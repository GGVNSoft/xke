/* ACPI: walk the firmware tables down to the power management block
 * and switch the machine off through it.  No AML interpreter here -
 * the static tables (RSDP -> RSDT/XSDT -> FADT -> DSDT) carry
 * everything needed for diagnostics and S5 poweroff. */
#include "ACPI.H"
#include "IO.H"
#include "STRING.H"
#include "SERIAL.H"
#include "PIT.H"

static struct {
    u64 rsdp, root, fadt, dsdt;
    int root_xsdt;      /* root entries are 64-bit (XSDT)      */
    u32 pm1a_cnt;       /* PM1a_CNT I/O port                   */
    u8  pm1_cnt_len;    /* register width in bytes             */
    u32 smi_cmd;        /* port that turns ACPI mode on        */
    u8  acpi_enable;    /* value written to SMI_CMD            */
    u8  sci_en;         /* PM1_CNT bit 0 as found at boot      */
    u8  slp_typa;       /* SLP_TYP for S5, from DSDT _S5_      */
    int have_s5;
} acpi;

/* ACPI tables are checksummed by summing every byte to zero. */
static int sum_ok(const u8 *p, u32 len) {
    u8 s = 0;
    if (!p || !len) return 0;
    for (u32 i = 0; i < len; i++) s += p[i];
    return s == 0;
}

static int sig_is(const u8 *p, const char *sig) {
    return p && memcmp(p, sig, 4) == 0;
}

static int rsdp_ok(const u8 *p) {
    if (!p || memcmp(p, "RSD PTR ", 8) != 0) return 0;
    return sum_ok(p, p[15] >= 2 ? 36 : 20);   /* rev 2+ adds 16 bytes */
}

/* The loader hands the pointer over; scan the legacy BIOS areas if
 * it could not find one (both lie below the 4 GB identity map). */
static u64 rsdp_scan(void) {
    for (u64 a = 0xE0000; a < 0x100000; a += 16)
        if (rsdp_ok((const u8 *)a)) return a;
    for (u64 a = 0x200000; a < 0x400000; a += 16)
        if (rsdp_ok((const u8 *)a)) return a;
    return 0;
}

static int root_find(void) {
    if (acpi.rsdp >= 0x100000000ULL) return -1;

    u8 rev = *(const u8 *)(acpi.rsdp + 15);
    u64 xsdt = rev >= 2 ? *(const u64 *)(acpi.rsdp + 24) : 0;
    u64 rsdt = *(const u32 *)(acpi.rsdp + 16);

    if (xsdt && xsdt < 0x100000000ULL) {
        const u8 *t = (const u8 *)xsdt;
        u32 len = *(const u32 *)(t + 4);
        if (sig_is(t, "XSDT") && len >= 36 && len < 0x400000 && sum_ok(t, len)) {
            acpi.root = xsdt;
            acpi.root_xsdt = 1;
            return 0;
        }
    }
    if (rsdt && rsdt < 0x100000000ULL) {
        const u8 *t = (const u8 *)rsdt;
        u32 len = *(const u32 *)(t + 4);
        if (sig_is(t, "RSDT") && len >= 36 && len < 0x400000 && sum_ok(t, len)) {
            acpi.root = rsdt;
            acpi.root_xsdt = 0;
            return 0;
        }
    }
    return -1;
}

/* The root table is a list of pointers; look for the FADT ("FACP"). */
static int fadt_find(void) {
    const u8 *t = (const u8 *)acpi.root;
    u32 len = *(const u32 *)(t + 4);
    u32 esz = acpi.root_xsdt ? 8 : 4;

    for (u32 off = 36; off + esz <= len; off += esz) {
        u64 e = acpi.root_xsdt ? *(const u64 *)(t + off) : *(const u32 *)(t + off);
        if (!e || e >= 0x100000000ULL) continue;
        const u8 *q = (const u8 *)e;
        u32 flen = *(const u32 *)(q + 4);
        if (!sig_is(q, "FACP") || flen < 76 || flen > 0x1000 || !sum_ok(q, flen))
            continue;
        acpi.fadt = e;
        return 0;
    }
    return -1;
}

/* Fixed ACPI power management: the PM1a_CNT port, the SMI that
 * enables ACPI mode, and the DSDT that holds the sleep types. */
