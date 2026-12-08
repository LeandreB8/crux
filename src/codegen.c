#include "codegen.h"

#include <stdlib.h>
#include <string.h>

// =========================================================================
// Mini table de variables locales (pour connaître le type de {var} dans print)
// =========================================================================

typedef struct {
    const char *name;
    size_t length;
    SemaTypeKind kind;
} CgVar;

typedef struct CgScope {
    struct CgScope *parent;
    CgVar *vars;
    size_t count;
    size_t capacity;
} CgScope;

// État interne du générateur de code C.
typedef struct {
    const Program *program;
    const TypeExpr *current_return_type;
    FILE *out;
    int indent;
    int tmp_counter; // Compteur pour les variables temporaires `_crx_res_N`
    CgScope *scope;
} Codegen;

// Compare une tranche source (ptr, len) avec une chaîne C terminée par '\0'.
static bool slice_eq_cstr(const char *ptr, size_t len, const char *cstr) {
    return strlen(cstr) == len && memcmp(ptr, cstr, len) == 0;
}

// Compare deux tranches source pour égalité exacte.
static bool slice_eq(const char *a, size_t alen, const char *b, size_t blen) {
    return alen == blen && memcmp(a, b, alen) == 0;
}

// Empile une portée locale dans le générateur de code.
static void cg_push_scope(Codegen *cg) {
    CgScope *s = (CgScope *)calloc(1, sizeof(CgScope));
    s->parent = cg->scope;
    cg->scope = s;
}

// Dépile et libère la portée locale courante.
static void cg_pop_scope(Codegen *cg) {
    CgScope *old = cg->scope;
    if (old == NULL) {
        return;
    }
    cg->scope = old->parent;
    free(old->vars);
    free(old);
}

// Enregistre la catégorie de type d'une variable locale dans la portée courante.
static void cg_add_var(Codegen *cg, Token name, SemaTypeKind kind) {
    CgScope *s = cg->scope;
    if (s->count == s->capacity) {
        s->capacity = (s->capacity == 0) ? 8 : s->capacity * 2;
        s->vars = (CgVar *)realloc(s->vars, s->capacity * sizeof(CgVar));
    }
    s->vars[s->count].name = name.start;
    s->vars[s->count].length = name.length;
    s->vars[s->count].kind = kind;
    s->count++;
}

// Recherche la catégorie de type d'une variable locale en remontant les portées.
static SemaTypeKind cg_find_var(const Codegen *cg, const char *name, size_t len) {
    for (CgScope *s = cg->scope; s != NULL; s = s->parent) {
        for (size_t i = 0; i < s->count; i++) {
            if (slice_eq(s->vars[i].name, s->vars[i].length, name, len)) {
                return s->vars[i].kind;
            }
        }
    }
    return STYPE_ERROR;
}

// Recherche une déclaration `op` dans le programme par son nom.
static const OpDecl *cg_find_op(const Codegen *cg, const char *name, size_t len) {
    for (size_t i = 0; i < cg->program->op_count; i++) {
        const OpDecl *op = cg->program->ops[i];
        if (slice_eq(op->name.start, op->name.length, name, len)) {
            return op;
        }
    }
    return NULL;
}

// =========================================================================
// Utilitaires de types C11 et d'optionnels (?T / ?*T)
// =========================================================================

// Écrit l'indentation courante (4 espaces par niveau) dans le fichier C.
static void emit_indent(Codegen *cg) {
    for (int i = 0; i < cg->indent; i++) {
        fputs("    ", cg->out);
    }
}

// Écrit un identifiant/lexème depuis sa tranche source.
static void emit_token(Codegen *cg, Token tok) {
    fprintf(cg->out, "%.*s", (int)tok.length, tok.start);
}

// Détermine la catégorie SemaTypeKind d'un TypeExpr.
static SemaTypeKind type_expr_kind(const TypeExpr *type) {
    if (type == NULL) {
        return STYPE_ERROR;
    }
    if (type->kind == TYPE_POINTER) {
        return STYPE_POINTER;
    }
    if (type->kind == TYPE_OPTIONAL) {
        return STYPE_OPTIONAL;
    }
    if (type->kind == TYPE_FALLIBLE) {
        return STYPE_FALLIBLE;
    }
    if (type->kind != TYPE_SIMPLE) {
        return STYPE_ERROR;
    }
    Token name = type->as.simple.name;
    switch (name.kind) {
        case TOKEN_VOID: return STYPE_VOID;
        case TOKEN_BOOL: return STYPE_BOOL;
        case TOKEN_CHAR: return STYPE_CHAR;
        case TOKEN_I8:   return STYPE_I8;
        case TOKEN_I16:  return STYPE_I16;
        case TOKEN_I32:  return STYPE_I32;
        case TOKEN_I64:  return STYPE_I64;
        case TOKEN_U8:   return STYPE_U8;
        case TOKEN_U16:  return STYPE_U16;
        case TOKEN_U32:  return STYPE_U32;
        case TOKEN_U64:  return STYPE_U64;
        case TOKEN_F32:  return STYPE_F32;
        case TOKEN_F64:  return STYPE_F64;
        default:
            if (slice_eq_cstr(name.start, name.length, "String")) {
                return STYPE_STRING;
            }
            return STYPE_ERROR;
    }
}

