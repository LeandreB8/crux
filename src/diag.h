#ifndef CRUX_DIAG_H
#define CRUX_DIAG_H

#include <stdbool.h>
#include <stddef.h>

// Severity levels for compiler diagnostics.
typedef enum {
    DIAG_ERROR,
    DIAG_WARNING,
    DIAG_NOTE
} DiagLevel;

// Maximum number of errors reported before suppressing further diagnostics.
#define CRUX_MAX_ERRORS 20

// Resets error/warning counters and registered source files for a new run.
void diag_reset(void);

// Registers the source text associated with a filename so diagnostics can
// display the offending source line and caret underline.
void diag_register_source(const char *filename, const char *source);

// Enables or disables compact single-line output (`file:line:col: level: msg`),
// used by the LSP server to parse diagnostics cleanly.
void diag_set_compact(bool compact);

// Reports a diagnostic with optional span length (>= 1) and optional help hint.
void diag_report(DiagLevel level, const char *filename, int line, int col,
                 int span_len, const char *message, const char *help);

// Returns the number of errors reported since the last diag_reset().
int diag_error_count(void);

// Returns the number of warnings reported since the last diag_reset().
int diag_warning_count(void);

// Returns true if the error cap (CRUX_MAX_ERRORS) has been reached.
bool diag_limit_reached(void);

// Computes the Levenshtein edit distance between two string slices,
// used for "did you mean '...'?" suggestions.
int diag_levenshtein(const char *a, size_t alen, const char *b, size_t blen);

#endif // CRUX_DIAG_H