static void fadt_parse(void) {
    const u8 *f = (const u8 *)acpi.fadt;
    u32 len = *(const u32 *)(f + 4);

    acpi.smi_cmd     = *(const u32 *)(f + 48);
    acpi.acpi_enable = f[52];
    acpi.pm1_cnt_len = f[89] ? f[89] : 2;
    acpi.pm1a_cnt    = *(const u32 *)(f + 64);
    if (!acpi.pm1a_cnt && len >= 172) {          /* X_PM1a_CNT_BLK */
        u64 x = *(const u64 *)(f + 164);
        if (x && x < 0x10000) acpi.pm1a_cnt = (u32)x;
    }
    acpi.dsdt = *(const u32 *)(f + 40);
    if (len >= 148) {                           /* X_Dsdt */
        u64 x = *(const u64 *)(f + 140);
        if (x) acpi.dsdt = x;
    }
}

/* PkgLength: bits 7:6 say how many bytes follow the first one. */
static u32 pkg_length(const u8 *p, u32 avail, u32 *used) {
    *used = 0;
    if (!avail) return 0;
    u32 extra = (p[0] >> 6) & 3;
    if (extra == 0) { *used = 1; return p[0] & 0x3F; }
    if (extra + 1 > avail) { *used = avail; return 0; }
    u32 v = p[0] & 0x0F;
    for (u32 i = 0; i < extra; i++) v |= (u32)p[1 + i] << (4 + 8 * i);
    *used = extra + 1;
    return v;
}

/* Minimal AML values: the battery methods return a Package of these. */
#define AML_ELEMS 16

typedef struct {
    int is_str;
    u32 num;
    const char *str;
    u32 slen;
} AmlElem;

typedef struct {
    int is_pkg;
    int is_str;
    u32 num;
    const char *str;
    u32 slen;
    int n;
    AmlElem e[AML_ELEMS];
} AmlVal;

static int aml_bad_op;      /* opcode the evaluator refused, for reports */

static u32 le32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

/* One expression: an integer, a string, or a Package of them.  Nested
 * packages and computed values are outside the battery subset. */
static int aml_expr(const u8 *p, u32 len, u32 *used, AmlVal *out) {
    *used = 0;
    if (!len) return -1;
    memset(out, 0, sizeof *out);

    switch (p[0]) {
    case 0x00: *used = 1; out->num = 0; return 0;              /* ZeroOp  */
    case 0x01: *used = 1; out->num = 1; return 0;              /* OneOp   */
    case 0x0A: if (len < 2) return -1;
               *used = 2; out->num = p[1]; return 0;           /* Byte    */
    case 0x0B: if (len < 3) return -1;
               *used = 3; out->num = (u32)p[1] | ((u32)p[2] << 8); return 0;
    case 0x0C: if (len < 5) return -1;
               *used = 5; out->num = le32(p + 1); return 0;    /* DWord   */
    case 0x0D: {                                               /* String  */
        u32 i = 1;
        while (i < len && p[i]) i++;
        if (i >= len) return -1;
        *used = i + 1;
        out->is_str = 1;
        out->str = (const char *)p + 1;
        out->slen = i - 1;
        return 0;
    }
    case 0x12: {                                               /* Package */
        u32 u2 = 0;
        u32 plen = pkg_length(p + 1, len - 1, &u2);
        u32 q = 1 + u2;
        if (!u2 || plen < u2 + 1 || q >= len) return -1;
        u32 n = p[q++];
        if (n > AML_ELEMS) return -1;
        out->is_pkg = 1;
        out->n = (int)n;
        for (u32 k = 0; k < n; k++) {
            u32 eu = 0;
            AmlVal v;
            int rc = aml_expr(p + q, len - q, &eu, &v);
            if (rc) return rc;
            if (v.is_pkg) { aml_bad_op = 0x12; return -2; }
            q += eu;
            out->e[k].is_str = v.is_str;
            out->e[k].num = v.num;
            out->e[k].str = v.str;
            out->e[k].slen = v.slen;
        }
        *used = q;
        return 0;
    }
    default:
        aml_bad_op = p[0];
        return -2;
    }
}

