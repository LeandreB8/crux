#include "lexer.h"

#include <ctype.h>
#include <string.h>

// =========================================================================
// Table des mots-clés réservés de Crux
// =========================================================================

typedef struct {
    const char *text;
    TokenKind kind;
} Keyword;

static const Keyword KEYWORDS[] = {
    // Déclarations
    { "var",      TOKEN_VAR },
    { "const",    TOKEN_CONST },
    { "op",       TOKEN_OP },
    { "type",     TOKEN_TYPE },
    { "mixin",    TOKEN_MIXIN },
    { "enum",     TOKEN_ENUM },
    { "extend",   TOKEN_EXTEND },
    { "use",      TOKEN_USE },
    { "import",   TOKEN_IMPORT },
    { "extern",   TOKEN_EXTERN },
    { "mem",      TOKEN_MEM },
    { "static",   TOKEN_STATIC },

    // Contrôle
    { "if",       TOKEN_IF },
    { "else",     TOKEN_ELSE },
    { "for",      TOKEN_FOR },
    { "in",       TOKEN_IN },
    { "switch",   TOKEN_SWITCH },
    { "case",     TOKEN_CASE },
    { "default",  TOKEN_DEFAULT },
    { "break",    TOKEN_BREAK },
    { "continue", TOKEN_CONTINUE },
    { "return",   TOKEN_RETURN },
    { "catch",    TOKEN_CATCH },

    // Valeurs spéciales
    { "self",     TOKEN_SELF },
    { "none",     TOKEN_NONE },
    { "true",     TOKEN_TRUE },
    { "false",    TOKEN_FALSE },
    { "void",     TOKEN_VOID },

    // Types primitifs
    { "i8",       TOKEN_I8 },
    { "i16",      TOKEN_I16 },
    { "i32",      TOKEN_I32 },
    { "i64",      TOKEN_I64 },
    { "u8",       TOKEN_U8 },
    { "u16",      TOKEN_U16 },
    { "u32",      TOKEN_U32 },
    { "u64",      TOKEN_U64 },
    { "f32",      TOKEN_F32 },
    { "f64",      TOKEN_F64 },
    { "bool",     TOKEN_BOOL },
    { "char",     TOKEN_CHAR },
};

static const size_t KEYWORD_COUNT = sizeof(KEYWORDS) / sizeof(KEYWORDS[0]);

// =========================================================================
// Fonctions utilitaires de navigation dans le texte source
// =========================================================================

// Indique si le lexer a atteint la fin du buffer source ('\0').
static bool is_at_end(const Lexer *lexer) {
    return *lexer->current == '\0';
}

// Regarde le caractère courant sans avancer le curseur.
static char peek(const Lexer *lexer) {
    return *lexer->current;
}

// Regarde le caractère juste après le courant (lookahead de 1).
static char peek_next(const Lexer *lexer) {
    if (is_at_end(lexer)) {
        return '\0';
    }
    return lexer->current[1];
}

// Consomme et renvoie le caractère courant en mettant à jour ligne et colonne.
static char advance(Lexer *lexer) {
    char c = *lexer->current;
    lexer->current++;
    if (c == '\n') {
        lexer->line++;
        lexer->col = 1;
    } else {
        lexer->col++;
    }
    return c;
}

// Si le caractère courant vaut `expected`, on le consomme et on renvoie true.
static bool match(Lexer *lexer, char expected) {
    if (is_at_end(lexer) || *lexer->current != expected) {
        return false;
    }
    advance(lexer);
    return true;
}

// Construit un Token à partir de son type, de sa tranche source et de sa position.
static Token make_token(TokenKind kind, const char *start, size_t length, int line, int col) {
    Token tok;
    tok.kind = kind;
    tok.start = start;
    tok.length = length;
    tok.line = line;
    tok.col = col;
    return tok;
}

// Construit un token d'erreur dont le texte est le message d'explication.
static Token error_token(const char *message, int line, int col) {
    return make_token(TOKEN_ERROR, message, strlen(message), line, col);
}

// =========================================================================
// Espaces et commentaires //
// =========================================================================

// Saute les espaces, tabulations, '\r' et les commentaires // jusqu'à la fin de ligne.
static void skip_spaces_and_comments(Lexer *lexer) {
    for (;;) {
        char c = peek(lexer);
        if (c == ' ' || c == '\t' || c == '\r') {
            advance(lexer);
        } else if (c == '/' && peek_next(lexer) == '/') {
            // On laisse le '\n' pour que le lexer puisse émettre TOKEN_NEWLINE
            while (!is_at_end(lexer) && peek(lexer) != '\n') {
                advance(lexer);
            }
        } else {
            break;
        }
    }
}

