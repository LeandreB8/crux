#include "sema.h"
#include "diag.h"
#include "mono.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// =========================================================================
// Internal structures: Symbol table (variables & `op` functions)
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

// Lexical scope (a `{ ... }` block), linked to its parent scope.
typedef struct Scope {
    struct Scope *parent;
    VarSymbol *vars;
    size_t count;
    size_t capacity;
} Scope;

// Represents the signature of an `op` function registered in Pass 1.
typedef struct {
    const char *name;
    size_t length;
    SemaType *return_type;
    SemaType **param_types;
    size_t param_count;
    size_t min_param_count;
} OpSymbol;

// Global state of the semantic analyzer while checking a file.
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
    TypeDecl *current_type;    // Non-NULL inside a method or constructor of this `type`
    SemaType *current_ext_self;// Non-NULL inside an `extend` on primitive / String / enum
    bool in_ctor;              // true inside a constructor (allows initializing const fields)
    bool in_static_method;     // true inside a static method (`self` forbidden)
    int loop_depth;         // > 0 when inside a `for` loop (allows break/continue)
    bool had_error;
} Sema;

// =========================================================================
// Construction, formatting, and comparison of recursive SemaTypes
// =========================================================================

// Allocates a simple SemaType (with no inner type) in the arena.
static SemaType *make_simple_type(Arena *arena, SemaTypeKind kind) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = kind;
    t->inner = NULL;
    t->name = NULL;
    t->name_len = 0;
    return t;
}

// Allocates a SemaType wrapping an inner type (*T, ?T, !T) in the arena.
static SemaType *make_wrapped_type(Arena *arena, SemaTypeKind kind, SemaType *inner) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = kind;
    t->inner = inner;
    t->name = NULL;
    t->name_len = 0;
    return t;
}

// Allocates a SemaType representing a named enum (e.g., State).
static SemaType *make_enum_type(Arena *arena, const char *name, size_t len) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = STYPE_ENUM;
    t->inner = NULL;
    t->name = name;
    t->name_len = len;
    return t;
}

// Allocates a SemaType representing a named user `type` (e.g., Player).
static SemaType *make_struct_type(Arena *arena, const char *name, size_t len) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = STYPE_STRUCT;
    t->inner = NULL;
    t->name = name;
    t->name_len = len;
    return t;
}

// Allocates a SemaType representing a `Dict<K, V>` in the arena.
static SemaType *make_dict_type(Arena *arena, SemaType *key_type, SemaType *val_type) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    t->kind = STYPE_DICT;
    t->inner = key_type;
    t->value_type = val_type;
    t->name = NULL;
    t->name_len = 0;
    return t;
}

// Returns whether `type` can be used as a `Dict<K, V>` key or `Set<T>` element.
static bool is_hashable_type(const SemaType *type) {
    if (type == NULL) {
        return false;
    }
    return type->kind == STYPE_STRING || type->kind == STYPE_BOOL ||
           type->kind == STYPE_CHAR || type->kind == STYPE_ENUM ||
           (type->kind >= STYPE_I8 && type->kind <= STYPE_U64);
}

// Allocates a SemaType representing a function type `op Ret(P1, P2)`.
static SemaType *make_func_type(Arena *arena, SemaType *ret,
                                SemaType **params, size_t param_count) {
    SemaType *t = (SemaType *)arena_alloc(arena, sizeof(SemaType));
    memset(t, 0, sizeof(SemaType));
    t->kind = STYPE_FUNC;
    t->inner = ret;
    t->param_count = param_count;
    if (param_count > 0 && params != NULL) {
        t->param_types = (SemaType **)arena_alloc(arena, param_count * sizeof(SemaType *));
        memcpy(t->param_types, params, param_count * sizeof(SemaType *));
    }
    return t;
}

// Writes the human-readable name of a SemaType (recursively for *T, ?T, !T) into `buf`.
void sema_type_format(const SemaType *type, char *buf, size_t buf_size) {
    if (type == NULL) {
        snprintf(buf, buf_size, "<error>");
        return;
    }

    switch (type->kind) {
        case STYPE_ERROR:         snprintf(buf, buf_size, "<error>"); break;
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
        case STYPE_INT_UNTYPED:   snprintf(buf, buf_size, "int"); break;
        case STYPE_FLOAT_UNTYPED: snprintf(buf, buf_size, "float"); break;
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
        case STYPE_FUNC: {
            char ret_buf[64];
            sema_type_format(type->inner, ret_buf, sizeof(ret_buf));
            int n = snprintf(buf, buf_size, "op %s(", ret_buf);
            for (size_t i = 0; i < type->param_count && n > 0 && (size_t)n < buf_size; i++) {
                if (i > 0) {
                    n += snprintf(buf + n, buf_size - (size_t)n, ", ");
                }
                char pbuf[64];
                sema_type_format(type->param_types[i], pbuf, sizeof(pbuf));
                n += snprintf(buf + n, buf_size - (size_t)n, "%s", pbuf);
            }
            if (n > 0 && (size_t)n < buf_size) {
                snprintf(buf + n, buf_size - (size_t)n, ")");
            }
            break;
        }
    }
}

// Returns whether `type` is an error sentinel type.
static bool is_error_type(const SemaType *type) {
    return type == NULL || type->kind == STYPE_ERROR;
}

// Returns whether `type` is a concrete integer type (i8..i64, u8..u64).
static bool is_concrete_int(const SemaType *type) {
    return type != NULL && type->kind >= STYPE_I8 && type->kind <= STYPE_U64;
}

// Returns whether `type` is a concrete floating-point type (f32 or f64).
static bool is_concrete_float(const SemaType *type) {
    return type != NULL && (type->kind == STYPE_F32 || type->kind == STYPE_F64);
}

// Returns whether `type` is numeric (integer or float, concrete or untyped literal).
static bool is_numeric(const SemaType *type) {
    return is_concrete_int(type) || is_concrete_float(type) ||
           (type != NULL && (type->kind == STYPE_INT_UNTYPED || type->kind == STYPE_FLOAT_UNTYPED));
}

// Checks exact structural equality between two recursive SemaTypes (e.g., **i32 == **i32).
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
    if (a->kind == STYPE_FUNC) {
        if (!types_equal(a->inner, b->inner) || a->param_count != b->param_count) {
            return false;
        }
        for (size_t i = 0; i < a->param_count; i++) {
            if (!types_equal(a->param_types[i], b->param_types[i])) {
                return false;
            }
        }
        return true;
    }
    if (a->kind == STYPE_ENUM || a->kind == STYPE_STRUCT) {
        return a->name_len == b->name_len && memcmp(a->name, b->name, a->name_len) == 0;
    }
    return true;
}

static TypeDecl *find_type(Sema *s, const char *name, size_t len);
static bool is_subtype_of(Sema *s, const TypeDecl *child, const TypeDecl *ancestor);

