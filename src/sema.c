#include "sema.h"
#include "diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// =========================================================================
// Structures internes : Table des symboles (variables & fonctions `op`)
// =========================================================================

// Represents a variable or parameter in a lexical scope.
typedef struct {
    const char *name;
    size_t length;
    SemaType *type;
    bool is_const;
    int line;
    int col;
    bool used;
    bool is_local;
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
    size_t min_param_count;
} OpSymbol;

// État global de l'analyseur sémantique pendant la vérification d'un fichier.
typedef struct {
    const char *filename;
    Arena *arena;
    EnumDecl **enums;
    size_t enum_count;
    size_t enum_capacity;
    MixinDecl **mixins;
    size_t mixin_count;
    size_t mixin_capacity;
    TypeDecl **types;
    size_t type_count;
    size_t type_capacity;
    ExtendDecl **extends;
    SemaType **extend_types;
    size_t extend_count;
    size_t extend_capacity;
    OpSymbol *ops;
    size_t op_count;
    size_t op_capacity;
    Scope *current_scope;
    SemaType *current_return_type;
    TypeDecl *current_type;    // Non-NULL dans une méthode ou un constructeur de ce `type`
    SemaType *current_ext_self;// Non-NULL dans un `extend` sur primitif / String / enum
    bool in_ctor;              // true dans un constructeur (autorise init de champs const)
    bool in_static_method;     // true dans une méthode static (`self` interdit)
    int loop_depth;         // > 0 si on est dans une boucle `for` (autorise break/continue)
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

// Alloue un SemaType représentant un `type` utilisateur nommé (ex: Player).
static SemaType *make_struct_type(Arena *arena, const char *name, size_t len) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = STYPE_STRUCT;
    t->inner = NULL;
    t->name = name;
    t->name_len = len;
    return t;
}

// Alloue un SemaType représentant un `Dict<K, V>` dans l'arène.
static SemaType *make_dict_type(Arena *arena, SemaType *key_type, SemaType *val_type) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = STYPE_DICT;
    t->inner = key_type;
    t->value_type = val_type;
    t->name = NULL;
    t->name_len = 0;
    return t;
}

// Indique si `type` peut servir de clé dans `Dict<K, V>` ou d'élément dans `Set<T>`.
static bool is_hashable_type(const SemaType *type) {
    if (type == NULL) {
        return false;
    }
    return type->kind == STYPE_STRING || type->kind == STYPE_BOOL ||
           type->kind == STYPE_CHAR || type->kind == STYPE_ENUM ||
           (type->kind >= STYPE_I8 && type->kind <= STYPE_U64);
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
        case STYPE_LIST: {
            char inner_buf[128];
            sema_type_format(type->inner, inner_buf, sizeof(inner_buf));
            snprintf(buf, buf_size, "List<%s>", inner_buf);
            break;
        }
        case STYPE_STACK: {
            char inner_buf[128];
            sema_type_format(type->inner, inner_buf, sizeof(inner_buf));
            snprintf(buf, buf_size, "Stack<%s>", inner_buf);
            break;
        }
        case STYPE_QUEUE: {
            char inner_buf[128];
            sema_type_format(type->inner, inner_buf, sizeof(inner_buf));
            snprintf(buf, buf_size, "Queue<%s>", inner_buf);
            break;
        }
        case STYPE_DICT: {
            char k_buf[64], v_buf[64];
            sema_type_format(type->inner, k_buf, sizeof(k_buf));
            sema_type_format(type->value_type, v_buf, sizeof(v_buf));
            snprintf(buf, buf_size, "Dict<%s, %s>", k_buf, v_buf);
            break;
        }
        case STYPE_SET: {
            char inner_buf[128];
            sema_type_format(type->inner, inner_buf, sizeof(inner_buf));
            snprintf(buf, buf_size, "Set<%s>", inner_buf);
            break;
        }
        case STYPE_ENUM:
        case STYPE_STRUCT:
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
    if (a->kind == STYPE_POINTER || a->kind == STYPE_OPTIONAL || a->kind == STYPE_FALLIBLE ||
        a->kind == STYPE_LIST || a->kind == STYPE_STACK || a->kind == STYPE_QUEUE ||
        a->kind == STYPE_SET) {
        return types_equal(a->inner, b->inner);
    }
    if (a->kind == STYPE_DICT) {
        return types_equal(a->inner, b->inner) && types_equal(a->value_type, b->value_type);
    }
    if (a->kind == STYPE_ENUM || a->kind == STYPE_STRUCT) {
        return a->name_len == b->name_len && memcmp(a->name, b->name, a->name_len) == 0;
    }
    return true;
}

static TypeDecl *find_type(Sema *s, const char *name, size_t len);
static bool is_subtype_of(Sema *s, const TypeDecl *child, const TypeDecl *ancestor);

