#include "codegen.h"

#include <stdlib.h>
#include <string.h>

// =========================================================================
// Mini table de variables locales (pour connaître le type de {var} dans print)
// =========================================================================

typedef struct {
    const char *name;
    size_t length;
    ResolvedType type;
} CgVar;

typedef struct CgScope {
    struct CgScope *parent;
    CgVar *vars;
    size_t count;
    size_t capacity;
} CgScope;

// État interne du générateur de code C.
typedef struct {
    FILE *out;
    int indent;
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

// Enregistre le type d'une variable locale dans la portée courante.
static void cg_add_var(Codegen *cg, Token name, ResolvedType type) {
    CgScope *s = cg->scope;
    if (s->count == s->capacity) {
        s->capacity = (s->capacity == 0) ? 8 : s->capacity * 2;
        s->vars = (CgVar *)realloc(s->vars, s->capacity * sizeof(CgVar));
    }
    s->vars[s->count].name = name.start;
    s->vars[s->count].length = name.length;
    s->vars[s->count].type = type;
    s->count++;
}

// Recherche le ResolvedType d'une variable locale en remontant les portées.
static ResolvedType cg_find_var(const Codegen *cg, const char *name, size_t len) {
    for (CgScope *s = cg->scope; s != NULL; s = s->parent) {
        for (size_t i = 0; i < s->count; i++) {
            if (slice_eq(s->vars[i].name, s->vars[i].length, name, len)) {
                return s->vars[i].type;
            }
        }
    }
    return RTYPE_ERROR;
}

// =========================================================================
// Utilitaires d'écriture de code C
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

// Convertit un TypeExpr Crux en ResolvedType pour la v0.1.
static ResolvedType type_expr_to_resolved(const TypeExpr *type) {
    if (type == NULL || type->kind != TYPE_SIMPLE) {
        return RTYPE_ERROR;
    }
    Token name = type->as.simple.name;
    switch (name.kind) {
        case TOKEN_VOID: return RTYPE_VOID;
        case TOKEN_BOOL: return RTYPE_BOOL;
        case TOKEN_CHAR: return RTYPE_CHAR;
        case TOKEN_I8:   return RTYPE_I8;
        case TOKEN_I16:  return RTYPE_I16;
        case TOKEN_I32:  return RTYPE_I32;
        case TOKEN_I64:  return RTYPE_I64;
        case TOKEN_U8:   return RTYPE_U8;
        case TOKEN_U16:  return RTYPE_U16;
        case TOKEN_U32:  return RTYPE_U32;
        case TOKEN_U64:  return RTYPE_U64;
        case TOKEN_F32:  return RTYPE_F32;
        case TOKEN_F64:  return RTYPE_F64;
        default:
            if (slice_eq_cstr(name.start, name.length, "String")) {
                return RTYPE_STRING;
            }
            return RTYPE_ERROR;
    }
}

// Renvoie le nom du type C11 correspondant à un TypeExpr Crux.
static const char *c_type_name(const TypeExpr *type) {
    ResolvedType rt = type_expr_to_resolved(type);
    switch (rt) {
        case RTYPE_VOID:   return "void";
        case RTYPE_BOOL:   return "bool";
        case RTYPE_CHAR:   return "char";
        case RTYPE_I8:     return "int8_t";
        case RTYPE_I16:    return "int16_t";
        case RTYPE_I32:    return "int32_t";
        case RTYPE_I64:    return "int64_t";
        case RTYPE_U8:     return "uint8_t";
        case RTYPE_U16:    return "uint16_t";
        case RTYPE_U32:    return "uint32_t";
        case RTYPE_U64:    return "uint64_t";
        case RTYPE_F32:    return "float";
        case RTYPE_F64:    return "double";
        case RTYPE_STRING: return "const char *";
        default:           return "int32_t";
    }
}

// Renvoie l'opérateur C correspondant à un TokenKind binaire ou d'affectation.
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
        case TOKEN_AMP_AMP:   return "&&";
        case TOKEN_PIPE_PIPE: return "||";
        case TOKEN_BANG:      return "!";
        default:              return "?";
    }
}

// =========================================================================
// Génération de `print("...{var}...")`
// =========================================================================

// Émet le `printf(...)` C adapté au type d'une variable interpolée `{var}`.
static void emit_print_var(Codegen *cg, const char *name, size_t len, ResolvedType type) {
    emit_indent(cg);
    switch (type) {
        case RTYPE_I8:
            fprintf(cg->out, "printf(\"%%\" PRId8, %.*s);\n", (int)len, name);
            break;
        case RTYPE_I16:
            fprintf(cg->out, "printf(\"%%\" PRId16, %.*s);\n", (int)len, name);
            break;
        case RTYPE_I32:
            fprintf(cg->out, "printf(\"%%\" PRId32, %.*s);\n", (int)len, name);
            break;
        case RTYPE_I64:
            fprintf(cg->out, "printf(\"%%\" PRId64, %.*s);\n", (int)len, name);
            break;
        case RTYPE_U8:
            fprintf(cg->out, "printf(\"%%\" PRIu8, %.*s);\n", (int)len, name);
            break;
        case RTYPE_U16:
            fprintf(cg->out, "printf(\"%%\" PRIu16, %.*s);\n", (int)len, name);
            break;
        case RTYPE_U32:
            fprintf(cg->out, "printf(\"%%\" PRIu32, %.*s);\n", (int)len, name);
            break;
        case RTYPE_U64:
            fprintf(cg->out, "printf(\"%%\" PRIu64, %.*s);\n", (int)len, name);
            break;
        case RTYPE_F32:
        case RTYPE_F64:
            fprintf(cg->out, "printf(\"%%g\", %.*s);\n", (int)len, name);
            break;
        case RTYPE_BOOL:
            fprintf(cg->out, "fputs((%.*s) ? \"true\" : \"false\", stdout);\n", (int)len, name);
            break;
        case RTYPE_CHAR:
            fprintf(cg->out, "putchar(%.*s);\n", (int)len, name);
            break;
        case RTYPE_STRING:
            fprintf(cg->out, "fputs(%.*s, stdout);\n", (int)len, name);
            break;
        default:
            fprintf(cg->out, "fputs(\"<val>\", stdout);\n");
            break;
    }
}