// Checks whether a value of type `actual` is strictly assignable to `expected`.
// Rule 2: no implicit conversion between concrete types (i32 != f64, *i32 != *i64).
// Only untyped literals (42, 3.14) and `*Child -> *Parent` upcasting are allowed.
static bool types_compatible(Sema *s, const SemaType *expected, const SemaType *actual) {
    if (is_error_type(expected) || is_error_type(actual)) {
        return true; // Avoid cascading errors
    }
    if (types_equal(expected, actual)) {
        return true;
    }
    // Safe pointer upcasting: `*Child` is compatible with `*Parent`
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
    // An optional `?T` accepts `none` as well as any value compatible with `T`.
    if (expected->kind == STYPE_OPTIONAL) {
        if (actual->kind == STYPE_NONE) {
            return true;
        }
        return types_compatible(s, expected->inner, actual);
    }
    // A fallible result `!T` accepts an error (`Error`) or a value of type `T`.
    if (expected->kind == STYPE_FALLIBLE) {
        if (actual->kind == STYPE_ERROR_VAL) {
            return true;
        }
        return types_compatible(s, expected->inner, actual);
    }
    return false;
}

// Compares a source slice (ptr, len) with a null-terminated C string.
static bool slice_eq_cstr(const char *ptr, size_t len, const char *cstr) {
    return strlen(cstr) == len && memcmp(ptr, cstr, len) == 0;
}

// Compares two source slices for exact equality.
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
// Scope and symbol table management
// =========================================================================

// Pushes a new local scope linked to the current scope.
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

// Looks up a variable only in the current local scope (detects duplicates).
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

// Looks up a top-level `op` function declared in the file.
static OpSymbol *find_op(Sema *s, const char *name, size_t len) {
    for (size_t i = 0; i < s->op_count; i++) {
        if (slice_eq(s->ops[i].name, s->ops[i].length, name, len)) {
            return &s->ops[i];
        }
    }
    return NULL;
}

// Looks up a top-level `enum` declared in the file.
static EnumDecl *find_enum(Sema *s, const char *name, size_t len) {
    for (size_t i = 0; i < s->enum_count; i++) {
        if (slice_eq(s->enums[i]->name.start, s->enums[i]->name.length, name, len)) {
            return s->enums[i];
        }
    }
    return NULL;
}

// Looks up the index of a variant in an `enum` (-1 if not found).
static int find_enum_variant(const EnumDecl *en, const char *name, size_t len) {
    for (size_t i = 0; i < en->variant_count; i++) {
        if (slice_eq(en->variants[i].start, en->variants[i].length, name, len)) {
            return (int)i;
        }
    }
    return -1;
}

// Looks up a top-level `mixin` declared in the file.
static MixinDecl *find_mixin(Sema *s, const char *name, size_t len) {
    for (size_t i = 0; i < s->mixin_count; i++) {
        if (slice_eq(s->mixins[i]->name.start, s->mixins[i]->name.length, name, len)) {
            return s->mixins[i];
        }
    }
    return NULL;
}

// Looks up a top-level user `type` declared in the file.
static TypeDecl *find_type(Sema *s, const char *name, size_t len) {
    for (size_t i = 0; i < s->type_count; i++) {
        if (slice_eq(s->types[i]->name.start, s->types[i]->name.length, name, len)) {
            return s->types[i];
        }
    }
    return NULL;
}

// Returns the direct parent `TypeDecl` of `td` (NULL if it has no parent).
static TypeDecl *find_parent_type(Sema *s, const TypeDecl *td) {
    if (td == NULL || !td->has_parent) {
        return NULL;
    }
    return find_type(s, td->parent_name.start, td->parent_name.length);
}

// Returns whether `child` inherits directly or indirectly from `ancestor`.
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

// Looks up a field in `td` and its ancestors. Writes the owning type to `out_owner`.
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

// Looks up a method in `td` and its ancestors (overrides take precedence).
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

// Looks up an extension method (`extend`) on a primitive type, String, or enum.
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

// Checks whether `td` (or one of its ancestors) defines `+op String to_s()` (0 parameters).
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

// Checks built-in compile-time introspection methods on any `type`:
// `type_name()`, `field_count()`, `fields()`, `methods()`. Returns NULL if not one.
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
        snprintf(buf, sizeof(buf), "introspection method '%.*s()' takes no arguments",
                 (int)mname.length, mname.start);
        sema_error(s, call_expr->line, call_expr->col, buf);
    }
    return make_simple_type(s->arena, is_str_intro ? STYPE_STRING : STYPE_U64);
}

// =========================================================================
// Resolving a syntactic TypeExpr into a recursive SemaType
// =========================================================================

// Converts an AST TypeExpr node into a SemaType allocated in the arena.
static SemaType *resolve_type(Sema *s, const TypeExpr *type) {
    if (type == NULL) {
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    if (type->kind == TYPE_POINTER) {
        SemaType *inner = resolve_type(s, type->as.modifier.inner);
        if (inner->kind == STYPE_VOID) {
            sema_error(s, type->line, type->col, "pointer to 'void' ('*void') is not allowed in Crux");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        return make_wrapped_type(s->arena, STYPE_POINTER, inner);
    }

    if (type->kind == TYPE_OPTIONAL) {
        SemaType *inner = resolve_type(s, type->as.modifier.inner);
        if (inner->kind == STYPE_VOID) {
            sema_error(s, type->line, type->col, "optional 'void' ('?void') is not allowed in Crux");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        return make_wrapped_type(s->arena, STYPE_OPTIONAL, inner);
    }

    if (type->kind == TYPE_FALLIBLE) {
        SemaType *inner = resolve_type(s, type->as.modifier.inner);
        return make_wrapped_type(s->arena, STYPE_FALLIBLE, inner);
    }

    if (type->kind == TYPE_FUNC) {
        SemaType *ret = resolve_type(s, type->as.func.return_type);
        size_t n = type->as.func.param_count;
        SemaType **ptypes = NULL;
        if (n > 0) {
            ptypes = (SemaType **)arena_alloc(s->arena, n * sizeof(SemaType *));
            for (size_t i = 0; i < n; i++) {
                ptypes[i] = resolve_type(s, type->as.func.param_types[i]);
            }
        }
        return make_func_type(s->arena, ret, ptypes, n);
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
        snprintf(buf, sizeof(buf), "unknown type '%.*s'", (int)name.length, name.start);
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
                sema_error(s, type->line, type->col, "collection element type cannot be 'void'");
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
                           "Dict<K, V> key type must be an integer, char, bool, String, or enum");
                return make_simple_type(s->arena, STYPE_ERROR);
            }
            if (vtype->kind == STYPE_VOID) {
                sema_error(s, type->line, type->col, "Dict<K, V> value type cannot be 'void'");
                return make_simple_type(s->arena, STYPE_ERROR);
            }
            return make_dict_type(s->arena, ktype, vtype);
        }
        if (slice_eq_cstr(gname.start, gname.length, "Set") && type->as.generic.arg_count == 1) {
            SemaType *ttype = resolve_type(s, type->as.generic.type_args[0]);
            if (!is_error_type(ttype) && !is_hashable_type(ttype)) {
                sema_error(s, type->line, type->col,
                           "Set<T> element type must be an integer, char, bool, String, or enum");
                return make_simple_type(s->arena, STYPE_ERROR);
            }
            return make_wrapped_type(s->arena, STYPE_SET, ttype);
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "unsupported generic type '%.*s' or invalid number of type arguments",
                 (int)gname.length, gname.start);
        sema_error(s, type->line, type->col, buf);
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    sema_error(s, type->line, type->col, "unsupported type modifier");
    return make_simple_type(s->arena, STYPE_ERROR);
}

// =========================================================================
// Expression checking (and annotating `expr->resolved_type`)
// =========================================================================

static SemaType *check_expr(Sema *s, Expr *expr);
static void check_stmt(Sema *s, Stmt *stmt);

// Returns the number of required parameters (without a default value).
static size_t count_required_params(const Param *params, size_t count) {
    size_t req = 0;
    for (size_t i = 0; i < count; i++) {
        if (params[i].default_value == NULL) {
            req++;
        }
    }
    return req;
}

// Type-checks the default value expressions of a parameter list.
// Evaluated without `self` or local scope (since they are injected at the call site).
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
                     "incompatible default value for parameter '%.*s': expected '%s', found '%s'",
                     (int)params[i].name.length, params[i].name.start, p_s, d_s);
            sema_error(s, params[i].default_value->line, params[i].default_value->col, buf);
        }
    }
    s->current_type = saved_type;
    s->current_ext_self = saved_ext;
}
static void check_block(Sema *s, Stmt *block, bool create_scope);

