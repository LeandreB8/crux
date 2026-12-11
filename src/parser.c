#include "parser.h"
#include "diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// =========================================================================
// Token stream navigation helpers
// =========================================================================

// Returns the token at `pos + offset` (or TOKEN_EOF if out of bounds).
static Token peek_at(const Parser *p, size_t offset) {
    if (p->pos + offset >= p->count) {
        return p->tokens[p->count - 1]; // TOKEN_EOF
    }
    return p->tokens[p->pos + offset];
}

// Returns the current token without advancing.
static Token peek(const Parser *p) {
    return peek_at(p, 0);
}

// Consumes and returns the current token.
static Token advance(Parser *p) {
    Token tok = peek(p);
    if (p->pos + 1 < p->count) {
        p->pos++;
    }
    return tok;
}

// Checks whether the current token has type `kind`.
static bool check(const Parser *p, TokenKind kind) {
    return peek(p).kind == kind;
}

// Consumes the current token and returns true if it matches `kind`.
static bool match(Parser *p, TokenKind kind) {
    if (!check(p, kind)) {
        return false;
    }
    advance(p);
    return true;
}

// Skips all consecutive newlines.
static void skip_newlines(Parser *p) {
    while (match(p, TOKEN_NEWLINE)) {
    }
}

// Reports a syntax error using the diagnostic engine and enters panic mode
// to prevent cascading errors until the parser synchronizes.
static void parser_error(Parser *p, Token tok, const char *message) {
    if (p->panic_mode) {
        return;
    }
    p->had_error = true;
    p->panic_mode = true;

    char buf[512];
    int span = (tok.length > 0 && tok.kind != TOKEN_NEWLINE && tok.kind != TOKEN_EOF)
               ? (int)tok.length : 1;
    if (tok.kind == TOKEN_EOF) {
        snprintf(buf, sizeof(buf), "%s (found end of file)", message);
    } else if (tok.kind == TOKEN_NEWLINE) {
        snprintf(buf, sizeof(buf), "%s (found end of line)", message);
    } else {
        snprintf(buf, sizeof(buf), "%s (found '%.*s')",
                 message, (int)tok.length, tok.start);
    }
    diag_report(DIAG_ERROR, p->filename, tok.line, tok.col, span, buf, NULL);
}

// Recovers from a syntax error inside a block by skipping to the next line
// or statement boundary.
static void synchronize_stmt(Parser *p) {
    p->panic_mode = false;
    while (!check(p, TOKEN_EOF)) {
        if (check(p, TOKEN_NEWLINE)) {
            advance(p);
            return;
        }
        switch (peek(p).kind) {
            case TOKEN_RBRACE:
            case TOKEN_VAR:
            case TOKEN_CONST:
            case TOKEN_IF:
            case TOKEN_FOR:
            case TOKEN_SWITCH:
            case TOKEN_RETURN:
            case TOKEN_BREAK:
            case TOKEN_CONTINUE:
            case TOKEN_MEM:
                return;
            default:
                advance(p);
                break;
        }
    }
}

// Recovers from a syntax error at top level by skipping to the next declaration.
static void synchronize_top_level(Parser *p) {
    p->panic_mode = false;
    while (!check(p, TOKEN_EOF)) {
        switch (peek(p).kind) {
            case TOKEN_IMPORT:
            case TOKEN_OP:
            case TOKEN_TYPE:
            case TOKEN_MIXIN:
            case TOKEN_EXTEND:
            case TOKEN_ENUM:
            case TOKEN_EXTERN:
                return;
            default:
                advance(p);
                break;
        }
    }
}

// Expects a token of type `kind`, reporting an error otherwise.
static Token expect(Parser *p, TokenKind kind, const char *message) {
    if (check(p, kind)) {
        return advance(p);
    }
    Token tok = peek(p);
    parser_error(p, tok, message);
    return tok;
}

// Returns true if `kind` is a Crux primitive type keyword.
static bool is_primitive_type(TokenKind kind) {
    switch (kind) {
        case TOKEN_I8:
        case TOKEN_I16:
        case TOKEN_I32:
        case TOKEN_I64:
        case TOKEN_U8:
        case TOKEN_U16:
        case TOKEN_U32:
        case TOKEN_U64:
        case TOKEN_F32:
        case TOKEN_F64:
        case TOKEN_BOOL:
        case TOKEN_CHAR:
        case TOKEN_VOID:
            return true;
        default:
            return false;
    }
}

// Returns true if `kind` is an assignment operator (=, +=, -=, *=, /=).
static bool is_assign_op(TokenKind kind) {
    return kind == TOKEN_EQ || kind == TOKEN_PLUS_EQ || kind == TOKEN_MINUS_EQ ||
           kind == TOKEN_STAR_EQ || kind == TOKEN_SLASH_EQ;
}

// =========================================================================
// Forward declarations (mutual recursion between parsers)
// =========================================================================

static TypeExpr *parse_type(Parser *p);
static Expr *parse_expr(Parser *p);
static Stmt *parse_stmt(Parser *p);
static Stmt *parse_block(Parser *p);
static void parse_param_list(Parser *p, Param **out_params, size_t *out_count);
static Token *tokenize_all(const char *filename, const char *source, size_t *out_count, bool *had_error);

// =========================================================================
// Type parsing (e.g. i32, *i32, ?*Player, !String, List<String>)
// =========================================================================

// Parses a type expression (prefix modifiers *, ?, ! followed by name/generic).
static TypeExpr *parse_type(Parser *p) {
    Token tok = peek(p);

    // Function type: `op ReturnType(ParamType1, ParamType2)`
    if (tok.kind == TOKEN_OP) {
        advance(p);
        TypeExpr *ret = parse_type(p);
        expect(p, TOKEN_LPAREN, "expected '(' in function type");
        TypeExpr **ptypes = NULL;
        size_t pcount = 0;
        size_t pcap = 0;
        if (!check(p, TOKEN_RPAREN)) {
            for (;;) {
                if (pcount == pcap) {
                    pcap = (pcap == 0) ? 4 : pcap * 2;
                    ptypes = (TypeExpr **)realloc(ptypes, pcap * sizeof(TypeExpr *));
                }
                ptypes[pcount++] = parse_type(p);
                if (!match(p, TOKEN_COMMA)) {
                    break;
                }
            }
        }
        expect(p, TOKEN_RPAREN, "expected ')' after function parameter types");

        TypeExpr *node = (TypeExpr *)arena_alloc(p->arena, sizeof(TypeExpr));
        node->kind = TYPE_FUNC;
        node->line = tok.line;
        node->col = tok.col;
        node->as.func.return_type = ret;
        node->as.func.param_count = pcount;
        if (pcount > 0) {
            node->as.func.param_types = (TypeExpr **)arena_alloc(p->arena, pcount * sizeof(TypeExpr *));
            memcpy(node->as.func.param_types, ptypes, pcount * sizeof(TypeExpr *));
        } else {
            node->as.func.param_types = NULL;
        }
        free(ptypes);
        return node;
    }

    // Prefix modifiers attached to the type: *T, ?T, !T
    if (tok.kind == TOKEN_STAR || tok.kind == TOKEN_QUESTION || tok.kind == TOKEN_BANG) {
        advance(p);
        TypeExpr *node = (TypeExpr *)arena_alloc(p->arena, sizeof(TypeExpr));
        node->line = tok.line;
        node->col = tok.col;
        if (tok.kind == TOKEN_STAR) {
            node->kind = TYPE_POINTER;
        } else if (tok.kind == TOKEN_QUESTION) {
            node->kind = TYPE_OPTIONAL;
        } else {
            node->kind = TYPE_FALLIBLE;
        }
        node->as.modifier.inner = parse_type(p);
        return node;
    }

    // Primitive type or type identifier (String, Player, List<T>...)
    if (is_primitive_type(tok.kind) || tok.kind == TOKEN_IDENT) {
        Token name = advance(p);

        // Generic case: List<String>, Map<String, i32>
        if (match(p, TOKEN_LT)) {
            TypeExpr **args = NULL;
            size_t count = 0;
            size_t cap = 0;

            if (!check(p, TOKEN_GT)) {
                for (;;) {
                    if (count == cap) {
                        cap = (cap == 0) ? 4 : cap * 2;
                        args = (TypeExpr **)realloc(args, cap * sizeof(TypeExpr *));
                    }
                    args[count++] = parse_type(p);
                    if (!match(p, TOKEN_COMMA)) {
                        break;
                    }
                }
            }
            expect(p, TOKEN_GT, "expected '>' after generic type arguments");

            TypeExpr *node = (TypeExpr *)arena_alloc(p->arena, sizeof(TypeExpr));
            node->kind = TYPE_GENERIC;
            node->line = name.line;
            node->col = name.col;
            node->as.generic.name = name;
            node->as.generic.arg_count = count;
            if (count > 0) {
                node->as.generic.type_args = (TypeExpr **)arena_alloc(p->arena, count * sizeof(TypeExpr *));
                memcpy(node->as.generic.type_args, args, count * sizeof(TypeExpr *));
            }
            free(args);
            return node;
        }

        TypeExpr *node = (TypeExpr *)arena_alloc(p->arena, sizeof(TypeExpr));
        node->kind = TYPE_SIMPLE;
        node->line = name.line;
        node->col = name.col;
        node->as.simple.name = name;
        return node;
    }

    parser_error(p, tok, "expected type name");
    advance(p);
    return NULL;
}