// Cherche si `name` correspond à un `enum` déclaré dans le programme.
static bool cg_is_enum_name(const Codegen *cg, const char *name, size_t len) {
    if (cg == NULL || cg->program == NULL) {
        return false;
    }
    for (size_t i = 0; i < cg->program->enum_count; i++) {
        Token en_name = cg->program->enums[i]->name;
        if (en_name.length == len && memcmp(en_name.start, name, len) == 0) {
            return true;
        }
    }
    return false;
}

// Renvoie le suffixe utilisé pour nommer les types/helpers CrxOpt_<suffix> et CrxRes_<suffix>.
static const char *opt_suffix(SemaTypeKind kind) {
    switch (kind) {
        case STYPE_VOID:   return "void";
        case STYPE_BOOL:   return "bool";
        case STYPE_CHAR:   return "char";
        case STYPE_I8:     return "i8";
        case STYPE_I16:    return "i16";
        case STYPE_I32:    return "i32";
        case STYPE_I64:    return "i64";
        case STYPE_U8:     return "u8";
        case STYPE_U16:    return "u16";
        case STYPE_U32:    return "u32";
        case STYPE_U64:    return "u64";
        case STYPE_F32:    return "f32";
        case STYPE_F64:    return "f64";
        case STYPE_STRING: return "String";
        default:           return "i32";
    }
}

// Émet le suffixe de type pour CrxOpt_/CrxRes_/crx_unwrap_ à partir d'un SemaType.
static void emit_sema_suffix(Codegen *cg, const SemaType *type) {
    if (type != NULL && type->kind == STYPE_ENUM) {
        fprintf(cg->out, "Enum_%.*s", (int)type->name_len, type->name);
    } else {
        fputs(opt_suffix(type != NULL ? type->kind : STYPE_I32), cg->out);
    }
}

// Émet le suffixe de type pour CrxOpt_/CrxRes_ à partir d'un TypeExpr.
static void emit_type_suffix(Codegen *cg, const TypeExpr *type) {
    if (type != NULL && type->kind == TYPE_SIMPLE) {
        Token name = type->as.simple.name;
        if (cg_is_enum_name(cg, name.start, name.length)) {
            fprintf(cg->out, "Enum_%.*s", (int)name.length, name.start);
            return;
        }
    }
    fputs(opt_suffix(type_expr_kind(type)), cg->out);
}

// Émet le type C11 correspondant à un SemaType résolu (utilisé pour les casts de ?*T).
static void emit_sema_c_type(Codegen *cg, const SemaType *type) {
    if (type == NULL) {
        fputs("int32_t", cg->out);
        return;
    }
    if (type->kind == STYPE_POINTER) {
        emit_sema_c_type(cg, type->inner);
        fputs("*", cg->out);
        return;
    }
    if (type->kind == STYPE_OPTIONAL) {
        if (type->inner != NULL && type->inner->kind == STYPE_POINTER) {
            // ?*T a zéro coût mémoire en C : c'est directement T* (none == NULL)
            emit_sema_c_type(cg, type->inner);
        } else if (type->inner != NULL) {
            fputs("CrxOpt_", cg->out);
            emit_sema_suffix(cg, type->inner);
        }
        return;
    }
    if (type->kind == STYPE_ENUM) {
        fprintf(cg->out, "CrxEnum_%.*s", (int)type->name_len, type->name);
        return;
    }
    switch (type->kind) {
        case STYPE_VOID:   fputs("void", cg->out); break;
        case STYPE_BOOL:   fputs("bool", cg->out); break;
        case STYPE_CHAR:   fputs("char", cg->out); break;
        case STYPE_I8:     fputs("int8_t", cg->out); break;
        case STYPE_I16:    fputs("int16_t", cg->out); break;
        case STYPE_I32:    fputs("int32_t", cg->out); break;
        case STYPE_I64:    fputs("int64_t", cg->out); break;
        case STYPE_U8:     fputs("uint8_t", cg->out); break;
        case STYPE_U16:    fputs("uint16_t", cg->out); break;
        case STYPE_U32:    fputs("uint32_t", cg->out); break;
        case STYPE_U64:    fputs("uint64_t", cg->out); break;
        case STYPE_F32:    fputs("float", cg->out); break;
        case STYPE_F64:    fputs("double", cg->out); break;
        case STYPE_STRING: fputs("const char *", cg->out); break;
        default:           fputs("int32_t", cg->out); break;
    }
}