// Checks `{var_name}` interpolations in a string passed to `print(...)`.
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
                           "unterminated '{' in print interpolation");
                return;
            }
            size_t var_len = (size_t)(p - var_start);
            if (var_len == 0) {
                sema_error(s, str_tok.line, str_tok.col,
                           "interpolation '{}' vide dans print");
            } else if (find_var(s, var_start, var_len) == NULL) {
                char buf[256];
                snprintf(buf, sizeof(buf),
                         "undefined variable '%.*s' in print interpolation",
                         (int)var_len, var_start);
                sema_error(s, str_tok.line, str_tok.col, buf);
            }
            p++;
            continue;
        }
        p++;
    }
}

// Checks a function call, method call (`obj.m(...)`), or constructor call (`Player(...)`).
static SemaType *check_call_expr(Sema *s, Expr *expr) {
    Expr *callee = expr->as.call.callee;

    // 1. Method call: `Type.static_m(...)`, `obj.m(...)`, or introspection
    if (callee != NULL && callee->kind == EXPR_MEMBER) {
        Expr *obj = callee->as.member.object;
        Token mname = callee->as.member.member;

        // 1a. Built-in `fs` module (`fs.read`, `fs.write`, `fs.exists`)
        if (obj != NULL && obj->kind == EXPR_IDENT) {
            Token obj_tok = obj->as.literal.token;
            if (slice_eq_cstr(obj_tok.start, obj_tok.length, "fs") &&
                find_var(s, obj_tok.start, obj_tok.length) == NULL) {
                if (slice_eq_cstr(mname.start, mname.length, "read")) {
                    if (expr->as.call.arg_count != 1) {
                        sema_error(s, expr->line, expr->col, "fs.read() expects 1 argument (String path)");
                    } else {
                        SemaType *pt = check_expr(s, expr->as.call.args[0]);
                        if (!is_error_type(pt) && pt->kind != STYPE_STRING) {
                            sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                       "fs.read() expects a String path");
                        }
                    }
                    return make_wrapped_type(s->arena, STYPE_FALLIBLE,
                                             make_simple_type(s->arena, STYPE_STRING));
                }
                if (slice_eq_cstr(mname.start, mname.length, "write")) {
                    if (expr->as.call.arg_count != 2) {
                        sema_error(s, expr->line, expr->col, "fs.write() expects 2 arguments (path, content)");
                    } else {
                        SemaType *pt = check_expr(s, expr->as.call.args[0]);
                        SemaType *ct = check_expr(s, expr->as.call.args[1]);
                        if (!is_error_type(pt) && pt->kind != STYPE_STRING) {
                            sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                       "fs.write() expects a String path");
                        }
                        if (!is_error_type(ct) && ct->kind != STYPE_STRING) {
                            sema_error(s, expr->as.call.args[1]->line, expr->as.call.args[1]->col,
                                       "fs.write() expects a String content");
                        }
                    }
                    return make_wrapped_type(s->arena, STYPE_FALLIBLE,
                                             make_simple_type(s->arena, STYPE_VOID));
                }
                if (slice_eq_cstr(mname.start, mname.length, "exists")) {
                    if (expr->as.call.arg_count != 1) {
                        sema_error(s, expr->line, expr->col, "fs.exists() expects 1 argument (String path)");
                    } else {
                        SemaType *pt = check_expr(s, expr->as.call.args[0]);
                        if (!is_error_type(pt) && pt->kind != STYPE_STRING) {
                            sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                       "fs.exists() expects a String path");
                        }
                    }
                    return make_simple_type(s->arena, STYPE_BOOL);
                }
                char buf[256];
                snprintf(buf, sizeof(buf), "unknown function 'fs.%.*s'", (int)mname.length, mname.start);
                sema_error(s, mname.line, mname.col, buf);
                return make_simple_type(s->arena, STYPE_ERROR);
            }
        }

        // 1b. Call on a type name: `Player.guest()` or `Player.type_name()`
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
                        snprintf(buf, sizeof(buf), "unknown method '%.*s' on type '%.*s'",
                                 (int)mname.length, mname.start,
                                 (int)static_td->name.length, static_td->name.start);
                        sema_error(s, mname.line, mname.col, buf);
                        return make_simple_type(s->arena, STYPE_ERROR);
                    }
                    if (!m->is_static) {
                        char buf[256];
                        snprintf(buf, sizeof(buf),
                                 "method '%.*s' on '%.*s' is not static (call it on an instance)",
                                 (int)mname.length, mname.start,
                                 (int)static_td->name.length, static_td->name.start);
                        sema_error(s, mname.line, mname.col, buf);
                        return make_simple_type(s->arena, STYPE_ERROR);
                    }
                    if (!m->is_public && s->current_type != owner) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "static method '%.*s' on '%.*s' is private",
                                 (int)mname.length, mname.start,
                                 (int)owner->name.length, owner->name.start);
                        sema_error(s, mname.line, mname.col, buf);
                    }
                    size_t min_args = count_required_params(m->op.params, m->op.param_count);
                    if (expr->as.call.arg_count < min_args || expr->as.call.arg_count > m->op.param_count) {
                        char buf[256];
                        if (min_args == m->op.param_count) {
                            snprintf(buf, sizeof(buf),
                                     "method '%.*s.%.*s' expects %zu argument(s), got %zu",
                                     (int)static_td->name.length, static_td->name.start,
                                     (int)mname.length, mname.start,
                                     m->op.param_count, expr->as.call.arg_count);
                        } else {
                            snprintf(buf, sizeof(buf),
                                     "method '%.*s.%.*s' expects between %zu and %zu argument(s), got %zu",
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
                                     "invalid argument %zu to '%.*s': expected '%s', got '%s'",
                                     i + 1, (int)mname.length, mname.start, exp_s, got_s);
                            sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
                        }
                    }
                    return resolve_type(s, m->op.return_type);
                }
            }
        }

        // 1c. Call on an instance: `obj.method(args...)` (works on T and *T / self)
        SemaType *obj_type = check_expr(s, obj);
        if (is_error_type(obj_type)) {
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        const SemaType *st = (obj_type->kind == STYPE_POINTER) ? obj_type->inner : obj_type;
        // Built-in methods on List<T>, Stack<T>, Queue<T>
        if (st != NULL && (st->kind == STYPE_LIST || st->kind == STYPE_STACK || st->kind == STYPE_QUEUE)) {
            if (slice_eq_cstr(mname.start, mname.length, "push")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "push() expects exactly 1 argument");
                } else {
                    SemaType *arg_t = check_expr(s, expr->as.call.args[0]);
                    if (!types_compatible(s, st->inner, arg_t)) {
                        char exp_s[64], got_s[64], buf[256];
                        sema_type_format(st->inner, exp_s, sizeof(exp_s));
                        sema_type_format(arg_t, got_s, sizeof(got_s));
                        snprintf(buf, sizeof(buf),
                                 "push() expects '%s', got '%s'", exp_s, got_s);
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
                    sema_error(s, expr->line, expr->col, "List.reserve() expects exactly 1 integer argument");
                } else {
                    SemaType *at = check_expr(s, expr->as.call.args[0]);
                    if (!is_error_type(at) && !is_concrete_int(at) && at->kind != STYPE_INT_UNTYPED) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "List.reserve() expects an integer capacity");
                    }
                }
                return make_simple_type(s->arena, STYPE_VOID);
            }
            char buf[256];
            snprintf(buf, sizeof(buf), "unknown method '%.*s' on this collection",
                     (int)mname.length, mname.start);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }

        // Built-in methods on Dict<K, V>
        if (st != NULL && st->kind == STYPE_DICT) {
            if (slice_eq_cstr(mname.start, mname.length, "set")) {
                if (expr->as.call.arg_count != 2) {
                    sema_error(s, expr->line, expr->col, "Dict.set() expects exactly 2 arguments (key, value)");
                } else {
                    SemaType *kt = check_expr(s, expr->as.call.args[0]);
                    SemaType *vt = check_expr(s, expr->as.call.args[1]);
                    if (!types_compatible(s, st->inner, kt)) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "incompatible key type for Dict.set()");
                    }
                    if (!types_compatible(s, st->value_type, vt)) {
                        sema_error(s, expr->as.call.args[1]->line, expr->as.call.args[1]->col,
                                   "incompatible value type for Dict.set()");
                    }
                }
                return make_simple_type(s->arena, STYPE_VOID);
            }
            if (slice_eq_cstr(mname.start, mname.length, "get")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "Dict.get() expects exactly 1 argument (key)");
                } else {
                    SemaType *kt = check_expr(s, expr->as.call.args[0]);
                    if (!types_compatible(s, st->inner, kt)) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "incompatible key type for Dict.get()");
                    }
                }
                return make_wrapped_type(s->arena, STYPE_OPTIONAL, st->value_type);
            }
            if (slice_eq_cstr(mname.start, mname.length, "has") ||
                slice_eq_cstr(mname.start, mname.length, "remove")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "Dict.has()/remove() expects exactly 1 argument (key)");
                } else {
                    SemaType *kt = check_expr(s, expr->as.call.args[0]);
                    if (!types_compatible(s, st->inner, kt)) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "incompatible key type for Dict.has()/remove()");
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
            snprintf(buf, sizeof(buf), "unknown method '%.*s' on Dict", (int)mname.length, mname.start);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }

        // Built-in methods on Set<T>
        if (st != NULL && st->kind == STYPE_SET) {
            if (slice_eq_cstr(mname.start, mname.length, "add") ||
                slice_eq_cstr(mname.start, mname.length, "has") ||
                slice_eq_cstr(mname.start, mname.length, "remove")) {
                if (expr->as.call.arg_count != 1) {
                    sema_error(s, expr->line, expr->col, "Set.add()/has()/remove() expects exactly 1 argument");
                } else {
                    SemaType *vt = check_expr(s, expr->as.call.args[0]);
                    if (!types_compatible(s, st->inner, vt)) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "incompatible element type for Set");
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
            snprintf(buf, sizeof(buf), "unknown method '%.*s' on Set", (int)mname.length, mname.start);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }

        // Built-in methods on String (available without import)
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
                               "String.contains()/starts_with()/ends_with() expects exactly 1 String argument");
                } else {
                    SemaType *at = check_expr(s, expr->as.call.args[0]);
                    if (!is_error_type(at) && at->kind != STYPE_STRING) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "expected a String argument");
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
                    sema_error(s, expr->line, expr->col, "String.split() expects exactly 1 String argument");
                } else {
                    SemaType *at = check_expr(s, expr->as.call.args[0]);
                    if (!is_error_type(at) && at->kind != STYPE_STRING) {
                        sema_error(s, expr->as.call.args[0]->line, expr->as.call.args[0]->col,
                                   "expected a String separator for String.split()");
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
            // Check for an extension method (`extend i32`, `extend String`, etc.)
            MethodDecl *em = find_extend_method(s, obj_type, mname.start, mname.length);
            if (em != NULL) {
                size_t min_args = count_required_params(em->op.params, em->op.param_count);
                if (expr->as.call.arg_count < min_args || expr->as.call.arg_count > em->op.param_count) {
                    char buf[256];
                    if (min_args == em->op.param_count) {
                        snprintf(buf, sizeof(buf),
                                 "extension method '%.*s' expects %zu argument(s), got %zu",
                                 (int)mname.length, mname.start,
                                 em->op.param_count, expr->as.call.arg_count);
                    } else {
                        snprintf(buf, sizeof(buf),
                                 "extension method '%.*s' expects between %zu and %zu argument(s), got %zu",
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
                                 "invalid argument %zu to '%.*s': expected '%s', got '%s'",
                                 i + 1, (int)mname.length, mname.start, exp_s, got_s);
                        sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
                    }
                }
                return resolve_type(s, em->op.return_type);
            }
            sema_error(s, callee->line, callee->col,
                       "unknown method call on this type");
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
            snprintf(buf, sizeof(buf), "unknown method '%.*s' on type '%.*s'",
                     (int)mname.length, mname.start, (int)st->name_len, st->name);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        if (m->is_static) {
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "method '%.*s' is static: call it via '%.*s.%.*s(...)'",
                     (int)mname.length, mname.start,
                     (int)owner->name.length, owner->name.start,
                     (int)mname.length, mname.start);
            sema_error(s, mname.line, mname.col, buf);
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        if (!m->is_public && s->current_type != owner) {
            char buf[256];
            snprintf(buf, sizeof(buf), "method '%.*s' on '%.*s' is private",
                     (int)mname.length, mname.start, (int)owner->name.length, owner->name.start);
            sema_error(s, mname.line, mname.col, buf);
        }
        size_t min_args = count_required_params(m->op.params, m->op.param_count);
        if (expr->as.call.arg_count < min_args || expr->as.call.arg_count > m->op.param_count) {
            char buf[256];
            if (min_args == m->op.param_count) {
                snprintf(buf, sizeof(buf),
                         "method '%.*s.%.*s' expects %zu argument(s), got %zu",
                         (int)td->name.length, td->name.start,
                         (int)mname.length, mname.start,
                         m->op.param_count, expr->as.call.arg_count);
            } else {
                snprintf(buf, sizeof(buf),
                         "method '%.*s.%.*s' expects between %zu and %zu argument(s), got %zu",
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
                         "invalid argument %zu to '%.*s': expected '%s', got '%s'",
                         i + 1, (int)mname.length, mname.start, exp_s, got_s);
                sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
            }
        }
        return resolve_type(s, m->op.return_type);
    }

    if (callee == NULL) {
        sema_error(s, expr->line, expr->col, "invalid function call");
        return make_simple_type(s->arena, STYPE_ERROR);
    }

    // Indirect call on a function-typed expression (e.g. `(op i32(i32 n){...})(5)`).
    if (callee->kind != EXPR_IDENT) {
        SemaType *ft = check_expr(s, callee);
        if (is_error_type(ft)) {
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        if (ft->kind != STYPE_FUNC) {
            sema_error(s, expr->line, expr->col, "expression is not callable");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        if (expr->as.call.arg_count != ft->param_count) {
            char buf[256];
            snprintf(buf, sizeof(buf), "function value expects %zu argument(s), got %zu",
                     ft->param_count, expr->as.call.arg_count);
            sema_error(s, expr->line, expr->col, buf);
            return ft->inner;
        }
        for (size_t i = 0; i < expr->as.call.arg_count; i++) {
            SemaType *actual = check_expr(s, expr->as.call.args[i]);
            if (!types_compatible(s, ft->param_types[i], actual)) {
                char exp_s[64], act_s[64], buf[512];
                sema_type_format(ft->param_types[i], exp_s, sizeof(exp_s));
                sema_type_format(actual, act_s, sizeof(act_s));
                snprintf(buf, sizeof(buf), "argument %zu: expected '%s', found '%s'",
                         i + 1, exp_s, act_s);
                sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
            }
        }
        return ft->inner;
    }

    Token name = callee->as.literal.token;

    // Local variable / parameter holding a function pointer (`var op i32(i32) f = ...; f(5)`).
    VarSymbol *fn_var = find_var(s, name.start, name.length);
    if (fn_var != NULL && fn_var->type != NULL && fn_var->type->kind == STYPE_FUNC) {
        SemaType *ft = fn_var->type;
        callee->resolved_type = ft;
        if (expr->as.call.arg_count != ft->param_count) {
            char buf[256];
            snprintf(buf, sizeof(buf), "function '%.*s' expects %zu argument(s), got %zu",
                     (int)name.length, name.start, ft->param_count, expr->as.call.arg_count);
            sema_error(s, expr->line, expr->col, buf);
            return ft->inner;
        }
        for (size_t i = 0; i < expr->as.call.arg_count; i++) {
            SemaType *actual = check_expr(s, expr->as.call.args[i]);
            if (!types_compatible(s, ft->param_types[i], actual)) {
                char exp_s[64], act_s[64], buf[512];
                sema_type_format(ft->param_types[i], exp_s, sizeof(exp_s));
                sema_type_format(actual, act_s, sizeof(act_s));
                snprintf(buf, sizeof(buf), "argument %zu to '%.*s': expected '%s', found '%s'",
                         i + 1, (int)name.length, name.start, exp_s, act_s);
                sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
            }
        }
        return ft->inner;
    }

    // Built-in `print(...)` function
    if (slice_eq_cstr(name.start, name.length, "print")) {
        if (expr->as.call.arg_count != 1) {
            sema_error(s, expr->line, expr->col, "print() expects exactly 1 argument");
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
                           "print() expects a String or a type implementing '+op String to_s()'");
            }
        } else if (arg->kind == EXPR_STRING) {
            check_print_interpolation(s, arg->as.literal.token);
        }
        return make_simple_type(s->arena, STYPE_VOID);
    }

    // Built-in `input()` function: reads a line from stdin -> `!String`
    if (slice_eq_cstr(name.start, name.length, "input")) {
        if (expr->as.call.arg_count != 0) {
            sema_error(s, expr->line, expr->col, "input() takes no arguments");
        }
        return make_wrapped_type(s->arena, STYPE_FALLIBLE,
                                 make_simple_type(s->arena, STYPE_STRING));
    }

    // Built-in `error("message")` function: creates an error value for a `!T` return
    if (slice_eq_cstr(name.start, name.length, "error")) {
        if (expr->as.call.arg_count != 1) {
            sema_error(s, expr->line, expr->col, "error() expects exactly 1 String message");
            return make_simple_type(s->arena, STYPE_ERROR_VAL);
        }
        Expr *arg = expr->as.call.args[0];
        SemaType *arg_type = check_expr(s, arg);
        if (!is_error_type(arg_type) && arg_type->kind != STYPE_STRING) {
            sema_error(s, arg->line, arg->col, "error() expects a String");
        }
        return make_simple_type(s->arena, STYPE_ERROR_VAL);
    }

    // Constructor of a `type`: `Player(args...)`
    TypeDecl *td = find_type(s, name.start, name.length);
    if (td != NULL) {
        size_t max_params = (td->ctor != NULL) ? td->ctor->param_count : 0;
        size_t min_params = (td->ctor != NULL)
            ? count_required_params(td->ctor->params, td->ctor->param_count) : 0;
        if (expr->as.call.arg_count < min_params || expr->as.call.arg_count > max_params) {
            char buf[256];
            if (min_params == max_params) {
                snprintf(buf, sizeof(buf),
                         "constructor '%.*s' expects %zu argument(s), got %zu",
                         (int)name.length, name.start, max_params, expr->as.call.arg_count);
            } else {
                snprintf(buf, sizeof(buf),
                         "constructor '%.*s' expects between %zu and %zu argument(s), got %zu",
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
                         "invalid argument %zu to constructor '%.*s': expected '%s', got '%s'",
                         i + 1, (int)name.length, name.start, exp_s, got_s);
                sema_error(s, expr->as.call.args[i]->line, expr->as.call.args[i]->col, buf);
            }
        }
        return make_struct_type(s->arena, td->name.start, td->name.length);
    }

    // `op` function defined in the file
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
                     "function '%.*s' expects %zu argument(s), got %zu",
                     (int)name.length, name.start, op->param_count, expr->as.call.arg_count);
        } else {
            snprintf(buf, sizeof(buf),
                     "function '%.*s' expects between %zu and %zu argument(s), got %zu",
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
                     "argument %zu to '%.*s': expected '%s', found '%s'",
                     i + 1, (int)(name.length < 64 ? name.length : 64), name.start, exp_s, act_s);
            sema_error(s, arg->line, arg->col, buf);
        }
    }

    return op->return_type;
}