// =========================================================================
// Expression parsing (recursive descent by operator precedence)
// =========================================================================

// Allocates an Expr node in the arena with its kind and source position.
static Expr *new_expr(Parser *p, ExprKind kind, Token tok) {
    Expr *e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    e->kind = kind;
    e->line = tok.line;
    e->col = tok.col;
    return e;
}

// Creates a synthetic EXPR_STRING node for a literal text segment (with quotes).
static Expr *make_string_chunk(Parser *p, const char *start, size_t len, Token origin) {
    // Copies the text wrapped in '"' and unescapes \{ and \} to avoid C warnings
    char *buf = (char *)arena_alloc(p->arena, len + 3);
    size_t out = 0;
    buf[out++] = '"';
    for (size_t i = 0; i < len; i++) {
        if (start[i] == '\\' && i + 1 < len && (start[i + 1] == '{' || start[i + 1] == '}')) {
            buf[out++] = start[i + 1];
            i++;
        } else {
            buf[out++] = start[i];
        }
    }
    buf[out++] = '"';
    buf[out] = '\0';

    Token chunk_tok;
    chunk_tok.kind = TOKEN_STRING_LIT;
    chunk_tok.start = buf;
    chunk_tok.length = out;
    chunk_tok.line = origin.line;
    chunk_tok.col = origin.col;

    Expr *e = new_expr(p, EXPR_STRING, origin);
    e->as.literal.token = chunk_tok;
    return e;
}

// Parses a string literal, splitting `{expr}` interpolations into an EXPR_INTERP node.
static Expr *parse_string_expr(Parser *p, Token tok) {
    const char *cur = tok.start + 1;
    const char *end = tok.start + tok.length - 1;

    // Quick check: is there at least one unescaped '{'?
    bool has_interp = false;
    bool has_escaped_brace = false;
    for (const char *s = cur; s < end; s++) {
        if (*s == '\\' && s + 1 < end) {
            if (s[1] == '{' || s[1] == '}') {
                has_escaped_brace = true;
            }
            s++;
            continue;
        }
        if (*s == '{') {
            has_interp = true;
            break;
        }
    }

    if (!has_interp) {
        if (has_escaped_brace) {
            return make_string_chunk(p, cur, (size_t)(end - cur), tok);
        }
        Expr *e = new_expr(p, EXPR_STRING, tok);
        e->as.literal.token = tok;
        return e;
    }

    Expr **parts = NULL;
    size_t count = 0;
    size_t cap = 0;
    const char *chunk_start = cur;

    while (cur < end) {
        if (*cur == '\\' && cur + 1 < end) {
            cur += 2;
            continue;
        }
        if (*cur == '{') {
            if (cur > chunk_start) {
                if (count == cap) {
                    cap = (cap == 0) ? 4 : cap * 2;
                    parts = (Expr **)realloc(parts, cap * sizeof(Expr *));
                }
                parts[count++] = make_string_chunk(p, chunk_start, (size_t)(cur - chunk_start), tok);
            }

            cur++; // skip '{'
            const char *expr_start = cur;
            int depth = 1;
            bool in_str = false;
            while (cur < end && depth > 0) {
                if (*cur == '\\' && cur + 1 < end) {
                    cur += 2;
                    continue;
                }
                if (*cur == '"') {
                    in_str = !in_str;
                } else if (!in_str) {
                    if (*cur == '{') depth++;
                    else if (*cur == '}') depth--;
                }
                if (depth > 0) {
                    cur++;
                }
            }

            if (depth != 0) {
                parser_error(p, tok, "unterminated '{...}' interpolation in string literal");
                break;
            }

            size_t expr_len = (size_t)(cur - expr_start);
            if (expr_len == 0) {
                parser_error(p, tok, "empty '{}' interpolation is not allowed in string literal");
            } else {
                // Copy the sub-expression into the arena so its tokens remain valid
                char *sub_src = (char *)arena_alloc(p->arena, expr_len + 1);
                memcpy(sub_src, expr_start, expr_len);
                sub_src[expr_len] = '\0';

                bool sub_err = false;
                size_t sub_count = 0;
                Token *sub_tokens = tokenize_all(p->filename, sub_src, &sub_count, &sub_err);
                for (size_t t = 0; t < sub_count; t++) {
                    sub_tokens[t].line = tok.line;
                    sub_tokens[t].col = tok.col;
                }

                Parser sub;
                sub.filename = p->filename;
                sub.tokens = sub_tokens;
                sub.count = sub_count;
                sub.pos = 0;
                sub.arena = p->arena;
                sub.had_error = sub_err;
                sub.panic_mode = false;

                Expr *sub_expr = parse_expr(&sub);
                if (!check(&sub, TOKEN_EOF)) {
                    parser_error(&sub, peek(&sub), "expected end of expression inside '{...}' interpolation");
                }
                if (sub.had_error) {
                    p->had_error = true;
                }
                free(sub_tokens);

                if (sub_expr != NULL) {
                    if (count == cap) {
                        cap = (cap == 0) ? 4 : cap * 2;
                        parts = (Expr **)realloc(parts, cap * sizeof(Expr *));
                    }
                    parts[count++] = sub_expr;
                }
            }

            cur++; // skip '}'
            chunk_start = cur;
            continue;
        }
        cur++;
    }

    if (cur > chunk_start) {
        if (count == cap) {
            cap = (cap == 0) ? 4 : cap * 2;
            parts = (Expr **)realloc(parts, cap * sizeof(Expr *));
        }
        parts[count++] = make_string_chunk(p, chunk_start, (size_t)(cur - chunk_start), tok);
    }

    Expr *interp = new_expr(p, EXPR_INTERP, tok);
    interp->as.interp.part_count = count;
    if (count > 0) {
        interp->as.interp.parts = (Expr **)arena_alloc(p->arena, count * sizeof(Expr *));
        memcpy(interp->as.interp.parts, parts, count * sizeof(Expr *));
    }
    free(parts);
    return interp;
}

