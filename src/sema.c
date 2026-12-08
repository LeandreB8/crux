#include "sema.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// =========================================================================
// Structures internes : Table des symboles (variables & fonctions `op`)
// =========================================================================

// Représente une variable ou un paramètre dans une portée donnée.
typedef struct {
    const char *name;
    size_t length;
    ResolvedType type;
    bool is_const;
} VarSymbol;

// Portée lexicale (un bloc `{ ... }`), chaînée vers sa portée parente.
typedef struct Scope {
    struct Scope *parent;
    VarSymbol *vars;
    size_t count;
    size_t capacity;
} Scope;

// Représente la signature d'une fonction `op` enregistrée en Passe 1.
typedef struct {
    const char *name;
    size_t length;
    ResolvedType return_type;
    ResolvedType *param_types;
    size_t param_count;
} OpSymbol;

// État global de l'analyseur sémantique pendant la vérification d'un fichier.
typedef struct {
    const char *filename;
    OpSymbol *ops;
    size_t op_count;
    size_t op_capacity;
    Scope *current_scope;
    ResolvedType current_return_type;
    int loop_depth; // > 0 si on est dans une boucle `for` (autorise break/continue)
    bool had_error;
} Sema;

// =========================================================================
// Utilitaires sur les types résolus
// =========================================================================

// Renvoie le nom lisible d'un ResolvedType pour les messages d'erreur.
const char *resolved_type_name(ResolvedType type) {
    switch (type) {
        case RTYPE_ERROR:         return "<erreur>";
        case RTYPE_VOID:          return "void";
        case RTYPE_BOOL:          return "bool";
        case RTYPE_CHAR:          return "char";
        case RTYPE_I8:            return "i8";
        case RTYPE_I16:           return "i16";
        case RTYPE_I32:           return "i32";
        case RTYPE_I64:           return "i64";
        case RTYPE_U8:            return "u8";
        case RTYPE_U16:           return "u16";
        case RTYPE_U32:           return "u32";
        case RTYPE_U64:           return "u64";
        case RTYPE_F32:           return "f32";
        case RTYPE_F64:           return "f64";
        case RTYPE_STRING:        return "String";
        case RTYPE_LIST_STRING:   return "List<String>";
        case RTYPE_INT_UNTYPED:   return "entier";
        case RTYPE_FLOAT_UNTYPED: return "flottant";
    }
    return "<inconnu>";
}

// Indique si `type` est un type entier concret (i8..i64, u8..u64).
static bool is_concrete_int(ResolvedType type) {
    return (type >= RTYPE_I8 && type <= RTYPE_U64);
}

// Indique si `type` est un type flottant concret (f32 ou f64).
static bool is_concrete_float(ResolvedType type) {
    return (type == RTYPE_F32 || type == RTYPE_F64);
}

// Indique si `type` est un type numérique (entier ou flottant, concret ou littéral).
static bool is_numeric(ResolvedType type) {
    return is_concrete_int(type) || is_concrete_float(type) ||
           type == RTYPE_INT_UNTYPED || type == RTYPE_FLOAT_UNTYPED;
}

// Vérifie si une valeur de type `actual` est strictement assignable à `expected`.
// Règle 2 : aucune conversion implicite entre types concrets (ex: i32 != f64, i32 != i64).
// Seuls les littéraux non typés (42, 3.14) s'adaptent à leur famille (entier ou flottant).
static bool types_compatible(ResolvedType expected, ResolvedType actual) {
    if (expected == RTYPE_ERROR || actual == RTYPE_ERROR) {
        return true; // Évite les erreurs en cascade
    }
    if (expected == actual) {
        return true;
    }
    if (actual == RTYPE_INT_UNTYPED && is_concrete_int(expected)) {
        return true;
    }
    if (actual == RTYPE_FLOAT_UNTYPED && is_concrete_float(expected)) {
        return true;
    }
    return false;
}