// Checks a binary operation (+, -, *, /, %, ==, !=, <, <=, >, >=, &&, ||).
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
                       "logical operators '&&' and '||' require bool operands");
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
                         "type '%.*s' must include 'use Equatable' or 'use Comparable' to use '==' / '!='",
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
                         "type '%.*s' must include 'use Comparable' to use ordering operators",
                         (int)common->name_len, common->name);
                sema_error(s, expr->line, expr->col, buf);
                return make_simple_type(s->arena, STYPE_ERROR);
            }
            return make_simple_type(s->arena, STYPE_BOOL);
        }
        if (!is_numeric(common)) {
            sema_error(s, expr->line, expr->col,
                       "comparison is only allowed on numeric or Comparable types");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        return make_simple_type(s->arena, STYPE_BOOL);
    }

    if (op == TOKEN_PERCENT) {
        if (!is_concrete_int(common) && common->kind != STYPE_INT_UNTYPED) {
            sema_error(s, expr->line, expr->col,
                       "modulo operator '%' is only allowed on integer types");
            return make_simple_type(s->arena, STYPE_ERROR);
        }
        return common;
    }

    if (op == TOKEN_PLUS && common->kind == STYPE_STRING) {
        return common;
    }

    if (!is_numeric(common)) {
        sema_error(s, expr->line, expr->col,
                   "arithmetic operations are only allowed on numeric types");
        return make_simple_type(s->arena, STYPE_ERROR);
    }
    return common;
}