// Parses a primary expression: literals, identifiers, parentheses, primitive casts.
static Expr *parse_primary(Parser *p) {
    Token tok = peek(p);

    if (tok.kind == TOKEN_INT_LIT) {
        advance(p);
        Expr *e = new_expr(p, EXPR_INT, tok);
        e->as.literal.token = tok;
        return e;
    }
    if (tok.kind == TOKEN_FLOAT_LIT) {
        advance(p);
        Expr *e = new_expr(p, EXPR_FLOAT, tok);
        e->as.literal.token = tok;
        return e;
    }
    if (tok.kind == TOKEN_STRING_LIT) {
        advance(p);
        return parse_string_expr(p, tok);
    }
    if (tok.kind == TOKEN_CHAR_LIT) {
        advance(p);
        Expr *e = new_expr(p, EXPR_CHAR, tok);
        e->as.literal.token = tok;
        return e;
    }
    if (tok.kind == TOKEN_TRUE || tok.kind == TOKEN_FALSE) {
        advance(p);
        Expr *e = new_expr(p, EXPR_BOOL, tok);
        e->as.literal.token = tok;
        return e;
    }
    if (tok.kind == TOKEN_NONE) {
        advance(p);
        Expr *e = new_expr(p, EXPR_NONE, tok);
        e->as.literal.token = tok;
        return e;
    }
    if (tok.kind == TOKEN_SELF) {
        advance(p);
        Expr *e = new_expr(p, EXPR_SELF, tok);
        e->as.literal.token = tok;
        return e;
    }
    if (tok.kind == TOKEN_IDENT) {
        // Generic collection constructor: `List<i32>()`, `Stack<String>()`, `Queue<i32>()`, etc.
        bool is_builtin_generic =
            ((tok.length == 4 && memcmp(tok.start, "List", 4) == 0) ||
             (tok.length == 5 && memcmp(tok.start, "Stack", 5) == 0) ||
             (tok.length == 5 && memcmp(tok.start, "Queue", 5) == 0) ||
             (tok.length == 4 && memcmp(tok.start, "Dict", 4) == 0) ||
             (tok.length == 3 && memcmp(tok.start, "Set", 3) == 0));
        if (is_builtin_generic && peek_at(p, 1).kind == TOKEN_LT) {
            TypeExpr *gtype = parse_type(p);
            expect(p, TOKEN_LPAREN, "expected '(' after generic type");
            expect(p, TOKEN_RPAREN, "expected ')' after '(' to instantiate collection");
            Expr *e = new_expr(p, EXPR_GENERIC_NEW, tok);
            e->as.generic_new.type = gtype;
            return e;
        }
        advance(p);
        Expr *e = new_expr(p, EXPR_IDENT, tok);
        e->as.literal.token = tok;
        return e;
    }

    // Explicit primitive type cast: e.g. f64(x), i32(y)
    if (is_primitive_type(tok.kind) && tok.kind != TOKEN_VOID && peek_at(p, 1).kind == TOKEN_LPAREN) {
        TypeExpr *target = parse_type(p);
        expect(p, TOKEN_LPAREN, "expected '(' after cast type");
        Expr *inner = parse_expr(p);
        expect(p, TOKEN_RPAREN, "expected ')' after cast expression");

        Expr *e = new_expr(p, EXPR_CAST, tok);
        e->as.cast.target_type = target;
        e->as.cast.expr = inner;
        return e;
    }

    // Anonymous function (lambda): `op ReturnType(Type p1, ...) { ... }`
    if (tok.kind == TOKEN_OP) {
        advance(p);
        TypeExpr *ret = parse_type(p);
        Param *params = NULL;
        size_t param_count = 0;
        parse_param_list(p, &params, &param_count);
        skip_newlines(p);
        Stmt *body = parse_block(p);

        Expr *e = new_expr(p, EXPR_LAMBDA, tok);
        e->as.lambda.return_type = ret;
        e->as.lambda.params = params;
        e->as.lambda.param_count = param_count;
        e->as.lambda.body = body;
        e->as.lambda.lambda_id = -1;
        return e;
    }

    // Parenthesized expression: (a + b)
    if (match(p, TOKEN_LPAREN)) {
        Expr *inner = parse_expr(p);
        expect(p, TOKEN_RPAREN, "expected ')' after expression");
        return inner;
    }

    parser_error(p, tok, "expected expression");
    advance(p);
    return NULL;
}

// Speculative lookahead: returns true if the current `<` starts a generic
// type argument list `<T1, T2, ...>` immediately followed by `(`.
static bool looks_like_generic_call(const Parser *p) {
    if (!check(p, TOKEN_LT)) {
        return false;
    }
    size_t idx = p->pos + 1;
    int depth = 1;
    while (idx < p->count && depth > 0) {
        TokenKind k = p->tokens[idx].kind;
        if (k == TOKEN_LT) {
            depth++;
        } else if (k == TOKEN_GT) {
            depth--;
        } else if (k == TOKEN_IDENT || is_primitive_type(k) ||
                   k == TOKEN_STAR || k == TOKEN_QUESTION || k == TOKEN_BANG ||
                   k == TOKEN_COMMA) {
            // Valid token inside a type argument list.
        } else {
            return false;
        }
        idx++;
    }
    return depth == 0 && idx < p->count && p->tokens[idx].kind == TOKEN_LPAREN;
}

// Parses postfix operators: calls `f(...)`, generic calls `f<T>(...)`, member access `a.b`, and indexing `a[i]`.
static Expr *parse_call(Parser *p) {
    Expr *expr = parse_primary(p);

    for (;;) {
        if (expr != NULL && expr->kind == EXPR_IDENT && looks_like_generic_call(p)) {
            advance(p); // consume '<'
            TypeExpr **targs = NULL;
            size_t tcount = 0;
            size_t tcap = 0;
            for (;;) {
                if (tcount == tcap) {
                    tcap = (tcap == 0) ? 4 : tcap * 2;
                    targs = (TypeExpr **)realloc(targs, tcap * sizeof(TypeExpr *));
                }
                targs[tcount++] = parse_type(p);
                if (!match(p, TOKEN_COMMA)) {
                    break;
                }
            }
            expect(p, TOKEN_GT, "expected '>' after generic type arguments");
            Token lparen = expect(p, TOKEN_LPAREN, "expected '(' after generic type arguments");

            Expr **args = NULL;
            size_t count = 0;
            size_t cap = 0;
            if (!check(p, TOKEN_RPAREN)) {
                for (;;) {
                    if (count == cap) {
                        cap = (cap == 0) ? 4 : cap * 2;
                        args = (Expr **)realloc(args, cap * sizeof(Expr *));
                    }
                    args[count++] = parse_expr(p);
                    if (!match(p, TOKEN_COMMA)) {
                        break;
                    }
                }
            }
            expect(p, TOKEN_RPAREN, "expected ')' after call arguments");

            Expr *call = new_expr(p, EXPR_CALL, lparen);
            call->line = expr->line;
            call->col = expr->col;
            call->as.call.callee = expr;
            call->as.call.type_arg_count = tcount;
            if (tcount > 0) {
                call->as.call.type_args = (TypeExpr **)arena_alloc(p->arena, tcount * sizeof(TypeExpr *));
                memcpy(call->as.call.type_args, targs, tcount * sizeof(TypeExpr *));
            }
            free(targs);
            call->as.call.arg_count = count;
            if (count > 0) {
                call->as.call.args = (Expr **)arena_alloc(p->arena, count * sizeof(Expr *));
                memcpy(call->as.call.args, args, count * sizeof(Expr *));
            }
            free(args);
            expr = call;
            continue;
        }
        if (match(p, TOKEN_LPAREN)) {
            Token lparen = peek_at(p, 0);
            Expr **args = NULL;
            size_t count = 0;
            size_t cap = 0;

            if (!check(p, TOKEN_RPAREN)) {
                for (;;) {
                    if (count == cap) {
                        cap = (cap == 0) ? 4 : cap * 2;
                        args = (Expr **)realloc(args, cap * sizeof(Expr *));
                    }
                    args[count++] = parse_expr(p);
                    if (!match(p, TOKEN_COMMA)) {
                        break;
                    }
                }
            }
            expect(p, TOKEN_RPAREN, "expected ')' after call arguments");

            Expr *call = new_expr(p, EXPR_CALL, lparen);
            if (expr != NULL) {
                call->line = expr->line;
                call->col = expr->col;
            }
            call->as.call.callee = expr;
            call->as.call.arg_count = count;
            if (count > 0) {
                call->as.call.args = (Expr **)arena_alloc(p->arena, count * sizeof(Expr *));
                memcpy(call->as.call.args, args, count * sizeof(Expr *));
            }
            free(args);
            expr = call;
        } else if (match(p, TOKEN_DOT)) {
            Token member = expect(p, TOKEN_IDENT, "expected member or variant name after '.'");
            Expr *access = new_expr(p, EXPR_MEMBER, member);
            if (expr != NULL) {
                access->line = expr->line;
                access->col = expr->col;
            }
            access->as.member.object = expr;
            access->as.member.member = member;
            expr = access;
        } else if (match(p, TOKEN_LBRACKET)) {
            Token lb = peek_at(p, 0);
            Expr *idx = parse_expr(p);
            expect(p, TOKEN_RBRACKET, "expected ']' after index expression");
            Expr *indexing = new_expr(p, EXPR_INDEX, lb);
            if (expr != NULL) {
                indexing->line = expr->line;
                indexing->col = expr->col;
            }
            indexing->as.index_expr.target = expr;
            indexing->as.index_expr.index = idx;
            expr = indexing;
        } else {
            break;
        }
    }

    return expr;
}

