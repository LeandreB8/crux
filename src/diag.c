#define _POSIX_C_SOURCE 200809L

#include "diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ANSI escape codes for terminal styling (enabled only on interactive TTYs).
#define ANSI_RESET   "\033[0m"
#define ANSI_BOLD    "\033[1m"
#define ANSI_RED     "\033[1;31m"
#define ANSI_YELLOW  "\033[1;33m"
#define ANSI_BLUE    "\033[1;34m"
#define ANSI_CYAN    "\033[1;36m"

typedef struct {
    const char *filename;
    const char *source;
} DiagSourceEntry;

#define DIAG_MAX_SOURCES 128

static DiagSourceEntry g_sources[DIAG_MAX_SOURCES];
static size_t g_source_count = 0;
static int g_error_count = 0;
static int g_warning_count = 0;
static bool g_compact_mode = false;
static bool g_limit_notified = false;

// Returns true if ANSI color output should be used on stderr.
static bool diag_use_color(void) {
    if (g_compact_mode) {
        return false;
    }
    const char *no_color = getenv("NO_COLOR");
    if (no_color != NULL && no_color[0] != '\0') {
        return false;
    }
    return isatty(STDERR_FILENO) != 0;
}

// Resets diagnostic counters and registered source buffers.
void diag_reset(void) {
    g_source_count = 0;
    g_error_count = 0;
    g_warning_count = 0;
    g_limit_notified = false;
}

// Registers or updates the source text for a given filename.
void diag_register_source(const char *filename, const char *source) {
    if (filename == NULL || source == NULL) {
        return;
    }
    for (size_t i = 0; i < g_source_count; i++) {
        if (strcmp(g_sources[i].filename, filename) == 0) {
            g_sources[i].source = source;
            return;
        }
    }
    if (g_source_count < DIAG_MAX_SOURCES) {
        g_sources[g_source_count].filename = filename;
        g_sources[g_source_count].source = source;
        g_source_count++;
    }
}

// Enables or disables compact single-line diagnostic formatting.
void diag_set_compact(bool compact) {
    g_compact_mode = compact;
}

// Looks up the registered source text for a filename (NULL if unavailable).
static const char *diag_find_source(const char *filename) {
    if (filename == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < g_source_count; i++) {
        if (strcmp(g_sources[i].filename, filename) == 0) {
            return g_sources[i].source;
        }
    }
    return NULL;
}

// Locates the start pointer and byte length of 1-based line `target_line` in `src`.
static bool diag_get_line(const char *src, int target_line,
                          const char **out_start, size_t *out_len) {
    if (src == NULL || target_line < 1) {
        return false;
    }
    int cur = 1;
    const char *p = src;
    while (*p != '\0' && cur < target_line) {
        if (*p == '\n') {
            cur++;
        }
        p++;
    }
    if (cur != target_line) {
        return false;
    }
    const char *end = p;
    while (*end != '\0' && *end != '\n' && *end != '\r') {
        end++;
    }
    *out_start = p;
    *out_len = (size_t)(end - p);
    return true;
}

// Returns the number of decimal digits needed to print a positive line number.
static int diag_num_width(int n) {
    int w = 1;
    while (n >= 10) {
        n /= 10;
        w++;
    }
    return w;
}