// Checks any expression and annotates `expr->resolved_type`.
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
                           "'self' can only be used inside an instance method, constructor, or 'extend'");
            } else {
                SemaType *st = make_struct_type(s->arena, s->current_type->name.start,
                                                s->current_type->name.length);
                result = make_wrapped_type(s->arena, STYPE_POINTER, st);
            }
            break;

        case EXPR_IDENT: {
            Token tok = expr->as.literal.token;
            VarSymbol *var = find_var(s, tok.start, tok.length);
            if (var != NULL) {
                result = var->type;
            } else {
                // Allow passing a top-level `op` function by name as a function value.
                OpSymbol *op = find_op(s, tok.start, tok.length);
                if (op != NULL) {
                    result = make_func_type(s->arena, op->return_type,
                                            op->param_types, op->param_count);
                } else {
                    char buf[256], hint_buf[128];
                    snprintf(buf, sizeof(buf), "undefined variable '%.*s'",
                             (int)tok.length, tok.start);
                    const char *hint = suggest_var(s, tok.start, tok.length, hint_buf, sizeof(hint_buf));
                    sema_error_help(s, tok.line, tok.col, (int)tok.length, buf, hint);
                }
            }
            break;
        }

        case EXPR_UNARY: {
            TokenKind op = expr->as.unary.op;
            Expr *operand = expr->as.unary.operand;

            if (op == TOKEN_AMP) {
                // `&x`: only allowed on a mutable variable (never on const or a literal)
                if (operand == NULL || operand->kind != EXPR_IDENT) {
                    sema_error(s, expr->line, expr->col,
                               "address-of operator '&' can only be applied to a variable");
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
                // `*ptr`: dereference of a `*T` pointer -> returns `T`
                if (inner->kind != STYPE_POINTER) {
                    char t_s[128], buf[256];
                    sema_type_format(inner, t_s, sizeof(t_s));
                    snprintf(buf, sizeof(buf),
                             "cannot dereference value of type '%s' (pointer '*T' required)",
                             t_s);
                    sema_error(s, expr->line, expr->col, buf);
                } else {
                    result = inner->inner;
                }
            } else if (op == TOKEN_MINUS) {
                if (!is_numeric(inner)) {
                    sema_error(s, expr->line, expr->col,
                               "unary '-' requires a numeric type");
                } else {
                    result = inner;
                }
            } else if (op == TOKEN_BANG) {
                if (inner->kind != STYPE_BOOL) {
                    sema_error(s, expr->line, expr->col, "logical '!' requires a bool");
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
                sema_error(s, expr->line, expr->col, "invalid explicit cast");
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
                         "'else' operator requires an optional '?T' on the left (found '%s')",
                         o_s);
                sema_error(s, expr->line, expr->col, buf);
                break;
            }
            if (!types_compatible(s, opt_type->inner, fb_type)) {
                char exp_s[64], fb_s[64], buf[256];
                sema_type_format(opt_type->inner, exp_s, sizeof(exp_s));
                sema_type_format(fb_type, fb_s, sizeof(fb_s));
                snprintf(buf, sizeof(buf),
                         "incompatible fallback value after 'else': expected '%s', found '%s'",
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
                         "'catch' requires a fallible '!T' expression on the left (found '%s')", f_s);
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
                                 "unknown variant '%.*s' in enum '%.*s'",
                                 (int)mem.length, mem.start,
                                 (int)en->name.length, en->name.start);
                        sema_error(s, mem.line, mem.col, buf);
                        break;
                    }
                    result = make_enum_type(s->arena, en->name.start, en->name.length);
                    break;
                }
                // Static class field: `Player.MAX_HP` / `Player.count`
                if (find_var(s, obj_tok.start, obj_tok.length) == NULL) {
                    TypeDecl *static_td = find_type(s, obj_tok.start, obj_tok.length);
                    if (static_td != NULL) {
                        obj->resolved_type = make_struct_type(s->arena, static_td->name.start,
                                                              static_td->name.length);
                        TypeDecl *owner = NULL;
                        FieldDecl *f = find_field_in_hierarchy(s, static_td, mem.start, mem.length, &owner);
                        if (f == NULL) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "unknown field '%.*s' on type '%.*s'",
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
                            snprintf(buf, sizeof(buf), "static field '%.*s' on '%.*s' is private",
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
                snprintf(buf, sizeof(buf), "unknown property '%.*s' on String",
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
                snprintf(buf, sizeof(buf), "unknown property '%.*s' on this collection",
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
                    snprintf(buf, sizeof(buf), "unknown field '%.*s' on type '%.*s'",
                             (int)mem.length, mem.start, (int)st->name_len, st->name);
                    sema_error(s, mem.line, mem.col, buf);
                    break;
                }
                if (f->is_static) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "field '%.*s' is static: access it via '%.*s.%.*s'",
                             (int)mem.length, mem.start,
                             (int)owner->name.length, owner->name.start,
                             (int)mem.length, mem.start);
                    sema_error(s, mem.line, mem.col, buf);
                    break;
                }
                if (!f->is_public && s->current_type != owner) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "field '%.*s' on '%.*s' is private",
                             (int)mem.length, mem.start, (int)owner->name.length, owner->name.start);
                    sema_error(s, mem.line, mem.col, buf);
                    break;
                }
                result = resolve_type(s, f->type);
                break;
            }
            sema_error(s, expr->line, expr->col,
                       "member access '.' is not supported on this type");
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
                sema_error(s, expr->line, expr->col, "indexing '[i]' is only supported on List<T>");
                break;
            }
            if (!is_concrete_int(it) && it->kind != STYPE_INT_UNTYPED) {
                sema_error(s, expr->as.index_expr.index->line, expr->as.index_expr.index->col,
                           "List<T> index must be an integer");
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
                                 "type '%.*s' must define '+op String to_s()' to be interpolated",
                                 (int)pt->name_len, pt->name);
                        sema_error(s, part->line, part->col, buf);
                        continue;
                    }
                }
                if (!printable) {
                    char p_s[64], buf[256];
                    sema_type_format(pt, p_s, sizeof(p_s));
                    snprintf(buf, sizeof(buf),
                             "type '%s' is not printable in '{...}' interpolation", p_s);
                    sema_error(s, part->line, part->col, buf);
                }
            }
            result = make_simple_type(s->arena, STYPE_STRING);
            break;
        }

        case EXPR_LAMBDA: {
            SemaType *ret_t = resolve_type(s, expr->as.lambda.return_type);
            size_t pc = expr->as.lambda.param_count;
            SemaType **ptypes = NULL;
            if (pc > 0) {
                ptypes = (SemaType **)arena_alloc(s->arena, pc * sizeof(SemaType *));
                for (size_t i = 0; i < pc; i++) {
                    ptypes[i] = resolve_type(s, expr->as.lambda.params[i].type);
                }
            }
            SemaType *saved_ret = s->current_return_type;
            TypeDecl *saved_type = s->current_type;
            SemaType *saved_ext = s->current_ext_self;
            int saved_loop = s->loop_depth;
            bool saved_ctor = s->in_ctor;
            bool saved_static = s->in_static_method;

            s->current_return_type = ret_t;
            s->current_type = NULL;
            s->current_ext_self = NULL;
            s->loop_depth = 0;
            s->in_ctor = false;
            s->in_static_method = false;

            push_scope(s);
            for (size_t i = 0; i < pc; i++) {
                declare_var(s, expr->as.lambda.params[i].name, ptypes[i], false);
            }
            check_stmt(s, expr->as.lambda.body);
            pop_scope(s);

            s->current_return_type = saved_ret;
            s->current_type = saved_type;
            s->current_ext_self = saved_ext;
            s->loop_depth = saved_loop;
            s->in_ctor = saved_ctor;
            s->in_static_method = saved_static;

            result = make_func_type(s->arena, ret_t, ptypes, pc);
            break;
        }
    }

    expr->resolved_type = result;
    return result;
}