/* Name(_S5_, Package(...)): the first element is SLP_TYPa. */
static void s5_parse(void) {
    acpi.have_s5 = 0;
    if (!acpi.dsdt || acpi.dsdt >= 0x100000000ULL) return;

    const u8 *t = (const u8 *)acpi.dsdt;
    u32 len = *(const u32 *)(t + 4);
    if (!sig_is(t, "DSDT") || len < 48 || len > 0x1000000 || !sum_ok(t, len))
        return;

    for (u32 i = 36; i + 12 < len; i++) {
        if (memcmp(t + i, "_S5_", 4) != 0) continue;
        if (t[i - 1] != 0x08) continue;            /* NameOp before it */
        u32 p = i + 4;
        if (p >= len || t[p] != 0x12) continue;    /* PackageOp        */
        p++;
        u32 used;
        pkg_length(t + p, len - p, &used);         /* size, unused     */
        p += used;
        if (p >= len || t[p] == 0) continue;       /* no elements      */
        p++;                                       /* skip NumElements */

        AmlVal v;
        if (aml_expr(t + p, len - p, &used, &v) != 0 || v.is_pkg) continue;
        acpi.slp_typa = (u8)(v.num & 7);           /* SLP_TYP is 3 bits */
        acpi.have_s5 = 1;
        return;
    }
}

/* ---- battery (PNP0C0A) --------------------------------------------
 * Find the battery device by its _HID and run _BIF/_BST: both are
 * zero-argument methods that Return a Package.  The numbers usually
 * come out of EC fields; when a method does more than that, the
 * evaluator reports the opcode instead of guessing a value. */
#define HID_PNP0C0A 0x41D00C0Au        /* EISAID("PNP0C0A") */

static struct {
    int found;          /* 0 = device seen, -1 = no battery        */
    int src;            /* 0 = DSDT, 1 = SSDT                      */
    int bif_err, bst_err;
    u32 unit, design, full, voltage, warn, low;
    const char *model;
    u32 model_len;
    u32 state, rate, remaining, pvoltage;
} batt;

/* Name(_HID, <EISAID constant or "PNP0C0A" string>) */
static int hid_find(const u8 *t, u32 len, u32 *pos) {
    for (u32 i = 0; i + 14 < len; i++) {
        if (t[i] != 0x08 || memcmp(t + i + 1, "_HID", 4)) continue;
        u32 p = i + 5;
        if (t[p] == 0x0C && p + 5 <= len && le32(t + p + 1) == HID_PNP0C0A) {
            *pos = i;
            return 0;
        }
        if (t[p] == 0x0D && p + 8 <= len &&
            memcmp(t + p + 1, "PNP0C0A", 7) == 0) {
            *pos = i;
            return 0;
        }
    }
    return -1;
}

/* The next device begins where the next _HID does. */
static u32 hid_limit(const u8 *t, u32 len, u32 from) {
    for (u32 i = from + 14; i + 14 < len; i++)
        if (t[i] == 0x08 && !memcmp(t + i + 1, "_HID", 4)) return i;
    return len;
}

/* MethodOp PkgLength "_NAME" MethodFlags ... -> body bounds. */
static int method_find(const u8 *t, u32 len, u32 from, u32 limit,
                       const char *name, u32 *body, u32 *blen) {
    for (u32 i = from; i + 8 < limit; i++) {
        if (t[i] != 0x14) continue;
        u32 used = 0;
        u32 plen = pkg_length(t + i + 1, len - i - 1, &used);
        if (!used || plen < used + 6 || i + 1 + plen > len) continue;
        u32 ns = i + 1 + used;                     /* NameString      */
        if (memcmp(t + ns, name, 4)) continue;
        if (t[ns + 4] & 7) continue;               /* takes arguments */
        *body = ns + 5;
        *blen = i + 1 + plen - (ns + 5);           /* plen skips the opcode */
        return 0;
    }
    return -1;
}

/* Run a zero-argument method body: Return(<expr>) is all _BIF/_BST
 * need; If, Store or Field access are refused, not interpreted. */
static int aml_run(const u8 *p, u32 len, AmlVal *out) {
    for (u32 i = 0; i < len; i++) {
        if (p[i] != 0xA4) {                        /* ReturnOp only   */
            aml_bad_op = p[i];
            return -2;
        }
        u32 used = 0;
        return aml_expr(p + i + 1, len - i - 1, &used, out);
    }
    return -3;                                     /* no Return       */
}