// Compare une tranche source (ptr, len) avec une chaîne C terminée par '\0'.
static bool slice_eq_cstr(const char *ptr, size_t len, const char *cstr) {
    return strlen(cstr) == len && memcmp(ptr, cstr, len) == 0;
}

// Compare deux tranches source pour égalité exacte.
static bool slice_eq(const char *a, size_t alen, const char *b, size_t blen) {
    return alen == blen && memcmp(a, b, alen) == 0;
}

// Affiche une erreur sémantique avec fichier, ligne et colonne.
static void sema_error(Sema *s, int line, int col, const char *message) {
    s->had_error = true;
    fprintf(stderr, "%s:%d:%d: erreur sémantique: %s\n", s->filename, line, col, message);
}

// =========================================================================
// Gestion des portées (Scopes) et de la table des symboles
// =========================================================================

// Empile une nouvelle portée locale liée à la portée courante.
static void push_scope(Sema *s) {
    Scope *scope = (Scope *)calloc(1, sizeof(Scope));
    scope->parent = s->current_scope;
    s->current_scope = scope;
}

// Dépile et libère la portée locale courante.
static void pop_scope(Sema *s) {
    Scope *old = s->current_scope;
    if (old == NULL) {
        return;
    }
    s->current_scope = old->parent;
    free(old->vars);
    free(old);
}

// Cherche une variable uniquement dans la portée locale courante (détecte les doublons).
static VarSymbol *find_var_in_current_scope(Sema *s, const char *name, size_t len) {
    Scope *scope = s->current_scope;
    if (scope == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < scope->count; i++) {
        if (slice_eq(scope->vars[i].name, scope->vars[i].length, name, len)) {
            return &scope->vars[i];
        }
    }
    return NULL;
}

// Cherche une variable en remontant la pile des portées (du bloc courant vers les parents).
static VarSymbol *find_var(Sema *s, const char *name, size_t len) {
    for (Scope *scope = s->current_scope; scope != NULL; scope = scope->parent) {
        for (size_t i = 0; i < scope->count; i++) {
            if (slice_eq(scope->vars[i].name, scope->vars[i].length, name, len)) {
                return &scope->vars[i];
            }
        }
    }
    return NULL;
}

// Ajoute une variable dans la portée courante (signale une erreur si déjà déclarée ici).
static void declare_var(Sema *s, Token name, ResolvedType type, bool is_const) {
    if (find_var_in_current_scope(s, name.start, name.length) != NULL) {
        char buf[256];
        snprintf(buf, sizeof(buf), "variable '%.*s' déjà déclarée dans ce bloc",
                 (int)name.length, name.start);
        sema_error(s, name.line, name.col, buf);
        return;
    }

    Scope *scope = s->current_scope;
    if (scope->count == scope->capacity) {
        scope->capacity = (scope->capacity == 0) ? 8 : scope->capacity * 2;
        scope->vars = (VarSymbol *)realloc(scope->vars, scope->capacity * sizeof(VarSymbol));
    }

    VarSymbol *sym = &scope->vars[scope->count++];
    sym->name = name.start;
    sym->length = name.length;
    sym->type = type;
    sym->is_const = is_const;
}

// Cherche une fonction `op` déclarée au niveau du fichier.
static OpSymbol *find_op(Sema *s, const char *name, size_t len) {
    for (size_t i = 0; i < s->op_count; i++) {
        if (slice_eq(s->ops[i].name, s->ops[i].length, name, len)) {
            return &s->ops[i];
        }
    }
    return NULL;
}

// =========================================================================
// Résolution d'un TypeExpr syntaxique en ResolvedType
// =========================================================================

