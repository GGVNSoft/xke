#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

static uint64_t parse_u64(const char *s, int *ok) {
    if (ok) *ok = 1;
    if (!s || !*s) {
        if (ok) *ok = 0;
        return 0;
    }

    int neg = 0;
    if (*s == '-') {
        neg = 1;
        s++;
    } else if (*s == '+') {
        s++;
    }

    uint64_t val = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (!*s) { if (ok) *ok = 0; return 0; }
        while (*s) {
            uint64_t d;
            if (*s >= '0' && *s <= '9') d = (uint64_t)(*s - '0');
            else if (*s >= 'a' && *s <= 'f') d = (uint64_t)(*s - 'a' + 10);
            else if (*s >= 'A' && *s <= 'F') d = (uint64_t)(*s - 'A' + 10);
            else if (*s == '_') { s++; continue; }
            else { if (ok) *ok = 0; return 0; }
            val = (val << 4) | d;
            s++;
        }
    } else if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) {
        s += 2;
        if (!*s) { if (ok) *ok = 0; return 0; }
        while (*s) {
            if (*s == '0' || *s == '1') val = (val << 1) | (uint64_t)(*s - '0');
            else if (*s == '_') { s++; continue; }
            else { if (ok) *ok = 0; return 0; }
            s++;
        }
    } else if (s[0] == '0' && (s[1] == 'o' || s[1] == 'O')) {
        s += 2;
        if (!*s) { if (ok) *ok = 0; return 0; }
        while (*s) {
            if (*s >= '0' && *s <= '7') val = (val << 3) | (uint64_t)(*s - '0');
            else if (*s == '_') { s++; continue; }
            else { if (ok) *ok = 0; return 0; }
            s++;
        }
    } else {
        if (!*s) { if (ok) *ok = 0; return 0; }
        while (*s) {
            if (*s >= '0' && *s <= '9') val = val * 10ULL + (uint64_t)(*s - '0');
            else if (*s == '_') { s++; continue; }
            else { if (ok) *ok = 0; return 0; }
            s++;
        }
    }

    return neg ? (uint64_t)(-(int64_t)val) : val;
}

static void print_bin64(uint64_t v) {
    for (int i = 63; i >= 0; i--) {
        putchar((v & (1ULL << i)) ? '1' : '0');
        if (i > 0 && (i % 8) == 0) putchar('_');
    }
}

static void print_result(uint64_t v) {
    printf("dec: %llu\n", (unsigned long long)v);
    printf("hex: 0x%llx\n", (unsigned long long)v);
    printf("oct: 0%llo\n", (unsigned long long)v);
    printf("bin: ");
    print_bin64(v);
    putchar('\n');
}

static void print_usage(void) {
    printf("usage:\n");
    printf("  xcp <val> <op> <val>   (+ - * / %% & | ^ << >>)\n");
    printf("  xcp ~ <val>            (bitwise NOT)\n");
    printf("  xcp align <step> <val> (round up to step)\n");
    printf("  xcp <val>              (convert dec/hex/bin/oct)\n");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    int ok = 0;
    if (argc == 2) {
        uint64_t v = parse_u64(argv[1], &ok);
        if (!ok) { printf("xcp: bad number '%s'\n", argv[1]); return 1; }
        print_result(v);
        return 0;
    }

    if (strcmp(argv[1], "~") == 0 && argc >= 3) {
        uint64_t v = parse_u64(argv[2], &ok);
        if (!ok) { printf("xcp: bad number '%s'\n", argv[2]); return 1; }
        print_result(~v);
        return 0;
    }

    if (strcmp(argv[1], "align") == 0 && argc >= 4) {
        int ok1 = 0, ok2 = 0;
        uint64_t step = parse_u64(argv[2], &ok1);
        uint64_t val = parse_u64(argv[3], &ok2);
        if (!ok1 || !ok2 || step == 0) {
            printf("xcp: bad align args\n");
            return 1;
        }
        uint64_t aligned = ((val + step - 1ULL) / step) * step;
        print_result(aligned);
        return 0;
    }

    if (argc >= 4) {
        int ok1 = 0, ok2 = 0;
        uint64_t a = parse_u64(argv[1], &ok1);
        const char *op = argv[2];
        uint64_t b = parse_u64(argv[3], &ok2);
        if (!ok1 || !ok2) {
            printf("xcp: bad operands\n");
            return 1;
        }

        uint64_t res = 0;
        if (strcmp(op, "+") == 0) res = a + b;
        else if (strcmp(op, "-") == 0) res = a - b;
        else if (strcmp(op, "*") == 0) res = a * b;
        else if (strcmp(op, "/") == 0) {
            if (b == 0) { printf("xcp: division by zero\n"); return 1; }
            res = a / b;
        } else if (strcmp(op, "%") == 0) {
            if (b == 0) { printf("xcp: modulo by zero\n"); return 1; }
            res = a % b;
        } else if (strcmp(op, "&") == 0) res = a & b;
        else if (strcmp(op, "|") == 0) res = a | b;
        else if (strcmp(op, "^") == 0) res = a ^ b;
        else if (strcmp(op, "<<") == 0) res = (b < 64) ? (a << b) : 0;
        else if (strcmp(op, ">>") == 0) res = (b < 64) ? (a >> b) : 0;
        else {
            printf("xcp: unknown op '%s'\n", op);
            return 1;
        }

        print_result(res);
        return 0;
    }

    print_usage();
    return 1;
}