static void bif_take(const AmlVal *v) {
    if (v->n >= 5) {
        batt.unit = v->e[0].num;                   /* 0 = mW, 1 = mA  */
        batt.design = v->e[1].num;
        batt.full = v->e[2].num;
        batt.voltage = v->e[4].num;
    }
    if (v->n >= 7) {
        batt.warn = v->e[5].num;
        batt.low = v->e[6].num;
    }
    if (v->n >= 10 && v->e[9].is_str) {
        batt.model = v->e[9].str;
        batt.model_len = v->e[9].slen;
    }
}

static void bst_take(const AmlVal *v) {
    if (v->n >= 4) {
        batt.state = v->e[0].num;
        batt.rate = v->e[1].num;
        batt.remaining = v->e[2].num;
        batt.pvoltage = v->e[3].num;
    }
}

static int eval_into(const u8 *t, u32 len, u32 from, u32 limit,
                     const char *name, void (*take)(const AmlVal *)) {
    u32 body = 0, blen = 0;
    AmlVal v;

    if (method_find(t, len, from, limit, name, &body, &blen) != 0)
        return -1;
    int rc = aml_run(t + body, blen, &v);
    if (rc) return rc;
    if (!v.is_pkg) return -4;
    take(&v);
    return 0;
}

int acpi_battery_scan(const u64 *tables, int n) {
    memset(&batt, 0, sizeof batt);
    batt.found = -1;
    batt.bif_err = batt.bst_err = -1;

    for (int ti = 0; ti < n; ti++) {
        u64 a = tables[ti];
        if (!a || a >= 0x100000000ULL) continue;
        const u8 *t = (const u8 *)a;
        u32 len = *(const u32 *)(t + 4);
        if (len < 48 || len > 0x1000000) continue;
        if (memcmp(t, "DSDT", 4) && memcmp(t, "SSDT", 4)) continue;
        if (!sum_ok(t, len)) continue;

        u32 hid;
        if (hid_find(t, len, &hid) != 0) continue;

        u32 lim = hid_limit(t, len, hid);
        batt.found = 0;
        batt.src = ti ? 1 : 0;
        batt.bif_err = eval_into(t, len, hid, lim, "_BIF", bif_take);
        batt.bst_err = eval_into(t, len, hid, lim, "_BST", bst_take);
        return 0;
    }
    return -1;
}

/* DSDT plus every SSDT the root table lists. */
int acpi_battery(void) {
    u64 tbl[16];
    int n = 0;

    if (acpi.dsdt) tbl[n++] = acpi.dsdt;
    if (acpi.root) {
        const u8 *t = (const u8 *)acpi.root;
        u32 len = *(const u32 *)(t + 4);
        u32 esz = acpi.root_xsdt ? 8 : 4;
        for (u32 off = 36; off + esz <= len && n < 16; off += esz) {
            u64 e = acpi.root_xsdt ? *(const u64 *)(t + off)
                                   : *(const u32 *)(t + off);
            if (!e || e >= 0x100000000ULL) continue;
            const u8 *q = (const u8 *)e;
            if (memcmp(q, "SSDT", 4)) continue;
            u32 l = *(const u32 *)(q + 4);
            if (l < 48 || l > 0x1000000 || !sum_ok(q, l)) continue;
            tbl[n++] = e;
        }
    }
    return acpi_battery_scan(tbl, n);
}

static void batt_err(const char *what, int err) {
    serial_puts("  ");
    serial_puts(what);
    if (err == -1) { serial_puts(": not found\n"); return; }
    if (err == -2) {
        serial_puts(": unsupported opcode 0x");
        serial_hex(aml_bad_op, 2);
        serial_puts("\n");
        return;
    }
    if (err == -3) { serial_puts(": no Return\n"); return; }
    serial_puts(": not a package\n");
}

void acpi_battery_dump(void) {
    if (batt.found != 0) {
        serial_puts("battery: no PNP0C0A device\n");
        return;
    }
    serial_puts("battery: PNP0C0A in ");
    serial_puts(batt.src ? "SSDT\n" : "DSDT\n");

    if (batt.bif_err == 0) {
        serial_puts("  _BIF: unit=");
        serial_puts(batt.unit ? "mA" : "mW");
        serial_puts(" design=");   serial_dec(batt.design);
        serial_puts(" full=");     serial_dec(batt.full);
        serial_puts(" voltage=");  serial_dec(batt.voltage);
        serial_puts(" warn=");     serial_dec(batt.warn);
        serial_puts(" low=");      serial_dec(batt.low);
        serial_puts("\n");
        if (batt.model && batt.model_len) {
            serial_puts("        model=");
            for (u32 i = 0; i < batt.model_len && i < 32; i++)
                serial_putc(batt.model[i]);
            serial_puts("\n");
        }
    } else batt_err("_BIF", batt.bif_err);

    if (batt.bst_err == 0) {
        serial_puts("  _BST: ");
        serial_puts(batt.state & 1 ? "discharging"
                   : batt.state & 2 ? "charging"
                   : batt.state & 4 ? "critical" : "idle");
        serial_puts(" rate=");      serial_dec(batt.rate);
        serial_puts(" remaining="); serial_dec(batt.remaining);
        serial_puts(" voltage=");   serial_dec(batt.pvoltage);
        serial_puts("\n");
    } else batt_err("_BST", batt.bst_err);
}

