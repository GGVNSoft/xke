#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

/* ============================================================
 * Dissasembly-Required v1.0.2  –  Interactive Disassembler
 * -----------------------------------------------------------
 * 16‑bit CPU, 5‑bit opcode, 32 instructions
 * New in 1.0.2:
 *   - Automatic labels for jump/call targets
 *   - Paged output for long listings
 *   - strings & stats commands
 *   - Hex numbers with 'h' suffix
 *   - Bugfixes from 1.0.1
 * ============================================================ */

#define MAX_CMD_LEN  256
#define MAX_PAT_LEN  1024
#define MAX_LABELS   2048
#define PAGE_ROWS    25          // rows per page (excluding progress bar)

static const char* mnemonics[] = {
    "LOAD", "ADD", "SUB", "AND", "OR", "XOR", "NOT", "CMP",
    "SHL", "SHR", "JMP", "JZ", "JNZ", "CALL", "RET", "HALT",
    "NOP", "PUSH","POP", "INC", "DEC", "MUL", "DIV", "MOD",
    "NEG", "MOV", "ADD_R","SUB_R","AND_R","OR_R","XOR_R","CMP_R"
};

static const char* spinner_frames[] = { "|", "/", "-", "\\" };
static int spinner_idx = 0;
static clock_t last_spinner_update = 0;
static const int SPINNER_INTERVAL_MS = 100;

// Global state
static uint8_t* binary_data = NULL;
static size_t    binary_size = 0;
static uint32_t  base_address = 0;
static int       little_endian = 1;
static int       use_colors = 1;
static int       running = 1;

// Label tracking
static uint32_t  label_addrs[MAX_LABELS];  // addresses that have a label
static int       label_count = 0;

/* ---------- ANSI helpers ---------- */
static void ansi_save_cursor(void) { printf("\033[s"); }
static void ansi_restore_cursor(void) { printf("\033[u"); }
static void ansi_goto_bottom(void) { printf("\033[999;1H"); }
static void ansi_clear_line(void) { printf("\033[2K"); }
static void ansi_hide_cursor(void) { printf("\033[?25l"); }
static void ansi_show_cursor(void) { printf("\033[?25h"); }

#define COLOR_RESET   (use_colors ? "\033[0m" : "")
#define COLOR_ADDR    (use_colors ? "\033[38;5;244m" : "")
#define COLOR_OPCODE  (use_colors ? "\033[1;36m" : "")
#define COLOR_REG     (use_colors ? "\033[1;32m" : "")
#define COLOR_IMM     (use_colors ? "\033[1;33m" : "")
#define COLOR_LABEL   (use_colors ? "\033[1;35m" : "")
#define COLOR_COMMENT (use_colors ? "\033[38;5;240m" : "")

/* ---------- Binary helpers ---------- */
static uint16_t read_word(size_t offset) {
    if (offset + 1 >= binary_size) return 0;
    uint16_t w;
    if (little_endian)
        w = binary_data[offset] | (binary_data[offset + 1] << 8);
    else
        w = (binary_data[offset] << 8) | binary_data[offset + 1];
    return w;
}

static unsigned get_opcode(uint16_t instr) { return (instr >> 11) & 0x1F; }
static unsigned get_reg(uint16_t instr) { return (instr >> 7) & 0xF; }
static int get_imm(uint16_t instr) {
    int raw = instr & 0x7F;
    if (raw & 0x40) raw -= 0x80;
    return raw;
}
static unsigned get_reg2(uint16_t instr) { return (instr >> 3) & 0xF; }

// Helper: convert string to number (supports 0x, 0X, and trailing 'h')
static unsigned long parse_number(const char* s) {
    char* end;
    unsigned long v = strtoul(s, &end, 0);
    if (end == s) {
        // try decimal with 'h' suffix?
        size_t len = strlen(s);
        if (len > 1 && (s[len - 1] == 'h' || s[len - 1] == 'H')) {
            char tmp[32];
            strncpy(tmp, s, len - 1); tmp[len - 1] = '\0';
            v = strtoul(tmp, &end, 16);
            if (end == tmp) return 0; // invalid
        }
    }
    return v;
}

/* ---------- Label management ---------- */
static void clear_labels(void) {
    label_count = 0;
}