// Émet le type C11 complet correspondant à un TypeExpr (y compris *T, ?T, ?*T, !T, Enum).
static void emit_c_type(Codegen *cg, const TypeExpr *type) {
    if (type == NULL) {
        fputs("int32_t", cg->out);
        return;
    }
    if (type->kind == TYPE_POINTER) {
        emit_c_type(cg, type->as.modifier.inner);
        fputs("*", cg->out);
        return;
    }
    if (type->kind == TYPE_OPTIONAL) {
        const TypeExpr *inner = type->as.modifier.inner;
        if (inner != NULL && inner->kind == TYPE_POINTER) {
            // ?*T se compile directement en T* sans struct supplémentaire
            emit_c_type(cg, inner);
        } else {
            fputs("CrxOpt_", cg->out);
            emit_type_suffix(cg, inner);
        }
        return;
    }
    if (type->kind == TYPE_FALLIBLE) {
        const TypeExpr *inner = type->as.modifier.inner;
        fputs("CrxRes_", cg->out);
        emit_type_suffix(cg, inner);
        return;
    }
    if (type->kind == TYPE_SIMPLE) {
        Token name = type->as.simple.name;
        if (cg_is_enum_name(cg, name.start, name.length)) {
            fprintf(cg->out, "CrxEnum_%.*s", (int)name.length, name.start);
            return;
        }
    }

    switch (type_expr_kind(type)) {
        case STYPE_VOID:   fputs("void", cg->out); break;
        case STYPE_BOOL:   fputs("bool", cg->out); break;
        case STYPE_CHAR:   fputs("char", cg->out); break;
        case STYPE_I8:     fputs("int8_t", cg->out); break;
        case STYPE_I16:    fputs("int16_t", cg->out); break;
        case STYPE_I32:    fputs("int32_t", cg->out); break;
        case STYPE_I64:    fputs("int64_t", cg->out); break;
        case STYPE_U8:     fputs("uint8_t", cg->out); break;
        case STYPE_U16:    fputs("uint16_t", cg->out); break;
        case STYPE_U32:    fputs("uint32_t", cg->out); break;
        case STYPE_U64:    fputs("uint64_t", cg->out); break;
        case STYPE_F32:    fputs("float", cg->out); break;
        case STYPE_F64:    fputs("double", cg->out); break;
        case STYPE_STRING: fputs("const char *", cg->out); break;
        default:           fputs("int32_t", cg->out); break;
    }
}

// Renvoie l'opérateur C correspondant à un TokenKind (unaire, binaire ou affectation).
static const char *c_op_str(TokenKind op) {
    switch (op) {
        case TOKEN_PLUS:      return "+";
        case TOKEN_MINUS:     return "-";
        case TOKEN_STAR:      return "*";
        case TOKEN_SLASH:     return "/";
        case TOKEN_PERCENT:   return "%";
        case TOKEN_EQ:        return "=";
        case TOKEN_PLUS_EQ:   return "+=";
        case TOKEN_MINUS_EQ:  return "-=";
        case TOKEN_STAR_EQ:   return "*=";
        case TOKEN_SLASH_EQ:  return "/=";
        case TOKEN_EQ_EQ:     return "==";
        case TOKEN_BANG_EQ:   return "!=";
        case TOKEN_LT:        return "<";
        case TOKEN_LT_EQ:     return "<=";
        case TOKEN_GT:        return ">";
        case TOKEN_GT_EQ:     return ">=";
        case TOKEN_AMP:       return "&";
        case TOKEN_AMP_AMP:   return "&&";
        case TOKEN_PIPE_PIPE: return "||";
        case TOKEN_BANG:      return "!";
        default:              return "?";
    }
}

// Émet les définitions C11 des types optionnels `CrxOpt_<T>` et de leurs helpers `crx_unwrap_*`.
static void emit_optional_helpers(FILE *out) {
    static const struct {
        const char *suffix;
        const char *c_type;
    } OPT_TYPES[] = {
        { "bool",   "bool" },
        { "char",   "char" },
        { "i8",     "int8_t" },
        { "i16",    "int16_t" },
        { "i32",    "int32_t" },
        { "i64",    "int64_t" },
        { "u8",     "uint8_t" },
        { "u16",    "uint16_t" },
        { "u32",    "uint32_t" },
        { "u64",    "uint64_t" },
        { "f32",    "float" },
        { "f64",    "double" },
        { "String", "const char *" },
    };

    fputs("// Helpers Null-Safety (?T et ?*T)\n", out);
    fputs("static inline void *crx_unwrap_ptr(void *opt, void *fallback) {\n", out);
    fputs("    return (opt != NULL) ? opt : fallback;\n", out);
    fputs("}\n", out);

    size_t n = sizeof(OPT_TYPES) / sizeof(OPT_TYPES[0]);
    for (size_t i = 0; i < n; i++) {
        fprintf(out, "typedef struct { bool has_value; %s value; } CrxOpt_%s;\n",
                OPT_TYPES[i].c_type, OPT_TYPES[i].suffix);
        fprintf(out, "static inline %s crx_unwrap_%s(CrxOpt_%s opt, %s fallback) {\n",
                OPT_TYPES[i].c_type, OPT_TYPES[i].suffix, OPT_TYPES[i].suffix, OPT_TYPES[i].c_type);
        fputs("    return opt.has_value ? opt.value : fallback;\n", out);
        fputs("}\n", out);
    }
    fputs("\n", out);

    fputs("// Helpers gestion d'erreurs sans exceptions (!T et catch)\n", out);
    fputs("typedef const char *CrxError;\n", out);
    fputs("typedef struct { bool ok; CrxError err; } CrxRes_void;\n", out);
    for (size_t i = 0; i < n; i++) {
        fprintf(out, "typedef struct { bool ok; %s value; CrxError err; } CrxRes_%s;\n",
                OPT_TYPES[i].c_type, OPT_TYPES[i].suffix);
    }
    fputs("\n", out);
}