// =========================================================================
// Lecture des différents types de lexèmes
// =========================================================================

// Vérifie si la tranche [start, start + length) est un mot-clé réservé.
// Renvoie le TokenKind du mot-clé, ou TOKEN_IDENT sinon.
static TokenKind lookup_keyword(const char *start, size_t length) {
    for (size_t i = 0; i < KEYWORD_COUNT; i++) {
        if (strlen(KEYWORDS[i].text) == length &&
            memcmp(start, KEYWORDS[i].text, length) == 0) {
            return KEYWORDS[i].kind;
        }
    }
    return TOKEN_IDENT;
}

// Lit un identifiant ou un mot-clé (commence par lettre ou '_').
static Token scan_identifier(Lexer *lexer, const char *start, int line, int col) {
    while (isalnum((unsigned char)peek(lexer)) || peek(lexer) == '_') {
        advance(lexer);
    }
    size_t length = (size_t)(lexer->current - start);
    TokenKind kind = lookup_keyword(start, length);
    return make_token(kind, start, length, line, col);
}

// Lit un entier décimal, un entier hexadécimal (0x...) ou un flottant (3.14).
static Token scan_number(Lexer *lexer, const char *start, int line, int col) {
    // Cas hexadécimal : 0x1A2F
    if (*start == '0' && (peek(lexer) == 'x' || peek(lexer) == 'X')) {
        advance(lexer);
        if (!isxdigit((unsigned char)peek(lexer))) {
            return error_token("Littéral hexadécimal invalide (chiffres attendus après 0x)", line, col);
        }
        while (isxdigit((unsigned char)peek(lexer))) {
            advance(lexer);
        }
        return make_token(TOKEN_INT_LIT, start, (size_t)(lexer->current - start), line, col);
    }

    while (isdigit((unsigned char)peek(lexer))) {
        advance(lexer);
    }

    // Attention à la plage `0..5` : on ne lit un flottant que si le '.'
    // est immédiatement suivi d'un chiffre (ex: 2.0).
    if (peek(lexer) == '.' && isdigit((unsigned char)peek_next(lexer))) {
        advance(lexer); // consomme '.'
        while (isdigit((unsigned char)peek(lexer))) {
            advance(lexer);
        }
        return make_token(TOKEN_FLOAT_LIT, start, (size_t)(lexer->current - start), line, col);
    }

    return make_token(TOKEN_INT_LIT, start, (size_t)(lexer->current - start), line, col);
}

// Lit une chaîne entre guillemets doubles ("...") en gérant les échappements (\n, \", etc.).
static Token scan_string(Lexer *lexer, const char *start, int line, int col) {
    while (!is_at_end(lexer) && peek(lexer) != '"') {
        if (peek(lexer) == '\n') {
            return error_token("Chaîne de caractères non fermée avant la fin de ligne", line, col);
        }
        if (peek(lexer) == '\\' && !is_at_end(lexer)) {
            advance(lexer); // consomme '\'
            if (!is_at_end(lexer)) {
                advance(lexer); // consomme le caractère échappé
            }
            continue;
        }
        advance(lexer);
    }

    if (is_at_end(lexer)) {
        return error_token("Chaîne de caractères non fermée (fin de fichier)", line, col);
    }

    advance(lexer); // consomme le '"' fermant
    return make_token(TOKEN_STRING_LIT, start, (size_t)(lexer->current - start), line, col);
}

// Lit un littéral caractère entre guillemets simples ('a', '\n').
static Token scan_char(Lexer *lexer, const char *start, int line, int col) {
    if (is_at_end(lexer) || peek(lexer) == '\n') {
        return error_token("Littéral char non fermé", line, col);
    }

    if (peek(lexer) == '\\') {
        advance(lexer);
        if (is_at_end(lexer)) {
            return error_token("Séquence d'échappement char incomplète", line, col);
        }
        advance(lexer);
    } else {
        advance(lexer);
    }

    if (peek(lexer) != '\'') {
        return error_token("Littéral char invalide (guillemet simple fermant attendu)", line, col);
    }

    advance(lexer); // consomme le '\'' fermant
    return make_token(TOKEN_CHAR_LIT, start, (size_t)(lexer->current - start), line, col);
}

// =========================================================================
// API publique du Lexer
// =========================================================================

// Initialise le lexer au début du buffer source (ligne 1, colonne 1).
void lexer_init(Lexer *lexer, const char *source) {
    lexer->source = source;
    lexer->current = source;
    lexer->line = 1;
    lexer->col = 1;
    lexer->last_was_newline = true; // Évite un NEWLINE inutile en tout début de fichier
}