// Convertit un nœud TypeExpr de l'AST en ResolvedType connu en v0.1.
static ResolvedType resolve_type(Sema *s, const TypeExpr *type) {
    if (type == NULL) {
        return RTYPE_ERROR;
    }

    if (type->kind == TYPE_SIMPLE) {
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
                break;
        }
        if (slice_eq_cstr(name.start, name.length, "String")) {
            return RTYPE_STRING;
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "type inconnu '%.*s' (en v0.1)",
                 (int)name.length, name.start);
        sema_error(s, type->line, type->col, buf);
        return RTYPE_ERROR;
    }

    if (type->kind == TYPE_GENERIC) {
        if (slice_eq_cstr(type->as.generic.name.start, type->as.generic.name.length, "List") &&
            type->as.generic.arg_count == 1 &&
            resolve_type(s, type->as.generic.type_args[0]) == RTYPE_STRING) {
            return RTYPE_LIST_STRING;
        }
        sema_error(s, type->line, type->col, "seul List<String> est supporté en v0.1");
        return RTYPE_ERROR;
    }

    sema_error(s, type->line, type->col, "modificateurs de type (*, ?, !) prévus en Phase 2");
    return RTYPE_ERROR;
}

// =========================================================================
// Vérification des Expressions (et annotation de `expr->resolved_type`)
// =========================================================================

static ResolvedType check_expr(Sema *s, Expr *expr);

// Vérifie les interpolations `{nom_var}` dans une chaîne passée à `print(...)`.
static void check_print_interpolation(Sema *s, Token str_tok) {
    // str_tok inclut les guillemets ouvrant et fermant : "..."
    const char *p = str_tok.start + 1;
    const char *end = str_tok.start + str_tok.length - 1;

    while (p < end) {
        if (*p == '\\' && p + 1 < end) {
            p += 2; // Saute les séquences d'échappement (\n, \{, ...)
            continue;
        }
        if (*p == '{') {
            p++;
            const char *var_start = p;
            while (p < end && *p != '}') {
                p++;
            }
            if (p >= end) {
                sema_error(s, str_tok.line, str_tok.col,
                           "accolade '{' non fermée dans l'interpolation de print");
                return;
            }
            size_t var_len = (size_t)(p - var_start);
            if (var_len == 0) {
                sema_error(s, str_tok.line, str_tok.col,
                           "interpolation '{}' vide dans print");
            } else if (find_var(s, var_start, var_len) == NULL) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                         "variable '%.*s' non déclarée dans l'interpolation de print",
                         (int)var_len, var_start);
                sema_error(s, str_tok.line, str_tok.col, buf);
            }
            p++; // consomme '}'
            continue;
        }
        p++;
    }
}

// Vérifie un appel de fonction (built-in `print` ou fonction `op` utilisateur).
static ResolvedType check_call_expr(Sema *s, Expr *expr) {
    Expr *callee = expr->as.call.callee;
    if (callee == NULL || callee->kind != EXPR_IDENT) {
        sema_error(s, expr->line, expr->col, "appel de fonction invalide");
        return RTYPE_ERROR;
    }

    Token name = callee->as.literal.token;

    // Cas spécial : fonction native `print(...)`
    if (slice_eq_cstr(name.start, name.length, "print")) {
        if (expr->as.call.arg_count != 1) {
            sema_error(s, expr->line, expr->col, "print() attend exactement 1 argument");
            return RTYPE_VOID;
        }
        Expr *arg = expr->as.call.args[0];
        ResolvedType arg_type = check_expr(s, arg);
        if (arg_type != RTYPE_ERROR && arg_type != RTYPE_STRING) {
            sema_error(s, arg->line, arg->col,
                       "print() attend une chaîne String en v0.1 (utilisez \"{var}\")");
        } else if (arg->kind == EXPR_STRING) {
            check_print_interpolation(s, arg->as.literal.token);
        }
        return RTYPE_VOID;
    }

    // Cas général : fonction `op` définie dans le fichier
    OpSymbol *op = find_op(s, name.start, name.length);
    if (op == NULL) {
        char buf[256];
        snprintf(buf, sizeof(buf), "fonction '%.*s' non déclarée",
                 (int)name.length, name.start);
        sema_error(s, name.line, name.col, buf);
        return RTYPE_ERROR;
    }

    if (expr->as.call.arg_count != op->param_count) {
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "fonction '%.*s' attend %zu argument(s), mais %zu fourni(s)",
                 (int)name.length, name.start, op->param_count, expr->as.call.arg_count);
        sema_error(s, expr->line, expr->col, buf);
        return op->return_type;
    }

    for (size_t i = 0; i < expr->as.call.arg_count; i++) {
        Expr *arg = expr->as.call.args[i];
        ResolvedType actual = check_expr(s, arg);
        ResolvedType expected = op->param_types[i];
        if (!types_compatible(expected, actual)) {
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "argument %zu de '%.*s' : type '%s' attendu, mais '%s' trouvé",
                     i + 1, (int)name.length, name.start,
                     resolved_type_name(expected), resolved_type_name(actual));
            sema_error(s, arg->line, arg->col, buf);
        }
    }

    return op->return_type;
}