// =========================================================================
// Génération de `print("...{var}...")`
// =========================================================================

// Émet le `printf(...)` C adapté au type d'une variable interpolée `{var}`.
static void emit_print_var(Codegen *cg, const char *name, size_t len, SemaTypeKind kind) {
    emit_indent(cg);
    switch (kind) {
        case STYPE_I8:
            fprintf(cg->out, "printf(\"%%\" PRId8, %.*s);\n", (int)len, name);
            break;
        case STYPE_I16:
            fprintf(cg->out, "printf(\"%%\" PRId16, %.*s);\n", (int)len, name);
            break;
        case STYPE_I32:
            fprintf(cg->out, "printf(\"%%\" PRId32, %.*s);\n", (int)len, name);
            break;
        case STYPE_I64:
            fprintf(cg->out, "printf(\"%%\" PRId64, %.*s);\n", (int)len, name);
            break;
        case STYPE_U8:
            fprintf(cg->out, "printf(\"%%\" PRIu8, %.*s);\n", (int)len, name);
            break;
        case STYPE_U16:
            fprintf(cg->out, "printf(\"%%\" PRIu16, %.*s);\n", (int)len, name);
            break;
        case STYPE_U32:
            fprintf(cg->out, "printf(\"%%\" PRIu32, %.*s);\n", (int)len, name);
            break;
        case STYPE_U64:
            fprintf(cg->out, "printf(\"%%\" PRIu64, %.*s);\n", (int)len, name);
            break;
        case STYPE_F32:
        case STYPE_F64:
            fprintf(cg->out, "printf(\"%%g\", %.*s);\n", (int)len, name);
            break;
        case STYPE_BOOL:
            fprintf(cg->out, "fputs((%.*s) ? \"true\" : \"false\", stdout);\n", (int)len, name);
            break;
        case STYPE_CHAR:
            fprintf(cg->out, "putchar(%.*s);\n", (int)len, name);
            break;
        case STYPE_STRING:
        case STYPE_ERROR_VAL:
            fprintf(cg->out, "fputs(%.*s, stdout);\n", (int)len, name);
            break;
        case STYPE_POINTER:
            fprintf(cg->out, "printf(\"%%p\", (const void *)%.*s);\n", (int)len, name);
            break;
        default:
            fprintf(cg->out, "fputs(\"<val>\", stdout);\n");
            break;
    }
}

// Traduit un appel `print(...)` en appels `fputs`/`printf` sans `\n` automatique.
static void emit_print_call(Codegen *cg, const Expr *call_expr) {
    const Expr *arg = call_expr->as.call.args[0];

    if (arg->kind != EXPR_STRING) {
        emit_indent(cg);
        fputs("fputs(", cg->out);
        if (arg->kind == EXPR_IDENT) {
            emit_token(cg, arg->as.literal.token);
        }
        fputs(", stdout);\n", cg->out);
        return;
    }

    Token tok = arg->as.literal.token;
    const char *p = tok.start + 1;
    const char *end = tok.start + tok.length - 1;
    const char *chunk_start = p;

    while (p < end) {
        if (*p == '\\' && p + 1 < end) {
            p += 2;
            continue;
        }
        if (*p == '{') {
            if (p > chunk_start) {
                emit_indent(cg);
                fprintf(cg->out, "fputs(\"%.*s\", stdout);\n", (int)(p - chunk_start), chunk_start);
            }
            p++;
            const char *var_start = p;
            while (p < end && *p != '}') {
                p++;
            }
            size_t var_len = (size_t)(p - var_start);
            SemaTypeKind var_kind = cg_find_var(cg, var_start, var_len);
            emit_print_var(cg, var_start, var_len, var_kind);

            if (p < end && *p == '}') {
                p++;
            }
            chunk_start = p;
            continue;
        }
        p++;
    }

    if (p > chunk_start) {
        emit_indent(cg);
        fprintf(cg->out, "fputs(\"%.*s\", stdout);\n", (int)(p - chunk_start), chunk_start);
    }
}

// =========================================================================
// Génération des Expressions et des Instructions (Statements)
// =========================================================================

static void emit_expr(Codegen *cg, const Expr *expr);