// Traduit un appel `print(...)` en appels `fputs`/`printf` sans `\n` automatique.
static void emit_print_call(Codegen *cg, const Expr *call_expr) {
    const Expr *arg = call_expr->as.call.args[0];

    // Cas variable String : print(msg)
    if (arg->kind != EXPR_STRING) {
        emit_indent(cg);
        fputs("fputs(", cg->out);
        if (arg->kind == EXPR_IDENT) {
            emit_token(cg, arg->as.literal.token);
        }
        fputs(", stdout);\n", cg->out);
        return;
    }

    // Cas chaîne littérale avec interpolation possible : "Resultat = {res}\n"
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
            // Émet le texte littéral avant '{'
            if (p > chunk_start) {
                emit_indent(cg);
                fprintf(cg->out, "fputs(\"%.*s\", stdout);\n", (int)(p - chunk_start), chunk_start);
            }
            p++; // consomme '{'
            const char *var_start = p;
            while (p < end && *p != '}') {
                p++;
            }
            size_t var_len = (size_t)(p - var_start);
            ResolvedType var_type = cg_find_var(cg, var_start, var_len);
            emit_print_var(cg, var_start, var_len, var_type);

            if (p < end && *p == '}') {
                p++; // consomme '}'
            }
            chunk_start = p;
            continue;
        }
        p++;
    }

    // Émet le reste du texte littéral après la dernière interpolation
    if (p > chunk_start) {
        emit_indent(cg);
        fprintf(cg->out, "fputs(\"%.*s\", stdout);\n", (int)(p - chunk_start), chunk_start);
    }
}

// =========================================================================
// Génération des Expressions et des Instructions (Statements)
// =========================================================================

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

        case EXPR_CALL:
            emit_expr(cg, expr->as.call.callee);
            fputs("(", cg->out);
            for (size_t i = 0; i < expr->as.call.arg_count; i++) {
                if (i > 0) {
                    fputs(", ", cg->out);
                }
                emit_expr(cg, expr->as.call.args[i]);
            }
            fputs(")", cg->out);
            break;

        case EXPR_CAST:
            fprintf(cg->out, "((%s)(", c_type_name(expr->as.cast.target_type));
            emit_expr(cg, expr->as.cast.expr);
            fputs("))", cg->out);
            break;
    }
}

static void emit_stmt(Codegen *cg, const Stmt *stmt);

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
            ResolvedType rt = type_expr_to_resolved(stmt->as.var_decl.type);
            cg_add_var(cg, stmt->as.var_decl.name, rt);

            emit_indent(cg);
            if (stmt->as.var_decl.is_const) {
                fputs("const ", cg->out);
            }
            fprintf(cg->out, "%s ", c_type_name(stmt->as.var_decl.type));
            emit_token(cg, stmt->as.var_decl.name);
            if (stmt->as.var_decl.init != NULL) {
                fputs(" = ", cg->out);
                emit_expr(cg, stmt->as.var_decl.init);
            }
            fputs(";\n", cg->out);
            break;
        }

        case STMT_ASSIGN:
            emit_indent(cg);
            emit_token(cg, stmt->as.assign.target);
            fprintf(cg->out, " %s ", c_op_str(stmt->as.assign.op));
            emit_expr(cg, stmt->as.assign.value);
            fputs(";\n", cg->out);
            break;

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

        case STMT_FOR_RANGE: {
            ResolvedType rt = type_expr_to_resolved(stmt->as.for_range.var_type);
            cg_push_scope(cg);
            cg_add_var(cg, stmt->as.for_range.var_name, rt);

            emit_indent(cg);
            fprintf(cg->out, "for (%s ", c_type_name(stmt->as.for_range.var_type));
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
                emit_expr(cg, stmt->as.return_stmt.value);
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
            if (e != NULL && e->kind == EXPR_CALL &&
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

    fprintf(cg->out, "%s ", c_type_name(op->return_type));
    emit_token(cg, op->name);
    fputs("(", cg->out);
    if (op->param_count == 0) {
        fputs("void", cg->out);
    } else {
        for (size_t i = 0; i < op->param_count; i++) {
            if (i > 0) {
                fputs(", ", cg->out);
            }
            fprintf(cg->out, "%s ", c_type_name(op->params[i].type));
            emit_token(cg, op->params[i].name);
        }
    }
    fputs(")", cg->out);
}

// Traduit tout un Program Crux en un fichier source C11 autonome.
bool codegen_emit_c(const Program *program, FILE *out) {
    Codegen cg;
    cg.out = out;
    cg.indent = 0;
    cg.scope = NULL;

    // En-tête standard C11
    fputs("// Code C11 généré automatiquement par le compilateur Crux\n", out);
    fputs("#include <inttypes.h>\n", out);
    fputs("#include <stdbool.h>\n", out);
    fputs("#include <stdint.h>\n", out);
    fputs("#include <stdio.h>\n\n", out);

    // 1. Prototypes des fonctions (hors main) pour permettre un ordre libre dans Crux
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
                cg_add_var(&cg, op->params[p].name, type_expr_to_resolved(op->params[p].type));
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