static u32 pm1_read(void) {
    if (acpi.pm1_cnt_len >= 4) return inl((u16)acpi.pm1a_cnt);
    return inw((u16)acpi.pm1a_cnt);
}

static void pm1_write(u32 v) {
    if (acpi.pm1_cnt_len >= 4) outl((u16)acpi.pm1a_cnt, v);
    else outw((u16)acpi.pm1a_cnt, (u16)v);
}

int acpi_init(u64 rsdp) {
    memset(&acpi, 0, sizeof acpi);

    acpi.rsdp = rsdp;
    if (!rsdp_ok((const u8 *)acpi.rsdp)) acpi.rsdp = rsdp_scan();
    if (!rsdp_ok((const u8 *)acpi.rsdp)) { acpi.rsdp = 0; return -1; }

    if (root_find() != 0) return -1;
    if (fadt_find() != 0) return -2;
    fadt_parse();
    if (!acpi.pm1a_cnt) return -3;
    if (acpi.pm1_cnt_len > 4) acpi.pm1_cnt_len = 4;
    s5_parse();

    acpi.sci_en = (u8)(pm1_read() & 1);
    return 0;
}

void acpi_dump(void) {
    serial_puts("ACPI: rsdp = 0x"); serial_hex(acpi.rsdp, 16); serial_puts("\n");
    serial_puts("  root    = 0x");   serial_hex(acpi.root, 16);
    serial_puts(acpi.root_xsdt ? " (XSDT)\n" : " (RSDT)\n");
    serial_puts("  fadt    = 0x");   serial_hex(acpi.fadt, 16); serial_puts("\n");
    serial_puts("  pm1a_cnt= 0x");   serial_hex(acpi.pm1a_cnt, 4);
    serial_puts("  len=");           serial_dec(acpi.pm1_cnt_len); serial_puts("\n");
    serial_puts("  sci_en  = ");     serial_dec(acpi.sci_en);      serial_puts("\n");
    serial_puts("  smi_cmd = 0x");   serial_hex(acpi.smi_cmd, 4);
    serial_puts("  enable=0x");      serial_hex(acpi.acpi_enable, 2); serial_puts("\n");
    serial_puts("  dsdt    = 0x");   serial_hex(acpi.dsdt, 16); serial_puts("\n");
    serial_puts("  s5 slp_typa = "); serial_dec(acpi.slp_typa);
    serial_puts(acpi.have_s5 ? "\n" : " (no _S5_)\n");
    if (!acpi.pm1a_cnt) serial_puts("  no PM1a_CNT: poweroff unavailable\n");
}

/* S5: ask the firmware for sleep state 5 through PM1a_CNT.  QEMU
 * drops the VM on this write; real hardware does the same via SMI. */
int acpi_poweroff(void) {
    if (!acpi.pm1a_cnt) return -1;
    if (!acpi.have_s5) return -3;

    u32 v = pm1_read();
    if (!(v & 1) && acpi.smi_cmd && acpi.acpi_enable) {
        outb((u16)acpi.smi_cmd, acpi.acpi_enable);   /* ACPI_ENABLE  */
        for (int i = 0; i < 50 && !(pm1_read() & 1); i++) pit_msleep(1);
    }
    if (!(pm1_read() & 1)) return -2;                /* SCI never came up */

    v &= ~((7u << 10) | (1u << 13));                 /* SLP_TYPa, SLP_EN */
    v |= ((u32)acpi.slp_typa << 10) | (1u << 13);
    cli();
    pm1_write(v);
    for (;;) hlt();
    return 0;                                        /* not reached */
}