// Parses prefix unary operators: -x, !flag, *ptr, &x.
static Expr *parse_unary(Parser *p) {
    Token tok = peek(p);
    if (tok.kind == TOKEN_MINUS || tok.kind == TOKEN_BANG ||
        tok.kind == TOKEN_STAR || tok.kind == TOKEN_AMP) {
        advance(p);
        Expr *operand = parse_unary(p);
        Expr *e = new_expr(p, EXPR_UNARY, tok);
        e->as.unary.op = tok.kind;
        e->as.unary.operand = operand;
        return e;
    }
    return parse_call(p);
}

// Parses multiplication, division, and modulo (*, /, %).
static Expr *parse_factor(Parser *p) {
    Expr *left = parse_unary(p);
    while (check(p, TOKEN_STAR) || check(p, TOKEN_SLASH) || check(p, TOKEN_PERCENT)) {
        Token op = advance(p);
        Expr *right = parse_unary(p);
        Expr *bin = new_expr(p, EXPR_BINARY, op);
        bin->as.binary.op = op.kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

// Parses addition and subtraction (+, -).
static Expr *parse_term(Parser *p) {
    Expr *left = parse_factor(p);
    while (check(p, TOKEN_PLUS) || check(p, TOKEN_MINUS)) {
        Token op = advance(p);
        Expr *right = parse_factor(p);
        Expr *bin = new_expr(p, EXPR_BINARY, op);
        bin->as.binary.op = op.kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

// Parses comparisons (<, <=, >, >=).
static Expr *parse_comparison(Parser *p) {
    Expr *left = parse_term(p);
    while (check(p, TOKEN_LT) || check(p, TOKEN_LT_EQ) ||
           check(p, TOKEN_GT) || check(p, TOKEN_GT_EQ)) {
        Token op = advance(p);
        Expr *right = parse_term(p);
        Expr *bin = new_expr(p, EXPR_BINARY, op);
        bin->as.binary.op = op.kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

// Parses equality checks (==, !=).
static Expr *parse_equality(Parser *p) {
    Expr *left = parse_comparison(p);
    while (check(p, TOKEN_EQ_EQ) || check(p, TOKEN_BANG_EQ)) {
        Token op = advance(p);
        Expr *right = parse_comparison(p);
        Expr *bin = new_expr(p, EXPR_BINARY, op);
        bin->as.binary.op = op.kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

// Parses logical AND (&&).
static Expr *parse_and(Parser *p) {
    Expr *left = parse_equality(p);
    while (check(p, TOKEN_AMP_AMP)) {
        Token op = advance(p);
        Expr *right = parse_equality(p);
        Expr *bin = new_expr(p, EXPR_BINARY, op);
        bin->as.binary.op = op.kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

// Parses logical OR (||): lowest precedence binary expression level.
static Expr *parse_or(Parser *p) {
    Expr *left = parse_and(p);
    while (check(p, TOKEN_PIPE_PIPE)) {
        Token op = advance(p);
        Expr *right = parse_and(p);
        Expr *bin = new_expr(p, EXPR_BINARY, op);
        bin->as.binary.op = op.kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

// Parses optional unwrapping `maybe else fallback` and `expr catch err { ... }`.
static Expr *parse_or_else(Parser *p) {
    Expr *expr = parse_or(p);
    while (check(p, TOKEN_ELSE) || check(p, TOKEN_CATCH)) {
        if (check(p, TOKEN_ELSE)) {
            Token kw = advance(p);
            Expr *fallback = parse_or(p);
            Expr *node = new_expr(p, EXPR_OR_ELSE, kw);
            node->as.or_else.optional_expr = expr;
            node->as.or_else.fallback_expr = fallback;
            expr = node;
        } else {
            Token kw = advance(p); // TOKEN_CATCH
            Token err_name = expect(p, TOKEN_IDENT, "expected error variable name after 'catch'");
            skip_newlines(p);
            Stmt *handler = parse_block(p);
            Expr *node = new_expr(p, EXPR_CATCH, kw);
            node->as.catch_expr.fallible_expr = expr;
            node->as.catch_expr.err_name = err_name;
            node->as.catch_expr.handler = handler;
            expr = node;
        }
    }
    return expr;
}

// Entry point for parsing any expression.
static Expr *parse_expr(Parser *p) {
    return parse_or_else(p);
}

// =========================================================================
// Statement parsing
// =========================================================================

// Allocates a Stmt node in the arena with its kind and source position.
static Stmt *new_stmt(Parser *p, StmtKind kind, Token tok) {
    Stmt *s = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    s->kind = kind;
    s->line = tok.line;
    s->col = tok.col;
    return s;
}

// Checks that a statement ends cleanly with a newline or '}'.
static void expect_stmt_end(Parser *p) {
    if (check(p, TOKEN_NEWLINE)) {
        advance(p);
        return;
    }
    if (check(p, TOKEN_RBRACE) || check(p, TOKEN_EOF)) {
        return;
    }
    parser_error(p, peek(p), "expected end of line after statement");
}

// Parses a `var Type name = expr` or `const Type name = expr` declaration.
static Stmt *parse_var_decl(Parser *p) {
    Token kw = advance(p); // TOKEN_VAR or TOKEN_CONST
    bool is_const = (kw.kind == TOKEN_CONST);

    TypeExpr *type = parse_type(p);
    Token name = expect(p, TOKEN_IDENT, "expected variable name");

    Expr *init = NULL;
    if (match(p, TOKEN_EQ)) {
        init = parse_expr(p);
    } else if (is_const) {
        parser_error(p, name, "a 'const' declaration must be initialized with '='");
    }

    expect_stmt_end(p);

    Stmt *stmt = new_stmt(p, STMT_VAR_DECL, kw);
    stmt->as.var_decl.is_const = is_const;
    stmt->as.var_decl.type = type;
    stmt->as.var_decl.name = name;
    stmt->as.var_decl.init = init;
    return stmt;
}

// Parses an `if (cond) { ... }` optionally followed by `else` on the next line.
static Stmt *parse_if_stmt(Parser *p) {
    Token kw = advance(p); // TOKEN_IF
    expect(p, TOKEN_LPAREN, "expected '(' after 'if'");
    Expr *cond = parse_expr(p);
    expect(p, TOKEN_RPAREN, "expected ')' after 'if' condition");

    skip_newlines(p);
    Stmt *then_branch = parse_block(p);

    // In Crux, `else` is placed on a new line after '}'.
    // Look past newlines to check for an `else`.
    Stmt *else_branch = NULL;
    size_t saved_pos = p->pos;
    skip_newlines(p);
    if (match(p, TOKEN_ELSE)) {
        skip_newlines(p);
        if (check(p, TOKEN_IF)) {
            else_branch = parse_if_stmt(p);
        } else {
            else_branch = parse_block(p);
        }
    } else {
        p->pos = saved_pos;
    }

    Stmt *stmt = new_stmt(p, STMT_IF, kw);
    stmt->as.if_stmt.condition = cond;
    stmt->as.if_stmt.then_branch = then_branch;
    stmt->as.if_stmt.else_branch = else_branch;
    return stmt;
}

// Parses the unified `for (...)` loop: infinite, range `0..10`, iterable, or condition.
static Stmt *parse_for_stmt(Parser *p) {
    Token kw = advance(p); // TOKEN_FOR
    expect(p, TOKEN_LPAREN, "expected '(' after 'for'");

    // Case 1: infinite loop `for () { ... }`
    if (match(p, TOKEN_RPAREN)) {
        skip_newlines(p);
        Stmt *body = parse_block(p);
        Stmt *stmt = new_stmt(p, STMT_FOR_INF, kw);
        stmt->as.for_inf.body = body;
        return stmt;
    }

    // Case 2: `for (Type x in ...)` loop — either range `a..b` or collection iteration
    if ((is_primitive_type(peek(p).kind) || peek(p).kind == TOKEN_IDENT) &&
        peek_at(p, 1).kind == TOKEN_IDENT &&
        peek_at(p, 2).kind == TOKEN_IN) {
        TypeExpr *var_type = parse_type(p);
        Token var_name = advance(p); // IDENT
        advance(p);                  // IN

        Expr *first = parse_expr(p);
        if (match(p, TOKEN_DOT_DOT)) {
            Expr *end = parse_expr(p);
            expect(p, TOKEN_RPAREN, "expected ')' after 'for' range header");
            skip_newlines(p);
            Stmt *body = parse_block(p);

            Stmt *stmt = new_stmt(p, STMT_FOR_RANGE, kw);
            stmt->as.for_range.var_type = var_type;
            stmt->as.for_range.var_name = var_name;
            stmt->as.for_range.start = first;
            stmt->as.for_range.end = end;
            stmt->as.for_range.body = body;
            return stmt;
        }

        expect(p, TOKEN_RPAREN, "expected ')' after 'for' iterable");
        skip_newlines(p);
        Stmt *body = parse_block(p);

        Stmt *stmt = new_stmt(p, STMT_FOR_IN, kw);
        stmt->as.for_in.var_type = var_type;
        stmt->as.for_in.var_name = var_name;
        stmt->as.for_in.iterable = first;
        stmt->as.for_in.body = body;
        return stmt;
    }

    // Case 3: conditional loop `for (cond) { ... }`
    Expr *cond = parse_expr(p);
    expect(p, TOKEN_RPAREN, "expected ')' after 'for' condition");
    skip_newlines(p);
    Stmt *body = parse_block(p);

    Stmt *stmt = new_stmt(p, STMT_FOR_COND, kw);
    stmt->as.for_cond.condition = cond;
    stmt->as.for_cond.body = body;
    return stmt;
}

// Parses `return` or `return expr`.
static Stmt *parse_return_stmt(Parser *p) {
    Token kw = advance(p); // TOKEN_RETURN
    Expr *value = NULL;
    if (!check(p, TOKEN_NEWLINE) && !check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        value = parse_expr(p);
    }
    expect_stmt_end(p);

    Stmt *stmt = new_stmt(p, STMT_RETURN, kw);
    stmt->as.return_stmt.value = value;
    return stmt;
}

// Parses a block `{ stmt1; stmt2; ... }`.
static Stmt *parse_block(Parser *p) {
    Token lbrace = expect(p, TOKEN_LBRACE, "expected '{' to open block");

    Stmt **stmts = NULL;
    size_t count = 0;
    size_t cap = 0;

    skip_newlines(p);
    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        Stmt *s = parse_stmt(p);
        if (p->panic_mode) {
            synchronize_stmt(p);
        } else if (s != NULL) {
            if (count == cap) {
                cap = (cap == 0) ? 8 : cap * 2;
                stmts = (Stmt **)realloc(stmts, cap * sizeof(Stmt *));
            }
            stmts[count++] = s;
        }
        skip_newlines(p);
    }

    expect(p, TOKEN_RBRACE, "expected '}' to close block");

    Stmt *block = new_stmt(p, STMT_BLOCK, lbrace);
    block->as.block.count = count;
    if (count > 0) {
        block->as.block.stmts = (Stmt **)arena_alloc(p->arena, count * sizeof(Stmt *));
        memcpy(block->as.block.stmts, stmts, count * sizeof(Stmt *));
    }
    free(stmts);
    return block;
}

// Parses a `switch (expr) { case val { ... } default { ... } }` statement.
static Stmt *parse_switch_stmt(Parser *p) {
    Token kw = expect(p, TOKEN_SWITCH, "expected 'switch'");
    expect(p, TOKEN_LPAREN, "expected '(' after 'switch'");
    Expr *subject = parse_expr(p);
    expect(p, TOKEN_RPAREN, "expected ')' after 'switch' expression");

    skip_newlines(p);
    expect(p, TOKEN_LBRACE, "expected '{' to open 'switch' body");
    skip_newlines(p);

    SwitchCase *cases = NULL;
    size_t count = 0;
    size_t cap = 0;
    Stmt *default_body = NULL;

    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        if (check(p, TOKEN_CASE)) {
            Token case_kw = advance(p);
            Expr *val = parse_expr(p);
            skip_newlines(p);
            Stmt *body = parse_block(p);

            if (count == cap) {
                cap = (cap == 0) ? 4 : cap * 2;
                cases = (SwitchCase *)realloc(cases, cap * sizeof(SwitchCase));
            }
            cases[count].value = val;
            cases[count].body = body;
            cases[count].line = case_kw.line;
            cases[count].col = case_kw.col;
            count++;
        } else if (check(p, TOKEN_DEFAULT)) {
            Token def_kw = advance(p);
            if (default_body != NULL) {
                parser_error(p, def_kw, "'switch' can only have one 'default' branch");
            }
            skip_newlines(p);
            default_body = parse_block(p);
        } else {
            parser_error(p, peek(p), "expected 'case' or 'default' inside 'switch'");
            advance(p);
        }
        skip_newlines(p);
    }

    expect(p, TOKEN_RBRACE, "expected '}' to close 'switch'");

    Stmt *stmt = new_stmt(p, STMT_SWITCH, kw);
    stmt->as.switch_stmt.subject = subject;
    stmt->as.switch_stmt.case_count = count;
    if (count > 0) {
        stmt->as.switch_stmt.cases = (SwitchCase *)arena_alloc(p->arena, count * sizeof(SwitchCase));
        memcpy(stmt->as.switch_stmt.cases, cases, count * sizeof(SwitchCase));
    }
    free(cases);
    stmt->as.switch_stmt.default_body = default_body;
    return stmt;
}

// Parses any statement inside a block.
static Stmt *parse_stmt(Parser *p) {
    Token tok = peek(p);

    if (tok.kind == TOKEN_VAR || tok.kind == TOKEN_CONST) {
        return parse_var_decl(p);
    }
    if (tok.kind == TOKEN_IF) {
        return parse_if_stmt(p);
    }
    if (tok.kind == TOKEN_SWITCH) {
        return parse_switch_stmt(p);
    }
    if (tok.kind == TOKEN_FOR) {
        return parse_for_stmt(p);
    }
    if (tok.kind == TOKEN_RETURN) {
        return parse_return_stmt(p);
    }
    if (tok.kind == TOKEN_BREAK) {
        advance(p);
        expect_stmt_end(p);
        return new_stmt(p, STMT_BREAK, tok);
    }
    if (tok.kind == TOKEN_CONTINUE) {
        advance(p);
        expect_stmt_end(p);
        return new_stmt(p, STMT_CONTINUE, tok);
    }
    if (tok.kind == TOKEN_LBRACE) {
        return parse_block(p);
    }
    if (tok.kind == TOKEN_MEM) {
        Token kw = advance(p);
        skip_newlines(p);
        Stmt *body = parse_block(p);
        Stmt *stmt = new_stmt(p, STMT_MEM, kw);
        stmt->as.mem_stmt.body = body;
        return stmt;
    }

    // Expression or assignment (`x = expr`, `*ptr = expr`, `x += 1`, etc.)
    Expr *expr = parse_expr(p);
    if (is_assign_op(peek(p).kind)) {
        Token op = advance(p);
        Expr *value = parse_expr(p);
        expect_stmt_end(p);

        Stmt *stmt = new_stmt(p, STMT_ASSIGN, tok);
        stmt->as.assign.target = expr;
        stmt->as.assign.op = op.kind;
        stmt->as.assign.value = value;
        return stmt;
    }

    expect_stmt_end(p);

    Stmt *stmt = new_stmt(p, STMT_EXPR, tok);
    stmt->as.expr_stmt.expr = expr;
    return stmt;
}

// =========================================================================
// Top-level declaration parsing (`enum`, `op`, etc.)
// =========================================================================

// Parses an enum declaration: `enum State { Idle, Running, Dead }`.
static EnumDecl *parse_enum_decl(Parser *p) {
    Token kw = expect(p, TOKEN_ENUM, "expected 'enum'");
    Token name = expect(p, TOKEN_IDENT, "expected enum name");
    skip_newlines(p);
    expect(p, TOKEN_LBRACE, "expected '{' after enum name");
    skip_newlines(p);

    Token *variants = NULL;
    size_t count = 0;
    size_t cap = 0;

    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        Token var_tok = expect(p, TOKEN_IDENT, "expected enum variant name");
        if (count == cap) {
            cap = (cap == 0) ? 4 : cap * 2;
            variants = (Token *)realloc(variants, cap * sizeof(Token));
        }
        variants[count++] = var_tok;

        skip_newlines(p);
        if (match(p, TOKEN_COMMA)) {
            skip_newlines(p);
        } else {
            break;
        }
    }

    if (count == 0) {
        parser_error(p, kw, "an enum must declare at least one variant");
    }

    expect(p, TOKEN_RBRACE, "expected '}' to close enum");

    EnumDecl *decl = (EnumDecl *)arena_alloc(p->arena, sizeof(EnumDecl));
    decl->name = name;
    decl->variant_count = count;
    if (count > 0) {
        decl->variants = (Token *)arena_alloc(p->arena, count * sizeof(Token));
        memcpy(decl->variants, variants, count * sizeof(Token));
    }
    free(variants);
    decl->line = kw.line;
    decl->col = kw.col;
    return decl;
}

// Parses a parameter list `(Type p1, Type p2, ...)` (including parentheses).
static void parse_param_list(Parser *p, Param **out_params, size_t *out_count) {
    expect(p, TOKEN_LPAREN, "expected '(' for parameter list");

    Param *params = NULL;
    size_t count = 0;
    size_t cap = 0;
    bool seen_default = false;

    if (!check(p, TOKEN_RPAREN)) {
        for (;;) {
            if (count == cap) {
                cap = (cap == 0) ? 4 : cap * 2;
                params = (Param *)realloc(params, cap * sizeof(Param));
            }
            params[count].type = parse_type(p);
            params[count].name = expect(p, TOKEN_IDENT, "expected parameter name");
            if (match(p, TOKEN_EQ)) {
                params[count].default_value = parse_expr(p);
                seen_default = true;
            } else {
                params[count].default_value = NULL;
                if (seen_default) {
                    parser_error(p, params[count].name,
                                 "required parameter cannot follow a parameter with a default value");
                }
            }
            count++;
            if (!match(p, TOKEN_COMMA)) {
                break;
            }
        }
    }
    expect(p, TOKEN_RPAREN, "expected ')' after parameter list");

    *out_count = count;
    if (count > 0) {
        *out_params = (Param *)arena_alloc(p->arena, count * sizeof(Param));
        memcpy(*out_params, params, count * sizeof(Param));
    } else {
        *out_params = NULL;
    }
    free(params);
}

// Parses an optional generic type parameter list `<T, U, ...>`.
static void parse_type_param_list(Parser *p, Token **out_params, size_t *out_count) {
    *out_params = NULL;
    *out_count = 0;
    if (!match(p, TOKEN_LT)) {
        return;
    }
    Token *tparams = NULL;
    size_t count = 0;
    size_t cap = 0;
    for (;;) {
        if (count == cap) {
            cap = (cap == 0) ? 4 : cap * 2;
            tparams = (Token *)realloc(tparams, cap * sizeof(Token));
        }
        tparams[count++] = expect(p, TOKEN_IDENT, "expected generic type parameter name");
        if (!match(p, TOKEN_COMMA)) {
            break;
        }
    }
    expect(p, TOKEN_GT, "expected '>' after generic type parameters");
    *out_count = count;
    if (count > 0) {
        *out_params = (Token *)arena_alloc(p->arena, count * sizeof(Token));
        memcpy(*out_params, tparams, count * sizeof(Token));
    }
    free(tparams);
}

// Parses a function declaration: `op ReturnType name[<T, ...>](Type p1, ...) { ... }`.
static OpDecl *parse_op_decl(Parser *p) {
    Token kw = expect(p, TOKEN_OP, "expected 'op' to declare a function");
    TypeExpr *return_type = parse_type(p);
    Token name = expect(p, TOKEN_IDENT, "expected function name");

    Token *type_params = NULL;
    size_t type_param_count = 0;
    parse_type_param_list(p, &type_params, &type_param_count);

    Param *params = NULL;
    size_t count = 0;
    parse_param_list(p, &params, &count);

    skip_newlines(p);
    Stmt *body = parse_block(p);

    OpDecl *decl = (OpDecl *)arena_alloc(p->arena, sizeof(OpDecl));
    decl->return_type = return_type;
    decl->name = name;
    decl->type_params = type_params;
    decl->type_param_count = type_param_count;
    decl->params = params;
    decl->param_count = count;
    decl->body = body;
    decl->is_extern = false;
    decl->line = kw.line;
    decl->col = kw.col;
    return decl;
}

// Parses a C function prototype inside `extern "C" { op Ret name(Params) }`.
static OpDecl *parse_extern_op_decl(Parser *p) {
    Token kw = expect(p, TOKEN_OP, "expected 'op' inside extern \"C\" block");
    TypeExpr *return_type = parse_type(p);
    Token name = expect(p, TOKEN_IDENT, "expected external function name");

    Param *params = NULL;
    size_t count = 0;
    parse_param_list(p, &params, &count);
    expect_stmt_end(p);

    OpDecl *decl = (OpDecl *)arena_alloc(p->arena, sizeof(OpDecl));
    decl->return_type = return_type;
    decl->name = name;
    decl->params = params;
    decl->param_count = count;
    decl->body = NULL;
    decl->is_extern = true;
    decl->line = kw.line;
    decl->col = kw.col;
    return decl;
}

// Parses a mixin declaration: `mixin Name { fields, methods }`.
static MixinDecl *parse_mixin_decl(Parser *p) {
    Token kw = expect(p, TOKEN_MIXIN, "expected 'mixin'");
    Token name = expect(p, TOKEN_IDENT, "expected mixin name");
    skip_newlines(p);
    expect(p, TOKEN_LBRACE, "expected '{' after mixin name");
    skip_newlines(p);

    FieldDecl *fields = NULL;
    size_t field_count = 0;
    size_t field_cap = 0;

    MethodDecl *methods = NULL;
    size_t method_count = 0;
    size_t method_cap = 0;

    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        bool is_public = false;
        if (match(p, TOKEN_PLUS)) {
            is_public = true;
        } else if (match(p, TOKEN_MINUS)) {
            is_public = false;
        }
        bool is_static = match(p, TOKEN_STATIC);

        Token member_tok = peek(p);
        if (member_tok.kind == TOKEN_VAR || member_tok.kind == TOKEN_CONST) {
            bool is_const = (member_tok.kind == TOKEN_CONST);
            advance(p);
            TypeExpr *ftype = parse_type(p);
            Token fname = expect(p, TOKEN_IDENT, "expected field name in 'mixin'");
            Expr *init = NULL;
            if (match(p, TOKEN_EQ)) {
                init = parse_expr(p);
            }
            expect_stmt_end(p);

            if (field_count == field_cap) {
                field_cap = (field_cap == 0) ? 4 : field_cap * 2;
                fields = (FieldDecl *)realloc(fields, field_cap * sizeof(FieldDecl));
            }
            fields[field_count].is_public = is_public;
            fields[field_count].is_static = is_static;
            fields[field_count].is_const = is_const;
            fields[field_count].type = ftype;
            fields[field_count].name = fname;
            fields[field_count].default_init = init;
            fields[field_count].line = member_tok.line;
            fields[field_count].col = member_tok.col;
            field_count++;
        } else if (member_tok.kind == TOKEN_OP) {
            OpDecl *op = parse_op_decl(p);
            if (method_count == method_cap) {
                method_cap = (method_cap == 0) ? 4 : method_cap * 2;
                methods = (MethodDecl *)realloc(methods, method_cap * sizeof(MethodDecl));
            }
            methods[method_count].is_public = is_public;
            methods[method_count].is_static = is_static;
            methods[method_count].op = *op;
            method_count++;
        } else {
            parser_error(p, member_tok, "expected field ('var'/'const') or method ('op') in 'mixin'");
            advance(p);
        }
        skip_newlines(p);
    }

    expect(p, TOKEN_RBRACE, "expected '}' to close 'mixin'");

    MixinDecl *decl = (MixinDecl *)arena_alloc(p->arena, sizeof(MixinDecl));
    decl->name = name;
    decl->field_count = field_count;
    if (field_count > 0) {
        decl->fields = (FieldDecl *)arena_alloc(p->arena, field_count * sizeof(FieldDecl));
        memcpy(decl->fields, fields, field_count * sizeof(FieldDecl));
    }
    free(fields);

    decl->method_count = method_count;
    if (method_count > 0) {
        decl->methods = (MethodDecl *)arena_alloc(p->arena, method_count * sizeof(MethodDecl));
        memcpy(decl->methods, methods, method_count * sizeof(MethodDecl));
    }
    free(methods);

    decl->line = kw.line;
    decl->col = kw.col;
    return decl;
}

// Parses an extension declaration: `extend Type { +op ... }`.
static ExtendDecl *parse_extend_decl(Parser *p) {
    Token kw = expect(p, TOKEN_EXTEND, "expected 'extend'");
    TypeExpr *target_type = parse_type(p);
    skip_newlines(p);
    expect(p, TOKEN_LBRACE, "expected '{' after target type in 'extend'");
    skip_newlines(p);

    MethodDecl *methods = NULL;
    size_t method_count = 0;
    size_t method_cap = 0;

    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        bool is_public = true;
        if (match(p, TOKEN_PLUS)) {
            is_public = true;
        } else if (match(p, TOKEN_MINUS)) {
            is_public = false;
        }
        bool is_static = match(p, TOKEN_STATIC);

        if (check(p, TOKEN_OP)) {
            OpDecl *op = parse_op_decl(p);
            if (method_count == method_cap) {
                method_cap = (method_cap == 0) ? 4 : method_cap * 2;
                methods = (MethodDecl *)realloc(methods, method_cap * sizeof(MethodDecl));
            }
            methods[method_count].is_public = is_public;
            methods[method_count].is_static = is_static;
            methods[method_count].op = *op;
            method_count++;
        } else {
            parser_error(p, peek(p), "expected method declaration ('op') in 'extend'");
            advance(p);
        }
        skip_newlines(p);
    }

    expect(p, TOKEN_RBRACE, "expected '}' to close 'extend'");

    ExtendDecl *decl = (ExtendDecl *)arena_alloc(p->arena, sizeof(ExtendDecl));
    decl->target_type = target_type;
    decl->method_count = method_count;
    if (method_count > 0) {
        decl->methods = (MethodDecl *)arena_alloc(p->arena, method_count * sizeof(MethodDecl));
        memcpy(decl->methods, methods, method_count * sizeof(MethodDecl));
    }
    free(methods);
    decl->line = kw.line;
    decl->col = kw.col;
    return decl;
}

// Parses a class/struct declaration: `type Name[<T, ...>] [: Parent] { fields, constructor, methods }`.
static TypeDecl *parse_type_decl(Parser *p) {
    Token kw = expect(p, TOKEN_TYPE, "expected 'type'");
    Token name = expect(p, TOKEN_IDENT, "expected type name");

    Token *type_params = NULL;
    size_t type_param_count = 0;
    parse_type_param_list(p, &type_params, &type_param_count);

    bool has_parent = false;
    Token parent_name = {0};
    if (match(p, TOKEN_COLON)) {
        has_parent = true;
        parent_name = expect(p, TOKEN_IDENT, "expected parent type name after ':'");
    }
    skip_newlines(p);
    expect(p, TOKEN_LBRACE, "expected '{' after type name");
    skip_newlines(p);

    Token *uses = NULL;
    size_t use_count = 0;
    size_t use_cap = 0;

    FieldDecl *fields = NULL;
    size_t field_count = 0;
    size_t field_cap = 0;

    MethodDecl *methods = NULL;
    size_t method_count = 0;
    size_t method_cap = 0;

    CtorDecl *ctor = NULL;

    while (!check(p, TOKEN_RBRACE) && !check(p, TOKEN_EOF)) {
        if (match(p, TOKEN_USE)) {
            Token mixin_name = expect(p, TOKEN_IDENT, "expected mixin name after 'use'");
            expect_stmt_end(p);
            if (use_count == use_cap) {
                use_cap = (use_cap == 0) ? 4 : use_cap * 2;
                uses = (Token *)realloc(uses, use_cap * sizeof(Token));
            }
            uses[use_count++] = mixin_name;
            skip_newlines(p);
            continue;
        }

        bool is_public = false;
        if (match(p, TOKEN_PLUS)) {
            is_public = true;
        } else if (match(p, TOKEN_MINUS)) {
            is_public = false;
        }

        bool is_static = match(p, TOKEN_STATIC);

        Token member_tok = peek(p);
        if (member_tok.kind == TOKEN_VAR || member_tok.kind == TOKEN_CONST) {
            bool is_const = (member_tok.kind == TOKEN_CONST);
            advance(p);
            TypeExpr *ftype = parse_type(p);
            Token fname = expect(p, TOKEN_IDENT, "expected field name");
            Expr *init = NULL;
            if (match(p, TOKEN_EQ)) {
                init = parse_expr(p);
            }
            expect_stmt_end(p);

            if (field_count == field_cap) {
                field_cap = (field_cap == 0) ? 4 : field_cap * 2;
                fields = (FieldDecl *)realloc(fields, field_cap * sizeof(FieldDecl));
            }
            fields[field_count].is_public = is_public;
            fields[field_count].is_static = is_static;
            fields[field_count].is_const = is_const;
            fields[field_count].type = ftype;
            fields[field_count].name = fname;
            fields[field_count].default_init = init;
            fields[field_count].line = member_tok.line;
            fields[field_count].col = member_tok.col;
            field_count++;
        } else if (member_tok.kind == TOKEN_OP) {
            OpDecl *op = parse_op_decl(p);
            if (method_count == method_cap) {
                method_cap = (method_cap == 0) ? 4 : method_cap * 2;
                methods = (MethodDecl *)realloc(methods, method_cap * sizeof(MethodDecl));
            }
            methods[method_count].is_public = is_public;
            methods[method_count].is_static = is_static;
            methods[method_count].op = *op;
            method_count++;
        } else if (!is_static && member_tok.kind == TOKEN_IDENT &&
                   member_tok.length == name.length &&
                   memcmp(member_tok.start, name.start, name.length) == 0 &&
                   peek_at(p, 1).kind == TOKEN_LPAREN) {
            advance(p); // consume constructor name
            if (ctor != NULL) {
                parser_error(p, member_tok, "a 'type' can only define one constructor");
            }
            Param *params = NULL;
            size_t param_count = 0;
            parse_param_list(p, &params, &param_count);
            skip_newlines(p);
            Stmt *body = parse_block(p);

            ctor = (CtorDecl *)arena_alloc(p->arena, sizeof(CtorDecl));
            ctor->params = params;
            ctor->param_count = param_count;
            ctor->body = body;
            ctor->line = member_tok.line;
            ctor->col = member_tok.col;
        } else {
            parser_error(p, member_tok, "expected field ('var'/'const'), method ('op'), or constructor in 'type'");
            advance(p);
        }
        skip_newlines(p);
    }

    expect(p, TOKEN_RBRACE, "expected '}' to close 'type'");

    TypeDecl *decl = (TypeDecl *)arena_alloc(p->arena, sizeof(TypeDecl));
    decl->name = name;
    decl->type_params = type_params;
    decl->type_param_count = type_param_count;
    decl->has_parent = has_parent;
    decl->parent_name = parent_name;
    decl->use_count = use_count;
    if (use_count > 0) {
        decl->uses = (Token *)arena_alloc(p->arena, use_count * sizeof(Token));
        memcpy(decl->uses, uses, use_count * sizeof(Token));
    }
    free(uses);
    decl->field_count = field_count;
    if (field_count > 0) {
        decl->fields = (FieldDecl *)arena_alloc(p->arena, field_count * sizeof(FieldDecl));
        memcpy(decl->fields, fields, field_count * sizeof(FieldDecl));
    }
    free(fields);

    decl->ctor = ctor;
    decl->method_count = method_count;
    if (method_count > 0) {
        decl->methods = (MethodDecl *)arena_alloc(p->arena, method_count * sizeof(MethodDecl));
        memcpy(decl->methods, methods, method_count * sizeof(MethodDecl));
    }
    free(methods);

    decl->line = kw.line;
    decl->col = kw.col;
    return decl;
}

// =========================================================================
// Public API: full tokenization followed by program parsing
// =========================================================================

// Runs the lexer over the entire file and returns the token array (terminated by EOF).
static Token *tokenize_all(const char *filename, const char *source, size_t *out_count, bool *had_error) {
    Lexer lexer;
    lexer_init(&lexer, source);

    Token *tokens = NULL;
    size_t count = 0;
    size_t cap = 0;

    for (;;) {
        Token tok = lexer_next_token(&lexer);
        if (tok.kind == TOKEN_ERROR) {
            char msg[256];
            snprintf(msg, sizeof(msg), "%.*s", (int)tok.length, tok.start);
            diag_report(DIAG_ERROR, filename, tok.line, tok.col, 1, msg, NULL);
            *had_error = true;
            continue;
        }

        if (count == cap) {
            cap = (cap == 0) ? 64 : cap * 2;
            tokens = (Token *)realloc(tokens, cap * sizeof(Token));
        }
        tokens[count++] = tok;

        if (tok.kind == TOKEN_EOF) {
            break;
        }
    }

    *out_count = count;
    return tokens;
}

// Parses a complete Crux source file and returns the root Program AST node.
Program *parser_parse_source(const char *filename, const char *source, Arena *arena, bool *had_error) {
    *had_error = false;
    diag_register_source(filename, source);

    size_t token_count = 0;
    Token *tokens = tokenize_all(filename, source, &token_count, had_error);

    Parser p;
    p.filename = filename;
    p.tokens = tokens;
    p.count = token_count;
    p.pos = 0;
    p.arena = arena;
    p.had_error = *had_error;
    p.panic_mode = false;

    ImportDecl *imports = NULL;
    size_t import_count = 0;
    size_t import_cap = 0;

    EnumDecl **enums = NULL;
    size_t enum_count = 0;
    size_t enum_cap = 0;

    MixinDecl **mixins = NULL;
    size_t mixin_count = 0;
    size_t mixin_cap = 0;

    TypeDecl **types = NULL;
    size_t type_count = 0;
    size_t type_cap = 0;

    ExtendDecl **extends = NULL;
    size_t extend_count = 0;
    size_t extend_cap = 0;

    OpDecl **ops = NULL;
    size_t op_count = 0;
    size_t op_cap = 0;

    skip_newlines(&p);
    while (!check(&p, TOKEN_EOF)) {
        if (check(&p, TOKEN_IMPORT)) {
            Token kw = advance(&p);
            Token target = peek(&p);
            bool is_str = false;
            if (target.kind == TOKEN_STRING_LIT) {
                is_str = true;
                advance(&p);
            } else if (target.kind == TOKEN_IDENT) {
                is_str = false;
                advance(&p);
                // Supports hierarchical module paths: `import std/math`, `import a/b`
                if (check(&p, TOKEN_SLASH)) {
                    char path_buf[512];
                    size_t pos = 0;
                    if (target.length < sizeof(path_buf)) {
                        memcpy(path_buf, target.start, target.length);
                        pos = target.length;
                    }
                    while (match(&p, TOKEN_SLASH)) {
                        Token seg = expect(&p, TOKEN_IDENT, "expected module name after '/'");
                        if (pos + 1 + seg.length < sizeof(path_buf)) {
                            path_buf[pos++] = '/';
                            memcpy(path_buf + pos, seg.start, seg.length);
                            pos += seg.length;
                        }
                    }
                    char *stored = (char *)arena_alloc(p.arena, pos + 1);
                    memcpy(stored, path_buf, pos);
                    stored[pos] = '\0';
                    target.start = stored;
                    target.length = pos;
                }
            } else {
                parser_error(&p, target, "expected module name or \"file.crx\" path after 'import'");
                advance(&p);
            }
            expect_stmt_end(&p);
            if (import_count == import_cap) {
                import_cap = (import_cap == 0) ? 4 : import_cap * 2;
                imports = (ImportDecl *)realloc(imports, import_cap * sizeof(ImportDecl));
            }
            imports[import_count].path = target;
            imports[import_count].is_string = is_str;
            imports[import_count].line = kw.line;
            imports[import_count].col = kw.col;
            import_count++;
        } else if (check(&p, TOKEN_ENUM)) {
            EnumDecl *decl = parse_enum_decl(&p);
            if (enum_count == enum_cap) {
                enum_cap = (enum_cap == 0) ? 4 : enum_cap * 2;
                enums = (EnumDecl **)realloc(enums, enum_cap * sizeof(EnumDecl *));
            }
            enums[enum_count++] = decl;
        } else if (check(&p, TOKEN_MIXIN)) {
            MixinDecl *decl = parse_mixin_decl(&p);
            if (mixin_count == mixin_cap) {
                mixin_cap = (mixin_cap == 0) ? 4 : mixin_cap * 2;
                mixins = (MixinDecl **)realloc(mixins, mixin_cap * sizeof(MixinDecl *));
            }
            mixins[mixin_count++] = decl;
        } else if (check(&p, TOKEN_TYPE)) {
            TypeDecl *decl = parse_type_decl(&p);
            if (type_count == type_cap) {
                type_cap = (type_cap == 0) ? 4 : type_cap * 2;
                types = (TypeDecl **)realloc(types, type_cap * sizeof(TypeDecl *));
            }
            types[type_count++] = decl;
        } else if (check(&p, TOKEN_EXTEND)) {
            ExtendDecl *decl = parse_extend_decl(&p);
            if (extend_count == extend_cap) {
                extend_cap = (extend_cap == 0) ? 4 : extend_cap * 2;
                extends = (ExtendDecl **)realloc(extends, extend_cap * sizeof(ExtendDecl *));
            }
            extends[extend_count++] = decl;
        } else if (check(&p, TOKEN_EXTERN)) {
            advance(&p);
            Token abi = expect(&p, TOKEN_STRING_LIT, "expected ABI string \"C\" after 'extern'");
            if (abi.kind == TOKEN_STRING_LIT &&
                !(abi.length == 3 && memcmp(abi.start, "\"C\"", 3) == 0)) {
                parser_error(&p, abi, "only extern \"C\" is supported");
            }
            skip_newlines(&p);
            expect(&p, TOKEN_LBRACE, "expected '{' after extern \"C\"");
            skip_newlines(&p);
            while (!check(&p, TOKEN_RBRACE) && !check(&p, TOKEN_EOF)) {
                OpDecl *decl = parse_extern_op_decl(&p);
                if (op_count == op_cap) {
                    op_cap = (op_cap == 0) ? 8 : op_cap * 2;
                    ops = (OpDecl **)realloc(ops, op_cap * sizeof(OpDecl *));
                }
                ops[op_count++] = decl;
                skip_newlines(&p);
            }
            expect(&p, TOKEN_RBRACE, "expected '}' to close extern \"C\"");
        } else if (check(&p, TOKEN_OP)) {
            OpDecl *decl = parse_op_decl(&p);
            if (op_count == op_cap) {
                op_cap = (op_cap == 0) ? 8 : op_cap * 2;
                ops = (OpDecl **)realloc(ops, op_cap * sizeof(OpDecl *));
            }
            ops[op_count++] = decl;
        } else {
            parser_error(&p, peek(&p), "expected top-level declaration ('import', 'op', 'type', 'mixin', 'extend', 'enum', or 'extern')");
            advance(&p);
        }
        if (p.panic_mode) {
            synchronize_top_level(&p);
        }
        skip_newlines(&p);
    }

    Program *program = (Program *)arena_alloc(arena, sizeof(Program));
    program->import_count = import_count;
    if (import_count > 0) {
        program->imports = (ImportDecl *)arena_alloc(arena, import_count * sizeof(ImportDecl));
        memcpy(program->imports, imports, import_count * sizeof(ImportDecl));
    }
    free(imports);
    program->enum_count = enum_count;
    if (enum_count > 0) {
        program->enums = (EnumDecl **)arena_alloc(arena, enum_count * sizeof(EnumDecl *));
        memcpy(program->enums, enums, enum_count * sizeof(EnumDecl *));
    }
    free(enums);

    program->mixin_count = mixin_count;
    if (mixin_count > 0) {
        program->mixins = (MixinDecl **)arena_alloc(arena, mixin_count * sizeof(MixinDecl *));
        memcpy(program->mixins, mixins, mixin_count * sizeof(MixinDecl *));
    }
    free(mixins);

    program->type_count = type_count;
    if (type_count > 0) {
        program->types = (TypeDecl **)arena_alloc(arena, type_count * sizeof(TypeDecl *));
        memcpy(program->types, types, type_count * sizeof(TypeDecl *));
    }
    free(types);

    program->extend_count = extend_count;
    if (extend_count > 0) {
        program->extends = (ExtendDecl **)arena_alloc(arena, extend_count * sizeof(ExtendDecl *));
        memcpy(program->extends, extends, extend_count * sizeof(ExtendDecl *));
    }
    free(extends);

    program->op_count = op_count;
    if (op_count > 0) {
        program->ops = (OpDecl **)arena_alloc(arena, op_count * sizeof(OpDecl *));
        memcpy(program->ops, ops, op_count * sizeof(OpDecl *));
    }
    free(ops);
    free(tokens);

    *had_error = p.had_error;
    return program;
}