static void add_label(uint32_t addr) {
    if (label_count >= MAX_LABELS) return;
    for (int i = 0; i < label_count; i++)
        if (label_addrs[i] == addr) return;
    label_addrs[label_count++] = addr;
}

static int has_label(uint32_t addr) {
    for (int i = 0; i < label_count; i++)
        if (label_addrs[i] == addr) return 1;
    return 0;
}

/* ---------- Pre-scan for labels (over the range) ---------- */
static void scan_labels(size_t offset, size_t len) {
    clear_labels();
    for (size_t i = 0; i < len; i += 2) {
        uint16_t instr = read_word(offset + i);
        unsigned op = get_opcode(instr);
        int imm = get_imm(instr);
        if (op == 0x0A || op == 0x0B || op == 0x0C || op == 0x0D) {
            // JMP, JZ, JNZ, CALL: target = imm (treated as absolute address in our simple CPU)
            uint32_t target = imm & 0x7F;
            // Only add label if target is within the loaded binary range
            if (target >= base_address && target < base_address + binary_size)
                add_label(target);
        }
    }
}

/* ---------- Disassemble one instruction (with label on address) ---------- */
static void disasm_one(FILE* out, uint32_t addr, uint16_t instr) {
    unsigned opcode = get_opcode(instr);
    unsigned reg = get_reg(instr);
    int      imm = get_imm(instr);
    int      is_stdout = (out == stdout);

    const char* c_reset = (is_stdout ? COLOR_RESET : "");
    const char* c_addr = (is_stdout ? COLOR_ADDR : "");
    const char* c_opcode = (is_stdout ? COLOR_OPCODE : "");
    const char* c_reg = (is_stdout ? COLOR_REG : "");
    const char* c_imm = (is_stdout ? COLOR_IMM : "");
    const char* c_label = (is_stdout ? COLOR_LABEL : "");
    const char* c_comment = (is_stdout ? COLOR_COMMENT : "");

    // Print label if present
    if (has_label(addr)) {
        fprintf(out, "%s%08X <%s_%04X>:%s\n", c_label, addr, "loc", addr, c_reset);
        fprintf(out, "          ");
    }
    else {
        fprintf(out, "%s%08X%s:  ", c_addr, addr, c_reset);
    }
    fprintf(out, "%s%04X%s  ", c_addr, instr, c_reset);

    if (opcode > 0x1F) {
        fprintf(out, "%s???%s (unknown opcode 0x%02X)\n", c_opcode, c_reset, opcode);
        return;
    }
    fprintf(out, "%s%-6s%s ", c_opcode, mnemonics[opcode], c_reset);

    switch (opcode) {
    case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05:
    case 0x07:
        fprintf(out, "%sr%u%s, %s0x%02X%s (%s%d%s)\n",
            c_reg, reg, c_reset, c_imm, imm & 0x7F, c_reset,
            c_comment, imm, c_reset);
        break;
    case 0x06: case 0x11: case 0x12: case 0x13: case 0x14: case 0x18:
        fprintf(out, "%sr%u%s\n", c_reg, reg, c_reset);
        break;
    case 0x08: case 0x09:
        fprintf(out, "%sr%u%s, %s%d%s\n", c_reg, reg, c_reset, c_imm, imm & 0x7F, c_reset);
        break;
    case 0x0A: // JMP addr
    {
        uint32_t target = imm & 0x7F;
        if (has_label(target))
            fprintf(out, "%s<loc_%04X>%s\n", c_label, target, c_reset);
        else
            fprintf(out, "%s0x%02X%s\n", c_imm, target, c_reset);
    }
    break;
    case 0x0B: case 0x0C: // JZ, JNZ
    {
        uint32_t target = imm & 0x7F;
        if (has_label(target))
            fprintf(out, "%sr%u%s, %s<loc_%04X>%s\n", c_reg, reg, c_reset, c_label, target, c_reset);
        else
            fprintf(out, "%sr%u%s, %s0x%02X%s\n", c_reg, reg, c_reset, c_imm, target, c_reset);
    }
    break;
    case 0x0D: // CALL addr
    {
        uint32_t target = imm & 0x7F;
        if (has_label(target))
            fprintf(out, "%s<loc_%04X>%s\n", c_label, target, c_reset);
        else
            fprintf(out, "%s0x%02X%s\n", c_imm, target, c_reset);
    }
    break;
    case 0x15: case 0x16: case 0x17:
        fprintf(out, "%sr%u%s, %s0x%02X%s (%s%d%s)\n",
            c_reg, reg, c_reset, c_imm, imm & 0x7F, c_reset,
            c_comment, imm, c_reset);
        break;
    case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
    {
        unsigned reg2 = get_reg2(instr);
        fprintf(out, "%sr%u%s, %sr%u%s\n", c_reg, reg, c_reset, c_reg, reg2, c_reset);
    }
    break;
    default:
        fprintf(out, "\n");
        break;
    }
}