// Émet `expr` en l'enveloppant dans `CrxOpt_<T>` si `expected` est un `?T` non-pointeur.
static void emit_expr_for_type(Codegen *cg, const Expr *expr, const TypeExpr *expected) {
    if (expected != NULL && expected->kind == TYPE_OPTIONAL) {
        const TypeExpr *inner = expected->as.modifier.inner;
        if (inner != NULL && inner->kind == TYPE_POINTER) {
            // ?*T : `none` -> NULL, sinon expression directe
            if (expr->kind == EXPR_NONE) {
                fputs("NULL", cg->out);
            } else {
                emit_expr(cg, expr);
            }
            return;
        }

        if (expr->kind == EXPR_NONE) {
            fputs("((CrxOpt_", cg->out);
            emit_type_suffix(cg, inner);
            fputs("){ .has_value = false })", cg->out);
            return;
        }
        if (expr->resolved_type != NULL && expr->resolved_type->kind != STYPE_OPTIONAL) {
            fputs("((CrxOpt_", cg->out);
            emit_type_suffix(cg, inner);
            fputs("){ .has_value = true, .value = (", cg->out);
            emit_expr(cg, expr);
            fputs(") })", cg->out);
            return;
        }
    }

    if (expected != NULL && expected->kind == TYPE_FALLIBLE) {
        const TypeExpr *inner = expected->as.modifier.inner;
        if (expr->resolved_type != NULL && expr->resolved_type->kind == STYPE_ERROR_VAL) {
            fputs("((CrxRes_", cg->out);
            emit_type_suffix(cg, inner);
            fputs("){ .ok = false, .err = (", cg->out);
            emit_expr(cg, expr);
            fputs(") })", cg->out);
            return;
        }
        if (expr->resolved_type != NULL && expr->resolved_type->kind != STYPE_FALLIBLE) {
            fputs("((CrxRes_", cg->out);
            emit_type_suffix(cg, inner);
            fputs("){ .ok = true, .value = (", cg->out);
            emit_expr(cg, expr);
            fputs("), .err = NULL })", cg->out);
            return;
        }
    }

    emit_expr(cg, expr);
}

// Émet `expr` en l'enveloppant dans `CrxOpt_<T>` selon un SemaType attendu (pour affectations).
static void emit_expr_for_sema_type(Codegen *cg, const Expr *expr, const SemaType *expected) {
    if (expected != NULL && expected->kind == STYPE_OPTIONAL) {
        if (expected->inner != NULL && expected->inner->kind == STYPE_POINTER) {
            if (expr->kind == EXPR_NONE) {
                fputs("NULL", cg->out);
            } else {
                emit_expr(cg, expr);
            }
            return;
        }
        if (expected->inner != NULL) {
            if (expr->kind == EXPR_NONE) {
                fputs("((CrxOpt_", cg->out);
                emit_sema_suffix(cg, expected->inner);
                fputs("){ .has_value = false })", cg->out);
                return;
            }
            if (expr->resolved_type != NULL && expr->resolved_type->kind != STYPE_OPTIONAL) {
                fputs("((CrxOpt_", cg->out);
                emit_sema_suffix(cg, expected->inner);
                fputs("){ .has_value = true, .value = (", cg->out);
                emit_expr(cg, expr);
                fputs(") })", cg->out);
                return;
            }
        }
    }

    emit_expr(cg, expr);
}

// Émet le code C correspondant à une expression Crux.
static void emit_expr(Codegen *cg, const Expr *expr) {
    if (expr == NULL) {
        return;
    }

    switch (expr->kind) {
        case EXPR_INT:
        case EXPR_FLOAT:
        case EXPR_STRING:
        case EXPR_CHAR:
        case EXPR_BOOL:
        case EXPR_IDENT:
            emit_token(cg, expr->as.literal.token);
            break;

        case EXPR_NONE:
            fputs("NULL", cg->out);
            break;

        case EXPR_UNARY:
            fputs("(", cg->out);
            fputs(c_op_str(expr->as.unary.op), cg->out);
            emit_expr(cg, expr->as.unary.operand);
            fputs(")", cg->out);
            break;

        case EXPR_BINARY:
            fputs("(", cg->out);
            emit_expr(cg, expr->as.binary.left);
            fprintf(cg->out, " %s ", c_op_str(expr->as.binary.op));
            emit_expr(cg, expr->as.binary.right);
            fputs(")", cg->out);
            break;

        case EXPR_CALL: {
            // `error("msg")` renvoie directement la chaîne CrxError
            if (expr->as.call.callee != NULL && expr->as.call.callee->kind == EXPR_IDENT &&
                slice_eq_cstr(expr->as.call.callee->as.literal.token.start,
                              expr->as.call.callee->as.literal.token.length, "error") &&
                expr->as.call.arg_count == 1) {
                emit_expr(cg, expr->as.call.args[0]);
                break;
            }

            const OpDecl *callee_op = NULL;
            if (expr->as.call.callee != NULL && expr->as.call.callee->kind == EXPR_IDENT) {
                Token name = expr->as.call.callee->as.literal.token;
                callee_op = cg_find_op(cg, name.start, name.length);
            }

            emit_expr(cg, expr->as.call.callee);
            fputs("(", cg->out);
            for (size_t i = 0; i < expr->as.call.arg_count; i++) {
                if (i > 0) {
                    fputs(", ", cg->out);
                }
                const TypeExpr *param_type = (callee_op != NULL && i < callee_op->param_count)
                                                 ? callee_op->params[i].type
                                                 : NULL;
                emit_expr_for_type(cg, expr->as.call.args[i], param_type);
            }
            fputs(")", cg->out);
            break;
        }

        case EXPR_CAST:
            fputs("((", cg->out);
            emit_c_type(cg, expr->as.cast.target_type);
            fputs(")(", cg->out);
            emit_expr(cg, expr->as.cast.expr);
            fputs("))", cg->out);
            break;

        case EXPR_OR_ELSE: {
            const SemaType *opt_t = expr->as.or_else.optional_expr->resolved_type;
            if (opt_t != NULL && opt_t->inner != NULL && opt_t->inner->kind == STYPE_POINTER) {
                fputs("((", cg->out);
                emit_sema_c_type(cg, opt_t->inner);
                fputs(")crx_unwrap_ptr(", cg->out);
                emit_expr(cg, expr->as.or_else.optional_expr);
                fputs(", ", cg->out);
                emit_expr(cg, expr->as.or_else.fallback_expr);
                fputs("))", cg->out);
            } else if (opt_t != NULL && opt_t->inner != NULL) {
                fputs("crx_unwrap_", cg->out);
                emit_sema_suffix(cg, opt_t->inner);
                fputs("(", cg->out);
                emit_expr(cg, expr->as.or_else.optional_expr);
                fputs(", ", cg->out);
                emit_expr(cg, expr->as.or_else.fallback_expr);
                fputs(")", cg->out);
            }
            break;
        }

        case EXPR_CATCH:
            // Géré au niveau des instructions (STMT_VAR_DECL, STMT_ASSIGN, STMT_EXPR)
            break;

        case EXPR_MEMBER:
            if (expr->resolved_type != NULL && expr->resolved_type->kind == STYPE_ENUM) {
                fprintf(cg->out, "CrxEnum_%.*s_%.*s",
                        (int)expr->resolved_type->name_len, expr->resolved_type->name,
                        (int)expr->as.member.member.length, expr->as.member.member.start);
            }
            break;
    }
}

