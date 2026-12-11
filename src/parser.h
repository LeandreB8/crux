#ifndef CRUX_PARSER_H
#define CRUX_PARSER_H

#include "arena.h"
#include "ast.h"
#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>

// Parser state during syntax analysis of a .crx file.
typedef struct {
    const char *filename;   // File name (used for diagnostic messages)
    Token *tokens;          // Flat token array produced by the Lexer
    size_t count;           // Total number of tokens
    size_t pos;             // Index of the current token
    Arena *arena;           // Arena used to allocate all AST nodes
    bool had_error;         // True if at least one syntax error occurred
    bool panic_mode;        // Suppresses cascading errors until synchronized
} Parser;

// Parses an entire Crux source file and returns its Program (allocated in `arena`).
// On lexical or syntax errors, reports diagnostics and sets `*had_error = true`.
Program *parser_parse_source(const char *filename, const char *source, Arena *arena, bool *had_error);

#endif // CRUX_PARSER_H