/* ---------- Pause for page scroll ---------- */
static int wait_for_page_key(void) {
    printf("-- Press ENTER to continue, 'q' to quit listing --");
    fflush(stdout);
    int c = getchar();
    // Flush rest of line
    if (c != '\n') while (getchar() != '\n');
    return (c == 'q' || c == 'Q') ? 0 : 1;
}

/* ---------- Fixed progress bar ---------- */
static void update_progress_bar(size_t current, size_t total, int done) {
    ansi_goto_bottom();
    ansi_clear_line();
    if (done) {
        printf("Done. %zu instructions disassembled.\n", total);
        ansi_show_cursor();
        return;
    }
    clock_t now = clock();
    if ((now - last_spinner_update) * 1000 / CLOCKS_PER_SEC >= SPINNER_INTERVAL_MS) {
        spinner_idx = (spinner_idx + 1) % 4;
        last_spinner_update = now;
    }
    int pct = total ? (int)(current * 100 / total) : 100;
    int bar_width = 30;
    int filled = total ? (int)(current * bar_width / total) : bar_width;
    if (use_colors) printf("\033[32m");
    printf("Progress: [");
    for (int i = 0; i < bar_width; i++) putchar(i < filled ? '#' : ' ');
    printf("] %3d%%", pct);
    if (use_colors) printf("\033[0m");
    printf("  ");
    if (use_colors) printf("\033[33m");
    printf("%s", spinner_frames[spinner_idx]);
    if (use_colors) printf("\033[0m");
    fflush(stdout);
    ansi_restore_cursor();
}

/* ---------- Disassemble range with labels and paging ---------- */
static void disassemble_range(uint32_t start_addr, size_t len, FILE* outfile, int interactive_paging) {
    if (!binary_data) { printf("Error: no binary loaded.\n"); return; }
    if (start_addr < base_address) { printf("Error: start < base.\n"); return; }
    size_t offset = start_addr - base_address;
    if (offset >= binary_size) { printf("Error: start beyond end.\n"); return; }
    size_t max_len = binary_size - offset;
    if (len > max_len) { printf("Truncated to %zu bytes.\n", max_len); len = max_len; }
    if (len < 2) { printf("Need at least 2 bytes.\n"); return; }
    if (offset % 2) { printf("Aligning down.\n"); offset &= ~1; }

    // Pre-scan labels
    scan_labels(offset, len);

    size_t num_instr = len / 2;
    printf("Disassembly (%zu instructions):\n", num_instr);
    ansi_hide_cursor();

    int rows_since_page = 0;
    int page_active = interactive_paging && (outfile != stdout); // paging only for screen

    for (size_t i = 0; i < len; i += 2) {
        uint32_t addr = base_address + (uint32_t)(offset + i);
        uint16_t instr = read_word(offset + i);
        disasm_one(stdout, addr, instr);
        if (outfile) disasm_one(outfile, addr, instr);

        rows_since_page++;
        if (page_active && rows_since_page >= PAGE_ROWS && i + 2 < len) {
            ansi_show_cursor();
            if (!wait_for_page_key()) {
                ansi_hide_cursor();
                break; // user quit paging
            }
            ansi_hide_cursor();
            rows_since_page = 0;
        }

        if ((i / 2) % 10 == 0 || i + 2 >= len) {
            ansi_save_cursor();
            update_progress_bar(i / 2 + 1, num_instr, 0);
        }
    }

    ansi_goto_bottom();
    ansi_clear_line();
    printf("Done. %zu instructions disassembled.\n", num_instr);
    ansi_show_cursor();
}