// Avance dans le texte source et renvoie le prochain token reconnu.
Token lexer_next_token(Lexer *lexer) {
    for (;;) {
        skip_spaces_and_comments(lexer);

        if (is_at_end(lexer)) {
            return make_token(TOKEN_EOF, lexer->current, 0, lexer->line, lexer->col);
        }

        const char *start = lexer->current;
        int line = lexer->line;
        int col = lexer->col;
        char c = advance(lexer);

        // Fin de ligne significative (Crux n'utilise pas de ';')
        if (c == '\n') {
            if (lexer->last_was_newline) {
                // On regroupe les lignes vides consécutives
                continue;
            }
            lexer->last_was_newline = true;
            return make_token(TOKEN_NEWLINE, start, 1, line, col);
        }

        lexer->last_was_newline = false;

        // Identifiants et mots-clés
        if (isalpha((unsigned char)c) || c == '_') {
            return scan_identifier(lexer, start, line, col);
        }

        // Nombres
        if (isdigit((unsigned char)c)) {
            return scan_number(lexer, start, line, col);
        }

        // Chaînes et caractères
        if (c == '"') {
            return scan_string(lexer, start, line, col);
        }
        if (c == '\'') {
            return scan_char(lexer, start, line, col);
        }

        // Délimiteurs et opérateurs (1 ou 2 caractères)
        switch (c) {
            case '(': return make_token(TOKEN_LPAREN,   start, 1, line, col);
            case ')': return make_token(TOKEN_RPAREN,   start, 1, line, col);
            case '{': return make_token(TOKEN_LBRACE,   start, 1, line, col);
            case '}': return make_token(TOKEN_RBRACE,   start, 1, line, col);
            case '[': return make_token(TOKEN_LBRACKET, start, 1, line, col);
            case ']': return make_token(TOKEN_RBRACKET, start, 1, line, col);
            case ',': return make_token(TOKEN_COMMA,    start, 1, line, col);
            case ':': return make_token(TOKEN_COLON,    start, 1, line, col);
            case '%': return make_token(TOKEN_PERCENT,  start, 1, line, col);
            case '?': return make_token(TOKEN_QUESTION, start, 1, line, col);

            case '.':
                if (match(lexer, '.')) {
                    return make_token(TOKEN_DOT_DOT, start, 2, line, col);
                }
                return make_token(TOKEN_DOT, start, 1, line, col);

            case '+':
                if (match(lexer, '=')) {
                    return make_token(TOKEN_PLUS_EQ, start, 2, line, col);
                }
                return make_token(TOKEN_PLUS, start, 1, line, col);

            case '-':
                if (match(lexer, '=')) {
                    return make_token(TOKEN_MINUS_EQ, start, 2, line, col);
                }
                return make_token(TOKEN_MINUS, start, 1, line, col);

            case '*':
                if (match(lexer, '=')) {
                    return make_token(TOKEN_STAR_EQ, start, 2, line, col);
                }
                return make_token(TOKEN_STAR, start, 1, line, col);

            case '/':
                if (match(lexer, '=')) {
                    return make_token(TOKEN_SLASH_EQ, start, 2, line, col);
                }
                return make_token(TOKEN_SLASH, start, 1, line, col);

            case '=':
                if (match(lexer, '=')) {
                    return make_token(TOKEN_EQ_EQ, start, 2, line, col);
                }
                return make_token(TOKEN_EQ, start, 1, line, col);

            case '!':
                if (match(lexer, '=')) {
                    return make_token(TOKEN_BANG_EQ, start, 2, line, col);
                }
                return make_token(TOKEN_BANG, start, 1, line, col);

            case '<':
                if (match(lexer, '=')) {
                    return make_token(TOKEN_LT_EQ, start, 2, line, col);
                }
                return make_token(TOKEN_LT, start, 1, line, col);

            case '>':
                if (match(lexer, '=')) {
                    return make_token(TOKEN_GT_EQ, start, 2, line, col);
                }
                return make_token(TOKEN_GT, start, 1, line, col);

            case '&':
                if (match(lexer, '&')) {
                    return make_token(TOKEN_AMP_AMP, start, 2, line, col);
                }
                return make_token(TOKEN_AMP, start, 1, line, col);

            case '|':
                if (match(lexer, '|')) {
                    return make_token(TOKEN_PIPE_PIPE, start, 2, line, col);
                }
                return make_token(TOKEN_PIPE, start, 1, line, col);

            default:
                return error_token("Caractère inattendu", line, col);
        }
    }
}