// =========================================================================
// Statement checking
// =========================================================================

static void check_stmt(Sema *s, Stmt *stmt);

// Checks a `{ ... }` block, optionally creating a new lexical scope.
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

// Checks an assignment (`x = val` or `*ptr = val`).
static void check_assign_stmt(Sema *s, Stmt *stmt) {
    Expr *target = stmt->as.assign.target;
    SemaType *val_type = check_expr(s, stmt->as.assign.value);

    if (target == NULL) {
        sema_error(s, stmt->line, stmt->col, "invalid assignment target");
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
        // `*ptr = val`: checks that `ptr` is a `*T` pointer
        target_type = check_expr(s, target);
    } else if (target->kind == EXPR_INDEX) {
        // `list[i] = val`
        target_type = check_expr(s, target);
    } else if (target->kind == EXPR_MEMBER) {
        // `Type.static_var = val`, `self.field = val`, or `obj.field = val`
        Expr *obj = target->as.member.object;
        Token mem = target->as.member.member;

        // Case 1: assignment to a static class field (`Player.count += 1`)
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
                    snprintf(buf, sizeof(buf), "unknown field '%.*s' on type '%.*s'",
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
                    snprintf(buf, sizeof(buf), "static field '%.*s' on '%.*s' is private",
                             (int)mem.length, mem.start,
                             (int)owner->name.length, owner->name.start);
                    sema_error(s, mem.line, mem.col, buf);
                    return;
                }
                if (f->is_const) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "cannot modify static constant '%.*s.%.*s'",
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
                snprintf(buf, sizeof(buf), "cannot modify a field of constant '%.*s'",
                         (int)root->length, root->name);
                sema_error(s, target->line, target->col, buf);
                return;
            }
        }
        const SemaType *st = (obj_type->kind == STYPE_POINTER) ? obj_type->inner : obj_type;
        if (st == NULL || st->kind != STYPE_STRUCT) {
            sema_error(s, target->line, target->col, "invalid member assignment target");
            return;
        }
        TypeDecl *td = find_type(s, st->name, st->name_len);
        TypeDecl *owner = NULL;
        FieldDecl *f = (td != NULL) ? find_field_in_hierarchy(s, td, mem.start, mem.length, &owner) : NULL;
        if (f == NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "unknown field '%.*s' on type '%.*s'",
                     (int)mem.length, mem.start, (int)st->name_len, st->name);
            sema_error(s, mem.line, mem.col, buf);
            return;
        }
        if (!f->is_public && s->current_type != owner) {
            char buf[256];
            snprintf(buf, sizeof(buf), "field '%.*s' on '%.*s' is private",
                     (int)mem.length, mem.start, (int)owner->name.length, owner->name.start);
            sema_error(s, mem.line, mem.col, buf);
            return;
        }
        bool allow_const_init = (s->in_ctor && s->current_type == td && obj->kind == EXPR_SELF);
        if (f->is_const && !allow_const_init) {
            char buf[256];
            snprintf(buf, sizeof(buf), "cannot modify constant field '%.*s' on '%.*s'",
                     (int)mem.length, mem.start, (int)owner->name.length, owner->name.start);
            sema_error(s, mem.line, mem.col, buf);
            return;
        }
        target_type = resolve_type(s, f->type);
        target->resolved_type = target_type;
    } else {
        sema_error(s, target->line, target->col,
                   "invalid assignment target (expected variable, field, or *ptr)");
        return;
    }

    check_assign_compat:
    if (!types_compatible(s, target_type, val_type)) {
        char t_s[64], v_s[64], buf[512];
        sema_type_format(target_type, t_s, sizeof(t_s));
        sema_type_format(val_type, v_s, sizeof(v_s));
        snprintf(buf, sizeof(buf),
                 "invalid assignment: expected '%s', found '%s'", t_s, v_s);
        sema_error(s, stmt->line, stmt->col, buf);
    }
}