/* ---------- Hexdump ---------- */
static void cmd_hexdump(uint32_t start_addr, size_t len) {
    if (!binary_data) { printf("No binary loaded.\n"); return; }
    if (start_addr < base_address) { printf("Error: start < base.\n"); return; }
    size_t offset = start_addr - base_address;
    if (offset >= binary_size) { printf("Error: start beyond end.\n"); return; }
    size_t max_len = binary_size - offset;
    if (len == 0 || len > max_len) len = max_len;

    printf("Hexdump of %zu bytes from 0x%08X:\n", len, start_addr);
    for (size_t i = 0; i < len; i += 16) {
        printf("%08X  ", base_address + (uint32_t)(offset + i));
        for (size_t j = 0; j < 16; j++) {
            if (i + j < len) printf("%02X ", binary_data[offset + i + j]);
            else printf("   ");
        }
        printf(" |");
        for (size_t j = 0; j < 16 && (i + j) < len; j++) {
            unsigned char c = binary_data[offset + i + j];
            putchar(isprint(c) ? c : '.');
        }
        printf("|\n");
    }
}

/* ---------- Strings extraction ---------- */
static void cmd_strings(int min_len) {
    if (!binary_data) { printf("No binary loaded.\n"); return; }
    printf("ASCII strings (min length %d):\n", min_len);
    int count = 0;
    for (size_t i = 0; i < binary_size; i++) {
        if (isprint(binary_data[i])) {
            size_t start = i;
            while (i < binary_size && isprint(binary_data[i])) i++;
            size_t len = i - start;
            if (len >= (size_t)min_len) {
                printf("%08X: ", base_address + (uint32_t)start);
                for (size_t j = 0; j < len; j++) putchar(binary_data[start + j]);
                putchar('\n');
                count++;
            }
        }
    }
    printf("%d strings found.\n", count);
}

/* ---------- Statistics ---------- */
static void cmd_stats() {
    if (!binary_data) { printf("No binary loaded.\n"); return; }
    size_t total = binary_size / 2;
    if (total == 0) { printf("Binary too small.\n"); return; }
    int counts[32] = { 0 };
    for (size_t off = 0; off + 1 < binary_size; off += 2) {
        uint16_t instr = read_word(off);
        unsigned op = get_opcode(instr);
        if (op < 32) counts[op]++;
    }
    printf("Instruction statistics (%zu instructions):\n", total);
    for (int i = 0; i < 32; i++) {
        if (counts[i] > 0)
            printf("  %-6s: %d (%.1f%%)\n", mnemonics[i], counts[i], 100.0 * counts[i] / total);
    }
}

/* ---------- Architecture table ---------- */
static void cmd_architecture() {
    printf("Opcode  Mnemonic    Format\n");
    for (int i = 0; i < 32; i++) {
        printf("0x%02X    %-8s ", i, mnemonics[i]);
        switch (i) {
        case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05:
        case 0x07: printf("r, imm\n"); break;
        case 0x06: case 0x11: case 0x12: case 0x13: case 0x14: case 0x18: printf("r\n"); break;
        case 0x08: case 0x09: printf("r, shift\n"); break;
        case 0x0A: case 0x0D: printf("addr\n"); break;
        case 0x0B: case 0x0C: printf("r, addr\n"); break;
        case 0x15: case 0x16: case 0x17: printf("r, imm\n"); break;
        case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: printf("r1, r2\n"); break;
        default: printf("\n"); break;
        }
    }
}

/* ---------- Load file ---------- */
static void load_file(const char* filename, uint32_t new_base) {
    FILE* fp = fopen(filename, "rb");
    if (!fp) { printf("Cannot open '%s'.\n", filename); return; }
    free(binary_data); binary_data = NULL; binary_size = 0;
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp); rewind(fp);
    if (size <= 0) { printf("Empty file.\n"); fclose(fp); return; }
    binary_data = (uint8_t*)malloc((size_t)size);
    if (!binary_data) { printf("Out of memory.\n"); fclose(fp); return; }
    size_t read = fread(binary_data, 1, size, fp);
    fclose(fp);
    binary_size = read;
    base_address = new_base;
    printf("Loaded '%s', %zu bytes, base=0x%X.\n", filename, binary_size, base_address);
}

