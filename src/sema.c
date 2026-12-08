#include "sema.h"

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
    SemaType *type;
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
    SemaType *return_type;
    SemaType **param_types;
    size_t param_count;
} OpSymbol;

// État global de l'analyseur sémantique pendant la vérification d'un fichier.
typedef struct {
    const char *filename;
    Arena *arena;
    EnumDecl **enums;
    size_t enum_count;
    size_t enum_capacity;
    OpSymbol *ops;
    size_t op_count;
    size_t op_capacity;
    Scope *current_scope;
    SemaType *current_return_type;
    int loop_depth; // > 0 si on est dans une boucle `for` (autorise break/continue)
    bool had_error;
} Sema;

// =========================================================================
// Construction, formatage et comparaison des SemaType récursifs
// =========================================================================

// Alloue un SemaType simple (sans type interne) dans l'arène.
static SemaType *make_simple_type(Arena *arena, SemaTypeKind kind) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = kind;
    t->inner = NULL;
    t->name = NULL;
    t->name_len = 0;
    return t;
}

// Alloue un SemaType enveloppant un type interne (*T, ?T, !T) dans l'arène.
static SemaType *make_wrapped_type(Arena *arena, SemaTypeKind kind, SemaType *inner) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = kind;
    t->inner = inner;
    t->name = NULL;
    t->name_len = 0;
    return t;
}

// Alloue un SemaType représentant une énumération nommée (ex: State).
static SemaType *make_enum_type(Arena *arena, const char *name, size_t len) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = STYPE_ENUM;
    t->inner = NULL;
    t->name = name;
    t->name_len = len;
    return t;
}

// Écrit le nom lisible d'un SemaType (y compris récursivement *T, ?T, !T) dans `buf`.
void sema_type_format(const SemaType *type, char *buf, size_t buf_size) {
    if (type == NULL) {
        snprintf(buf, buf_size, "<erreur>");
        return;
    }

    switch (type->kind) {
        case STYPE_ERROR:         snprintf(buf, buf_size, "<erreur>"); break;
        case STYPE_VOID:          snprintf(buf, buf_size, "void"); break;
        case STYPE_BOOL:          snprintf(buf, buf_size, "bool"); break;
        case STYPE_CHAR:          snprintf(buf, buf_size, "char"); break;
        case STYPE_I8:            snprintf(buf, buf_size, "i8"); break;
        case STYPE_I16:           snprintf(buf, buf_size, "i16"); break;
        case STYPE_I32:           snprintf(buf, buf_size, "i32"); break;
        case STYPE_I64:           snprintf(buf, buf_size, "i64"); break;
        case STYPE_U8:            snprintf(buf, buf_size, "u8"); break;
        case STYPE_U16:           snprintf(buf, buf_size, "u16"); break;
        case STYPE_U32:           snprintf(buf, buf_size, "u32"); break;
        case STYPE_U64:           snprintf(buf, buf_size, "u64"); break;
        case STYPE_F32:           snprintf(buf, buf_size, "f32"); break;
        case STYPE_F64:           snprintf(buf, buf_size, "f64"); break;
        case STYPE_STRING:        snprintf(buf, buf_size, "String"); break;
        case STYPE_LIST_STRING:   snprintf(buf, buf_size, "List<String>"); break;
        case STYPE_INT_UNTYPED:   snprintf(buf, buf_size, "entier"); break;
        case STYPE_FLOAT_UNTYPED: snprintf(buf, buf_size, "flottant"); break;
        case STYPE_NONE:          snprintf(buf, buf_size, "none"); break;
        case STYPE_ERROR_VAL:     snprintf(buf, buf_size, "Error"); break;
        case STYPE_POINTER: {
            char inner_buf[128];
            sema_type_format(type->inner, inner_buf, sizeof(inner_buf));
            snprintf(buf, buf_size, "*%s", inner_buf);
            break;
        }
        case STYPE_OPTIONAL: {
            char inner_buf[128];
            sema_type_format(type->inner, inner_buf, sizeof(inner_buf));
            snprintf(buf, buf_size, "?%s", inner_buf);
            break;
        }
        case STYPE_FALLIBLE: {
            char inner_buf[128];
            sema_type_format(type->inner, inner_buf, sizeof(inner_buf));
            snprintf(buf, buf_size, "!%s", inner_buf);
            break;
        }
        case STYPE_ENUM:
            snprintf(buf, buf_size, "%.*s", (int)type->name_len, type->name);
            break;
    }
}

// Indique si `type` est un type d'erreur (sentinel).
static bool is_error_type(const SemaType *type) {
    return type == NULL || type->kind == STYPE_ERROR;
}

// Indique si `type` est un type entier concret (i8..i64, u8..u64).
static bool is_concrete_int(const SemaType *type) {
    return type != NULL && type->kind >= STYPE_I8 && type->kind <= STYPE_U64;
}

// Indique si `type` est un type flottant concret (f32 ou f64).
static bool is_concrete_float(const SemaType *type) {
    return type != NULL && (type->kind == STYPE_F32 || type->kind == STYPE_F64);
}

// Indique si `type` est numérique (entier ou flottant, concret ou littéral).
static bool is_numeric(const SemaType *type) {
    return is_concrete_int(type) || is_concrete_float(type) ||
           (type != NULL && (type->kind == STYPE_INT_UNTYPED || type->kind == STYPE_FLOAT_UNTYPED));
}