static void emit_stmt(Codegen *cg, const Stmt *stmt);

// Émet le préambule C d'un `expr catch err { ... }` et renvoie l'identifiant temporaire `_crx_res_<id>`.
static int emit_catch_preamble(Codegen *cg, const Expr *catch_expr) {
    int id = cg->tmp_counter++;
    const SemaType *fallible = catch_expr->as.catch_expr.fallible_expr->resolved_type;

    emit_indent(cg);
    fputs("CrxRes_", cg->out);
    emit_sema_suffix(cg, (fallible != NULL) ? fallible->inner : NULL);
    fprintf(cg->out, " _crx_res_%d = ", id);
    emit_expr(cg, catch_expr->as.catch_expr.fallible_expr);
    fputs(";\n", cg->out);

    emit_indent(cg);
    fprintf(cg->out, "if (!_crx_res_%d.ok) {\n", id);
    cg->indent++;
    cg_push_scope(cg);

    Token err_tok = catch_expr->as.catch_expr.err_name;
    cg_add_var(cg, err_tok, STYPE_ERROR_VAL);
    emit_indent(cg);
    fputs("CrxError ", cg->out);
    emit_token(cg, err_tok);
    fprintf(cg->out, " = _crx_res_%d.err;\n", id);
    emit_indent(cg);
    fputs("(void)", cg->out);
    emit_token(cg, err_tok);
    fputs(";\n", cg->out);

    const Stmt *handler = catch_expr->as.catch_expr.handler;
    for (size_t i = 0; i < handler->as.block.count; i++) {
        emit_stmt(cg, handler->as.block.stmts[i]);
    }

    cg_pop_scope(cg);
    cg->indent--;
    emit_indent(cg);
    fputs("}\n", cg->out);
    return id;
}

// Émet un bloc `{ ... }` en gérant l'indentation et la portée locale.
static void emit_block(Codegen *cg, const Stmt *block, bool create_scope) {
    fputs("{\n", cg->out);
    cg->indent++;
    if (create_scope) {
        cg_push_scope(cg);
    }
    for (size_t i = 0; i < block->as.block.count; i++) {
        emit_stmt(cg, block->as.block.stmts[i]);
    }
    if (create_scope) {
        cg_pop_scope(cg);
    }
    cg->indent--;
    emit_indent(cg);
    fputs("}\n", cg->out);
}