/* ---------- Tokenize ---------- */
static int tokenize(char* s, char** argv, int max) {
    int argc = 0;
    while (*s && argc < max) {
        while (isspace(*s)) s++;
        if (!*s) break;
        argv[argc++] = s;
        while (*s && !isspace(*s)) s++;
        if (*s) *s++ = '\0';
    }
    return argc;
}

/* ---------- REPL ---------- */
static void exec_cmd(char* line) {
    char* argv[10];
    int argc = tokenize(line, argv, 10);
    if (!argc) return;

    if (!strcmp(argv[0], "help") || !strcmp(argv[0], "?")) {
        printf("Dissasembly-Required v1.0.2\n");
        printf("Commands:\n");
        printf("  load <file> [-b addr]       Load binary\n");
        printf("  disas [start] [len] [-o f]  Disassemble (with labels, paging)\n");
        printf("  save <filename>             Save full disassembly to file\n");
        printf("  hexdump [start] [len]       Hex dump (default: 256 bytes)\n");
        printf("  strings [min_len]           Extract ASCII strings (min 4)\n");
        printf("  stats                       Instruction statistics\n");
        printf("  search <hex_pattern>        Search for hex bytes\n");
        printf("  info                        File info\n");
        printf("  set base <addr>             Set base address\n");
        printf("  set endian <le|be>          Endianness\n");
        printf("  colors [on|off]             Toggle ANSI colors\n");
        printf("  architecture                Show ISA\n");
        printf("  exit / quit                 Exit\n");
    }
    else if (!strcmp(argv[0], "load")) {
        const char* fn = NULL; uint32_t base = 0;
        for (int i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "-b") && i + 1 < argc) base = parse_number(argv[++i]);
            else fn = argv[i];
        }
        if (fn) load_file(fn, base);
        else printf("Usage: load <file> [-b addr]\n");
    }
    else if (!strcmp(argv[0], "disas")) {
        if (!binary_data) { printf("Load a file first.\n"); return; }
        uint32_t start = base_address;
        size_t len = binary_size;
        const char* outfilename = NULL;
        FILE* outfile = NULL;
        int nums_found = 0;

        for (int i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "-o") && i + 1 < argc) {
                outfilename = argv[++i];
            }
            else {
                unsigned long val = parse_number(argv[i]);
                if (val == 0 && argv[i][0] != '0' && strcmp(argv[i], "0")) {
                    printf("Unknown argument: %s\n", argv[i]);
                    return;
                }
                if (nums_found == 0) { start = val; nums_found++; }
                else if (nums_found == 1) { len = val; nums_found++; }
                else { printf("Ignoring extra number: %s\n", argv[i]); }
            }
        }

        if (outfilename) {
            outfile = fopen(outfilename, "w");
            if (!outfile) { printf("Cannot open output file '%s'.\n", outfilename); return; }
            printf("Writing disassembly to '%s' ...\n", outfilename);
        }

        int do_paging = (outfile == NULL);
        disassemble_range(start, len, outfile, do_paging);

        if (outfile) {
            fclose(outfile);
            printf("Output saved to %s.\n", outfilename);
        }
    }
    else if (!strcmp(argv[0], "save")) {
        if (argc < 2) { printf("Usage: save <filename>\n"); return; }
        if (!binary_data) { printf("Load a file first.\n"); return; }
        FILE* outfile = fopen(argv[1], "w");
        if (!outfile) { printf("Cannot create '%s'.\n", argv[1]); return; }
        printf("Saving to '%s'...\n", argv[1]);
        disassemble_range(base_address, binary_size, outfile, 0);
        fclose(outfile);
        printf("Saved.\n");
    }
    else if (!strcmp(argv[0], "hexdump")) {
        if (!binary_data) { printf("No binary loaded.\n"); return; }
        uint32_t start = base_address;
        size_t len = binary_size;
        if (argc >= 2) start = parse_number(argv[1]);
        if (argc >= 3) len = parse_number(argv[2]);
        if (argc == 2 && (start - base_address) < binary_size)
            len = (binary_size - (start - base_address) < 256) ? binary_size - (start - base_address) : 256;
        cmd_hexdump(start, len);
    }
    else if (!strcmp(argv[0], "strings")) {
        if (!binary_data) { printf("No binary loaded.\n"); return; }
        int min_len = 4;
        if (argc >= 2) min_len = atoi(argv[1]);
        if (min_len < 1) min_len = 4;
        cmd_strings(min_len);
    }
    else if (!strcmp(argv[0], "stats")) {
        cmd_stats();
    }
    else if (!strcmp(argv[0], "search")) {
        if (argc < 2) { printf("Usage: search <hex_pattern>\n"); return; }
        char pattern[MAX_PAT_LEN] = { 0 };
        for (int i = 1; i < argc; i++) {
            strncat(pattern, argv[i], MAX_PAT_LEN - strlen(pattern) - 1);
            if (i < argc - 1) strncat(pattern, " ", MAX_PAT_LEN - strlen(pattern) - 1);
        }

        uint8_t bytes[MAX_PAT_LEN];
        size_t pat_len = 0;
        const char* p = pattern;
        while (*p) {
            while (isspace(*p)) p++;
            if (!*p) break;
            if (!isxdigit((unsigned char)*p) || !isxdigit((unsigned char)*(p + 1))) {
                printf("Invalid hex pattern.\n");
                return;
            }
            unsigned int byte;
            if (sscanf(p, "%2x", &byte) != 1) { printf("Error parsing hex.\n"); return; }
            if (pat_len >= MAX_PAT_LEN) { printf("Pattern too long.\n"); return; }
            bytes[pat_len++] = (uint8_t)byte;
            p += 2;
        }
        if (pat_len == 0) { printf("Empty pattern.\n"); return; }
        size_t found = 0;
        for (size_t i = 0; i + pat_len <= binary_size; i++) {
            if (memcmp(binary_data + i, bytes, pat_len) == 0) {
                printf("Found at offset 0x%zX (addr 0x%X)\n", i, base_address + (uint32_t)i);
                found++;
            }
        }
        if (found == 0) printf("Pattern not found.\n");
        else printf("%zu match(es).\n", found);
    }
    else if (!strcmp(argv[0], "info")) {
        if (!binary_data) printf("No binary loaded.\n");
        else printf("Size: %zu  Base: 0x%X  Endian: %s  Colors: %s\n",
            binary_size, base_address, little_endian ? "little" : "big", use_colors ? "on" : "off");
    }
    else if (!strcmp(argv[0], "set")) {
        if (argc < 3) { printf("Usage: set <base|endian> [value]\n"); return; }
        if (!strcmp(argv[1], "base")) {
            base_address = parse_number(argv[2]);
            printf("Base = 0x%X.\n", base_address);
        }
        else if (!strcmp(argv[1], "endian")) {
            if (!strcmp(argv[2], "le")) { little_endian = 1; printf("Little-endian.\n"); }
            else if (!strcmp(argv[2], "be")) { little_endian = 0; printf("Big-endian.\n"); }
            else printf("Expected 'le' or 'be'.\n");
        }
        else printf("Unknown setting.\n");
    }
    else if (!strcmp(argv[0], "colors")) {
        if (argc == 1) printf("Colors %s. Use 'colors on/off'.\n", use_colors ? "on" : "off");
        else if (!strcmp(argv[1], "on")) { use_colors = 1; printf("Colors enabled.\n"); }
        else if (!strcmp(argv[1], "off")) { use_colors = 0; printf("Colors disabled.\n"); }
        else printf("Usage: colors [on|off]\n");
    }
    else if (!strcmp(argv[0], "architecture")) {
        cmd_architecture();
    }
    else if (!strcmp(argv[0], "exit") || !strcmp(argv[0], "quit")) {
        running = 0;
    }
    else {
        printf("Unknown command. Type 'help'.\n");
    }
}

int main(int argc, char** argv) {
    printf("Dissasembly-Required v1.0.2  –  Interactive Disassembler\n");
    printf("Type 'help' for commands.\n");

    if (argc > 1) {
        const char* fn = NULL; uint32_t base = 0;
        for (int i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "-b") && i + 1 < argc) base = parse_number(argv[++i]);
            else fn = argv[i];
        }
        if (fn) load_file(fn, base);
    }

    char line[MAX_CMD_LEN];
    while (running) {
        printf("disasm> "); fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        line[strcspn(line, "\r\n")] = 0;
        exec_cmd(line);
    }

    free(binary_data);
    return 0;
}