// Vérifie si une valeur de type `actual` est strictement assignable à `expected`.
// Règle 2 : aucune conversion implicite entre types concrets (i32 != f64, *i32 != *i64).
// Seuls les littéraux non typés (42, 3.14) et l'upcasting `*Enfant -> *Parent` sont autorisés.
static bool types_compatible(Sema *s, const SemaType *expected, const SemaType *actual) {
    if (is_error_type(expected) || is_error_type(actual)) {
        return true; // Évite les erreurs en cascade
    }
    if (types_equal(expected, actual)) {
        return true;
    }
    // Upcasting sûr sur pointeurs : `*Enfant` est compatible avec `*Parent`
    if (expected->kind == STYPE_POINTER && actual->kind == STYPE_POINTER &&
        expected->inner != NULL && actual->inner != NULL &&
        expected->inner->kind == STYPE_STRUCT && actual->inner->kind == STYPE_STRUCT) {
        TypeDecl *parent_td = find_type(s, expected->inner->name, expected->inner->name_len);
        TypeDecl *child_td = find_type(s, actual->inner->name, actual->inner->name_len);
        if (parent_td != NULL && child_td != NULL && is_subtype_of(s, child_td, parent_td)) {
            return true;
        }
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
        return types_compatible(s, expected->inner, actual);
    }
    // Un résultat faillible `!T` accepte une erreur (`Error`) ou une valeur de type `T`.
    if (expected->kind == STYPE_FALLIBLE) {
        if (actual->kind == STYPE_ERROR_VAL) {
            return true;
        }
        return types_compatible(s, expected->inner, actual);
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

// Reports a semantic error via the diagnostic engine.
static void sema_error(Sema *s, int line, int col, const char *message) {
    s->had_error = true;
    diag_report(DIAG_ERROR, s->filename, line, col, 1, message, NULL);
}

// Reports a semantic error with an explicit token span and optional help hint.
static void sema_error_help(Sema *s, int line, int col, int span,
                            const char *message, const char *help) {
    s->had_error = true;
    diag_report(DIAG_ERROR, s->filename, line, col, span, message, help);
}

// Reports a semantic warning with an explicit token span and optional help hint.
static void sema_warn(Sema *s, int line, int col, int span,
                      const char *message, const char *help) {
    diag_report(DIAG_WARNING, s->filename, line, col, span, message, help);
}

// Finds the closest variable name in scope for "did you mean '...'?" hints.
static const char *suggest_var(Sema *s, const char *name, size_t len,
                               char *out, size_t out_cap) {
    const char *best = NULL;
    size_t best_len = 0;
    int best_dist = 3; // Only suggest when edit distance <= 2
    for (Scope *scope = s->current_scope; scope != NULL; scope = scope->parent) {
        for (size_t i = 0; i < scope->count; i++) {
            int d = diag_levenshtein(name, len, scope->vars[i].name, scope->vars[i].length);
            if (d > 0 && d < best_dist) {
                best_dist = d;
                best = scope->vars[i].name;
                best_len = scope->vars[i].length;
            }
        }
    }
    if (best != NULL) {
        snprintf(out, out_cap, "did you mean '%.*s'?", (int)best_len, best);
        return out;
    }
    return NULL;
}

// Finds the closest function or type constructor name for "did you mean '...'?" hints.
static const char *suggest_op(Sema *s, const char *name, size_t len,
                              char *out, size_t out_cap) {
    const char *best = NULL;
    size_t best_len = 0;
    int best_dist = 3;
    for (size_t i = 0; i < s->op_count; i++) {
        int d = diag_levenshtein(name, len, s->ops[i].name, s->ops[i].length);
        if (d > 0 && d < best_dist) {
            best_dist = d;
            best = s->ops[i].name;
            best_len = s->ops[i].length;
        }
    }
    for (size_t i = 0; i < s->type_count; i++) {
        int d = diag_levenshtein(name, len, s->types[i]->name.start, s->types[i]->name.length);
        if (d > 0 && d < best_dist) {
            best_dist = d;
            best = s->types[i]->name.start;
            best_len = s->types[i]->name.length;
        }
    }
    if (best != NULL) {
        snprintf(out, out_cap, "did you mean '%.*s'?", (int)best_len, best);
        return out;
    }
    return NULL;
}

// Builds a contextual help hint for common type mismatches (cast, catch, else).
static const char *build_type_mismatch_help(const SemaType *expected,
                                            const SemaType *actual,
                                            char *out, size_t out_cap) {
    if (expected == NULL || actual == NULL) {
        return NULL;
    }
    if (actual->kind == STYPE_FALLIBLE && expected->kind != STYPE_FALLIBLE) {
        snprintf(out, out_cap, "handle the fallible result with 'catch err { ... }'");
        return out;
    }
    if (actual->kind == STYPE_OPTIONAL && expected->kind != STYPE_OPTIONAL) {
        snprintf(out, out_cap, "unwrap the optional value with 'else <default>'");
        return out;
    }
    if (is_numeric(expected) && is_numeric(actual)) {
        char exp_s[64];
        sema_type_format(expected, exp_s, sizeof(exp_s));
        snprintf(out, out_cap, "Crux has no implicit conversions; use an explicit cast like '%s(...)'", exp_s);
        return out;
    }
    return NULL;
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

// Pops and frees the current lexical scope, warning on unused local variables.
static void pop_scope(Sema *s) {
    Scope *old = s->current_scope;
    if (old == NULL) {
        return;
    }
    if (!s->had_error) {
        for (size_t i = 0; i < old->count; i++) {
            VarSymbol *v = &old->vars[i];
            if (v->is_local && !v->used && !(v->length > 0 && v->name[0] == '_')) {
                char msg[256];
                snprintf(msg, sizeof(msg), "unused variable '%.*s'", (int)v->length, v->name);
                sema_warn(s, v->line, v->col, (int)v->length, msg,
                          "prefix the name with '_' to silence this warning");
            }
        }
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

// Looks up a variable across enclosing scopes and marks it as used.
static VarSymbol *find_var(Sema *s, const char *name, size_t len) {
    for (Scope *scope = s->current_scope; scope != NULL; scope = scope->parent) {
        for (size_t i = 0; i < scope->count; i++) {
            if (slice_eq(scope->vars[i].name, scope->vars[i].length, name, len)) {
                scope->vars[i].used = true;
                return &scope->vars[i];
            }
        }
    }
    return NULL;
}

// Declares a variable in the current scope (reports an error on redeclaration).
static VarSymbol *declare_var(Sema *s, Token name, SemaType *type, bool is_const) {
    if (find_var_in_current_scope(s, name.start, name.length) != NULL) {
        char buf[256];
        snprintf(buf, sizeof(buf), "variable '%.*s' is already declared in this scope",
                 (int)name.length, name.start);
        sema_error_help(s, name.line, name.col, (int)name.length, buf, NULL);
        return NULL;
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
    sym->line = name.line;
    sym->col = name.col;
    sym->used = false;
    sym->is_local = false;
    return sym;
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

// Cherche un `mixin` déclaré au niveau du fichier.
static MixinDecl *find_mixin(Sema *s, const char *name, size_t len) {
    for (size_t i = 0; i < s->mixin_count; i++) {
        if (slice_eq(s->mixins[i]->name.start, s->mixins[i]->name.length, name, len)) {
            return s->mixins[i];
        }
    }
    return NULL;
}

// Cherche un `type` utilisateur déclaré au niveau du fichier.
static TypeDecl *find_type(Sema *s, const char *name, size_t len) {
    for (size_t i = 0; i < s->type_count; i++) {
        if (slice_eq(s->types[i]->name.start, s->types[i]->name.length, name, len)) {
            return s->types[i];
        }
    }
    return NULL;
}

// Renvoie le `TypeDecl` parent direct de `td` (NULL s'il n'hérite de rien).
static TypeDecl *find_parent_type(Sema *s, const TypeDecl *td) {
    if (td == NULL || !td->has_parent) {
        return NULL;
    }
    return find_type(s, td->parent_name.start, td->parent_name.length);
}

// Indique si `child` hérite directement ou indirectement de `ancestor`.
static bool is_subtype_of(Sema *s, const TypeDecl *child, const TypeDecl *ancestor) {
    const TypeDecl *cur = find_parent_type(s, child);
    for (int depth = 0; cur != NULL && depth < 64; depth++) {
        if (cur == ancestor) {
            return true;
        }
        cur = find_parent_type(s, cur);
    }
    return false;
}

// Cherche un attribut dans `td` puis dans ses ancêtres. Écrit le propriétaire dans `out_owner`.
static FieldDecl *find_field_in_hierarchy(Sema *s, TypeDecl *td, const char *name, size_t len,
                                          TypeDecl **out_owner) {
    TypeDecl *cur = td;
    for (int depth = 0; cur != NULL && depth < 64; depth++) {
        for (size_t i = 0; i < cur->field_count; i++) {
            if (slice_eq(cur->fields[i].name.start, cur->fields[i].name.length, name, len)) {
                if (out_owner != NULL) {
                    *out_owner = cur;
                }
                return &cur->fields[i];
            }
        }
        cur = find_parent_type(s, cur);
    }
    return NULL;
}

// Cherche une méthode dans `td` puis dans ses ancêtres (override prioritaire).
static MethodDecl *find_method_in_hierarchy(Sema *s, TypeDecl *td, const char *name, size_t len,
                                            TypeDecl **out_owner) {
    TypeDecl *cur = td;
    for (int depth = 0; cur != NULL && depth < 64; depth++) {
        for (size_t i = 0; i < cur->method_count; i++) {
            if (slice_eq(cur->methods[i].op.name.start, cur->methods[i].op.name.length, name, len)) {
                if (out_owner != NULL) {
                    *out_owner = cur;
                }
                return &cur->methods[i];
            }
        }
        cur = find_parent_type(s, cur);
    }
    return NULL;
}

// Cherche une méthode d'extension (`extend`) sur un type primitif, String ou enum.
static MethodDecl *find_extend_method(Sema *s, const SemaType *obj_type, const char *name, size_t len) {
    if (obj_type == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < s->extend_count; i++) {
        const SemaType *et = s->extend_types[i];
        bool match = types_equal(et, obj_type) ||
                     (obj_type->kind == STYPE_INT_UNTYPED && et->kind == STYPE_I32) ||
                     (obj_type->kind == STYPE_FLOAT_UNTYPED && et->kind == STYPE_F64);
        if (!match) {
            continue;
        }
        ExtendDecl *ext = s->extends[i];
        for (size_t m = 0; m < ext->method_count; m++) {
            Token mn = ext->methods[m].op.name;
            if (slice_eq(mn.start, mn.length, name, len)) {
                return &ext->methods[m];
            }
        }
    }
    return NULL;
}

static SemaType *resolve_type(Sema *s, const TypeExpr *type);

// Vérifie si `td` (ou l'un de ses ancêtres) définit `+op String to_s()` (0 paramètre).
static bool type_has_public_to_s(Sema *s, TypeDecl *td) {
    if (td == NULL) {
        return false;
    }
    MethodDecl *m = find_method_in_hierarchy(s, td, "to_s", 4, NULL);
    if (m == NULL || !m->is_public || m->is_static || m->op.param_count != 0) {
        return false;
    }
    SemaType *ret = resolve_type(s, m->op.return_type);
    return ret != NULL && ret->kind == STYPE_STRING;
}

// Vérifie les méthodes natives d'introspection compile-time sur tout `type` :
// `type_name()`, `field_count()`, `fields()`, `methods()`. Renvoie NULL si ce n'en est pas une.
static SemaType *check_introspection_call(Sema *s, const Expr *call_expr, Token mname) {
    bool is_str_intro = slice_eq_cstr(mname.start, mname.length, "type_name") ||
                        slice_eq_cstr(mname.start, mname.length, "fields") ||
                        slice_eq_cstr(mname.start, mname.length, "methods");
    bool is_u64_intro = slice_eq_cstr(mname.start, mname.length, "field_count");
    if (!is_str_intro && !is_u64_intro) {
        return NULL;
    }
    if (call_expr->as.call.arg_count != 0) {
        char buf[256];
        snprintf(buf, sizeof(buf), "la méthode d'introspection '%.*s()' ne prend aucun argument",
                 (int)mname.length, mname.start);
        sema_error(s, call_expr->line, call_expr->col, buf);
    }
    return make_simple_type(s->arena, is_str_intro ? STYPE_STRING : STYPE_U64);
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
        TypeDecl *td = find_type(s, name.start, name.length);
        if (td != NULL) {
            return make_struct_type(s->arena, td->name.start, td->name.length);
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "type inconnu '%.*s'", (int)name.length, name.start);
        sema_error(s, type->line, type->col, buf);
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    if (type->kind == TYPE_GENERIC) {
        Token gname = type->as.generic.name;
        bool is_list = slice_eq_cstr(gname.start, gname.length, "List");
        bool is_stack = slice_eq_cstr(gname.start, gname.length, "Stack");
        bool is_queue = slice_eq_cstr(gname.start, gname.length, "Queue");
        if ((is_list || is_stack || is_queue) && type->as.generic.arg_count == 1) {
            SemaType *inner = resolve_type(s, type->as.generic.type_args[0]);
            if (inner->kind == STYPE_VOID) {
                sema_error(s, type->line, type->col, "une collection ne peut pas contenir 'void'");
                return make_simple_type(s->arena, STYPE_ERROR);
            }
            SemaTypeKind ck = is_list ? STYPE_LIST : (is_stack ? STYPE_STACK : STYPE_QUEUE);
            return make_wrapped_type(s->arena, ck, inner);
        }
        if (slice_eq_cstr(gname.start, gname.length, "Dict") && type->as.generic.arg_count == 2) {
            SemaType *ktype = resolve_type(s, type->as.generic.type_args[0]);
            SemaType *vtype = resolve_type(s, type->as.generic.type_args[1]);
            if (!is_error_type(ktype) && !is_hashable_type(ktype)) {
                sema_error(s, type->line, type->col,
                           "la clé d'un Dict<K, V> doit être un entier, char, bool, String ou enum");
                return make_simple_type(s->arena, STYPE_ERROR);
            }
            if (vtype->kind == STYPE_VOID) {
                sema_error(s, type->line, type->col, "la valeur d'un Dict<K, V> ne peut pas être 'void'");
                return make_simple_type(s->arena, STYPE_ERROR);
            }
            return make_dict_type(s->arena, ktype, vtype);
        }
        if (slice_eq_cstr(gname.start, gname.length, "Set") && type->as.generic.arg_count == 1) {
            SemaType *ttype = resolve_type(s, type->as.generic.type_args[0]);
            if (!is_error_type(ttype) && !is_hashable_type(ttype)) {
                sema_error(s, type->line, type->col,
                           "l'élément d'un Set<T> doit être un entier, char, bool, String ou enum");
                return make_simple_type(s->arena, STYPE_ERROR);
            }
            return make_wrapped_type(s->arena, STYPE_SET, ttype);
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "type générique '%.*s' non supporté ou nombre d'arguments invalide",
                 (int)gname.length, gname.start);
        sema_error(s, type->line, type->col, buf);
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    sema_error(s, type->line, type->col, "modificateurs '?' et '!' prévus dans les prochaines briques de la Phase 2");
    return make_simple_type(s->arena, STYPE_ERROR);
}

// =========================================================================
// Vérification des Expressions (et annotation de `expr->resolved_type`)
// =========================================================================

static SemaType *check_expr(Sema *s, Expr *expr);

// Renvoie le nombre de paramètres obligatoires (sans valeur par défaut).
static size_t count_required_params(const Param *params, size_t count) {
    size_t req = 0;
    for (size_t i = 0; i < count; i++) {
        if (params[i].default_value == NULL) {
            req++;
        }
    }
    return req;
}

// Vérifie le typage des expressions par défaut d'une liste de paramètres.
// Évaluées sans `self` ni portée locale (car injectées sur le site d'appel).
static void check_param_defaults(Sema *s, const Param *params, size_t count) {
    TypeDecl *saved_type = s->current_type;
    SemaType *saved_ext = s->current_ext_self;
    s->current_type = NULL;
    s->current_ext_self = NULL;
    for (size_t i = 0; i < count; i++) {
        if (params[i].default_value == NULL) {
            continue;
        }
        SemaType *pt = resolve_type(s, params[i].type);
        SemaType *dt = check_expr(s, params[i].default_value);
        if (!types_compatible(s, pt, dt)) {
            char p_s[64], d_s[64], buf[256];
            sema_type_format(pt, p_s, sizeof(p_s));
            sema_type_format(dt, d_s, sizeof(d_s));
            snprintf(buf, sizeof(buf),
                     "valeur par défaut incompatible pour le paramètre '%.*s' : '%s' attendu, '%s' trouvé",
                     (int)params[i].name.length, params[i].name.start, p_s, d_s);
            sema_error(s, params[i].default_value->line, params[i].default_value->col, buf);
        }
    }
    s->current_type = saved_type;
    s->current_ext_self = saved_ext;
}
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

// Vérifie un appel de fonction, de méthode (`obj.m(...)`) ou de constructeur (`Player(...)`).
static SemaType *check_call_expr(Sema *s, Expr *expr) {
    Expr *callee = expr->as.call.callee;

    // 1. Appel de méthode : `Type.static_m(...)`, `obj.m(...)` ou introspection
    if (callee != NULL && callee->kind == EXPR_MEMBER) {
        Expr *obj = callee->as.member.object;
        Token mname = callee->as.member.member;

        // 1a. Module natif `fs` (`fs.read`, `fs.write`, `fs.exists`)
        if (obj != NULL && obj->kind == EXPR_IDENT) {
            Token obj_tok = obj->as.literal.token;
            if (slice_eq_cstr(obj_tok.start, obj_tok.length, "fs") &&
                find_var(s, obj_tok.start, obj_tok.length) == NULL) {
                if (slice_eq_cstr(mname.start, mname.length, "read")) {
                    if (expr->as.call.arg_count != 1) {
                        sema_error(s, expr->line, expr->col, "fs.read() attend 1 argument (String path)");
                    } else {
                        SemaType *pt = check_expr(s, expr->as.call.args[0]);
                        if (!is_error_type(pt) && pt->kind != STYPE_STRING) {
                            sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                       "fs.read() attend un chemin String");
                        }
                    }
                    return make_wrapped_type(s->arena, STYPE_FALLIBLE,
                                             make_simple_type(s->arena, STYPE_STRING));
                }
                if (slice_eq_cstr(mname.start, mname.length, "write")) {
                    if (expr->as.call.arg_count != 2) {
                        sema_error(s, expr->line, expr->col, "fs.write() attend 2 arguments (path, content)");
                    } else {
                        SemaType *pt = check_expr(s, expr->as.call.args[0]);
                        SemaType *ct = check_expr(s, expr->as.call.args[1]);
                        if (!is_error_type(pt) && pt->kind != STYPE_STRING) {
                            sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                       "fs.write() attend un chemin String");
                        }
                        if (!is_error_type(ct) && ct->kind != STYPE_STRING) {
                            sema_error(s, expr->as.call.args[1]->line, expr->as.call.args[1]->col,
                                       "fs.write() attend un contenu String");
                        }
                    }
                    return make_wrapped_type(s->arena, STYPE_FALLIBLE,
                                             make_simple_type(s->arena, STYPE_VOID));
                }
                if (slice_eq_cstr(mname.start, mname.length, "exists")) {
                    if (expr->as.call.arg_count != 1) {
                        sema_error(s, expr->line, expr->col, "fs.exists() attend 1 argument (String path)");
                    } else {
                        SemaType *pt = check_expr(s, expr->as.call.args[0]);
                        if (!is_error_type(pt) && pt->kind != STYPE_STRING) {
                            sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                       "fs.exists() attend un chemin String");
                        }
                    }
                    return make_simple_type(s->arena, STYPE_BOOL);
                }
                char buf[256];
                snprintf(buf, sizeof(buf), "fonction 'fs.%.*s' inconnue", (int)mname.length, mname.start);
                sema_error(s, mname.line, mname.col, buf);
                return make_simple_type(s->arena, STYPE_ERROR);
            }
        }

        // 1b. Appel sur un nom de type : `Player.guest()` ou `Player.type_name()`
        if (obj != NULL && obj->kind == EXPR_IDENT) {
            Token obj_tok = obj->as.literal.token;
            if (find_var(s, obj_tok.start, obj_tok.length) == NULL) {
                TypeDecl *static_td = find_type(s, obj_tok.start, obj_tok.length);
                if (static_td != NULL) {
                    obj->resolved_type = make_struct_type(s->arena, static_td->name.start,
                                                          static_td->name.length);
                    SemaType *intro = check_introspection_call(s, expr, mname);
                    if (intro != NULL) {
                        return intro;
                    }
                    TypeDecl *owner = NULL;
                    MethodDecl *m = find_method_in_hierarchy(s, static_td, mname.start, mname.length, &owner);
                    if (m == NULL) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "méthode '%.*s' inconnue sur le type '%.*s'",
                                 (int)mname.length, mname.start,
                                 (int)static_td->name.length, static_td->name.start);
                        sema_error(s, mname.line, mname.col, buf);
                        return make_simple_type(s->arena, STYPE_ERROR);
                    }
                    if (!m->is_static) {
                        char buf[256];
                        snprintf(buf, sizeof(buf),
                                 "la méthode '%.*s' de '%.*s' n'est pas static (appelez-la sur une instance)",
                                 (int)mname.length, mname.start,
                                 (int)static_td->name.length, static_td->name.start);
                        sema_error(s, mname.line, mname.col, buf);
                        return make_simple_type(s->arena, STYPE_ERROR);
                    }
                    if (!m->is_public && s->current_type != owner) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "la méthode static '%.*s' de '%.*s' est privée",
                                 (int)mname.length, mname.start,
                                 (int)owner->name.length, owner->name.start);
                        sema_error(s, mname.line, mname.col, buf);
                    }
                    size_t min_args = count_required_params(m->op.params, m->op.param_count);
                    if (expr->as.call.arg_count < min_args || expr->as.call.arg_count > m->op.param_count) {
                        char buf[256];
                        if (min_args == m->op.param_count) {
                            snprintf(buf, sizeof(buf),
                                     "méthode '%.*s.%.*s' attend %zu argument(s), mais %zu fourni(s)",
                                     (int)static_td->name.length, static_td->name.start,
                                     (int)mname.length, mname.start,
                                     m->op.param_count, expr->as.call.arg_count);
                        } else {
                            snprintf(buf, sizeof(buf),
                                     "méthode '%.*s.%.*s' attend entre %zu et %zu argument(s), mais %zu fourni(s)",
                                     (int)static_td->name.length, static_td->name.start,
                                     (int)mname.length, mname.start,
                                     min_args, m->op.param_count, expr->as.call.arg_count);
                        }
                        sema_error(s, expr->line, expr->col, buf);
                        return resolve_type(s, m->op.return_type);
                    }
                    for (size_t i = 0; i < expr->as.call.arg_count; i++) {
                        SemaType *arg_t = check_expr(s, expr->as.call.args[i]);
                        SemaType *param_t = resolve_type(s, m->op.params[i].type);
                        if (!types_compatible(s, param_t, arg_t)) {
                            char exp_s[64], got_s[64], buf[512];
                            sema_type_format(param_t, exp_s, sizeof(exp_s));
                            sema_type_format(arg_t, got_s, sizeof(got_s));
                            snprintf(buf, sizeof(buf),
                                     "argument %zu de '%.*s' invalide : '%s' attendu, mais '%s' fourni",
                                     i + 1, (int)mname.length, mname.start, exp_s, got_s);
                            sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
                        }
                    }
                    return resolve_type(s, m->op.return_type);
                }
            }
        }

        // 1b. Appel sur une instance : `obj.methode(args...)` (fonctionne sur T et *T / self)
        SemaType *obj_type = check_expr(s, obj);
        if (is_error_type(obj_type)) {
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        const SemaType *st = (obj_type->kind == STYPE_POINTER) ? obj_type->inner : obj_type;
        // Méthodes natives sur List<T>, Stack<T>, Queue<T>
        if (st != NULL && (st->kind == STYPE_LIST || st->kind == STYPE_STACK || st->kind == STYPE_QUEUE)) {
            if (slice_eq_cstr(mname.start, mname.length, "push")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "push() attend exactement 1 argument");
                } else {
                    SemaType *arg_t = check_expr(s, expr->as.call.args[0]);
                    if (!types_compatible(s, st->inner, arg_t)) {
                        char exp_s[64], got_s[64], buf[256];
                        sema_type_format(st->inner, exp_s, sizeof(exp_s));
                        sema_type_format(arg_t, got_s, sizeof(got_s));
                        snprintf(buf, sizeof(buf),
                                 "push() attend '%s', mais '%s' fourni", exp_s, got_s);
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col, buf);
                    }
                }
                return make_simple_type(s->arena, STYPE_VOID);
            }
            if (slice_eq_cstr(mname.start, mname.length, "pop") ||
                slice_eq_cstr(mname.start, mname.length, "peek")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "pop()/peek() ne prend aucun argument");
                }
                return make_wrapped_type(s->arena, STYPE_OPTIONAL, st->inner);
            }
            if (slice_eq_cstr(mname.start, mname.length, "clear")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "clear() ne prend aucun argument");
                }
                return make_simple_type(s->arena, STYPE_VOID);
            }
            if (slice_eq_cstr(mname.start, mname.length, "is_empty")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "is_empty() ne prend aucun argument");
                }
                return make_simple_type(s->arena, STYPE_BOOL);
            }
            if (st->kind == STYPE_LIST && slice_eq_cstr(mname.start, mname.length, "reserve")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "List.reserve() attend exactement 1 argument entier");
                } else {
                    SemaType *at = check_expr(s, expr->as.call.args[0]);
                    if (!is_error_type(at) && !is_concrete_int(at) && at->kind != STYPE_INT_UNTYPED) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "List.reserve() attend une capacité entière");
                    }
                }
                return make_simple_type(s->arena, STYPE_VOID);
            }
            char buf[256];
            snprintf(buf, sizeof(buf), "méthode '%.*s' inconnue sur cette collection",
                     (int)mname.length, mname.start);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }

        // Méthodes natives sur Dict<K, V>
        if (st != NULL && st->kind == STYPE_DICT) {
            if (slice_eq_cstr(mname.start, mname.length, "set")) {
                if (expr->as.call.arg_count != 2) {
                    sema_error(s, expr->line, expr->col, "Dict.set() attend exactement 2 arguments (clé, valeur)");
                } else {
                    SemaType *kt = check_expr(s, expr->as.call.args[0]);
                    SemaType *vt = check_expr(s, expr->as.call.args[1]);
                    if (!types_compatible(s, st->inner, kt)) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "type de clé incompatible pour Dict.set()");
                    }
                    if (!types_compatible(s, st->value_type, vt)) {
                        sema_error(s, expr->as.call.args[1]->line, expr->as.call.args[1]->col,
                                   "type de valeur incompatible pour Dict.set()");
                    }
                }
                return make_simple_type(s->arena, STYPE_VOID);
            }
            if (slice_eq_cstr(mname.start, mname.length, "get")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "Dict.get() attend exactement 1 argument (clé)");
                } else {
                    SemaType *kt = check_expr(s, expr->as.call.args[0]);
                    if (!types_compatible(s, st->inner, kt)) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "type de clé incompatible pour Dict.get()");
                    }
                }
                return make_wrapped_type(s->arena, STYPE_OPTIONAL, st->value_type);
            }
            if (slice_eq_cstr(mname.start, mname.length, "has") ||
                slice_eq_cstr(mname.start, mname.length, "remove")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "Dict.has()/remove() attend exactement 1 argument (clé)");
                } else {
                    SemaType *kt = check_expr(s, expr->as.call.args[0]);
                    if (!types_compatible(s, st->inner, kt)) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "type de clé incompatible pour Dict.has()/remove()");
                    }
                }
                return make_simple_type(s->arena, STYPE_BOOL);
            }
            if (slice_eq_cstr(mname.start, mname.length, "clear")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "clear() ne prend aucun argument");
                }
                return make_simple_type(s->arena, STYPE_VOID);
            }
            if (slice_eq_cstr(mname.start, mname.length, "is_empty")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "is_empty() ne prend aucun argument");
                }
                return make_simple_type(s->arena, STYPE_BOOL);
            }
            char buf[256];
            snprintf(buf, sizeof(buf), "méthode '%.*s' inconnue sur Dict", (int)mname.length, mname.start);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }

        // Méthodes natives sur Set<T>
        if (st != NULL && st->kind == STYPE_SET) {
            if (slice_eq_cstr(mname.start, mname.length, "add") ||
                slice_eq_cstr(mname.start, mname.length, "has") ||
                slice_eq_cstr(mname.start, mname.length, "remove")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "Set.add()/has()/remove() attend exactement 1 argument");
                } else {
                    SemaType *vt = check_expr(s, expr->as.call.args[0]);
                    if (!types_compatible(s, st->inner, vt)) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "type d'élément incompatible pour Set");
                    }
                }
                return make_simple_type(s->arena, STYPE_BOOL);
            }
            if (slice_eq_cstr(mname.start, mname.length, "clear")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "clear() ne prend aucun argument");
                }
                return make_simple_type(s->arena, STYPE_VOID);
            }
            if (slice_eq_cstr(mname.start, mname.length, "is_empty")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "is_empty() ne prend aucun argument");
                }
                return make_simple_type(s->arena, STYPE_BOOL);
            }
            char buf[256];
            snprintf(buf, sizeof(buf), "méthode '%.*s' inconnue sur Set", (int)mname.length, mname.start);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }

        // Méthodes natives sur String (disponibles sans import)
        if (st != NULL && st->kind == STYPE_STRING) {
            if (slice_eq_cstr(mname.start, mname.length, "is_empty")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "String.is_empty() ne prend aucun argument");
                }
                return make_simple_type(s->arena, STYPE_BOOL);
            }
            if (slice_eq_cstr(mname.start, mname.length, "contains") ||
                slice_eq_cstr(mname.start, mname.length, "starts_with") ||
                slice_eq_cstr(mname.start, mname.length, "ends_with")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col,
                               "String.contains()/starts_with()/ends_with() attend exactement 1 argument String");
                } else {
                    SemaType *at = check_expr(s, expr->as.call.args[0]);
                    if (!is_error_type(at) && at->kind != STYPE_STRING) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "argument de type String attendu");
                    }
                }
                return make_simple_type(s->arena, STYPE_BOOL);
            }
            if (slice_eq_cstr(mname.start, mname.length, "trim")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "String.trim() ne prend aucun argument");
                }
                return make_simple_type(s->arena, STYPE_STRING);
            }
            if (slice_eq_cstr(mname.start, mname.length, "split")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "String.split() attend exactement 1 argument String");
                } else {
                    SemaType *at = check_expr(s, expr->as.call.args[0]);
                    if (!is_error_type(at) && at->kind != STYPE_STRING) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "séparateur de type String attendu pour String.split()");
                    }
                }
                return make_wrapped_type(s->arena, STYPE_LIST, make_simple_type(s->arena, STYPE_STRING));
            }
            if (slice_eq_cstr(mname.start, mname.length, "parse_i32")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "String.parse_i32() ne prend aucun argument");
                }
                return make_wrapped_type(s->arena, STYPE_FALLIBLE, make_simple_type(s->arena, STYPE_I32));
            }
            if (slice_eq_cstr(mname.start, mname.length, "parse_f64")) {
                if (expr->as.call.arg_count != 0) {
                    sema_error(s, expr->line, expr->col, "String.parse_f64() ne prend aucun argument");
                }
                return make_wrapped_type(s->arena, STYPE_FALLIBLE, make_simple_type(s->arena, STYPE_F64));
            }
        }

        if (st == NULL || st->kind != STYPE_STRUCT) {
            // Vérifie s'il existe une méthode d'extension (`extend i32`, `extend String`, etc.)
            MethodDecl *em = find_extend_method(s, obj_type, mname.start, mname.length);
            if (em != NULL) {
                size_t min_args = count_required_params(em->op.params, em->op.param_count);
                if (expr->as.call.arg_count < min_args || expr->as.call.arg_count > em->op.param_count) {
                    char buf[256];
                    if (min_args == em->op.param_count) {
                        snprintf(buf, sizeof(buf),
                                 "méthode d'extension '%.*s' attend %zu argument(s), mais %zu fourni(s)",
                                 (int)mname.length, mname.start,
                                 em->op.param_count, expr->as.call.arg_count);
                    } else {
                        snprintf(buf, sizeof(buf),
                                 "méthode d'extension '%.*s' attend entre %zu et %zu argument(s), mais %zu fourni(s)",
                                 (int)mname.length, mname.start,
                                 min_args, em->op.param_count, expr->as.call.arg_count);
                    }
                    sema_error(s, expr->line, expr->col, buf);
                    return resolve_type(s, em->op.return_type);
                }
                for (size_t i = 0; i < expr->as.call.arg_count; i++) {
                    SemaType *arg_t = check_expr(s, expr->as.call.args[i]);
                    SemaType *param_t = resolve_type(s, em->op.params[i].type);
                    if (!types_compatible(s, param_t, arg_t)) {
                        char exp_s[64], got_s[64], buf[512];
                        sema_type_format(param_t, exp_s, sizeof(exp_s));
                        sema_type_format(arg_t, got_s, sizeof(got_s));
                        snprintf(buf, sizeof(buf),
                                 "argument %zu de '%.*s' invalide : '%s' attendu, mais '%s' fourni",
                                 i + 1, (int)mname.length, mname.start, exp_s, got_s);
                        sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
                    }
                }
                return resolve_type(s, em->op.return_type);
            }
            sema_error(s, callee->line, callee->col,
                       "appel de méthode inconnu sur ce type");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        TypeDecl *td = find_type(s, st->name, st->name_len);
        TypeDecl *owner = NULL;
        MethodDecl *m = (td != NULL) ? find_method_in_hierarchy(s, td, mname.start, mname.length, &owner) : NULL;
        if (m == NULL) {
            SemaType *intro = check_introspection_call(s, expr, mname);
            if (intro != NULL) {
                return intro;
            }
            char buf[256];
            snprintf(buf, sizeof(buf), "méthode '%.*s' inconnue sur le type '%.*s'",
                     (int)mname.length, mname.start, (int)st->name_len, st->name);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        if (m->is_static) {
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "la méthode '%.*s' est static : appelez-la via '%.*s.%.*s(...)'",
                     (int)mname.length, mname.start,
                     (int)owner->name.length, owner->name.start,
                     (int)mname.length, mname.start);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        if (!m->is_public && s->current_type != owner) {
            char buf[256];
            snprintf(buf, sizeof(buf), "la méthode '%.*s' de '%.*s' est privée",
                     (int)mname.length, mname.start, (int)owner->name.length, owner->name.start);
            sema_error(s, mname.line, mname.col, buf);
        }
        size_t min_args = count_required_params(m->op.params, m->op.param_count);
        if (expr->as.call.arg_count < min_args || expr->as.call.arg_count > m->op.param_count) {
            char buf[256];
            if (min_args == m->op.param_count) {
                snprintf(buf, sizeof(buf),
                         "méthode '%.*s.%.*s' attend %zu argument(s), mais %zu fourni(s)",
                         (int)td->name.length, td->name.start,
                         (int)mname.length, mname.start,
                         m->op.param_count, expr->as.call.arg_count);
            } else {
                snprintf(buf, sizeof(buf),
                         "méthode '%.*s.%.*s' attend entre %zu et %zu argument(s), mais %zu fourni(s)",
                         (int)td->name.length, td->name.start,
                         (int)mname.length, mname.start,
                         min_args, m->op.param_count, expr->as.call.arg_count);
            }
            sema_error(s, expr->line, expr->col, buf);
            return resolve_type(s, m->op.return_type);
        }
        for (size_t i = 0; i < expr->as.call.arg_count; i++) {
            SemaType *arg_t = check_expr(s, expr->as.call.args[i]);
            SemaType *param_t = resolve_type(s, m->op.params[i].type);
            if (!types_compatible(s, param_t, arg_t)) {
                char exp_s[64], got_s[64], buf[512];
                sema_type_format(param_t, exp_s, sizeof(exp_s));
                sema_type_format(arg_t, got_s, sizeof(got_s));
                snprintf(buf, sizeof(buf),
                         "argument %zu de '%.*s' invalide : '%s' attendu, mais '%s' fourni",
                         i + 1, (int)mname.length, mname.start, exp_s, got_s);
                sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
            }
        }
        return resolve_type(s, m->op.return_type);
    }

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
            bool ok_to_s = false;
            if (arg_type->kind == STYPE_STRUCT) {
                ok_to_s = type_has_public_to_s(s, find_type(s, arg_type->name, arg_type->name_len));
            }
            if (!ok_to_s) {
                sema_error(s, arg->line, arg->col,
                           "print() attend une String ou un type avec '+op String to_s()'");
            }
        } else if (arg->kind == EXPR_STRING) {
            check_print_interpolation(s, arg->as.literal.token);
        }
        return make_simple_type(s->arena, STYPE_VOID);
    }

    // Fonction native `input()` : lit une ligne sur stdin -> `!String`
    if (slice_eq_cstr(name.start, name.length, "input")) {
        if (expr->as.call.arg_count != 0) {
            sema_error(s, expr->line, expr->col, "input() ne prend aucun argument");
        }
        return make_wrapped_type(s->arena, STYPE_FALLIBLE,
                                 make_simple_type(s->arena, STYPE_STRING));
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

    // Constructeur d'un `type` : `Player(args...)`
    TypeDecl *td = find_type(s, name.start, name.length);
    if (td != NULL) {
        size_t max_params = (td->ctor != NULL) ? td->ctor->param_count : 0;
        size_t min_params = (td->ctor != NULL)
            ? count_required_params(td->ctor->params, td->ctor->param_count) : 0;
        if (expr->as.call.arg_count < min_params || expr->as.call.arg_count > max_params) {
            char buf[256];
            if (min_params == max_params) {
                snprintf(buf, sizeof(buf),
                         "constructeur '%.*s' attend %zu argument(s), mais %zu fourni(s)",
                         (int)name.length, name.start, max_params, expr->as.call.arg_count);
            } else {
                snprintf(buf, sizeof(buf),
                         "constructeur '%.*s' attend entre %zu et %zu argument(s), mais %zu fourni(s)",
                         (int)name.length, name.start, min_params, max_params, expr->as.call.arg_count);
            }
            sema_error(s, expr->line, expr->col, buf);
            return make_struct_type(s->arena, td->name.start, td->name.length);
        }
        for (size_t i = 0; i < expr->as.call.arg_count; i++) {
            SemaType *arg_t = check_expr(s, expr->as.call.args[i]);
            SemaType *param_t = resolve_type(s, td->ctor->params[i].type);
            if (!types_compatible(s, param_t, arg_t)) {
                char exp_s[64], got_s[64], buf[512];
                sema_type_format(param_t, exp_s, sizeof(exp_s));
                sema_type_format(arg_t, got_s, sizeof(got_s));
                snprintf(buf, sizeof(buf),
                         "argument %zu du constructeur '%.*s' invalide : '%s' attendu, mais '%s' fourni",
                         i + 1, (int)name.length, name.start, exp_s, got_s);
                sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
            }
        }
        return make_struct_type(s->arena, td->name.start, td->name.length);
    }

    // Fonction `op` définie dans le fichier
    OpSymbol *op = find_op(s, name.start, name.length);
    if (op == NULL) {
        char buf[256], hint_buf[128];
        snprintf(buf, sizeof(buf), "undefined function '%.*s'",
                 (int)name.length, name.start);
        const char *hint = suggest_op(s, name.start, name.length, hint_buf, sizeof(hint_buf));
        sema_error_help(s, name.line, name.col, (int)name.length, buf, hint);
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    if (expr->as.call.arg_count < op->min_param_count || expr->as.call.arg_count > op->param_count) {
        char buf[256];
        if (op->min_param_count == op->param_count) {
            snprintf(buf, sizeof(buf),
                     "fonction '%.*s' attend %zu argument(s), mais %zu fourni(s)",
                     (int)name.length, name.start, op->param_count, expr->as.call.arg_count);
        } else {
            snprintf(buf, sizeof(buf),
                     "fonction '%.*s' attend entre %zu et %zu argument(s), mais %zu fourni(s)",
                     (int)name.length, name.start, op->min_param_count, op->param_count,
                     expr->as.call.arg_count);
        }
        sema_error(s, expr->line, expr->col, buf);
        return op->return_type;
    }

    for (size_t i = 0; i < expr->as.call.arg_count; i++) {
        Expr *arg = expr->as.call.args[i];
        SemaType *actual = check_expr(s, arg);
        SemaType *expected = op->param_types[i];
        if (!types_compatible(s, expected, actual)) {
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
        char l_s[64], r_s[64], buf[512], hint_buf[160];
        sema_type_format(left, l_s, sizeof(l_s));
        sema_type_format(right, r_s, sizeof(r_s));
        snprintf(buf, sizeof(buf),
                 "mismatched types '%s' and '%s' in binary expression", l_s, r_s);
        const char *hint = build_type_mismatch_help(left, right, hint_buf, sizeof(hint_buf));
        sema_error_help(s, expr->line, expr->col, 1, buf, hint);
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    if (op == TOKEN_EQ_EQ || op == TOKEN_BANG_EQ) {
        if (common->kind == STYPE_STRUCT) {
            TypeDecl *td = find_type(s, common->name, common->name_len);
            bool ok = false;
            for (TypeDecl *cur = td; cur != NULL; cur = find_parent_type(s, cur)) {
                if (cur->is_equatable || cur->is_comparable) {
                    ok = true;
                    break;
                }
            }
            if (!ok) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                         "le type '%.*s' doit inclure 'use Equatable' ou 'use Comparable' pour utiliser == / !=",
                         (int)common->name_len, common->name);
                sema_error(s, expr->line, expr->col, buf);
                return make_simple_type(s->arena, STYPE_ERROR);
            }
        }
        return make_simple_type(s->arena, STYPE_BOOL);
    }

    if (op == TOKEN_LT || op == TOKEN_LT_EQ || op == TOKEN_GT || op == TOKEN_GT_EQ) {
        if (common->kind == STYPE_STRUCT) {
            TypeDecl *td = find_type(s, common->name, common->name_len);
            bool ok = false;
            for (TypeDecl *cur = td; cur != NULL; cur = find_parent_type(s, cur)) {
                if (cur->is_comparable) {
                    ok = true;
                    break;
                }
            }
            if (!ok) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                         "le type '%.*s' doit inclure 'use Comparable' pour utiliser les opérateurs d'ordre",
                         (int)common->name_len, common->name);
                sema_error(s, expr->line, expr->col, buf);
                return make_simple_type(s->arena, STYPE_ERROR);
            }
            return make_simple_type(s->arena, STYPE_BOOL);
        }
        if (!is_numeric(common)) {
            sema_error(s, expr->line, expr->col,
                       "comparaison autorisée uniquement sur des types numériques ou Comparable");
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

        case EXPR_SELF:
            if (s->current_ext_self != NULL && !s->in_static_method) {
                result = s->current_ext_self;
            } else if (s->current_type == NULL || s->in_static_method) {
                sema_error(s, expr->line, expr->col,
                           "'self' ne peut être utilisé que dans une méthode d'instance, un constructeur ou 'extend'");
            } else {
                SemaType *st = make_struct_type(s->arena, s->current_type->name.start,
                                                s->current_type->name.length);
                result = make_wrapped_type(s->arena, STYPE_POINTER, st);
            }
            break;

        case EXPR_IDENT: {
            Token tok = expr->as.literal.token;
            VarSymbol *var = find_var(s, tok.start, tok.length);
            if (var == NULL) {
                char buf[256], hint_buf[128];
                snprintf(buf, sizeof(buf), "undefined variable '%.*s'",
                         (int)tok.length, tok.start);
                const char *hint = suggest_var(s, tok.start, tok.length, hint_buf, sizeof(hint_buf));
                sema_error_help(s, tok.line, tok.col, (int)tok.length, buf, hint);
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
                    char buf[256], hint_buf[128];
                    snprintf(buf, sizeof(buf), "undefined variable '%.*s'",
                             (int)tok.length, tok.start);
                    const char *hint = suggest_var(s, tok.start, tok.length, hint_buf, sizeof(hint_buf));
                    sema_error_help(s, tok.line, tok.col, (int)tok.length, buf, hint);
                    break;
                }
                if (var->is_const) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "cannot take mutable pointer '&%.*s' to a 'const' variable",
                             (int)tok.length, tok.start);
                    sema_error_help(s, expr->line, expr->col, (int)tok.length + 1, buf,
                                    "declare the variable with 'var' instead of 'const'");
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
            if (!types_compatible(s, opt_type->inner, fb_type)) {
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
                // Attribut static de classe : `Player.MAX_HP` / `Player.count`
                if (find_var(s, obj_tok.start, obj_tok.length) == NULL) {
                    TypeDecl *static_td = find_type(s, obj_tok.start, obj_tok.length);
                    if (static_td != NULL) {
                        obj->resolved_type = make_struct_type(s->arena, static_td->name.start,
                                                              static_td->name.length);
                        TypeDecl *owner = NULL;
                        FieldDecl *f = find_field_in_hierarchy(s, static_td, mem.start, mem.length, &owner);
                        if (f == NULL) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "attribut '%.*s' inconnu dans le type '%.*s'",
                                     (int)mem.length, mem.start,
                                     (int)static_td->name.length, static_td->name.start);
                            sema_error(s, mem.line, mem.col, buf);
                            break;
                        }
                        if (!f->is_static) {
                            char buf[256];
                            snprintf(buf, sizeof(buf),
                                     "l'attribut '%.*s' de '%.*s' n'est pas static",
                                     (int)mem.length, mem.start,
                                     (int)static_td->name.length, static_td->name.start);
                            sema_error(s, mem.line, mem.col, buf);
                            break;
                        }
                        if (!f->is_public && s->current_type != owner) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "l'attribut static '%.*s' de '%.*s' est privé",
                                     (int)mem.length, mem.start,
                                     (int)owner->name.length, owner->name.start);
                            sema_error(s, mem.line, mem.col, buf);
                            break;
                        }
                        result = resolve_type(s, f->type);
                        break;
                    }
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
                if (slice_eq_cstr(mem.start, mem.length, "cstr")) {
                    result = make_wrapped_type(s->arena, STYPE_POINTER,
                                               make_simple_type(s->arena, STYPE_U8));
                    break;
                }
                char buf[256];
                snprintf(buf, sizeof(buf), "propriété '%.*s' inconnue sur String",
                         (int)mem.length, mem.start);
                sema_error(s, mem.line, mem.col, buf);
                break;
            }
            const SemaType *st = (obj_type->kind == STYPE_POINTER) ? obj_type->inner : obj_type;
            if (st != NULL && (st->kind == STYPE_LIST || st->kind == STYPE_STACK ||
                               st->kind == STYPE_QUEUE || st->kind == STYPE_DICT || st->kind == STYPE_SET)) {
                if (slice_eq_cstr(mem.start, mem.length, "len")) {
                    result = make_simple_type(s->arena, STYPE_U64);
                    break;
                }
                char buf[256];
                snprintf(buf, sizeof(buf), "propriété '%.*s' inconnue sur cette collection",
                         (int)mem.length, mem.start);
                sema_error(s, mem.line, mem.col, buf);
                break;
            }
            if (st != NULL && st->kind == STYPE_STRUCT) {
                TypeDecl *td = find_type(s, st->name, st->name_len);
                TypeDecl *owner = NULL;
                FieldDecl *f = (td != NULL) ? find_field_in_hierarchy(s, td, mem.start, mem.length, &owner) : NULL;
                if (f == NULL) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "attribut '%.*s' inconnu dans le type '%.*s'",
                             (int)mem.length, mem.start, (int)st->name_len, st->name);
                    sema_error(s, mem.line, mem.col, buf);
                    break;
                }
                if (f->is_static) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "l'attribut '%.*s' est static : accédez-y via '%.*s.%.*s'",
                             (int)mem.length, mem.start,
                             (int)owner->name.length, owner->name.start,
                             (int)mem.length, mem.start);
                    sema_error(s, mem.line, mem.col, buf);
                    break;
                }
                if (!f->is_public && s->current_type != owner) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "l'attribut '%.*s' de '%.*s' est privé",
                             (int)mem.length, mem.start, (int)owner->name.length, owner->name.start);
                    sema_error(s, mem.line, mem.col, buf);
                    break;
                }
                result = resolve_type(s, f->type);
                break;
            }
            sema_error(s, expr->line, expr->col,
                       "accès membre '.' non supporté sur ce type");
            break;
        }

        case EXPR_INDEX: {
            SemaType *tt = check_expr(s, expr->as.index_expr.target);
            SemaType *it = check_expr(s, expr->as.index_expr.index);
            if (is_error_type(tt) || is_error_type(it)) {
                break;
            }
            const SemaType *col = (tt->kind == STYPE_POINTER) ? tt->inner : tt;
            if (col == NULL || col->kind != STYPE_LIST) {
                sema_error(s, expr->line, expr->col, "l'indexation '[i]' est uniquement supportée sur List<T>");
                break;
            }
            if (!is_concrete_int(it) && it->kind != STYPE_INT_UNTYPED) {
                sema_error(s, expr->as.index_expr.index->line, expr->as.index_expr.index->col,
                           "l'index d'une List<T> doit être un entier");
                break;
            }
            result = col->inner;
            break;
        }

        case EXPR_GENERIC_NEW:
            result = resolve_type(s, expr->as.generic_new.type);
            break;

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
                if (!printable && pt->kind == STYPE_STRUCT) {
                    printable = type_has_public_to_s(s, find_type(s, pt->name, pt->name_len));
                    if (!printable) {
                        char buf[256];
                        snprintf(buf, sizeof(buf),
                                 "le type '%.*s' doit définir '+op String to_s()' pour être interpolé",
                                 (int)pt->name_len, pt->name);
                        sema_error(s, part->line, part->col, buf);
                        continue;
                    }
                }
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
            char buf[256], hint_buf[128];
            snprintf(buf, sizeof(buf), "undefined variable '%.*s'",
                     (int)name.length, name.start);
            const char *hint = suggest_var(s, name.start, name.length, hint_buf, sizeof(hint_buf));
            sema_error_help(s, name.line, name.col, (int)name.length, buf, hint);
            return;
        }
        if (var->is_const) {
            char buf[256];
            snprintf(buf, sizeof(buf), "cannot assign to immutable constant '%.*s'",
                     (int)name.length, name.start);
            sema_error_help(s, name.line, name.col, (int)name.length, buf,
                            "declare it with 'var' instead of 'const' to make it mutable");
            return;
        }
        target->resolved_type = var->type;
        target_type = var->type;
    } else if (target->kind == EXPR_UNARY && target->as.unary.op == TOKEN_STAR) {
        // `*ptr = val` : vérifie que `ptr` est bien un pointeur `*T`
        target_type = check_expr(s, target);
    } else if (target->kind == EXPR_INDEX) {
        // `list[i] = val`
        target_type = check_expr(s, target);
    } else if (target->kind == EXPR_MEMBER) {
        // `Type.static_var = val`, `self.champ = val` ou `obj.champ = val`
        Expr *obj = target->as.member.object;
        Token mem = target->as.member.member;

        // Cas 1 : affectation d'un attribut static de classe (`Player.count += 1`)
        if (obj != NULL && obj->kind == EXPR_IDENT &&
            find_var(s, obj->as.literal.token.start, obj->as.literal.token.length) == NULL) {
            TypeDecl *static_td = find_type(s, obj->as.literal.token.start, obj->as.literal.token.length);
            if (static_td != NULL) {
                obj->resolved_type = make_struct_type(s->arena, static_td->name.start,
                                                      static_td->name.length);
                TypeDecl *owner = NULL;
                FieldDecl *f = find_field_in_hierarchy(s, static_td, mem.start, mem.length, &owner);
                if (f == NULL) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "attribut '%.*s' inconnu dans le type '%.*s'",
                             (int)mem.length, mem.start,
                             (int)static_td->name.length, static_td->name.start);
                    sema_error(s, mem.line, mem.col, buf);
                    return;
                }
                if (!f->is_static) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "l'attribut '%.*s' de '%.*s' n'est pas static",
                             (int)mem.length, mem.start,
                             (int)static_td->name.length, static_td->name.start);
                    sema_error(s, mem.line, mem.col, buf);
                    return;
                }
                if (!f->is_public && s->current_type != owner) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "l'attribut static '%.*s' de '%.*s' est privé",
                             (int)mem.length, mem.start,
                             (int)owner->name.length, owner->name.start);
                    sema_error(s, mem.line, mem.col, buf);
                    return;
                }
                if (f->is_const) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "impossible de modifier la constante static '%.*s.%.*s'",
                             (int)static_td->name.length, static_td->name.start,
                             (int)mem.length, mem.start);
                    sema_error(s, mem.line, mem.col, buf);
                    return;
                }
                target_type = resolve_type(s, f->type);
                target->resolved_type = target_type;
                goto check_assign_compat;
            }
        }

        SemaType *obj_type = check_expr(s, obj);
        if (is_error_type(obj_type)) {
            return;
        }
        if (obj->kind == EXPR_IDENT) {
            VarSymbol *root = find_var(s, obj->as.literal.token.start, obj->as.literal.token.length);
            if (root != NULL && root->is_const) {
                char buf[256];
                snprintf(buf, sizeof(buf), "impossible de modifier un attribut de la constante '%.*s'",
                         (int)root->length, root->name);
                sema_error(s, target->line, target->col, buf);
                return;
            }
        }
        const SemaType *st = (obj_type->kind == STYPE_POINTER) ? obj_type->inner : obj_type;
        if (st == NULL || st->kind != STYPE_STRUCT) {
            sema_error(s, target->line, target->col, "cible d'affectation membre invalide");
            return;
        }
        TypeDecl *td = find_type(s, st->name, st->name_len);
        TypeDecl *owner = NULL;
        FieldDecl *f = (td != NULL) ? find_field_in_hierarchy(s, td, mem.start, mem.length, &owner) : NULL;
        if (f == NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "attribut '%.*s' inconnu dans le type '%.*s'",
                     (int)mem.length, mem.start, (int)st->name_len, st->name);
            sema_error(s, mem.line, mem.col, buf);
            return;
        }
        if (!f->is_public && s->current_type != owner) {
            char buf[256];
            snprintf(buf, sizeof(buf), "l'attribut '%.*s' de '%.*s' est privé",
                     (int)mem.length, mem.start, (int)owner->name.length, owner->name.start);
            sema_error(s, mem.line, mem.col, buf);
            return;
        }
        bool allow_const_init = (s->in_ctor && s->current_type == td && obj->kind == EXPR_SELF);
        if (f->is_const && !allow_const_init) {
            char buf[256];
            snprintf(buf, sizeof(buf), "impossible de modifier l'attribut constant '%.*s' de '%.*s'",
                     (int)mem.length, mem.start, (int)owner->name.length, owner->name.start);
            sema_error(s, mem.line, mem.col, buf);
            return;
        }
        target_type = resolve_type(s, f->type);
        target->resolved_type = target_type;
    } else {
        sema_error(s, target->line, target->col,
                   "cible d'affectation invalide (variable, champ ou *ptr attendu)");
        return;
    }

    check_assign_compat:
    if (!types_compatible(s, target_type, val_type)) {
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
                if (!types_compatible(s, subj, val_type)) {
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
                           "a variable cannot have type 'void'");
            } else if (decl_type->kind == STYPE_FALLIBLE) {
                sema_error_help(s, stmt->line, stmt->col, 1,
                                "fallible type '!T' is only allowed as an 'op' return type",
                                "handle fallible calls with 'catch err { ... }'");
            }
            if (stmt->as.var_decl.init != NULL) {
                SemaType *init_type = check_expr(s, stmt->as.var_decl.init);
                if (!types_compatible(s, decl_type, init_type)) {
                    char d_s[64], i_s[64], buf[512], hint_buf[160];
                    sema_type_format(decl_type, d_s, sizeof(d_s));
                    sema_type_format(init_type, i_s, sizeof(i_s));
                    snprintf(buf, sizeof(buf),
                             "cannot initialize '%.*s' of type '%s' with value of type '%s'",
                             (int)(stmt->as.var_decl.name.length < 64 ? stmt->as.var_decl.name.length : 64),
                             stmt->as.var_decl.name.start, d_s, i_s);
                    const char *hint = build_type_mismatch_help(decl_type, init_type,
                                                                hint_buf, sizeof(hint_buf));
                    sema_error_help(s, stmt->as.var_decl.init->line, stmt->as.var_decl.init->col,
                                    1, buf, hint);
                }
            } else if (decl_type->kind == STYPE_POINTER) {
                sema_error_help(s, stmt->line, stmt->col, 1,
                                "non-null pointer '*T' must be initialized",
                                "use '?*T' if the pointer can be 'none'");
            }
            VarSymbol *declared = declare_var(s, stmt->as.var_decl.name, decl_type, stmt->as.var_decl.is_const);
            if (declared != NULL) {
                declared->is_local = true;
            }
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
            if (!types_compatible(s, var_type, start_type) || !types_compatible(s, var_type, end_type)) {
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

        case STMT_FOR_IN: {
            SemaType *var_type = resolve_type(s, stmt->as.for_in.var_type);
            SemaType *iter_type = check_expr(s, stmt->as.for_in.iterable);
            if (!is_error_type(iter_type)) {
                const SemaType *col = (iter_type->kind == STYPE_POINTER) ? iter_type->inner : iter_type;
                if (col == NULL || col->kind != STYPE_LIST) {
                    sema_error(s, stmt->as.for_in.iterable->line, stmt->as.for_in.iterable->col,
                               "la boucle 'for (T x in col)' exige une List<T>");
                } else if (!is_error_type(var_type) && !types_equal(var_type, col->inner)) {
                    char v_s[64], e_s[64], buf[256];
                    sema_type_format(var_type, v_s, sizeof(v_s));
                    sema_type_format(col->inner, e_s, sizeof(e_s));
                    snprintf(buf, sizeof(buf),
                             "type de variable de boucle '%s' incompatible avec les éléments '%s'",
                             v_s, e_s);
                    sema_error(s, stmt->line, stmt->col, buf);
                }
            }
            push_scope(s);
            declare_var(s, stmt->as.for_in.var_name, var_type, false);
            s->loop_depth++;
            check_block(s, stmt->as.for_in.body, false);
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
                } else if (!types_compatible(s, s->current_return_type, val_type)) {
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

    // Passe 0a-bis : enregistrer tous les `mixin` déclarés au niveau global
    for (size_t i = 0; i < program->mixin_count; i++) {
        MixinDecl *mx = program->mixins[i];
        if (slice_eq_cstr(mx->name.start, mx->name.length, "Equatable") ||
            slice_eq_cstr(mx->name.start, mx->name.length, "Comparable") ||
            find_mixin(&s, mx->name.start, mx->name.length) != NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "mixin '%.*s' déjà défini ou réservé",
                     (int)mx->name.length, mx->name.start);
            sema_error(&s, mx->line, mx->col, buf);
            continue;
        }
        if (s.mixin_count == s.mixin_capacity) {
            s.mixin_capacity = (s.mixin_capacity == 0) ? 4 : s.mixin_capacity * 2;
            s.mixins = (MixinDecl **)realloc(s.mixins, s.mixin_capacity * sizeof(MixinDecl *));
        }
        s.mixins[s.mixin_count++] = mx;
    }

    // Passe 0b : enregistrer tous les `type` utilisateur et vérifier les doublons internes
    for (size_t i = 0; i < program->type_count; i++) {
        TypeDecl *td = program->types[i];
        if (slice_eq_cstr(td->name.start, td->name.length, "String") ||
            find_enum(&s, td->name.start, td->name.length) != NULL ||
            find_type(&s, td->name.start, td->name.length) != NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "type '%.*s' déjà défini",
                     (int)td->name.length, td->name.start);
            sema_error(&s, td->line, td->col, buf);
            continue;
        }
        for (size_t a = 0; a < td->field_count; a++) {
            for (size_t b = a + 1; b < td->field_count; b++) {
                if (slice_eq(td->fields[a].name.start, td->fields[a].name.length,
                             td->fields[b].name.start, td->fields[b].name.length)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "attribut '%.*s' défini en double dans '%.*s'",
                             (int)td->fields[b].name.length, td->fields[b].name.start,
                             (int)td->name.length, td->name.start);
                    sema_error(&s, td->fields[b].line, td->fields[b].col, buf);
                }
            }
        }
        for (size_t a = 0; a < td->method_count; a++) {
            for (size_t b = a + 1; b < td->method_count; b++) {
                if (slice_eq(td->methods[a].op.name.start, td->methods[a].op.name.length,
                             td->methods[b].op.name.start, td->methods[b].op.name.length)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "méthode '%.*s' définie en double dans '%.*s'",
                             (int)td->methods[b].op.name.length, td->methods[b].op.name.start,
                             (int)td->name.length, td->name.start);
                    sema_error(&s, td->methods[b].op.line, td->methods[b].op.col, buf);
                }
            }
        }

        if (s.type_count == s.type_capacity) {
            s.type_capacity = (s.type_capacity == 0) ? 4 : s.type_capacity * 2;
            s.types = (TypeDecl **)realloc(s.types, s.type_capacity * sizeof(TypeDecl *));
        }
        s.types[s.type_count++] = td;
    }

    // Passe 0b-bis : injecter les `use Mixin` dans chaque `type` (et activer Equatable/Comparable)
    for (size_t i = 0; i < program->type_count; i++) {
        TypeDecl *td = program->types[i];
        for (size_t u = 0; u < td->use_count; u++) {
            Token uname = td->uses[u];
            if (slice_eq_cstr(uname.start, uname.length, "Equatable")) {
                td->is_equatable = true;
                continue;
            }
            if (slice_eq_cstr(uname.start, uname.length, "Comparable")) {
                td->is_comparable = true;
                td->is_equatable = true;
                continue;
            }
            MixinDecl *mx = find_mixin(&s, uname.start, uname.length);
            if (mx == NULL) {
                char buf[256];
                snprintf(buf, sizeof(buf), "mixin '%.*s' inconnu dans le type '%.*s'",
                         (int)uname.length, uname.start,
                         (int)td->name.length, td->name.start);
                sema_error(&s, uname.line, uname.col, buf);
                continue;
            }

            // Injecter les attributs du mixin
            if (mx->field_count > 0) {
                size_t new_fc = td->field_count + mx->field_count;
                FieldDecl *nf = (FieldDecl *)arena_alloc(arena, new_fc * sizeof(FieldDecl));
                if (td->field_count > 0) {
                    memcpy(nf, td->fields, td->field_count * sizeof(FieldDecl));
                }
                size_t out_fc = td->field_count;
                for (size_t f = 0; f < mx->field_count; f++) {
                    bool dup = false;
                    for (size_t e = 0; e < out_fc; e++) {
                        if (slice_eq(nf[e].name.start, nf[e].name.length,
                                     mx->fields[f].name.start, mx->fields[f].name.length)) {
                            char buf[256];
                            snprintf(buf, sizeof(buf),
                                     "conflit d'attribut '%.*s' injecté par le mixin '%.*s' dans '%.*s'",
                                     (int)mx->fields[f].name.length, mx->fields[f].name.start,
                                     (int)mx->name.length, mx->name.start,
                                     (int)td->name.length, td->name.start);
                            sema_error(&s, uname.line, uname.col, buf);
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        nf[out_fc++] = mx->fields[f];
                    }
                }
                td->fields = nf;
                td->field_count = out_fc;
            }

            // Injecter les méthodes du mixin (les méthodes déjà définies dans `td` gardent priorité)
            if (mx->method_count > 0) {
                size_t new_mc = td->method_count + mx->method_count;
                MethodDecl *nm = (MethodDecl *)arena_alloc(arena, new_mc * sizeof(MethodDecl));
                if (td->method_count > 0) {
                    memcpy(nm, td->methods, td->method_count * sizeof(MethodDecl));
                }
                size_t out_mc = td->method_count;
                for (size_t m = 0; m < mx->method_count; m++) {
                    bool already = false;
                    for (size_t e = 0; e < out_mc; e++) {
                        if (slice_eq(nm[e].op.name.start, nm[e].op.name.length,
                                     mx->methods[m].op.name.start, mx->methods[m].op.name.length)) {
                            already = true;
                            break;
                        }
                    }
                    if (!already) {
                        nm[out_mc++] = mx->methods[m];
                    }
                }
                td->methods = nm;
                td->method_count = out_mc;
            }
        }
    }

    // Passe 0b-ter : traiter les `extend Type { ... }`
    // - Sur un `type` utilisateur : injection directe dans `td->methods`
    // - Sur un primitif / String / enum : enregistrement dans `s.extends`
    for (size_t i = 0; i < program->extend_count; i++) {
        ExtendDecl *ext = program->extends[i];
        SemaType *target = resolve_type(&s, ext->target_type);
        if (is_error_type(target)) {
            continue;
        }
        if (target->kind == STYPE_STRUCT) {
            TypeDecl *td = find_type(&s, target->name, target->name_len);
            if (td != NULL && ext->method_count > 0) {
                size_t new_mc = td->method_count + ext->method_count;
                MethodDecl *nm = (MethodDecl *)arena_alloc(arena, new_mc * sizeof(MethodDecl));
                if (td->method_count > 0) {
                    memcpy(nm, td->methods, td->method_count * sizeof(MethodDecl));
                }
                size_t out_mc = td->method_count;
                for (size_t m = 0; m < ext->method_count; m++) {
                    bool dup = false;
                    for (size_t e = 0; e < out_mc; e++) {
                        if (slice_eq(nm[e].op.name.start, nm[e].op.name.length,
                                     ext->methods[m].op.name.start, ext->methods[m].op.name.length)) {
                            char buf[256];
                            snprintf(buf, sizeof(buf),
                                     "la méthode '%.*s' existe déjà sur '%.*s'",
                                     (int)ext->methods[m].op.name.length, ext->methods[m].op.name.start,
                                     (int)td->name.length, td->name.start);
                            sema_error(&s, ext->methods[m].op.line, ext->methods[m].op.col, buf);
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        nm[out_mc++] = ext->methods[m];
                    }
                }
                td->methods = nm;
                td->method_count = out_mc;
            }
        } else {
            if (s.extend_count == s.extend_capacity) {
                s.extend_capacity = (s.extend_capacity == 0) ? 4 : s.extend_capacity * 2;
                s.extends = (ExtendDecl **)realloc(s.extends, s.extend_capacity * sizeof(ExtendDecl *));
                s.extend_types = (SemaType **)realloc(s.extend_types, s.extend_capacity * sizeof(SemaType *));
            }
            s.extends[s.extend_count] = ext;
            s.extend_types[s.extend_count] = target;
            s.extend_count++;
        }
    }

    // Passe 0c : valider l'héritage simple (`type B : A`) — existence, cycles, doublons d'attributs
    for (size_t i = 0; i < program->type_count; i++) {
        TypeDecl *td = program->types[i];
        if (!td->has_parent) {
            continue;
        }
        TypeDecl *parent = find_type(&s, td->parent_name.start, td->parent_name.length);
        if (parent == NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "type parent '%.*s' inconnu pour '%.*s'",
                     (int)td->parent_name.length, td->parent_name.start,
                     (int)td->name.length, td->name.start);
            sema_error(&s, td->parent_name.line, td->parent_name.col, buf);
            continue;
        }
        if (parent == td || is_subtype_of(&s, parent, td)) {
            char buf[256];
            snprintf(buf, sizeof(buf), "cycle d'héritage détecté pour le type '%.*s'",
                     (int)td->name.length, td->name.start);
            sema_error(&s, td->line, td->col, buf);
            continue;
        }
        for (size_t f = 0; f < td->field_count; f++) {
            TypeDecl *owner = NULL;
            if (find_field_in_hierarchy(&s, parent, td->fields[f].name.start,
                                        td->fields[f].name.length, &owner) != NULL) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                         "l'attribut '%.*s' de '%.*s' redéfinit un attribut déjà hérité de '%.*s'",
                         (int)td->fields[f].name.length, td->fields[f].name.start,
                         (int)td->name.length, td->name.start,
                         (int)owner->name.length, owner->name.start);
                sema_error(&s, td->fields[f].line, td->fields[f].col, buf);
            }
        }
    }

    // Passe 0d : valider les contrats des mixins standards (`Equatable` -> eq, `Comparable` -> cmp)
    for (size_t i = 0; i < program->type_count; i++) {
        TypeDecl *td = program->types[i];
        SemaType *self_st = make_struct_type(arena, td->name.start, td->name.length);
        if (td->is_comparable) {
            MethodDecl *cmp_m = find_method_in_hierarchy(&s, td, "cmp", 3, NULL);
            bool valid = false;
            if (cmp_m != NULL && cmp_m->is_public && !cmp_m->is_static && cmp_m->op.param_count == 1) {
                SemaType *rt = resolve_type(&s, cmp_m->op.return_type);
                SemaType *pt = resolve_type(&s, cmp_m->op.params[0].type);
                if (rt->kind == STYPE_I32 && types_equal(pt, self_st)) {
                    valid = true;
                }
            }
            if (!valid) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                         "le type '%.*s' utilise 'Comparable' et doit définir '+op i32 cmp(%.*s other)'",
                         (int)td->name.length, td->name.start,
                         (int)td->name.length, td->name.start);
                sema_error(&s, td->line, td->col, buf);
            }
        } else if (td->is_equatable) {
            MethodDecl *eq_m = find_method_in_hierarchy(&s, td, "eq", 2, NULL);
            bool valid = false;
            if (eq_m != NULL && eq_m->is_public && !eq_m->is_static && eq_m->op.param_count == 1) {
                SemaType *rt = resolve_type(&s, eq_m->op.return_type);
                SemaType *pt = resolve_type(&s, eq_m->op.params[0].type);
                if (rt->kind == STYPE_BOOL && types_equal(pt, self_st)) {
                    valid = true;
                }
            }
            if (!valid) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                         "le type '%.*s' utilise 'Equatable' et doit définir '+op bool eq(%.*s other)'",
                         (int)td->name.length, td->name.start,
                         (int)td->name.length, td->name.start);
                sema_error(&s, td->line, td->col, buf);
            }
        }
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
        sym->min_param_count = count_required_params(decl->params, decl->param_count);
        sym->param_types = NULL;
        if (decl->param_count > 0) {
            sym->param_types = (SemaType **)malloc(decl->param_count * sizeof(SemaType *));
            for (size_t p = 0; p < decl->param_count; p++) {
                sym->param_types[p] = resolve_type(&s, decl->params[p].type);
            }
        }
    }

    // Passe 2 : vérifier le corps de chaque `op` (et les valeurs par défaut)
    for (size_t i = 0; i < program->op_count; i++) {
        OpDecl *decl = program->ops[i];
        check_param_defaults(&s, decl->params, decl->param_count);
        if (decl->is_extern || decl->body == NULL) {
            continue;
        }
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

    // Passe 2b : vérifier les champs, constructeurs et méthodes de chaque `type`
    for (size_t i = 0; i < program->type_count; i++) {
        TypeDecl *td = program->types[i];
        s.current_type = td;

        for (size_t f = 0; f < td->field_count; f++) {
            SemaType *ft = resolve_type(&s, td->fields[f].type);
            if (ft->kind == STYPE_VOID) {
                sema_error(&s, td->fields[f].line, td->fields[f].col,
                           "un attribut ne peut pas être de type 'void'");
            }
            if (td->fields[f].default_init != NULL) {
                SemaType *it = check_expr(&s, td->fields[f].default_init);
                if (!types_compatible(&s, ft, it)) {
                    char f_s[64], i_s[64], buf[256];
                    sema_type_format(ft, f_s, sizeof(f_s));
                    sema_type_format(it, i_s, sizeof(i_s));
                    snprintf(buf, sizeof(buf),
                             "valeur par défaut incompatible pour l'attribut '%.*s' : '%s' attendu, '%s' trouvé",
                             (int)td->fields[f].name.length, td->fields[f].name.start, f_s, i_s);
                    sema_error(&s, td->fields[f].line, td->fields[f].col, buf);
                }
            }
        }

        if (td->ctor != NULL) {
            check_param_defaults(&s, td->ctor->params, td->ctor->param_count);
            s.in_ctor = true;
            s.current_return_type = make_simple_type(arena, STYPE_VOID);
            push_scope(&s);
            for (size_t p = 0; p < td->ctor->param_count; p++) {
                SemaType *pt = resolve_type(&s, td->ctor->params[p].type);
                declare_var(&s, td->ctor->params[p].name, pt, false);
            }
            check_block(&s, td->ctor->body, false);
            pop_scope(&s);
            s.in_ctor = false;
        }

        for (size_t m = 0; m < td->method_count; m++) {
            OpDecl *op = &td->methods[m].op;
            check_param_defaults(&s, op->params, op->param_count);
            s.in_static_method = td->methods[m].is_static;
            s.current_return_type = resolve_type(&s, op->return_type);
            push_scope(&s);
            for (size_t p = 0; p < op->param_count; p++) {
                SemaType *pt = resolve_type(&s, op->params[p].type);
                declare_var(&s, op->params[p].name, pt, false);
            }
            check_block(&s, op->body, false);
            pop_scope(&s);
            s.in_static_method = false;
        }

        s.current_type = NULL;
    }

    // Passe 2c : vérifier le corps des méthodes d'extension sur primitifs / String / enum
    for (size_t i = 0; i < s.extend_count; i++) {
        ExtendDecl *ext = s.extends[i];
        s.current_ext_self = s.extend_types[i];
        for (size_t m = 0; m < ext->method_count; m++) {
            OpDecl *op = &ext->methods[m].op;
            check_param_defaults(&s, op->params, op->param_count);
            s.in_static_method = ext->methods[m].is_static;
            s.current_return_type = resolve_type(&s, op->return_type);
            push_scope(&s);
            for (size_t p = 0; p < op->param_count; p++) {
                SemaType *pt = resolve_type(&s, op->params[p].type);
                declare_var(&s, op->params[p].name, pt, false);
            }
            check_block(&s, op->body, false);
            pop_scope(&s);
            s.in_static_method = false;
        }
        s.current_ext_self = NULL;
    }

    for (size_t i = 0; i < s.op_count; i++) {
        free(s.ops[i].param_types);
    }
    free(s.ops);
    free(s.enums);
    free(s.mixins);
    free(s.types);
    free(s.extends);
    free(s.extend_types);

    return !s.had_error;
}
