#ifndef CRUX_FMT_H
#define CRUX_FMT_H

// Formats Crux source code according to official conventions (4 spaces, `else` on a new line).
// The caller must free the returned string with free().
char *crux_format_source(const char *source);

#endif // CRUX_FMT_H