// Émet le code C correspondant à une instruction Crux.
static void emit_stmt(Codegen *cg, const Stmt *stmt) {
    if (stmt == NULL) {
        return;
    }

    switch (stmt->kind) {
        case STMT_BLOCK:
            emit_indent(cg);
            emit_block(cg, stmt, true);
            break;

        case STMT_VAR_DECL: {
            int catch_id = -1;
            if (stmt->as.var_decl.init != NULL && stmt->as.var_decl.init->kind == EXPR_CATCH) {
                catch_id = emit_catch_preamble(cg, stmt->as.var_decl.init);
            }

            cg_add_var(cg, stmt->as.var_decl.name, type_expr_kind(stmt->as.var_decl.type));

            emit_indent(cg);
            if (stmt->as.var_decl.is_const) {
                fputs("const ", cg->out);
            }
            emit_c_type(cg, stmt->as.var_decl.type);
            fputs(" ", cg->out);
            emit_token(cg, stmt->as.var_decl.name);
            if (catch_id >= 0) {
                fprintf(cg->out, " = _crx_res_%d.value", catch_id);
            } else if (stmt->as.var_decl.init != NULL) {
                fputs(" = ", cg->out);
                emit_expr_for_type(cg, stmt->as.var_decl.init, stmt->as.var_decl.type);
            } else if (stmt->as.var_decl.type->kind == TYPE_OPTIONAL) {
                // Un optionnel non initialisé démarre proprement à `none`
                const TypeExpr *inner = stmt->as.var_decl.type->as.modifier.inner;
                if (inner != NULL && inner->kind == TYPE_POINTER) {
                    fputs(" = NULL", cg->out);
                } else {
                    fprintf(cg->out, " = { .has_value = false }");
                }
            }
            fputs(";\n", cg->out);
            break;
        }

        case STMT_ASSIGN: {
            int catch_id = -1;
            if (stmt->as.assign.value != NULL && stmt->as.assign.value->kind == EXPR_CATCH) {
                catch_id = emit_catch_preamble(cg, stmt->as.assign.value);
            }
            emit_indent(cg);
            emit_expr(cg, stmt->as.assign.target);
            fprintf(cg->out, " %s ", c_op_str(stmt->as.assign.op));
            if (catch_id >= 0) {
                fprintf(cg->out, "_crx_res_%d.value", catch_id);
            } else {
                emit_expr_for_sema_type(cg, stmt->as.assign.value, stmt->as.assign.target->resolved_type);
            }
            fputs(";\n", cg->out);
            break;
        }

        case STMT_IF:
            emit_indent(cg);
            fputs("if (", cg->out);
            emit_expr(cg, stmt->as.if_stmt.condition);
            fputs(") ", cg->out);
            emit_block(cg, stmt->as.if_stmt.then_branch, true);
            if (stmt->as.if_stmt.else_branch != NULL) {
                emit_indent(cg);
                fputs("else ", cg->out);
                if (stmt->as.if_stmt.else_branch->kind == STMT_IF) {
                    emit_stmt(cg, stmt->as.if_stmt.else_branch);
                } else {
                    emit_block(cg, stmt->as.if_stmt.else_branch, true);
                }
            }
            break;

        case STMT_SWITCH:
            emit_indent(cg);
            fputs("switch (", cg->out);
            emit_expr(cg, stmt->as.switch_stmt.subject);
            fputs(") {\n", cg->out);
            cg->indent++;
            for (size_t i = 0; i < stmt->as.switch_stmt.case_count; i++) {
                const SwitchCase *c = &stmt->as.switch_stmt.cases[i];
                emit_indent(cg);
                fputs("case ", cg->out);
                emit_expr(cg, c->value);
                fputs(": ", cg->out);
                emit_block(cg, c->body, true);
                emit_indent(cg);
                fputs("break;\n", cg->out);
            }
            if (stmt->as.switch_stmt.default_body != NULL) {
                emit_indent(cg);
                fputs("default: ", cg->out);
                emit_block(cg, stmt->as.switch_stmt.default_body, true);
                emit_indent(cg);
                fputs("break;\n", cg->out);
            }
            cg->indent--;
            emit_indent(cg);
            fputs("}\n", cg->out);
            break;

        case STMT_FOR_RANGE: {
            cg_push_scope(cg);
            cg_add_var(cg, stmt->as.for_range.var_name, type_expr_kind(stmt->as.for_range.var_type));

            emit_indent(cg);
            fputs("for (", cg->out);
            emit_c_type(cg, stmt->as.for_range.var_type);
            fputs(" ", cg->out);
            emit_token(cg, stmt->as.for_range.var_name);
            fputs(" = ", cg->out);
            emit_expr(cg, stmt->as.for_range.start);
            fputs("; ", cg->out);
            emit_token(cg, stmt->as.for_range.var_name);
            fputs(" < ", cg->out);
            emit_expr(cg, stmt->as.for_range.end);
            fputs("; ", cg->out);
            emit_token(cg, stmt->as.for_range.var_name);
            fputs("++) ", cg->out);
            emit_block(cg, stmt->as.for_range.body, false);

            cg_pop_scope(cg);
            break;
        }

        case STMT_FOR_COND:
            emit_indent(cg);
            fputs("while (", cg->out);
            emit_expr(cg, stmt->as.for_cond.condition);
            fputs(") ", cg->out);
            emit_block(cg, stmt->as.for_cond.body, true);
            break;

        case STMT_FOR_INF:
            emit_indent(cg);
            fputs("for (;;) ", cg->out);
            emit_block(cg, stmt->as.for_inf.body, true);
            break;

        case STMT_RETURN:
            emit_indent(cg);
            fputs("return", cg->out);
            if (stmt->as.return_stmt.value != NULL) {
                fputs(" ", cg->out);
                emit_expr_for_type(cg, stmt->as.return_stmt.value, cg->current_return_type);
            } else if (cg->current_return_type != NULL &&
                       cg->current_return_type->kind == TYPE_FALLIBLE) {
                fputs(" ((CrxRes_void){ .ok = true, .err = NULL })", cg->out);
            }
            fputs(";\n", cg->out);
            break;

        case STMT_BREAK:
            emit_indent(cg);
            fputs("break;\n", cg->out);
            break;

        case STMT_CONTINUE:
            emit_indent(cg);
            fputs("continue;\n", cg->out);
            break;

        case STMT_EXPR: {
            const Expr *e = stmt->as.expr_stmt.expr;
            if (e != NULL && e->kind == EXPR_CATCH) {
                emit_catch_preamble(cg, e);
            } else if (e != NULL && e->kind == EXPR_CALL &&
                       e->as.call.callee != NULL && e->as.call.callee->kind == EXPR_IDENT &&
                       slice_eq_cstr(e->as.call.callee->as.literal.token.start,
                                     e->as.call.callee->as.literal.token.length, "print")) {
                emit_print_call(cg, e);
            } else {
                emit_indent(cg);
                emit_expr(cg, e);
                fputs(";\n", cg->out);
            }
            break;
        }
    }
}