// Vérifie une opération binaire (+, -, *, /, %, ==, !=, <, <=, >, >=, &&, ||).
static ResolvedType check_binary_expr(Sema *s, Expr *expr) {
    ResolvedType left = check_expr(s, expr->as.binary.left);
    ResolvedType right = check_expr(s, expr->as.binary.right);
    if (left == RTYPE_ERROR || right == RTYPE_ERROR) {
        return RTYPE_ERROR;
    }

    TokenKind op = expr->as.binary.op;

    // Opérateurs logiques : exigent deux bool
    if (op == TOKEN_AMP_AMP || op == TOKEN_PIPE_PIPE) {
        if (left != RTYPE_BOOL || right != RTYPE_BOOL) {
            sema_error(s, expr->line, expr->col,
                       "les opérateurs logiques && et || exigent deux opérandes de type bool");
            return RTYPE_ERROR;
        }
        return RTYPE_BOOL;
    }

    // Résout le type commun entre left et right sans aucune conversion implicite
    ResolvedType common = RTYPE_ERROR;
    if (left == right) {
        common = left;
    } else if (left == RTYPE_INT_UNTYPED && is_concrete_int(right)) {
        common = right;
    } else if (right == RTYPE_INT_UNTYPED && is_concrete_int(left)) {
        common = left;
    } else if (left == RTYPE_FLOAT_UNTYPED && is_concrete_float(right)) {
        common = right;
    } else if (right == RTYPE_FLOAT_UNTYPED && is_concrete_float(left)) {
        common = left;
    } else {
        char buf[256];
        snprintf(buf, sizeof(buf),
                 "types incompatibles '%s' et '%s' (conversion explicite requise)",
                 resolved_type_name(left), resolved_type_name(right));
        sema_error(s, expr->line, expr->col, buf);
        return RTYPE_ERROR;
    }

    // Égalité (==, !=) : valide sur tous les types compatibles, renvoie bool
    if (op == TOKEN_EQ_EQ || op == TOKEN_BANG_EQ) {
        return RTYPE_BOOL;
    }

    // Comparaisons (<, <=, >, >=) : numériques uniquement, renvoie bool
    if (op == TOKEN_LT || op == TOKEN_LT_EQ || op == TOKEN_GT || op == TOKEN_GT_EQ) {
        if (!is_numeric(common)) {
            sema_error(s, expr->line, expr->col,
                       "comparaison autorisée uniquement sur des types numériques");
            return RTYPE_ERROR;
        }
        return RTYPE_BOOL;
    }

    // Modulo (%) : entiers uniquement
    if (op == TOKEN_PERCENT) {
        if (!is_concrete_int(common) && common != RTYPE_INT_UNTYPED) {
            sema_error(s, expr->line, expr->col,
                       "l'opérateur '%' est autorisé uniquement sur des entiers");
            return RTYPE_ERROR;
        }
        return common;
    }

    // Arithmétique (+, -, *, /) : numériques uniquement
    if (!is_numeric(common)) {
        sema_error(s, expr->line, expr->col,
                   "opération arithmétique autorisée uniquement sur des types numériques");
        return RTYPE_ERROR;
    }
    return common;
}

