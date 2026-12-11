#include "fmt.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} FmtBuf;

// Appends `n` bytes to the formatting buffer.
static void fb_append_n(FmtBuf *fb, const char *s, size_t n) {
    if (fb->len + n + 1 > fb->cap) {
        size_t ncap = (fb->cap == 0) ? 512 : fb->cap * 2;
        while (ncap < fb->len + n + 1) ncap *= 2;
        fb->data = (char *)realloc(fb->data, ncap);
        fb->cap = ncap;
    }
    memcpy(fb->data + fb->len, s, n);
    fb->len += n;
    fb->data[fb->len] = '\0';
}

// Appends `indent` levels of indentation (4 spaces per level).
static void fb_append_indent(FmtBuf *fb, int indent) {
    for (int i = 0; i < indent; i++) {
        fb_append_n(fb, "    ", 4);
    }
}

// Counts brace delta `{` (+1) / `}` (-1) on a line while ignoring strings and `//`.
static void count_line_braces(const char *line, size_t len, int *leading_closes, int *net_delta) {
    int closes = 0;
    size_t i = 0;
    while (i < len && line[i] == '}') {
        closes++;
        i++;
        while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    }
    *leading_closes = closes;

    int delta = 0;
    bool in_str = false;
    bool in_char = false;
    for (size_t j = 0; j < len; j++) {
        char c = line[j];
        if (!in_str && !in_char && c == '/' && j + 1 < len && line[j + 1] == '/') {
            break; // comment to end of line
        }
        if (in_str) {
            if (c == '\\' && j + 1 < len) { j++; continue; }
            if (c == '"') in_str = false;
            continue;
        }
        if (in_char) {
            if (c == '\\' && j + 1 < len) { j++; continue; }
            if (c == '\'') in_char = false;
            continue;
        }
        if (c == '"') { in_str = true; continue; }
        if (c == '\'') { in_char = true; continue; }
        if (c == '{') delta++;
        else if (c == '}') delta--;
    }
    *net_delta = delta;
}

// Formats a complete Crux source file (4 spaces, `else` on a new line, preserves `//`).
char *crux_format_source(const char *source) {
    FmtBuf out = {0};
    fb_append_n(&out, "", 0);

    int indent = 0;
    int consecutive_blanks = 0;
    const char *p = source;

    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t raw_len = (nl != NULL) ? (size_t)(nl - p) : strlen(p);

        // Strip optional '\r' and leading/trailing whitespace
        size_t start = 0;
        while (start < raw_len && (p[start] == ' ' || p[start] == '\t' || p[start] == '\r')) {
            start++;
        }
        size_t end = raw_len;
        while (end > start && (p[end - 1] == ' ' || p[end - 1] == '\t' || p[end - 1] == '\r')) {
            end--;
        }

        const char *trimmed = p + start;
        size_t tlen = end - start;

        if (tlen == 0) {
            if (out.len > 0 && consecutive_blanks == 0) {
                fb_append_n(&out, "\n", 1);
                consecutive_blanks++;
            }
        } else {
            consecutive_blanks = 0;

            // Crux rule: if `} else ...` is on the same line, split onto two lines
            if (tlen > 5 && trimmed[0] == '}') {
                size_t k = 1;
                while (k < tlen && (trimmed[k] == ' ' || trimmed[k] == '\t')) k++;
                if (k + 4 <= tlen && memcmp(trimmed + k, "else", 4) == 0 &&
                    (k + 4 == tlen || !isalnum((unsigned char)trimmed[k + 4]))) {
                    if (indent > 0) indent--;
                    fb_append_indent(&out, indent);
                    fb_append_n(&out, "}\n", 2);

                    const char *else_part = trimmed + k;
                    size_t else_len = tlen - k;
                    int lc = 0, delta = 0;
                    count_line_braces(else_part, else_len, &lc, &delta);
                    fb_append_indent(&out, indent);
                    fb_append_n(&out, else_part, else_len);
                    fb_append_n(&out, "\n", 1);
                    indent += delta;
                    if (indent < 0) indent = 0;
                    goto next_line;
                }
            }

            int leading_closes = 0;
            int net_delta = 0;
            count_line_braces(trimmed, tlen, &leading_closes, &net_delta);

            int line_indent = indent - leading_closes;
            if (line_indent < 0) line_indent = 0;

            fb_append_indent(&out, line_indent);
            fb_append_n(&out, trimmed, tlen);
            fb_append_n(&out, "\n", 1);

            indent += net_delta;
            if (indent < 0) indent = 0;
        }

    next_line:
        if (nl == NULL) break;
        p = nl + 1;
    }

    // Strip trailing blank lines (keep exactly one '\n')
    while (out.len > 1 && out.data[out.len - 1] == '\n' && out.data[out.len - 2] == '\n') {
        out.data[--out.len] = '\0';
    }
    return out.data;
}
