#ifndef CRUX_LEXER_H
#define CRUX_LEXER_H

#include <stddef.h>
#include <stdbool.h>

// Tous les types de tokens reconnus par le langage Crux.
typedef enum {
    // Spéciaux
    TOKEN_EOF = 0,
    TOKEN_NEWLINE,
    TOKEN_ERROR,

    // Identifiants et littéraux
    TOKEN_IDENT,
    TOKEN_INT_LIT,
    TOKEN_FLOAT_LIT,
    TOKEN_STRING_LIT,
    TOKEN_CHAR_LIT,

    // Mots-clés de déclaration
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

    // Mots-clés de contrôle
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

    // Valeurs spéciales
    TOKEN_SELF,
    TOKEN_NONE,
    TOKEN_TRUE,
    TOKEN_FALSE,
    TOKEN_VOID,

    // Types primitifs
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

    // Délimiteurs et ponctuation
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

    // Opérateurs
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

// Un Token est un "String Slice" qui pointe directement dans le buffer
// du code source : zéro malloc par token.
typedef struct {
    TokenKind kind;
    const char *start;
    size_t length;
    int line;
    int col;
} Token;

// État interne du Lexer pendant la lecture d'un fichier source.
typedef struct {
    const char *source;     // Début du fichier source
    const char *current;    // Caractère en cours de lecture
    int line;               // Ligne courante (commence à 1)
    int col;                // Colonne courante (commence à 1)
    bool last_was_newline;  // Évite d'émettre plusieurs NEWLINE d'affilée
} Lexer;

// Initialise le lexer sur une chaîne source terminée par '\0'.
void lexer_init(Lexer *lexer, const char *source);

// Lit et renvoie le prochain token. Renvoie TOKEN_EOF à la fin du fichier.
Token lexer_next_token(Lexer *lexer);

// Renvoie le nom lisible d'un TokenKind (utile pour le debug et les erreurs).
const char *token_kind_name(TokenKind kind);

#endif // CRUX_LEXER_H