// Vérifie une expression quelconque et stocke son type dans `expr->resolved_type`.
static ResolvedType check_expr(Sema *s, Expr *expr) {
    if (expr == NULL) {
        return RTYPE_ERROR;
    }

    ResolvedType result = RTYPE_ERROR;

    switch (expr->kind) {
        case EXPR_INT:
            result = RTYPE_INT_UNTYPED;
            break;

        case EXPR_FLOAT:
            result = RTYPE_FLOAT_UNTYPED;
            break;

        case EXPR_STRING:
            result = RTYPE_STRING;
            break;

        case EXPR_CHAR:
            result = RTYPE_CHAR;
            break;

        case EXPR_BOOL:
            result = RTYPE_BOOL;
            break;

        case EXPR_NONE:
            sema_error(s, expr->line, expr->col, "'none' nécessite un type ?T (Phase 2)");
            result = RTYPE_ERROR;
            break;

        case EXPR_IDENT: {
            Token tok = expr->as.literal.token;
            VarSymbol *var = find_var(s, tok.start, tok.length);
            if (var == NULL) {
                char buf[256];
                snprintf(buf, sizeof(buf), "variable '%.*s' non déclarée",
                         (int)tok.length, tok.start);
                sema_error(s, tok.line, tok.col, buf);
                result = RTYPE_ERROR;
            } else {
                result = var->type;
            }
            break;
        }

        case EXPR_UNARY: {
            ResolvedType inner = check_expr(s, expr->as.unary.operand);
            if (inner == RTYPE_ERROR) {
                result = RTYPE_ERROR;
            } else if (expr->as.unary.op == TOKEN_MINUS) {
                if (!is_numeric(inner)) {
                    sema_error(s, expr->line, expr->col,
                               "l'opérateur unaire '-' exige un type numérique");
                    result = RTYPE_ERROR;
                } else {
                    result = inner;
                }
            } else if (expr->as.unary.op == TOKEN_BANG) {
                if (inner != RTYPE_BOOL) {
                    sema_error(s, expr->line, expr->col,
                               "l'opérateur '!' exige un bool");
                    result = RTYPE_ERROR;
                } else {
                    result = RTYPE_BOOL;
                }
            } else {
                sema_error(s, expr->line, expr->col,
                           "opérateurs de pointeur (*, &) prévus en Phase 2");
                result = RTYPE_ERROR;
            }
            break;
        }

        case EXPR_BINARY:
            result = check_binary_expr(s, expr);
            break;

        case EXPR_CALL:
            result = check_call_expr(s, expr);
            break;

        case EXPR_CAST: {
            ResolvedType target = resolve_type(s, expr->as.cast.target_type);
            ResolvedType inner = check_expr(s, expr->as.cast.expr);
            if (target == RTYPE_ERROR || inner == RTYPE_ERROR) {
                result = RTYPE_ERROR;
            } else if (!is_numeric(target) && target != RTYPE_CHAR && target != RTYPE_BOOL) {
                sema_error(s, expr->line, expr->col, "conversion explicite invalide");
                result = RTYPE_ERROR;
            } else {
                result = target;
            }
            break;
        }
    }

    expr->resolved_type = result;
    return result;
}

// =========================================================================
// Vérification des Instructions (Statements)
// =========================================================================

static void check_stmt(Sema *s, Stmt *stmt);

// Vérifie un bloc `{ ... }` dans sa propre nouvelle portée lexicale.
static void check_block(Sema *s, Stmt *block, bool create_scope) {
    if (create_scope) {
        push_scope(s);
    }
    for (size_t i = 0; i < block->as.block.count; i++) {
        check_stmt(s, block->as.block.stmts[i]);
    }
    if (create_scope) {
        pop_scope(s);
    }
}