// Traduit une valeur de l'enum TokenKind en chaîne lisible pour l'affichage.
const char *token_kind_name(TokenKind kind) {
    switch (kind) {
        case TOKEN_EOF:        return "EOF";
        case TOKEN_NEWLINE:    return "NEWLINE";
        case TOKEN_ERROR:      return "ERROR";
        case TOKEN_IDENT:      return "IDENT";
        case TOKEN_INT_LIT:    return "INT_LIT";
        case TOKEN_FLOAT_LIT:  return "FLOAT_LIT";
        case TOKEN_STRING_LIT: return "STRING_LIT";
        case TOKEN_CHAR_LIT:   return "CHAR_LIT";
        case TOKEN_VAR:        return "VAR";
        case TOKEN_CONST:      return "CONST";
        case TOKEN_OP:         return "OP";
        case TOKEN_TYPE:       return "TYPE";
        case TOKEN_MIXIN:      return "MIXIN";
        case TOKEN_ENUM:       return "ENUM";
        case TOKEN_EXTEND:     return "EXTEND";
        case TOKEN_USE:        return "USE";
        case TOKEN_IMPORT:     return "IMPORT";
        case TOKEN_EXTERN:     return "EXTERN";
        case TOKEN_MEM:        return "MEM";
        case TOKEN_STATIC:     return "STATIC";
        case TOKEN_IF:         return "IF";
        case TOKEN_ELSE:       return "ELSE";
        case TOKEN_FOR:        return "FOR";
        case TOKEN_IN:         return "IN";
        case TOKEN_SWITCH:     return "SWITCH";
        case TOKEN_CASE:       return "CASE";
        case TOKEN_DEFAULT:    return "DEFAULT";
        case TOKEN_BREAK:      return "BREAK";
        case TOKEN_CONTINUE:   return "CONTINUE";
        case TOKEN_RETURN:     return "RETURN";
        case TOKEN_CATCH:      return "CATCH";
        case TOKEN_SELF:       return "SELF";
        case TOKEN_NONE:       return "NONE";
        case TOKEN_TRUE:       return "TRUE";
        case TOKEN_FALSE:      return "FALSE";
        case TOKEN_VOID:       return "VOID";
        case TOKEN_I8:         return "I8";
        case TOKEN_I16:        return "I16";
        case TOKEN_I32:        return "I32";
        case TOKEN_I64:        return "I64";
        case TOKEN_U8:         return "U8";
        case TOKEN_U16:        return "U16";
        case TOKEN_U32:        return "U32";
        case TOKEN_U64:        return "U64";
        case TOKEN_F32:        return "F32";
        case TOKEN_F64:        return "F64";
        case TOKEN_BOOL:       return "BOOL";
        case TOKEN_CHAR:       return "CHAR";
        case TOKEN_LPAREN:     return "LPAREN";
        case TOKEN_RPAREN:     return "RPAREN";
        case TOKEN_LBRACE:     return "LBRACE";
        case TOKEN_RBRACE:     return "RBRACE";
        case TOKEN_LBRACKET:   return "LBRACKET";
        case TOKEN_RBRACKET:   return "RBRACKET";
        case TOKEN_COMMA:      return "COMMA";
        case TOKEN_COLON:      return "COLON";
        case TOKEN_DOT:        return "DOT";
        case TOKEN_DOT_DOT:    return "DOT_DOT";
        case TOKEN_PLUS:       return "PLUS";
        case TOKEN_PLUS_EQ:    return "PLUS_EQ";
        case TOKEN_MINUS:      return "MINUS";
        case TOKEN_MINUS_EQ:   return "MINUS_EQ";
        case TOKEN_STAR:       return "STAR";
        case TOKEN_STAR_EQ:    return "STAR_EQ";
        case TOKEN_SLASH:      return "SLASH";
        case TOKEN_SLASH_EQ:   return "SLASH_EQ";
        case TOKEN_PERCENT:    return "PERCENT";
        case TOKEN_EQ:         return "EQ";
        case TOKEN_EQ_EQ:      return "EQ_EQ";
        case TOKEN_BANG:       return "BANG";
        case TOKEN_BANG_EQ:    return "BANG_EQ";
        case TOKEN_LT:         return "LT";
        case TOKEN_LT_EQ:      return "LT_EQ";
        case TOKEN_GT:         return "GT";
        case TOKEN_GT_EQ:      return "GT_EQ";
        case TOKEN_AMP:        return "AMP";
        case TOKEN_AMP_AMP:    return "AMP_AMP";
        case TOKEN_PIPE:       return "PIPE";
        case TOKEN_PIPE_PIPE:  return "PIPE_PIPE";
        case TOKEN_QUESTION:   return "QUESTION";
    }
    return "UNKNOWN";
}
