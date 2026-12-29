#include "HTML.H"
#include "STRING.H"

static int lower_char(char c) {
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    return c;
}

static int tag_is(const char *p, u32 left, const char *name) {
    u32 i;
    if (!p || left < 2 || p[0] != '<') return 0;
    i = (p[1] == '/') ? 2 : 1;
    for (u32 j = 0; name[j]; j++, i++) {
        if (i >= left) return 0;
        if (lower_char(p[i]) != lower_char(name[j])) return 0;
    }
    return 1;
}

static void skip_to_gt(const char *src, u32 len, u32 *si) {
    while (*si < len && src[*si] != '>') (*si)++;
    if (*si < len) (*si)++;
}

int html_strip_to_text(const char *src, u32 src_len, char *dst, u32 dst_max) {
    if (!src || !dst || dst_max == 0) return -1;

    u32 si = 0, di = 0, adv = 1;
    int in_tag = 0, in_comment = 0, in_script = 0, in_style = 0;
    int last_space = 1;

    while (si < src_len && di + 1 < dst_max) {
        char c = src[si];
        adv = 1;

        if (!in_tag && !in_comment && !in_script && !in_style &&
            si + 3 < src_len && strncmp(src + si, "<!--", 4) == 0) {
            in_comment = 1;
            si += 4;
            continue;
        }
        if (in_comment) {
            if (si + 2 < src_len && src[si] == '-' && src[si + 1] == '-' &&
                src[si + 2] == '>') {
                in_comment = 0;
                si += 3;
            } else {
                si++;
            }
            continue;
        }

        if (!in_script && !in_style && !in_tag && c == '<') {
            u32 left = src_len - si;
            if (tag_is(src + si, left, "script")) {
                in_script = 1;
                in_tag = 1;
                si++;
                continue;
            }
            if (tag_is(src + si, left, "style")) {
                in_style = 1;
                in_tag = 1;
                si++;
                continue;
            }
        }
        if (in_script || in_style) {
            if (c == '<') {
                u32 left = src_len - si;
                if ((in_script && tag_is(src + si, left, "script")) ||
                    (in_style && tag_is(src + si, left, "style"))) {
                    in_script = 0;
                    in_style = 0;
                    in_tag = 0;
                    skip_to_gt(src, src_len, &si);
                    continue;
                }
            }
            si++;
            continue;
        }

        if (c == '<') { in_tag = 1; si++; continue; }
        if (c == '>') {
            in_tag = 0;
            if (di > 0 && dst[di - 1] != ' ' && dst[di - 1] != '\n') {
                dst[di++] = ' ';
                last_space = 1;
            }
            si++;
            continue;
        }
        if (in_tag) { si++; continue; }

        if (c == '&') {
            u32 left = src_len - si;
            if (left >= 5 && strncmp(src + si, "&amp;", 5) == 0) {
                c = '&'; adv = 5;
            } else if (left >= 6 && strncmp(src + si, "&nbsp;", 6) == 0) {
                c = ' '; adv = 6;
            } else if (left >= 4 && strncmp(src + si, "&lt;", 4) == 0) {
                c = '<'; adv = 4;
            } else if (left >= 4 && strncmp(src + si, "&gt;", 4) == 0) {
                c = '>'; adv = 4;
            } else if (left >= 6 && strncmp(src + si, "&quot;", 6) == 0) {
                c = '"'; adv = 6;
            } else if (left >= 5 && strncmp(src + si, "&#39;", 5) == 0) {
                c = '\''; adv = 5;
            } else if (left >= 4 && src[si + 1] == '#') {
                c = '?';
                adv = 2;
                while (si + adv < src_len && src[si + adv] != ';') adv++;
                if (si + adv < src_len) adv++;
            }
        }

        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!last_space) {
                dst[di++] = ' ';
                last_space = 1;
            }
        } else {
            dst[di++] = c;
            last_space = 0;
        }
        si += adv;
    }

    while (di > 0 && dst[di - 1] == ' ') di--;
    dst[di] = 0;
    return (int)di;
}