// Vérifie une instruction quelconque.
static void check_stmt(Sema *s, Stmt *stmt) {
    if (stmt == NULL) {
        return;
    }

    switch (stmt->kind) {
        case STMT_BLOCK:
            check_block(s, stmt, true);
            break;

        case STMT_VAR_DECL: {
            ResolvedType decl_type = resolve_type(s, stmt->as.var_decl.type);
            if (decl_type == RTYPE_VOID) {
                sema_error(s, stmt->line, stmt->col,
                           "une variable ne peut pas être de type 'void'");
            }
            if (stmt->as.var_decl.init != NULL) {
                ResolvedType init_type = check_expr(s, stmt->as.var_decl.init);
                if (!types_compatible(decl_type, init_type)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "impossible d'initialiser '%.*s' (%s) avec une valeur de type '%s'",
                             (int)stmt->as.var_decl.name.length, stmt->as.var_decl.name.start,
                             resolved_type_name(decl_type), resolved_type_name(init_type));
                    sema_error(s, stmt->line, stmt->col, buf);
                }
            }
            declare_var(s, stmt->as.var_decl.name, decl_type, stmt->as.var_decl.is_const);
            break;
        }

        case STMT_ASSIGN: {
            Token target = stmt->as.assign.target;
            VarSymbol *var = find_var(s, target.start, target.length);
            ResolvedType val_type = check_expr(s, stmt->as.assign.value);
            if (var == NULL) {
                char buf[256];
                snprintf(buf, sizeof(buf), "variable '%.*s' non déclarée",
                         (int)target.length, target.start);
                sema_error(s, target.line, target.col, buf);
                break;
            }
            if (var->is_const) {
                char buf[256];
                snprintf(buf, sizeof(buf), "impossible de modifier la constante '%.*s'",
                         (int)target.length, target.start);
                sema_error(s, target.line, target.col, buf);
            }
            if (!types_compatible(var->type, val_type)) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                         "affectation invalide : '%.*s' est de type '%s', pas '%s'",
                         (int)target.length, target.start,
                         resolved_type_name(var->type), resolved_type_name(val_type));
                sema_error(s, stmt->line, stmt->col, buf);
            }
            break;
        }

        case STMT_IF: {
            ResolvedType cond_type = check_expr(s, stmt->as.if_stmt.condition);
            if (cond_type != RTYPE_ERROR && cond_type != RTYPE_BOOL) {
                sema_error(s, stmt->as.if_stmt.condition->line, stmt->as.if_stmt.condition->col,
                           "la condition d'un 'if' doit être de type bool");
            }
            check_stmt(s, stmt->as.if_stmt.then_branch);
            if (stmt->as.if_stmt.else_branch != NULL) {
                check_stmt(s, stmt->as.if_stmt.else_branch);
            }
            break;
        }

        case STMT_FOR_RANGE: {
            ResolvedType var_type = resolve_type(s, stmt->as.for_range.var_type);
            if (var_type != RTYPE_ERROR && !is_concrete_int(var_type)) {
                sema_error(s, stmt->line, stmt->col,
                           "la variable d'une boucle for sur plage doit être un entier");
            }
            ResolvedType start_type = check_expr(s, stmt->as.for_range.start);
            ResolvedType end_type = check_expr(s, stmt->as.for_range.end);
            if (!types_compatible(var_type, start_type) || !types_compatible(var_type, end_type)) {
                sema_error(s, stmt->line, stmt->col,
                           "les bornes de la plage '..' doivent correspondre au type de la variable");
            }

            push_scope(s);
            declare_var(s, stmt->as.for_range.var_name, var_type, false);
            s->loop_depth++;
            check_block(s, stmt->as.for_range.body, false);
            s->loop_depth--;
            pop_scope(s);
            break;
        }

        case STMT_FOR_COND: {
            ResolvedType cond_type = check_expr(s, stmt->as.for_cond.condition);
            if (cond_type != RTYPE_ERROR && cond_type != RTYPE_BOOL) {
                sema_error(s, stmt->as.for_cond.condition->line, stmt->as.for_cond.condition->col,
                           "la condition d'un 'for' doit être de type bool");
            }
            s->loop_depth++;
            check_stmt(s, stmt->as.for_cond.body);
            s->loop_depth--;
            break;
        }

        case STMT_FOR_INF:
            s->loop_depth++;
            check_stmt(s, stmt->as.for_inf.body);
            s->loop_depth--;
            break;

        case STMT_RETURN: {
            if (stmt->as.return_stmt.value == NULL) {
                if (s->current_return_type != RTYPE_VOID && s->current_return_type != RTYPE_ERROR) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "'return' sans valeur dans une fonction qui renvoie '%s'",
                             resolved_type_name(s->current_return_type));
                    sema_error(s, stmt->line, stmt->col, buf);
                }
            } else {
                ResolvedType val_type = check_expr(s, stmt->as.return_stmt.value);
                if (s->current_return_type == RTYPE_VOID) {
                    sema_error(s, stmt->line, stmt->col,
                               "une fonction 'void' ne peut pas retourner de valeur");
                } else if (!types_compatible(s->current_return_type, val_type)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "type de retour '%s' attendu, mais '%s' retourné",
                             resolved_type_name(s->current_return_type),
                             resolved_type_name(val_type));
                    sema_error(s, stmt->line, stmt->col, buf);
                }
            }
            break;
        }

        case STMT_BREAK:
            if (s->loop_depth == 0) {
                sema_error(s, stmt->line, stmt->col, "'break' utilisé hors d'une boucle 'for'");
            }
            break;

        case STMT_CONTINUE:
            if (s->loop_depth == 0) {
                sema_error(s, stmt->line, stmt->col, "'continue' utilisé hors d'une boucle 'for'");
            }
            break;

        case STMT_EXPR:
            check_expr(s, stmt->as.expr_stmt.expr);
            break;
    }
}