// Vérifie l'égalité structurelle exacte entre deux SemaType récursifs (ex: **i32 == **i32).
static bool types_equal(const SemaType *a, const SemaType *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    if (a->kind != b->kind) {
        return false;
    }
    if (a->kind == STYPE_POINTER || a->kind == STYPE_OPTIONAL || a->kind == STYPE_FALLIBLE) {
        return types_equal(a->inner, b->inner);
    }
    if (a->kind == STYPE_ENUM) {
        return a->name_len == b->name_len && memcmp(a->name, b->name, a->name_len) == 0;
    }
    return true;
}

// Vérifie si une valeur de type `actual` est strictement assignable à `expected`.
// Règle 2 : aucune conversion implicite entre types concrets (i32 != f64, *i32 != *i64).
// Seuls les littéraux non typés (42, 3.14) s'adaptent à leur famille.
static bool types_compatible(const SemaType *expected, const SemaType *actual) {
    if (is_error_type(expected) || is_error_type(actual)) {
        return true; // Évite les erreurs en cascade
    }
    if (types_equal(expected, actual)) {
        return true;
    }
    if (actual->kind == STYPE_INT_UNTYPED && is_concrete_int(expected)) {
        return true;
    }
    if (actual->kind == STYPE_FLOAT_UNTYPED && is_concrete_float(expected)) {
        return true;
    }
    // Un optionnel `?T` accepte `none` ainsi que toute valeur compatible avec `T`.
    if (expected->kind == STYPE_OPTIONAL) {
        if (actual->kind == STYPE_NONE) {
            return true;
        }
        return types_compatible(expected->inner, actual);
    }
    // Un résultat faillible `!T` accepte une erreur (`Error`) ou une valeur de type `T`.
    if (expected->kind == STYPE_FALLIBLE) {
        if (actual->kind == STYPE_ERROR_VAL) {
            return true;
        }
        return types_compatible(expected->inner, actual);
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

// Cherche une variable en remontant la pile des portées.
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
static void declare_var(Sema *s, Token name, SemaType *type, bool is_const) {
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

// Cherche une énumération `enum` déclarée au niveau du fichier.
static EnumDecl *find_enum(Sema *s, const char *name, size_t len) {
    for (size_t i = 0; i < s->enum_count; i++) {
        if (slice_eq(s->enums[i]->name.start, s->enums[i]->name.length, name, len)) {
            return s->enums[i];
        }
    }
    return NULL;
}

// Cherche l'index d'une variante dans un `enum` (-1 si introuvable).
static int find_enum_variant(const EnumDecl *en, const char *name, size_t len) {
    for (size_t i = 0; i < en->variant_count; i++) {
        if (slice_eq(en->variants[i].start, en->variants[i].length, name, len)) {
            return (int)i;
        }
    }
    return -1;
}

// =========================================================================
// Résolution d'un TypeExpr syntaxique en SemaType récursif
// =========================================================================

// Convertit un nœud TypeExpr de l'AST en SemaType alloué dans l'arène.
static SemaType *resolve_type(Sema *s, const TypeExpr *type) {
    if (type == NULL) {
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    if (type->kind == TYPE_POINTER) {
        SemaType *inner = resolve_type(s, type->as.modifier.inner);
        if (inner->kind == STYPE_VOID) {
            sema_error(s, type->line, type->col, "un pointeur '*void' est interdit en Crux");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        return make_wrapped_type(s->arena, STYPE_POINTER, inner);
    }

    if (type->kind == TYPE_OPTIONAL) {
        SemaType *inner = resolve_type(s, type->as.modifier.inner);
        if (inner->kind == STYPE_VOID) {
            sema_error(s, type->line, type->col, "un optionnel '?void' est interdit en Crux");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        return make_wrapped_type(s->arena, STYPE_OPTIONAL, inner);
    }

    if (type->kind == TYPE_FALLIBLE) {
        SemaType *inner = resolve_type(s, type->as.modifier.inner);
        return make_wrapped_type(s->arena, STYPE_FALLIBLE, inner);
    }

    if (type->kind == TYPE_SIMPLE) {
        Token name = type->as.simple.name;
        switch (name.kind) {
            case TOKEN_VOID: return make_simple_type(s->arena, STYPE_VOID);
            case TOKEN_BOOL: return make_simple_type(s->arena, STYPE_BOOL);
            case TOKEN_CHAR: return make_simple_type(s->arena, STYPE_CHAR);
            case TOKEN_I8:   return make_simple_type(s->arena, STYPE_I8);
            case TOKEN_I16:  return make_simple_type(s->arena, STYPE_I16);
            case TOKEN_I32:  return make_simple_type(s->arena, STYPE_I32);
            case TOKEN_I64:  return make_simple_type(s->arena, STYPE_I64);
            case TOKEN_U8:   return make_simple_type(s->arena, STYPE_U8);
            case TOKEN_U16:  return make_simple_type(s->arena, STYPE_U16);
            case TOKEN_U32:  return make_simple_type(s->arena, STYPE_U32);
            case TOKEN_U64:  return make_simple_type(s->arena, STYPE_U64);
            case TOKEN_F32:  return make_simple_type(s->arena, STYPE_F32);
            case TOKEN_F64:  return make_simple_type(s->arena, STYPE_F64);
            default:
                break;
        }
        if (slice_eq_cstr(name.start, name.length, "String")) {
            return make_simple_type(s->arena, STYPE_STRING);
        }
        EnumDecl *en = find_enum(s, name.start, name.length);
        if (en != NULL) {
            return make_enum_type(s->arena, en->name.start, en->name.length);
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "type inconnu '%.*s'", (int)name.length, name.start);
        sema_error(s, type->line, type->col, buf);
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    if (type->kind == TYPE_GENERIC) {
        if (slice_eq_cstr(type->as.generic.name.start, type->as.generic.name.length, "List") &&
            type->as.generic.arg_count == 1 &&
            resolve_type(s, type->as.generic.type_args[0])->kind == STYPE_STRING) {
            return make_simple_type(s->arena, STYPE_LIST_STRING);
        }
        sema_error(s, type->line, type->col, "seul List<String> est supporté pour le moment");
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    sema_error(s, type->line, type->col, "modificateurs '?' et '!' prévus dans les prochaines briques de la Phase 2");
    return make_simple_type(s->arena, STYPE_ERROR);
}

// =========================================================================
// Vérification des Expressions (et annotation de `expr->resolved_type`)
// =========================================================================

static SemaType *check_expr(Sema *s, Expr *expr);
static void check_block(Sema *s, Stmt *block, bool create_scope);

// Vérifie les interpolations `{nom_var}` dans une chaîne passée à `print(...)`.
static void check_print_interpolation(Sema *s, Token str_tok) {
    const char *p = str_tok.start + 1;
    const char *end = str_tok.start + str_tok.length - 1;

    while (p < end) {
        if (*p == '\\' && p + 1 < end) {
            p += 2;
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
            p++;
            continue;
        }
        p++;
    }
}

// Vérifie un appel de fonction (built-in `print` ou fonction `op` utilisateur).
static SemaType *check_call_expr(Sema *s, Expr *expr) {
    Expr *callee = expr->as.call.callee;
    if (callee == NULL || callee->kind != EXPR_IDENT) {
        sema_error(s, expr->line, expr->col, "appel de fonction invalide");
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    Token name = callee->as.literal.token;

    // Fonction native `print(...)`
    if (slice_eq_cstr(name.start, name.length, "print")) {
        if (expr->as.call.arg_count != 1) {
            sema_error(s, expr->line, expr->col, "print() attend exactement 1 argument");
            return make_simple_type(s->arena, STYPE_VOID);
        }
        Expr *arg = expr->as.call.args[0];
        SemaType *arg_type = check_expr(s, arg);
        if (!is_error_type(arg_type) && arg_type->kind != STYPE_STRING) {
            sema_error(s, arg->line, arg->col,
                       "print() attend une chaîne String (utilisez \"{var}\")");
        } else if (arg->kind == EXPR_STRING) {
            check_print_interpolation(s, arg->as.literal.token);
        }
        return make_simple_type(s->arena, STYPE_VOID);
    }

    // Fonction native `error("message")` : crée une valeur d'erreur pour un retour `!T`
    if (slice_eq_cstr(name.start, name.length, "error")) {
        if (expr->as.call.arg_count != 1) {
            sema_error(s, expr->line, expr->col, "error() attend exactement 1 message String");
            return make_simple_type(s->arena, STYPE_ERROR_VAL);
        }
        Expr *arg = expr->as.call.args[0];
        SemaType *arg_type = check_expr(s, arg);
        if (!is_error_type(arg_type) && arg_type->kind != STYPE_STRING) {
            sema_error(s, arg->line, arg->col, "error() attend une chaîne String");
        }
        return make_simple_type(s->arena, STYPE_ERROR_VAL);
    }

    // Fonction `op` définie dans le fichier
    OpSymbol *op = find_op(s, name.start, name.length);
    if (op == NULL) {
        char buf[256];
        snprintf(buf, sizeof(buf), "fonction '%.*s' non déclarée",
                 (int)name.length, name.start);
        sema_error(s, name.line, name.col, buf);
        return make_simple_type(s->arena, STYPE_ERROR);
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
        SemaType *actual = check_expr(s, arg);
        SemaType *expected = op->param_types[i];
        if (!types_compatible(expected, actual)) {
            char exp_s[64], act_s[64], buf[512];
            sema_type_format(expected, exp_s, sizeof(exp_s));
            sema_type_format(actual, act_s, sizeof(act_s));
            snprintf(buf, sizeof(buf),
                     "argument %zu de '%.*s' : type '%s' attendu, mais '%s' trouvé",
                     i + 1, (int)(name.length < 64 ? name.length : 64), name.start, exp_s, act_s);
            sema_error(s, arg->line, arg->col, buf);
        }
    }

    return op->return_type;
}

// Vérifie une opération binaire (+, -, *, /, %, ==, !=, <, <=, >, >=, &&, ||).
static SemaType *check_binary_expr(Sema *s, Expr *expr) {
    SemaType *left = check_expr(s, expr->as.binary.left);
    SemaType *right = check_expr(s, expr->as.binary.right);
    if (is_error_type(left) || is_error_type(right)) {
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    TokenKind op = expr->as.binary.op;

    if (op == TOKEN_AMP_AMP || op == TOKEN_PIPE_PIPE) {
        if (left->kind != STYPE_BOOL || right->kind != STYPE_BOOL) {
            sema_error(s, expr->line, expr->col,
                       "les opérateurs logiques && et || exigent deux opérandes de type bool");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        return make_simple_type(s->arena, STYPE_BOOL);
    }

    SemaType *common = NULL;
    if (types_equal(left, right)) {
        common = left;
    } else if (left->kind == STYPE_INT_UNTYPED && is_concrete_int(right)) {
        common = right;
    } else if (right->kind == STYPE_INT_UNTYPED && is_concrete_int(left)) {
        common = left;
    } else if (left->kind == STYPE_FLOAT_UNTYPED && is_concrete_float(right)) {
        common = right;
    } else if (right->kind == STYPE_FLOAT_UNTYPED && is_concrete_float(left)) {
        common = left;
    } else {
        char l_s[64], r_s[64], buf[512];
        sema_type_format(left, l_s, sizeof(l_s));
        sema_type_format(right, r_s, sizeof(r_s));
        snprintf(buf, sizeof(buf),
                 "types incompatibles '%s' et '%s' (conversion explicite requise)", l_s, r_s);
        sema_error(s, expr->line, expr->col, buf);
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    if (op == TOKEN_EQ_EQ || op == TOKEN_BANG_EQ) {
        return make_simple_type(s->arena, STYPE_BOOL);
    }

    if (op == TOKEN_LT || op == TOKEN_LT_EQ || op == TOKEN_GT || op == TOKEN_GT_EQ) {
        if (op == TOKEN_PLUS && common->kind == STYPE_STRING) {
        return common;
    }

    if (!is_numeric(common)) {
            sema_error(s, expr->line, expr->col,
                       "comparaison autorisée uniquement sur des types numériques");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        return make_simple_type(s->arena, STYPE_BOOL);
    }

    if (op == TOKEN_PERCENT) {
        if (!is_concrete_int(common) && common->kind != STYPE_INT_UNTYPED) {
            sema_error(s, expr->line, expr->col,
                       "l'opérateur '%' est autorisé uniquement sur des entiers");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        return common;
    }

    if (op == TOKEN_PLUS && common->kind == STYPE_STRING) {
        return common;
    }

    if (!is_numeric(common)) {
        sema_error(s, expr->line, expr->col,
                   "opération arithmétique autorisée uniquement sur des types numériques");
        return make_simple_type(s->arena, STYPE_ERROR);
    }
    return common;
}

// Vérifie une expression quelconque et annote `expr->resolved_type`.
static SemaType *check_expr(Sema *s, Expr *expr) {
    if (expr == NULL) {
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    SemaType *result = make_simple_type(s->arena, STYPE_ERROR);

    switch (expr->kind) {
        case EXPR_INT:
            result = make_simple_type(s->arena, STYPE_INT_UNTYPED);
            break;

        case EXPR_FLOAT:
            result = make_simple_type(s->arena, STYPE_FLOAT_UNTYPED);
            break;

        case EXPR_STRING:
            result = make_simple_type(s->arena, STYPE_STRING);
            break;

        case EXPR_CHAR:
            result = make_simple_type(s->arena, STYPE_CHAR);
            break;

        case EXPR_BOOL:
            result = make_simple_type(s->arena, STYPE_BOOL);
            break;

        case EXPR_NONE:
            result = make_simple_type(s->arena, STYPE_NONE);
            break;

        case EXPR_IDENT: {
            Token tok = expr->as.literal.token;
            VarSymbol *var = find_var(s, tok.start, tok.length);
            if (var == NULL) {
                char buf[256];
                snprintf(buf, sizeof(buf), "variable '%.*s' non déclarée",
                         (int)tok.length, tok.start);
                sema_error(s, tok.line, tok.col, buf);
            } else {
                result = var->type;
            }
            break;
        }

        case EXPR_UNARY: {
            TokenKind op = expr->as.unary.op;
            Expr *operand = expr->as.unary.operand;

            if (op == TOKEN_AMP) {
                // `&x` : autorisé uniquement sur une variable mutable (jamais sur const ni littéral)
                if (operand == NULL || operand->kind != EXPR_IDENT) {
                    sema_error(s, expr->line, expr->col,
                               "l'opérateur '&' ne peut s'appliquer qu'à une variable");
                    break;
                }
                Token tok = operand->as.literal.token;
                VarSymbol *var = find_var(s, tok.start, tok.length);
                if (var == NULL) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "variable '%.*s' non déclarée",
                             (int)tok.length, tok.start);
                    sema_error(s, tok.line, tok.col, buf);
                    break;
                }
                if (var->is_const) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "impossible de prendre un pointeur mutable '&%.*s' sur une constante",
                             (int)tok.length, tok.start);
                    sema_error(s, expr->line, expr->col, buf);
                    break;
                }
                operand->resolved_type = var->type;
                result = make_wrapped_type(s->arena, STYPE_POINTER, var->type);
                break;
            }

            SemaType *inner = check_expr(s, operand);
            if (is_error_type(inner)) {
                break;
            }

            if (op == TOKEN_STAR) {
                // `*ptr` : déréférencement d'un pointeur `*T` -> renvoie `T`
                if (inner->kind != STYPE_POINTER) {
                    char t_s[128], buf[256];
                    sema_type_format(inner, t_s, sizeof(t_s));
                    snprintf(buf, sizeof(buf),
                             "impossible de déréférencer une valeur de type '%s' (pointeur *T requis)",
                             t_s);
                    sema_error(s, expr->line, expr->col, buf);
                } else {
                    result = inner->inner;
                }
            } else if (op == TOKEN_MINUS) {
                if (!is_numeric(inner)) {
                    sema_error(s, expr->line, expr->col,
                               "l'opérateur unaire '-' exige un type numérique");
                } else {
                    result = inner;
                }
            } else if (op == TOKEN_BANG) {
                if (inner->kind != STYPE_BOOL) {
                    sema_error(s, expr->line, expr->col, "l'opérateur '!' exige un bool");
                } else {
                    result = make_simple_type(s->arena, STYPE_BOOL);
                }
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
            SemaType *target = resolve_type(s, expr->as.cast.target_type);
            SemaType *inner = check_expr(s, expr->as.cast.expr);
            if (is_error_type(target) || is_error_type(inner)) {
                break;
            }
            if (!is_numeric(target) && target->kind != STYPE_CHAR && target->kind != STYPE_BOOL) {
                sema_error(s, expr->line, expr->col, "conversion explicite invalide");
            } else {
                result = target;
            }
            break;
        }

        case EXPR_OR_ELSE: {
            SemaType *opt_type = check_expr(s, expr->as.or_else.optional_expr);
            SemaType *fb_type = check_expr(s, expr->as.or_else.fallback_expr);
            if (is_error_type(opt_type) || is_error_type(fb_type)) {
                break;
            }
            if (opt_type->kind != STYPE_OPTIONAL) {
                char o_s[64], buf[256];
                sema_type_format(opt_type, o_s, sizeof(o_s));
                snprintf(buf, sizeof(buf),
                         "l'opérateur 'else' exige un type optionnel ?T à gauche (trouvé '%s')",
                         o_s);
                sema_error(s, expr->line, expr->col, buf);
                break;
            }
            if (!types_compatible(opt_type->inner, fb_type)) {
                char exp_s[64], fb_s[64], buf[256];
                sema_type_format(opt_type->inner, exp_s, sizeof(exp_s));
                sema_type_format(fb_type, fb_s, sizeof(fb_s));
                snprintf(buf, sizeof(buf),
                         "valeur de secours après 'else' incompatible : '%s' attendu, '%s' trouvé",
                         exp_s, fb_s);
                sema_error(s, expr->as.or_else.fallback_expr->line,
                           expr->as.or_else.fallback_expr->col, buf);
                break;
            }
            result = opt_type->inner;
            break;
        }

        case EXPR_CATCH: {
            SemaType *fallible = check_expr(s, expr->as.catch_expr.fallible_expr);
            if (is_error_type(fallible)) {
                break;
            }
            if (fallible->kind != STYPE_FALLIBLE) {
                char f_s[64], buf[256];
                sema_type_format(fallible, f_s, sizeof(f_s));
                snprintf(buf, sizeof(buf),
                         "'catch' exige un appel faillible '!T' à gauche (trouvé '%s')", f_s);
                sema_error(s, expr->line, expr->col, buf);
                break;
            }
            push_scope(s);
            declare_var(s, expr->as.catch_expr.err_name,
                        make_simple_type(s->arena, STYPE_ERROR_VAL), true);
            check_block(s, expr->as.catch_expr.handler, false);
            pop_scope(s);
            result = fallible->inner;
            break;
        }

        case EXPR_MEMBER: {
            Expr *obj = expr->as.member.object;
            Token mem = expr->as.member.member;
            if (obj != NULL && obj->kind == EXPR_IDENT) {
                Token obj_tok = obj->as.literal.token;
                EnumDecl *en = find_enum(s, obj_tok.start, obj_tok.length);
                if (en != NULL) {
                    if (find_enum_variant(en, mem.start, mem.length) < 0) {
                        char buf[256];
                        snprintf(buf, sizeof(buf),
                                 "variante '%.*s' inconnue dans l'énumération '%.*s'",
                                 (int)mem.length, mem.start,
                                 (int)en->name.length, en->name.start);
                        sema_error(s, mem.line, mem.col, buf);
                        break;
                    }
                    result = make_enum_type(s->arena, en->name.start, en->name.length);
                    break;
                }
            }
            SemaType *obj_type = check_expr(s, obj);
            if (is_error_type(obj_type)) {
                break;
            }
            if (obj_type->kind == STYPE_STRING) {
                if (slice_eq_cstr(mem.start, mem.length, "len")) {
                    result = make_simple_type(s->arena, STYPE_U64);
                    break;
                }
                char buf[256];
                snprintf(buf, sizeof(buf), "propriété '%.*s' inconnue sur String",
                         (int)mem.length, mem.start);
                sema_error(s, mem.line, mem.col, buf);
                break;
            }
            sema_error(s, expr->line, expr->col,
                       "accès membre '.' uniquement supporté sur les énumérations et String.len");
            break;
        }

        case EXPR_INTERP: {
            for (size_t i = 0; i < expr->as.interp.part_count; i++) {
                Expr *part = expr->as.interp.parts[i];
                SemaType *pt = check_expr(s, part);
                if (is_error_type(pt)) {
                    continue;
                }
                bool printable =
                    pt->kind == STYPE_STRING ||
                    pt->kind == STYPE_ERROR_VAL ||
                    pt->kind == STYPE_BOOL ||
                    pt->kind == STYPE_CHAR ||
                    pt->kind == STYPE_POINTER ||
                    pt->kind == STYPE_ENUM ||
                    is_numeric(pt);
                if (!printable) {
                    char p_s[64], buf[256];
                    sema_type_format(pt, p_s, sizeof(p_s));
                    snprintf(buf, sizeof(buf),
                             "type '%s' non affichable dans une interpolation '{...}'", p_s);
                    sema_error(s, part->line, part->col, buf);
                }
            }
            result = make_simple_type(s->arena, STYPE_STRING);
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

// Vérifie une affectation (`x = val` ou `*ptr = val`).
static void check_assign_stmt(Sema *s, Stmt *stmt) {
    Expr *target = stmt->as.assign.target;
    SemaType *val_type = check_expr(s, stmt->as.assign.value);

    if (target == NULL) {
        sema_error(s, stmt->line, stmt->col, "cible d'affectation invalide");
        return;
    }

    SemaType *target_type = NULL;

    if (target->kind == EXPR_IDENT) {
        Token name = target->as.literal.token;
        VarSymbol *var = find_var(s, name.start, name.length);
        if (var == NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "variable '%.*s' non déclarée",
                     (int)name.length, name.start);
            sema_error(s, name.line, name.col, buf);
            return;
        }
        if (var->is_const) {
            char buf[256];
            snprintf(buf, sizeof(buf), "impossible de modifier la constante '%.*s'",
                     (int)name.length, name.start);
            sema_error(s, name.line, name.col, buf);
            return;
        }
        target->resolved_type = var->type;
        target_type = var->type;
    } else if (target->kind == EXPR_UNARY && target->as.unary.op == TOKEN_STAR) {
        // `*ptr = val` : vérifie que `ptr` est bien un pointeur `*T`
        target_type = check_expr(s, target);
    } else {
        sema_error(s, target->line, target->col,
                   "cible d'affectation invalide (variable ou *ptr attendu)");
        return;
    }

    if (!types_compatible(target_type, val_type)) {
        char t_s[64], v_s[64], buf[512];
        sema_type_format(target_type, t_s, sizeof(t_s));
        sema_type_format(val_type, v_s, sizeof(v_s));
        snprintf(buf, sizeof(buf),
                 "affectation invalide : type '%s' attendu, mais '%s' trouvé", t_s, v_s);
        sema_error(s, stmt->line, stmt->col, buf);
    }
}

// Évalue une constante entière ou caractère pour un `case` de `switch`.
// Renvoie true si l'expression est une constante valide et écrit sa valeur dans `out_val`.
static bool eval_switch_const_int(const Expr *expr, long long *out_val) {
    if (expr == NULL) {
        return false;
    }
    if (expr->kind == EXPR_INT) {
        char tmp[64];
        size_t len = expr->as.literal.token.length;
        if (len >= sizeof(tmp)) {
            return false;
        }
        memcpy(tmp, expr->as.literal.token.start, len);
        tmp[len] = '\0';
        *out_val = strtoll(tmp, NULL, 10);
        return true;
    }
    if (expr->kind == EXPR_UNARY && expr->as.unary.op == TOKEN_MINUS &&
        expr->as.unary.operand != NULL && expr->as.unary.operand->kind == EXPR_INT) {
        long long v = 0;
        if (eval_switch_const_int(expr->as.unary.operand, &v)) {
            *out_val = -v;
            return true;
        }
    }
    if (expr->kind == EXPR_CHAR) {
        Token tok = expr->as.literal.token;
        // Format attendu : 'a' ou '\n', '\t', '\\', '\''
        if (tok.length == 3) {
            *out_val = (unsigned char)tok.start[1];
            return true;
        }
        if (tok.length == 4 && tok.start[1] == '\\') {
            switch (tok.start[2]) {
                case 'n':  *out_val = '\n'; return true;
                case 't':  *out_val = '\t'; return true;
                case 'r':  *out_val = '\r'; return true;
                case '0':  *out_val = '\0'; return true;
                case '\\': *out_val = '\\'; return true;
                case '\'': *out_val = '\''; return true;
                default:   *out_val = (unsigned char)tok.start[2]; return true;
            }
        }
    }
    return false;
}

// Vérifie une instruction `switch` (types, constantes, doublons et exhaustivité sur enum).
static void check_switch_stmt(Sema *s, Stmt *stmt) {
    SemaType *subj = check_expr(s, stmt->as.switch_stmt.subject);
    if (is_error_type(subj)) {
        return;
    }

    bool is_enum = (subj->kind == STYPE_ENUM);
    bool is_scalar = is_concrete_int(subj) || subj->kind == STYPE_INT_UNTYPED || subj->kind == STYPE_CHAR;
    if (!is_enum && !is_scalar) {
        char s_buf[64], buf[256];
        sema_type_format(subj, s_buf, sizeof(s_buf));
        snprintf(buf, sizeof(buf),
                 "'switch' supporte uniquement les enums, entiers ou char (trouvé '%s')", s_buf);
        sema_error(s, stmt->as.switch_stmt.subject->line, stmt->as.switch_stmt.subject->col, buf);
        return;
    }

    size_t case_count = stmt->as.switch_stmt.case_count;

    if (is_enum) {
        EnumDecl *en = find_enum(s, subj->name, subj->name_len);
        bool *covered = (en != NULL && en->variant_count > 0)
                            ? (bool *)calloc(en->variant_count, sizeof(bool))
                            : NULL;

        for (size_t i = 0; i < case_count; i++) {
            SwitchCase *c = &stmt->as.switch_stmt.cases[i];
            SemaType *val_type = check_expr(s, c->value);

            if (!is_error_type(val_type)) {
                if (!types_equal(subj, val_type)) {
                    char exp_s[64], got_s[64], buf[256];
                    sema_type_format(subj, exp_s, sizeof(exp_s));
                    sema_type_format(val_type, got_s, sizeof(got_s));
                    snprintf(buf, sizeof(buf),
                             "case incompatible : variante de '%s' attendue, mais '%s' trouvé",
                             exp_s, got_s);
                    sema_error(s, c->line, c->col, buf);
                } else if (c->value->kind != EXPR_MEMBER) {
                    sema_error(s, c->line, c->col,
                               "la valeur d'un 'case' sur un enum doit être une constante 'Enum.Variante'");
                } else if (en != NULL && covered != NULL) {
                    Token mem = c->value->as.member.member;
                    int idx = find_enum_variant(en, mem.start, mem.length);
                    if (idx >= 0) {
                        if (covered[idx]) {
                            char buf[256];
                            snprintf(buf, sizeof(buf),
                                     "case en double pour '%.*s.%.*s'",
                                     (int)en->name.length, en->name.start,
                                     (int)mem.length, mem.start);
                            sema_error(s, c->line, c->col, buf);
                        } else {
                            covered[idx] = true;
                        }
                    }
                }
            }
            check_stmt(s, c->body);
        }

        if (stmt->as.switch_stmt.default_body != NULL) {
            check_stmt(s, stmt->as.switch_stmt.default_body);
        } else if (en != NULL && covered != NULL) {
            // Vérification d'exhaustivité : toutes les variantes doivent être couvertes !
            for (size_t v = 0; v < en->variant_count; v++) {
                if (!covered[v]) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "switch non exhaustif sur '%.*s' : variante '%.*s' manquante (ajoutez un 'case' ou 'default')",
                             (int)en->name.length, en->name.start,
                             (int)en->variants[v].length, en->variants[v].start);
                    sema_error(s, stmt->line, stmt->col, buf);
                }
            }
        }
        free(covered);
    } else {
        long long *seen = (case_count > 0) ? (long long *)malloc(case_count * sizeof(long long)) : NULL;
        size_t seen_count = 0;

        for (size_t i = 0; i < case_count; i++) {
            SwitchCase *c = &stmt->as.switch_stmt.cases[i];
            SemaType *val_type = check_expr(s, c->value);

            if (!is_error_type(val_type)) {
                if (!types_compatible(subj, val_type)) {
                    char exp_s[64], got_s[64], buf[256];
                    sema_type_format(subj, exp_s, sizeof(exp_s));
                    sema_type_format(val_type, got_s, sizeof(got_s));
                    snprintf(buf, sizeof(buf),
                             "case incompatible : type '%s' attendu, mais '%s' trouvé",
                             exp_s, got_s);
                    sema_error(s, c->line, c->col, buf);
                } else {
                    long long val = 0;
                    if (!eval_switch_const_int(c->value, &val)) {
                        sema_error(s, c->line, c->col,
                                   "la valeur d'un 'case' doit être une constante littérale");
                    } else {
                        bool dup = false;
                        for (size_t j = 0; j < seen_count; j++) {
                            if (seen[j] == val) {
                                dup = true;
                                break;
                            }
                        }
                        if (dup) {
                            sema_error(s, c->line, c->col, "valeur de 'case' en double dans ce 'switch'");
                        } else {
                            seen[seen_count++] = val;
                        }
                    }
                }
            }
            check_stmt(s, c->body);
        }

        if (stmt->as.switch_stmt.default_body != NULL) {
            check_stmt(s, stmt->as.switch_stmt.default_body);
        }
        free(seen);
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

        case STMT_MEM:
            check_block(s, stmt->as.mem_stmt.body, true);
            break;

        case STMT_VAR_DECL: {
            SemaType *decl_type = resolve_type(s, stmt->as.var_decl.type);
            if (decl_type->kind == STYPE_VOID) {
                sema_error(s, stmt->line, stmt->col,
                           "une variable ne peut pas être de type 'void'");
            } else if (decl_type->kind == STYPE_FALLIBLE) {
                sema_error(s, stmt->line, stmt->col,
                           "le type faillible '!T' est uniquement autorisé en retour de fonction 'op'");
            }
            if (stmt->as.var_decl.init != NULL) {
                SemaType *init_type = check_expr(s, stmt->as.var_decl.init);
                if (!types_compatible(decl_type, init_type)) {
                    char d_s[64], i_s[64], buf[512];
                    sema_type_format(decl_type, d_s, sizeof(d_s));
                    sema_type_format(init_type, i_s, sizeof(i_s));
                    snprintf(buf, sizeof(buf),
                             "impossible d'initialiser '%.*s' (%s) avec une valeur de type '%s'",
                             (int)(stmt->as.var_decl.name.length < 64 ? stmt->as.var_decl.name.length : 64),
                             stmt->as.var_decl.name.start, d_s, i_s);
                    sema_error(s, stmt->line, stmt->col, buf);
                }
            } else if (decl_type->kind == STYPE_POINTER) {
                // Un pointeur `*T` est garanti non-nul : impossible de le laisser non initialisé !
                sema_error(s, stmt->line, stmt->col,
                           "un pointeur non-nul '*T' doit obligatoirement être initialisé");
            }
            declare_var(s, stmt->as.var_decl.name, decl_type, stmt->as.var_decl.is_const);
            break;
        }

        case STMT_ASSIGN:
            check_assign_stmt(s, stmt);
            break;

        case STMT_IF: {
            SemaType *cond_type = check_expr(s, stmt->as.if_stmt.condition);
            if (!is_error_type(cond_type) && cond_type->kind != STYPE_BOOL) {
                sema_error(s, stmt->as.if_stmt.condition->line, stmt->as.if_stmt.condition->col,
                           "la condition d'un 'if' doit être de type bool");
            }
            check_stmt(s, stmt->as.if_stmt.then_branch);
            if (stmt->as.if_stmt.else_branch != NULL) {
                check_stmt(s, stmt->as.if_stmt.else_branch);
            }
            break;
        }

        case STMT_SWITCH:
            check_switch_stmt(s, stmt);
            break;

        case STMT_FOR_RANGE: {
            SemaType *var_type = resolve_type(s, stmt->as.for_range.var_type);
            if (!is_error_type(var_type) && !is_concrete_int(var_type)) {
                sema_error(s, stmt->line, stmt->col,
                           "la variable d'une boucle for sur plage doit être un entier");
            }
            SemaType *start_type = check_expr(s, stmt->as.for_range.start);
            SemaType *end_type = check_expr(s, stmt->as.for_range.end);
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
            SemaType *cond_type = check_expr(s, stmt->as.for_cond.condition);
            if (!is_error_type(cond_type) && cond_type->kind != STYPE_BOOL) {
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
            bool allows_empty_return =
                is_error_type(s->current_return_type) ||
                s->current_return_type->kind == STYPE_VOID ||
                (s->current_return_type->kind == STYPE_FALLIBLE &&
                 s->current_return_type->inner != NULL &&
                 s->current_return_type->inner->kind == STYPE_VOID);
            if (stmt->as.return_stmt.value == NULL) {
                if (!allows_empty_return) {
                    char r_s[128], buf[256];
                    sema_type_format(s->current_return_type, r_s, sizeof(r_s));
                    snprintf(buf, sizeof(buf),
                             "'return' sans valeur dans une fonction qui renvoie '%s'", r_s);
                    sema_error(s, stmt->line, stmt->col, buf);
                }
            } else {
                SemaType *val_type = check_expr(s, stmt->as.return_stmt.value);
                if (s->current_return_type->kind == STYPE_VOID) {
                    sema_error(s, stmt->line, stmt->col,
                               "une fonction 'void' ne peut pas retourner de valeur");
                } else if (!types_compatible(s->current_return_type, val_type)) {
                    char r_s[64], v_s[64], buf[512];
                    sema_type_format(s->current_return_type, r_s, sizeof(r_s));
                    sema_type_format(val_type, v_s, sizeof(v_s));
                    snprintf(buf, sizeof(buf),
                             "type de retour '%s' attendu, mais '%s' retourné", r_s, v_s);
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

        case STMT_EXPR: {
            SemaType *t = check_expr(s, stmt->as.expr_stmt.expr);
            if (t != NULL && t->kind == STYPE_FALLIBLE) {
                sema_error(s, stmt->line, stmt->col,
                           "erreur potentielle '!T' ignorée : utilisez 'catch err { ... }'");
            }
            break;
        }
    }
}

// =========================================================================
// Point d'entrée de l'analyse sémantique (2 passes sur les `op`)
// =========================================================================

// Vérifie tout un programme en 2 passes (signatures `op`, puis corps des fonctions).
bool sema_check_program(const char *filename, Program *program, Arena *arena) {
    Sema s;
    memset(&s, 0, sizeof(Sema));
    s.filename = filename;
    s.arena = arena;

    // Passe 0 : enregistrer toutes les énumérations `enum` et vérifier leurs variantes
    for (size_t i = 0; i < program->enum_count; i++) {
        EnumDecl *en = program->enums[i];
        if (slice_eq_cstr(en->name.start, en->name.length, "String") ||
            find_enum(&s, en->name.start, en->name.length) != NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "énumération '%.*s' déjà définie",
                     (int)en->name.length, en->name.start);
            sema_error(&s, en->line, en->col, buf);
            continue;
        }

        // Vérifier l'absence de variantes en double dans l'enum
        for (size_t a = 0; a < en->variant_count; a++) {
            for (size_t b = a + 1; b < en->variant_count; b++) {
                if (slice_eq(en->variants[a].start, en->variants[a].length,
                             en->variants[b].start, en->variants[b].length)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "variante '%.*s' définie en double dans l'énumération '%.*s'",
                             (int)en->variants[b].length, en->variants[b].start,
                             (int)en->name.length, en->name.start);
                    sema_error(&s, en->variants[b].line, en->variants[b].col, buf);
                }
            }
        }

        if (s.enum_count == s.enum_capacity) {
            s.enum_capacity = (s.enum_capacity == 0) ? 4 : s.enum_capacity * 2;
            s.enums = (EnumDecl **)realloc(s.enums, s.enum_capacity * sizeof(EnumDecl *));
        }
        s.enums[s.enum_count++] = en;
    }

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
            sym->param_types = (SemaType **)malloc(decl->param_count * sizeof(SemaType *));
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

    for (size_t i = 0; i < s.op_count; i++) {
        free(s.ops[i].param_types);
    }
    free(s.ops);
    free(s.enums);

    return !s.had_error;
}
