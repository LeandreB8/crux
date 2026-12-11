#ifndef CRUX_LEXER_H
#define CRUX_LEXER_H

#include <stddef.h>
#include <stdbool.h>

// All token kinds recognized by the Crux language.
typedef enum {
    // Special
    TOKEN_EOF = 0,
    TOKEN_NEWLINE,
    TOKEN_ERROR,

    // Identifiers and literals
    TOKEN_IDENT,
    TOKEN_INT_LIT,
    TOKEN_FLOAT_LIT,
    TOKEN_STRING_LIT,
    TOKEN_CHAR_LIT,

    // Declaration keywords
    TOKEN_VAR,
    TOKEN_CONST,
    TOKEN_OP,
    TOKEN_TYPE,
    TOKEN_MIXIN,
    TOKEN_ENUM,
    TOKEN_EXTEND,
    TOKEN_USE,
    TOKEN_IMPORT,
    TOKEN_EXTERN,
    TOKEN_MEM,
    TOKEN_STATIC,

    // Control flow keywords
    TOKEN_IF,
    TOKEN_ELSE,
    TOKEN_FOR,
    TOKEN_IN,
    TOKEN_SWITCH,
    TOKEN_CASE,
    TOKEN_DEFAULT,
    TOKEN_BREAK,
    TOKEN_CONTINUE,
    TOKEN_RETURN,
    TOKEN_CATCH,

    // Special values
    TOKEN_SELF,
    TOKEN_NONE,
    TOKEN_TRUE,
    TOKEN_FALSE,
    TOKEN_VOID,

    // Primitive types
    TOKEN_I8,
    TOKEN_I16,
    TOKEN_I32,
    TOKEN_I64,
    TOKEN_U8,
    TOKEN_U16,
    TOKEN_U32,
    TOKEN_U64,
    TOKEN_F32,
    TOKEN_F64,
    TOKEN_BOOL,
    TOKEN_CHAR,

    // Delimiters and punctuation
    TOKEN_LPAREN,       // (
    TOKEN_RPAREN,       // )
    TOKEN_LBRACE,       // {
    TOKEN_RBRACE,       // }
    TOKEN_LBRACKET,     // [
    TOKEN_RBRACKET,     // ]
    TOKEN_COMMA,        // ,
    TOKEN_COLON,        // :
    TOKEN_DOT,          // .
    TOKEN_DOT_DOT,      // ..

    // Operators
    TOKEN_PLUS,         // +
    TOKEN_PLUS_EQ,      // +=
    TOKEN_MINUS,        // -
    TOKEN_MINUS_EQ,     // -=
    TOKEN_STAR,         // *
    TOKEN_STAR_EQ,      // *=
    TOKEN_SLASH,        // /
    TOKEN_SLASH_EQ,     // /=
    TOKEN_PERCENT,      // %
    TOKEN_EQ,           // =
    TOKEN_EQ_EQ,        // ==
    TOKEN_BANG,         // !
    TOKEN_BANG_EQ,      // !=
    TOKEN_LT,           // <
    TOKEN_LT_EQ,        // <=
    TOKEN_GT,           // >
    TOKEN_GT_EQ,        // >=
    TOKEN_AMP,          // &
    TOKEN_AMP_AMP,      // &&
    TOKEN_PIPE,         // |
    TOKEN_PIPE_PIPE,    // ||
    TOKEN_QUESTION      // ?
} TokenKind;

// A Token is a string slice pointing directly into the source buffer:
// zero malloc per token.
typedef struct {
    TokenKind kind;
    const char *start;
    size_t length;
    int line;
    int col;
} Token;

// Internal state of the Lexer while scanning a source file.
typedef struct {
    const char *source;     // Start of the source file
    const char *current;    // Current character being scanned
    int line;               // Current line (1-based)
    int col;                // Current column (1-based)
    bool last_was_newline;  // Avoids emitting consecutive NEWLINEs
} Lexer;

// Initializes the lexer on a null-terminated source string.
void lexer_init(Lexer *lexer, const char *source);

// Reads and returns the next token. Returns TOKEN_EOF at end of file.
Token lexer_next_token(Lexer *lexer);

// Returns the human-readable name of a TokenKind (useful for debugging and errors).
const char *token_kind_name(TokenKind kind);

#endif // CRUX_LEXER_H