// =========================================================================
// Point d'entrée de l'analyse sémantique (2 passes sur les `op`)
// =========================================================================

// Vérifie tout un programme en 2 passes :
//  Passe 1 : enregistre toutes les signatures `op` (ordre libre des fonctions)
//  Passe 2 : vérifie le corps de chaque fonction `op`
bool sema_check_program(const char *filename, Program *program) {
    Sema s;
    memset(&s, 0, sizeof(Sema));
    s.filename = filename;

    // Passe 1 : enregistrer toutes les signatures `op`
    for (size_t i = 0; i < program->op_count; i++) {
        OpDecl *decl = program->ops[i];
        if (find_op(&s, decl->name.start, decl->name.length) != NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "fonction '%.*s' déjà définie",
                     (int)decl->name.length, decl->name.start);
            sema_error(&s, decl->line, decl->col, buf);
            continue;
        }

        if (s.op_count == s.op_capacity) {
            s.op_capacity = (s.op_capacity == 0) ? 8 : s.op_capacity * 2;
            s.ops = (OpSymbol *)realloc(s.ops, s.op_capacity * sizeof(OpSymbol));
        }

        OpSymbol *sym = &s.ops[s.op_count++];
        sym->name = decl->name.start;
        sym->length = decl->name.length;
        sym->return_type = resolve_type(&s, decl->return_type);
        sym->param_count = decl->param_count;
        sym->param_types = NULL;
        if (decl->param_count > 0) {
            sym->param_types = (ResolvedType *)malloc(decl->param_count * sizeof(ResolvedType));
            for (size_t p = 0; p < decl->param_count; p++) {
                sym->param_types[p] = resolve_type(&s, decl->params[p].type);
            }
        }
    }

    // Passe 2 : vérifier le corps de chaque `op`
    for (size_t i = 0; i < program->op_count; i++) {
        OpDecl *decl = program->ops[i];
        OpSymbol *sym = find_op(&s, decl->name.start, decl->name.length);
        if (sym == NULL) {
            continue;
        }

        s.current_return_type = sym->return_type;
        push_scope(&s);
        for (size_t p = 0; p < decl->param_count; p++) {
            declare_var(&s, decl->params[p].name, sym->param_types[p], false);
        }
        check_block(&s, decl->body, false);
        pop_scope(&s);
    }

    // Nettoyage de la table des fonctions
    for (size_t i = 0; i < s.op_count; i++) {
        free(s.ops[i].param_types);
    }
    free(s.ops);

    return !s.had_error;
}