// Evaluates an integer or char constant for a `switch` `case`.
// Returns true if the expression is a valid constant and writes its value to `out_val`.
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
        // Expected format: 'a' or '\n', '\t', '\\', '\''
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

// Checks a `switch` statement (types, constants, duplicates, and enum exhaustiveness).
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
                 "'switch' only supports enums, integers, or char (found '%s')", s_buf);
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
                             "incompatible case: expected variant of '%s', found '%s'",
                             exp_s, got_s);
                    sema_error(s, c->line, c->col, buf);
                } else if (c->value->kind != EXPR_MEMBER) {
                    sema_error(s, c->line, c->col,
                               "enum 'case' value must be a constant 'Enum.Variant'");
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
            // Exhaustiveness check: every variant must be covered
            for (size_t v = 0; v < en->variant_count; v++) {
                if (!covered[v]) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "non-exhaustive switch on '%.*s': missing variant '%.*s' (add a 'case' or 'default')",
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
                             "incompatible case: expected '%s', found '%s'",
                             exp_s, got_s);
                    sema_error(s, c->line, c->col, buf);
                } else {
                    long long val = 0;
                    if (!eval_switch_const_int(c->value, &val)) {
                        sema_error(s, c->line, c->col,
                                   "'case' value must be a constant literal");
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

// Checks any statement.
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
                           "'if' condition must be of type bool");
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
                           "range 'for' loop variable must be an integer");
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
                             "loop variable type '%s' is incompatible with element type '%s'",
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
                           "'for' condition must be of type bool");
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
                               "a 'void' function cannot return a value");
                } else if (!types_compatible(s, s->current_return_type, val_type)) {
                    char r_s[64], v_s[64], buf[512];
                    sema_type_format(s->current_return_type, r_s, sizeof(r_s));
                    sema_type_format(val_type, v_s, sizeof(v_s));
                    snprintf(buf, sizeof(buf),
                             "expected return type '%s', found '%s'", r_s, v_s);
                    sema_error(s, stmt->line, stmt->col, buf);
                }
            }
            break;
        }

        case STMT_BREAK:
            if (s->loop_depth == 0) {
                sema_error(s, stmt->line, stmt->col, "'break' used outside of a 'for' loop");
            }
            break;

        case STMT_CONTINUE:
            if (s->loop_depth == 0) {
                sema_error(s, stmt->line, stmt->col, "'continue' used outside of a 'for' loop");
            }
            break;

        case STMT_EXPR: {
            SemaType *t = check_expr(s, stmt->as.expr_stmt.expr);
            if (t != NULL && t->kind == STYPE_FALLIBLE) {
                sema_error(s, stmt->line, stmt->col,
                           "unhandled fallible '!T' result: handle it with 'catch err { ... }'");
            }
            break;
        }
    }
}