// =========================================================================
// Génération des fonctions `op` et du fichier C complet
// =========================================================================

// Indique si la déclaration `op` est le point d'entrée `main`.
static bool is_main_op(const OpDecl *op) {
    return slice_eq_cstr(op->name.start, op->name.length, "main");
}

// Émet la signature C d'une fonction `op` (sans ';' ni '{').
static void emit_op_signature(Codegen *cg, const OpDecl *op) {
    if (is_main_op(op)) {
        fputs("int main(int argc, char **argv)", cg->out);
        return;
    }

    emit_c_type(cg, op->return_type);
    fputs(" ", cg->out);
    emit_token(cg, op->name);
    fputs("(", cg->out);
    if (op->param_count == 0) {
        fputs("void", cg->out);
    } else {
        for (size_t i = 0; i < op->param_count; i++) {
            if (i > 0) {
                fputs(", ", cg->out);
            }
            emit_c_type(cg, op->params[i].type);
            fputs(" ", cg->out);
            emit_token(cg, op->params[i].name);
        }
    }
    fputs(")", cg->out);
}

// Émet les `typedef enum` C11 ainsi que les helpers CrxOpt_/CrxRes_ pour chaque enum Crux.
static void emit_enum_decls(FILE *out, const Program *program) {
    if (program->enum_count == 0) {
        return;
    }
    fputs("// Énumérations déclarées dans le programme\n", out);
    for (size_t i = 0; i < program->enum_count; i++) {
        const EnumDecl *en = program->enums[i];
        fprintf(out, "typedef enum {\n");
        for (size_t v = 0; v < en->variant_count; v++) {
            fprintf(out, "    CrxEnum_%.*s_%.*s = %zu%s\n",
                    (int)en->name.length, en->name.start,
                    (int)en->variants[v].length, en->variants[v].start,
                    v, (v + 1 < en->variant_count) ? "," : "");
        }
        fprintf(out, "} CrxEnum_%.*s;\n", (int)en->name.length, en->name.start);

        fprintf(out,
                "typedef struct { bool has_value; CrxEnum_%.*s value; } CrxOpt_Enum_%.*s;\n",
                (int)en->name.length, en->name.start,
                (int)en->name.length, en->name.start);
        fprintf(out,
                "static inline CrxEnum_%.*s crx_unwrap_Enum_%.*s(CrxOpt_Enum_%.*s opt, CrxEnum_%.*s fallback) {\n"
                "    return opt.has_value ? opt.value : fallback;\n"
                "}\n",
                (int)en->name.length, en->name.start,
                (int)en->name.length, en->name.start,
                (int)en->name.length, en->name.start,
                (int)en->name.length, en->name.start);
        fprintf(out,
                "typedef struct { bool ok; CrxEnum_%.*s value; CrxError err; } CrxRes_Enum_%.*s;\n\n",
                (int)en->name.length, en->name.start,
                (int)en->name.length, en->name.start);
    }
}

// Traduit tout un Program Crux en un fichier source C11 autonome.
bool codegen_emit_c(const Program *program, FILE *out) {
    Codegen cg;
    cg.program = program;
    cg.current_return_type = NULL;
    cg.out = out;
    cg.indent = 0;
    cg.tmp_counter = 0;
    cg.scope = NULL;

    fputs("// Code C11 généré automatiquement par le compilateur Crux\n", out);
    fputs("#include <inttypes.h>\n", out);
    fputs("#include <stdbool.h>\n", out);
    fputs("#include <stddef.h>\n", out);
    fputs("#include <stdint.h>\n", out);
    fputs("#include <stdio.h>\n\n", out);

    emit_optional_helpers(out);
    emit_enum_decls(out, program);

    // 1. Prototypes des fonctions (hors main)
    for (size_t i = 0; i < program->op_count; i++) {
        if (!is_main_op(program->ops[i])) {
            emit_op_signature(&cg, program->ops[i]);
            fputs(";\n", out);
        }
    }
    fputs("\n", out);

    // 2. Définitions complètes de chaque fonction `op`
    for (size_t i = 0; i < program->op_count; i++) {
        const OpDecl *op = program->ops[i];
        cg.current_return_type = op->return_type;
        emit_op_signature(&cg, op);
        fputs(" {\n", out);

        cg.indent = 1;
        cg_push_scope(&cg);

        if (is_main_op(op)) {
            emit_indent(&cg);
            fputs("(void)argc;\n", out);
            emit_indent(&cg);
            fputs("(void)argv;\n", out);
        } else {
            for (size_t p = 0; p < op->param_count; p++) {
                cg_add_var(&cg, op->params[p].name, type_expr_kind(op->params[p].type));
            }
        }

        for (size_t s = 0; s < op->body->as.block.count; s++) {
            emit_stmt(&cg, op->body->as.block.stmts[s]);
        }

        cg_pop_scope(&cg);
        cg.indent = 0;
        fputs("}\n\n", out);
    }

    return true;
}