// Reports a rich Rust/Clang-style diagnostic (or compact single-line for LSP).
void diag_report(DiagLevel level, const char *filename, int line, int col,
                 int span_len, const char *message, const char *help) {
    if (level == DIAG_ERROR) {
        if (g_error_count >= CRUX_MAX_ERRORS) {
            if (!g_limit_notified && !g_compact_mode) {
                g_limit_notified = true;
                bool color = diag_use_color();
                fprintf(stderr, "%snote%s: too many errors emitted (%d), stopping now\n",
                        color ? ANSI_CYAN : "", color ? ANSI_RESET : "",
                        CRUX_MAX_ERRORS);
            }
            return;
        }
        g_error_count++;
    } else if (level == DIAG_WARNING) {
        g_warning_count++;
    }

    const char *fname = (filename != NULL) ? filename : "<input>";
    if (line < 1) line = 1;
    if (col < 1) col = 1;
    if (span_len < 1) span_len = 1;

    const char *level_str = "error";
    const char *level_color = ANSI_RED;
    if (level == DIAG_WARNING) {
        level_str = "warning";
        level_color = ANSI_YELLOW;
    } else if (level == DIAG_NOTE) {
        level_str = "note";
        level_color = ANSI_CYAN;
    }

    // Compact mode for LSP (`filename:line:col: error: message`).
    if (g_compact_mode) {
        if (help != NULL && help[0] != '\0') {
            fprintf(stderr, "%s:%d:%d: %s: %s (%s)\n",
                    fname, line, col, level_str, message, help);
        } else {
            fprintf(stderr, "%s:%d:%d: %s: %s\n",
                    fname, line, col, level_str, message);
        }
        return;
    }

    bool color = diag_use_color();
    const char *c_reset = color ? ANSI_RESET : "";
    const char *c_bold = color ? ANSI_BOLD : "";
    const char *c_lvl = color ? level_color : "";
    const char *c_blue = color ? ANSI_BLUE : "";
    const char *c_cyan = color ? ANSI_CYAN : "";

    // Header: `error: message`
    fprintf(stderr, "%s%s%s%s: %s%s\n",
            c_lvl, level_str, c_reset, c_bold, message, c_reset);

    int gutter = diag_num_width(line);
    if (gutter < 2) {
        gutter = 2;
    }

    // Location: `  --> file.crx:line:col`
    fprintf(stderr, "%*s%s-->%s %s:%d:%d\n",
            gutter, "", c_blue, c_reset, fname, line, col);

    // Optional source snippet with caret underline.
    const char *src = diag_find_source(fname);
    const char *line_start = NULL;
    size_t line_len = 0;
    if (diag_get_line(src, line, &line_start, &line_len)) {
        fprintf(stderr, "%*s %s|%s\n", gutter, "", c_blue, c_reset);
        fprintf(stderr, "%s%*d |%s %.*s\n",
                c_blue, gutter, line, c_reset, (int)line_len, line_start);

        // Caret line aligned with tabs preserved from the source line.
        fprintf(stderr, "%*s %s|%s ", gutter, "", c_blue, c_reset);
        int target_col = col - 1;
        for (int i = 0; i < target_col; i++) {
            if ((size_t)i < line_len && line_start[i] == '\t') {
                fputc('\t', stderr);
            } else {
                fputc(' ', stderr);
            }
        }
        fprintf(stderr, "%s^", c_lvl);
        for (int i = 1; i < span_len; i++) {
            fputc('~', stderr);
        }
        fprintf(stderr, "%s\n", c_reset);
    }

    // Optional actionable help hint.
    if (help != NULL && help[0] != '\0') {
        fprintf(stderr, "%*s %s=%s %shelp%s: %s\n",
                gutter, "", c_blue, c_reset, c_cyan, c_reset, help);
    }
    fprintf(stderr, "\n");
}

// Returns the current error count.
int diag_error_count(void) {
    return g_error_count;
}

// Returns the current warning count.
int diag_warning_count(void) {
    return g_warning_count;
}

// Returns true when the maximum error threshold has been reached.
bool diag_limit_reached(void) {
    return g_error_count >= CRUX_MAX_ERRORS;
}

// Computes the Levenshtein edit distance between two identifier slices.
// Uses O(min(m, n)) stack memory; caps strings at 64 chars for speed.
int diag_levenshtein(const char *a, size_t alen, const char *b, size_t blen) {
    if (alen > 64) alen = 64;
    if (blen > 64) blen = 64;
    int prev[65];
    int curr[65];
    for (size_t j = 0; j <= blen; j++) {
        prev[j] = (int)j;
    }
    for (size_t i = 1; i <= alen; i++) {
        curr[0] = (int)i;
        for (size_t j = 1; j <= blen; j++) {
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            int del = prev[j] + 1;
            int ins = curr[j - 1] + 1;
            int sub = prev[j - 1] + cost;
            int m = (del < ins) ? del : ins;
            curr[j] = (sub < m) ? sub : m;
        }
        memcpy(prev, curr, (blen + 1) * sizeof(int));
    }
    return prev[blen];
}