// =========================================================================
// Semantic analysis entry point (2 passes over `op` declarations)
// =========================================================================

// Checks an entire program in 2 passes (`op` signatures, then function bodies).
bool sema_check_program(const char *filename, Program *program, Arena *arena) {
    if (!mono_program(filename, program, arena)) {
        return false;
    }

    Sema s;
    memset(&s, 0, sizeof(Sema));
    s.filename = filename;
    s.arena = arena;

    // Pass 0: register all `enum` declarations and validate their variants
    for (size_t i = 0; i < program->enum_count; i++) {
        EnumDecl *en = program->enums[i];
        if (slice_eq_cstr(en->name.start, en->name.length, "String") ||
            find_enum(&s, en->name.start, en->name.length) != NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "enum '%.*s' is already defined",
                     (int)en->name.length, en->name.start);
            sema_error(&s, en->line, en->col, buf);
            continue;
        }

        // Check for duplicate variants in the enum
        for (size_t a = 0; a < en->variant_count; a++) {
            for (size_t b = a + 1; b < en->variant_count; b++) {
                if (slice_eq(en->variants[a].start, en->variants[a].length,
                             en->variants[b].start, en->variants[b].length)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf),
                             "duplicate variant '%.*s' in enum '%.*s'",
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

    // Pass 0a-bis: register all top-level `mixin` declarations
    for (size_t i = 0; i < program->mixin_count; i++) {
        MixinDecl *mx = program->mixins[i];
        if (slice_eq_cstr(mx->name.start, mx->name.length, "Equatable") ||
            slice_eq_cstr(mx->name.start, mx->name.length, "Comparable") ||
            find_mixin(&s, mx->name.start, mx->name.length) != NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "mixin '%.*s' is already defined or reserved",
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

    // Pass 0b: register all user `type` declarations and check for internal duplicates
    for (size_t i = 0; i < program->type_count; i++) {
        TypeDecl *td = program->types[i];
        if (slice_eq_cstr(td->name.start, td->name.length, "String") ||
            find_enum(&s, td->name.start, td->name.length) != NULL ||
            find_type(&s, td->name.start, td->name.length) != NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "type '%.*s' is already defined",
                     (int)td->name.length, td->name.start);
            sema_error(&s, td->line, td->col, buf);
            continue;
        }
        for (size_t a = 0; a < td->field_count; a++) {
            for (size_t b = a + 1; b < td->field_count; b++) {
                if (slice_eq(td->fields[a].name.start, td->fields[a].name.length,
                             td->fields[b].name.start, td->fields[b].name.length)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "duplicate field '%.*s' in '%.*s'",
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
                    snprintf(buf, sizeof(buf), "duplicate method '%.*s' in '%.*s'",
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

    // Pass 0b-bis: inject `use Mixin` members into each `type` (and enable Equatable/Comparable)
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
                snprintf(buf, sizeof(buf), "unknown mixin '%.*s' in type '%.*s'",
                         (int)uname.length, uname.start,
                         (int)td->name.length, td->name.start);
                sema_error(&s, uname.line, uname.col, buf);
                continue;
            }

            // Inject mixin fields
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
                                     "field conflict '%.*s' injected by mixin '%.*s' into '%.*s'",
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

            // Inject mixin methods (methods already defined in `td` take precedence)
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

    // Pass 0b-ter: process `extend Type { ... }` blocks
    // - On a user `type`: inject directly into `td->methods`
    // - On a primitive / String / enum: register in `s.extends`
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
                                     "method '%.*s' already exists on '%.*s'",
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

    // Pass 0c: validate single inheritance (`type B : A`) — existence, cycles, duplicate fields
    for (size_t i = 0; i < program->type_count; i++) {
        TypeDecl *td = program->types[i];
        if (!td->has_parent) {
            continue;
        }
        TypeDecl *parent = find_type(&s, td->parent_name.start, td->parent_name.length);
        if (parent == NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "unknown parent type '%.*s' for '%.*s'",
                     (int)td->parent_name.length, td->parent_name.start,
                     (int)td->name.length, td->name.start);
            sema_error(&s, td->parent_name.line, td->parent_name.col, buf);
            continue;
        }
        if (parent == td || is_subtype_of(&s, parent, td)) {
            char buf[256];
            snprintf(buf, sizeof(buf), "inheritance cycle detected for type '%.*s'",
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
                         "field '%.*s' on '%.*s' redefines an inherited field from '%.*s'",
                         (int)td->fields[f].name.length, td->fields[f].name.start,
                         (int)td->name.length, td->name.start,
                         (int)owner->name.length, owner->name.start);
                sema_error(&s, td->fields[f].line, td->fields[f].col, buf);
            }
        }
    }

    // Pass 0d: validate standard mixin contracts (`Equatable` -> eq, `Comparable` -> cmp)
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
                         "type '%.*s' uses 'Comparable' and must define '+op i32 cmp(%.*s other)'",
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
                         "type '%.*s' uses 'Equatable' and must define '+op bool eq(%.*s other)'",
                         (int)td->name.length, td->name.start,
                         (int)td->name.length, td->name.start);
                sema_error(&s, td->line, td->col, buf);
            }
        }
    }

    // Pass 1: register all `op` signatures
    for (size_t i = 0; i < program->op_count; i++) {
        OpDecl *decl = program->ops[i];
        if (find_op(&s, decl->name.start, decl->name.length) != NULL) {
            char buf[256];
            snprintf(buf, sizeof(buf), "function '%.*s' is already defined",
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

    // Pass 2: check the body of each `op` (and default parameter values)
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

    // Pass 2b: check fields, constructors, and methods of each `type`
    for (size_t i = 0; i < program->type_count; i++) {
        TypeDecl *td = program->types[i];
        s.current_type = td;

        for (size_t f = 0; f < td->field_count; f++) {
            SemaType *ft = resolve_type(&s, td->fields[f].type);
            if (ft->kind == STYPE_VOID) {
                sema_error(&s, td->fields[f].line, td->fields[f].col,
                           "a field cannot have type 'void'");
            }
            if (td->fields[f].default_init != NULL) {
                SemaType *it = check_expr(&s, td->fields[f].default_init);
                if (!types_compatible(&s, ft, it)) {
                    char f_s[64], i_s[64], buf[256];
                    sema_type_format(ft, f_s, sizeof(f_s));
                    sema_type_format(it, i_s, sizeof(i_s));
                    snprintf(buf, sizeof(buf),
                             "incompatible default value for field '%.*s': expected '%s', found '%s'",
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

    // Pass 2c: check extension method bodies on primitives / String / enum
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
