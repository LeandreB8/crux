#include "codegen.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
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
    bool in_main;
    bool in_ctor;
    FILE *out;
    int indent;
    int tmp_counter; // Compteur pour les variables temporaires `_crx_res_N` / `_crx_mem_N`
    int mem_stack[64];
    int mem_depth;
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

// Cherche un `type` utilisateur dans le programme par son nom (NULL si introuvable).
static const TypeDecl *cg_find_type(const Codegen *cg, const char *name, size_t len) {
    if (cg == NULL || cg->program == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < cg->program->type_count; i++) {
        Token tname = cg->program->types[i]->name;
        if (tname.length == len && memcmp(tname.start, name, len) == 0) {
            return cg->program->types[i];
        }
    }
    return NULL;
}

// Renvoie le `TypeDecl` parent direct de `td` (NULL s'il n'hérite de rien).
static const TypeDecl *cg_find_parent(const Codegen *cg, const TypeDecl *td) {
    if (td == NULL || !td->has_parent) {
        return NULL;
    }
    return cg_find_type(cg, td->parent_name.start, td->parent_name.length);
}

// Remplit `chain` avec la hiérarchie de `td` dans l'ordre racine -> ... -> `td`.
static size_t cg_collect_hierarchy(const Codegen *cg, const TypeDecl *td,
                                   const TypeDecl **chain, size_t max_depth) {
    const TypeDecl *rev[64];
    size_t count = 0;
    const TypeDecl *cur = td;
    while (cur != NULL && count < max_depth && count < 64) {
        rev[count++] = cur;
        cur = cg_find_parent(cg, cur);
    }
    for (size_t i = 0; i < count; i++) {
        chain[i] = rev[count - 1 - i];
    }
    return count;
}

// Cherche une méthode dans `td` puis dans ses ancêtres (override prioritaire).
static const MethodDecl *cg_find_method_in_hierarchy(const Codegen *cg, const TypeDecl *td,
                                                     const char *name, size_t len,
                                                     const TypeDecl **out_owner) {
    const TypeDecl *cur = td;
    for (int depth = 0; cur != NULL && depth < 64; depth++) {
        for (size_t i = 0; i < cur->method_count; i++) {
            Token mname = cur->methods[i].op.name;
            if (mname.length == len && memcmp(mname.start, name, len) == 0) {
                if (out_owner != NULL) {
                    *out_owner = cur;
                }
                return &cur->methods[i];
            }
        }
        cur = cg_find_parent(cg, cur);
    }
    return NULL;
}

// Cherche un attribut dans `td` puis dans ses ancêtres.
static const FieldDecl *cg_find_field_in_hierarchy(const Codegen *cg, const TypeDecl *td,
                                                   const char *name, size_t len,
                                                   const TypeDecl **out_owner) {
    const TypeDecl *cur = td;
    for (int depth = 0; cur != NULL && depth < 64; depth++) {
        for (size_t i = 0; i < cur->field_count; i++) {
            Token fname = cur->fields[i].name;
            if (fname.length == len && memcmp(fname.start, name, len) == 0) {
                if (out_owner != NULL) {
                    *out_owner = cur;
                }
                return &cur->fields[i];
            }
        }
        cur = cg_find_parent(cg, cur);
    }
    return NULL;
}

// Indique si `ext` cible un `type` utilisateur (déjà injecté dans `TypeDecl->methods`).
static bool cg_is_struct_extend(const Codegen *cg, const ExtendDecl *ext) {
    if (ext == NULL || ext->target_type == NULL || ext->target_type->kind != TYPE_SIMPLE) {
        return false;
    }
    Token name = ext->target_type->as.simple.name;
    return cg_find_type(cg, name.start, name.length) != NULL;
}

// Cherche une méthode d'extension (`extend`) sur un type non-struct pour `ot`.
static const MethodDecl *cg_find_extend_method(const Codegen *cg, const SemaType *ot,
                                               const char *name, size_t len,
                                               const ExtendDecl **out_ext) {
    if (ot == NULL || cg->program == NULL) {
        return NULL;
    }
    SemaTypeKind eff_kind = ot->kind;
    if (eff_kind == STYPE_INT_UNTYPED) eff_kind = STYPE_I32;
    if (eff_kind == STYPE_FLOAT_UNTYPED) eff_kind = STYPE_F64;

    for (size_t i = 0; i < cg->program->extend_count; i++) {
        const ExtendDecl *ext = cg->program->extends[i];
        if (cg_is_struct_extend(cg, ext)) {
            continue;
        }
        bool type_match = false;
        if (eff_kind == STYPE_ENUM && ext->target_type->kind == TYPE_SIMPLE) {
            Token tn = ext->target_type->as.simple.name;
            type_match = slice_eq(tn.start, tn.length, ot->name, ot->name_len);
        } else {
            type_match = (type_expr_kind(ext->target_type) == eff_kind);
        }
        if (!type_match) {
            continue;
        }
        for (size_t m = 0; m < ext->method_count; m++) {
            Token mn = ext->methods[m].op.name;
            if (mn.length == len && memcmp(mn.start, name, len) == 0) {
                if (out_ext != NULL) {
                    *out_ext = ext;
                }
                return &ext->methods[m];
            }
        }
    }
    return NULL;
}

// Émet l'expression C constante pour une méthode d'introspection compile-time sur `td`.
// Inclut les attributs et méthodes hérités. Renvoie true si `mname` est reconnue.
static bool emit_introspection_call(Codegen *cg, const TypeDecl *td, Token mname) {
    if (td == NULL) {
        return false;
    }
    if (slice_eq_cstr(mname.start, mname.length, "type_name")) {
        fprintf(cg->out, "crx_str_lit(\"%.*s\", %zu)",
                (int)td->name.length, td->name.start, td->name.length);
        return true;
    }
    const TypeDecl *chain[64];
    size_t depth = cg_collect_hierarchy(cg, td, chain, 64);

    if (slice_eq_cstr(mname.start, mname.length, "field_count")) {
        size_t inst_fields = 0;
        for (size_t c = 0; c < depth; c++) {
            for (size_t i = 0; i < chain[c]->field_count; i++) {
                if (!chain[c]->fields[i].is_static) {
                    inst_fields++;
                }
            }
        }
        fprintf(cg->out, "UINT64_C(%zu)", inst_fields);
        return true;
    }
    if (slice_eq_cstr(mname.start, mname.length, "fields")) {
        fputs("crx_str_lit(\"", cg->out);
        size_t total_len = 0;
        bool first = true;
        for (size_t c = 0; c < depth; c++) {
            for (size_t i = 0; i < chain[c]->field_count; i++) {
                if (chain[c]->fields[i].is_static) {
                    continue;
                }
                if (!first) {
                    fputs(", ", cg->out);
                    total_len += 2;
                }
                emit_token(cg, chain[c]->fields[i].name);
                total_len += chain[c]->fields[i].name.length;
                first = false;
            }
        }
        fprintf(cg->out, "\", %zu)", total_len);
        return true;
    }
    if (slice_eq_cstr(mname.start, mname.length, "methods")) {
        fputs("crx_str_lit(\"", cg->out);
        size_t total_len = 0;
        bool first = true;
        for (size_t c = 0; c < depth; c++) {
            for (size_t i = 0; i < chain[c]->method_count; i++) {
                Token mn = chain[c]->methods[i].op.name;
                // Évite les doublons si une méthode est surchargée dans un enfant
                bool overridden_later = false;
                for (size_t k = c + 1; k < depth; k++) {
                    for (size_t j = 0; j < chain[k]->method_count; j++) {
                        Token kn = chain[k]->methods[j].op.name;
                        if (kn.length == mn.length && memcmp(kn.start, mn.start, mn.length) == 0) {
                            overridden_later = true;
                            break;
                        }
                    }
                    if (overridden_later) break;
                }
                if (overridden_later) {
                    continue;
                }
                if (!first) {
                    fputs(", ", cg->out);
                    total_len += 2;
                }
                emit_token(cg, mn);
                total_len += mn.length;
                first = false;
            }
        }
        fprintf(cg->out, "\", %zu)", total_len);
        return true;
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
    } else if (type != NULL && type->kind == STYPE_STRUCT) {
        fprintf(cg->out, "Type_%.*s", (int)type->name_len, type->name);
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
        if (cg_find_type(cg, name.start, name.length) != NULL) {
            fprintf(cg->out, "Type_%.*s", (int)name.length, name.start);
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
    if (type->kind == STYPE_STRUCT) {
        fprintf(cg->out, "CrxType_%.*s", (int)type->name_len, type->name);
        return;
    }
    if (type->kind == STYPE_LIST) {
        fputs("CrxList_", cg->out);
        emit_sema_suffix(cg, type->inner);
        return;
    }
    if (type->kind == STYPE_STACK) {
        fputs("CrxStack_", cg->out);
        emit_sema_suffix(cg, type->inner);
        return;
    }
    if (type->kind == STYPE_QUEUE) {
        fputs("CrxQueue_", cg->out);
        emit_sema_suffix(cg, type->inner);
        return;
    }
    if (type->kind == STYPE_DICT) {
        fputs("CrxDict_", cg->out);
        emit_sema_suffix(cg, type->inner);
        fputs("_", cg->out);
        emit_sema_suffix(cg, type->value_type);
        return;
    }
    if (type->kind == STYPE_SET) {
        fputs("CrxSet_", cg->out);
        emit_sema_suffix(cg, type->inner);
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
        case STYPE_STRING: fputs("CrxString", cg->out); break;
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
    if (type->kind == TYPE_GENERIC && type->as.generic.arg_count == 1) {
        Token gname = type->as.generic.name;
        if (slice_eq_cstr(gname.start, gname.length, "List")) {
            fputs("CrxList_", cg->out);
            emit_type_suffix(cg, type->as.generic.type_args[0]);
            return;
        }
        if (slice_eq_cstr(gname.start, gname.length, "Stack")) {
            fputs("CrxStack_", cg->out);
            emit_type_suffix(cg, type->as.generic.type_args[0]);
            return;
        }
        if (slice_eq_cstr(gname.start, gname.length, "Queue")) {
            fputs("CrxQueue_", cg->out);
            emit_type_suffix(cg, type->as.generic.type_args[0]);
            return;
        }
        if (slice_eq_cstr(gname.start, gname.length, "Set")) {
            fputs("CrxSet_", cg->out);
            emit_type_suffix(cg, type->as.generic.type_args[0]);
            return;
        }
    }
    if (type->kind == TYPE_GENERIC && type->as.generic.arg_count == 2) {
        Token gname = type->as.generic.name;
        if (slice_eq_cstr(gname.start, gname.length, "Dict")) {
            fputs("CrxDict_", cg->out);
            emit_type_suffix(cg, type->as.generic.type_args[0]);
            fputs("_", cg->out);
            emit_type_suffix(cg, type->as.generic.type_args[1]);
            return;
        }
    }
    if (type->kind == TYPE_SIMPLE) {
        Token name = type->as.simple.name;
        if (cg_is_enum_name(cg, name.start, name.length)) {
            fprintf(cg->out, "CrxEnum_%.*s", (int)name.length, name.start);
            return;
        }
        if (cg_find_type(cg, name.start, name.length) != NULL) {
            fprintf(cg->out, "CrxType_%.*s", (int)name.length, name.start);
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
        case STYPE_STRING: fputs("CrxString", cg->out); break;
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

// Émet le runtime C11 minimal de Crux : CrxArena (mem { ... }) et CrxString (UTF-8).
static void emit_runtime_helpers(FILE *out) {
    fputs("// Runtime C11 Crux : Arènes mémoire (CrxArena) & Chaînes UTF-8 (CrxString)\n", out);
    fputs("#if defined(__GNUC__) || defined(__clang__)\n", out);
    fputs("#define CRX_LIKELY(x)   __builtin_expect(!!(x), 1)\n", out);
    fputs("#define CRX_UNLIKELY(x) __builtin_expect(!!(x), 0)\n", out);
    fputs("#else\n", out);
    fputs("#define CRX_LIKELY(x)   (x)\n", out);
    fputs("#define CRX_UNLIKELY(x) (x)\n", out);
    fputs("#endif\n\n", out);
    fputs("typedef struct CrxArenaChunk {\n", out);
    fputs("    struct CrxArenaChunk *next;\n", out);
    fputs("    size_t capacity;\n", out);
    fputs("    size_t used;\n", out);
    fputs("    unsigned char data[];\n", out);
    fputs("} CrxArenaChunk;\n\n", out);

    fputs("typedef struct CrxArena CrxArena;\n", out);
    fputs("typedef struct CrxHeapBuf {\n", out);
    fputs("    CrxArena *owner;\n", out);
    fputs("    struct CrxHeapBuf *prev;\n", out);
    fputs("    struct CrxHeapBuf *next;\n", out);
    fputs("    _Alignas(max_align_t) unsigned char data[];\n", out);
    fputs("} CrxHeapBuf;\n\n", out);

    fputs("struct CrxArena {\n", out);
    fputs("    CrxArenaChunk *head;\n", out);
    fputs("    CrxHeapBuf *bufs;\n", out);
    fputs("};\n\n", out);

    fputs("static CrxArena _crx_global_arena = { NULL, NULL };\n", out);
    fputs("static CrxArena *_crx_active_arena = &_crx_global_arena;\n", out);
    fputs("static CrxArenaChunk *_crx_chunk_pool = NULL;\n", out);
    fputs("static size_t _crx_chunk_pool_count = 0;\n\n", out);

    fputs("static inline void *crx_arena_alloc(CrxArena *arena, size_t size) {\n", out);
    fputs("    size_t aligned = (size + 7u) & ~(size_t)7u;\n", out);
    fputs("    if (aligned == 0) aligned = 8;\n", out);
    fputs("    CrxArenaChunk *chunk = arena->head;\n", out);
    fputs("    if (CRX_UNLIKELY(chunk == NULL || chunk->used + aligned > chunk->capacity)) {\n", out);
    fputs("        if (aligned <= 65536u && _crx_chunk_pool != NULL) {\n", out);
    fputs("            chunk = _crx_chunk_pool;\n", out);
    fputs("            _crx_chunk_pool = chunk->next;\n", out);
    fputs("            _crx_chunk_pool_count--;\n", out);
    fputs("            chunk->used = 0;\n", out);
    fputs("        } else {\n", out);
    fputs("            size_t cap = (aligned > 65536u) ? aligned : 65536u;\n", out);
    fputs("            chunk = (CrxArenaChunk *)malloc(sizeof(CrxArenaChunk) + cap);\n", out);
    fputs("            if (CRX_UNLIKELY(chunk == NULL)) { fprintf(stderr, \"crux: out of memory\\n\"); exit(1); }\n", out);
    fputs("            chunk->capacity = cap;\n", out);
    fputs("            chunk->used = 0;\n", out);
    fputs("        }\n", out);
    fputs("        chunk->next = arena->head;\n", out);
    fputs("        arena->head = chunk;\n", out);
    fputs("    }\n", out);
    fputs("    void *ptr = chunk->data + chunk->used;\n", out);
    fputs("    chunk->used += aligned;\n", out);
    fputs("    return ptr;\n", out);
    fputs("}\n\n", out);

    fputs("static inline void *crx_arena_realloc(CrxArena *arena, void *old_ptr, size_t new_size) {\n", out);
    fputs("    if (old_ptr == NULL) {\n", out);
    fputs("        CrxHeapBuf *b = (CrxHeapBuf *)malloc(sizeof(CrxHeapBuf) + new_size);\n", out);
    fputs("        if (CRX_UNLIKELY(b == NULL)) { fprintf(stderr, \"crux: out of memory\\n\"); exit(1); }\n", out);
    fputs("        b->owner = arena;\n", out);
    fputs("        b->prev = NULL;\n", out);
    fputs("        b->next = arena->bufs;\n", out);
    fputs("        if (arena->bufs != NULL) arena->bufs->prev = b;\n", out);
    fputs("        arena->bufs = b;\n", out);
    fputs("        return b->data;\n", out);
    fputs("    }\n", out);
    fputs("    CrxHeapBuf *old_b = (CrxHeapBuf *)((unsigned char *)old_ptr - offsetof(CrxHeapBuf, data));\n", out);
    fputs("    CrxArena *owner = old_b->owner;\n", out);
    fputs("    if (old_b->prev != NULL) old_b->prev->next = old_b->next;\n", out);
    fputs("    else owner->bufs = old_b->next;\n", out);
    fputs("    if (old_b->next != NULL) old_b->next->prev = old_b->prev;\n", out);
    fputs("    CrxHeapBuf *nb = (CrxHeapBuf *)realloc(old_b, sizeof(CrxHeapBuf) + new_size);\n", out);
    fputs("    if (CRX_UNLIKELY(nb == NULL)) { fprintf(stderr, \"crux: out of memory\\n\"); exit(1); }\n", out);
    fputs("    nb->owner = owner;\n", out);
    fputs("    nb->prev = NULL;\n", out);
    fputs("    nb->next = owner->bufs;\n", out);
    fputs("    if (owner->bufs != NULL) owner->bufs->prev = nb;\n", out);
    fputs("    owner->bufs = nb;\n", out);
    fputs("    return nb->data;\n", out);
    fputs("}\n\n", out);

    fputs("static inline void crx_arena_free_buf(void *ptr) {\n", out);
    fputs("    if (ptr == NULL) return;\n", out);
    fputs("    CrxHeapBuf *b = (CrxHeapBuf *)((unsigned char *)ptr - offsetof(CrxHeapBuf, data));\n", out);
    fputs("    CrxArena *owner = b->owner;\n", out);
    fputs("    if (b->prev != NULL) b->prev->next = b->next;\n", out);
    fputs("    else owner->bufs = b->next;\n", out);
    fputs("    if (b->next != NULL) b->next->prev = b->prev;\n", out);
    fputs("    free(b);\n", out);
    fputs("}\n\n", out);

    fputs("static inline void crx_arena_free(CrxArena *arena) {\n", out);
    fputs("    CrxArenaChunk *chunk = arena->head;\n", out);
    fputs("    while (chunk != NULL) {\n", out);
    fputs("        CrxArenaChunk *next = chunk->next;\n", out);
    fputs("        if (chunk->capacity == 65536u && _crx_chunk_pool_count < 8u) {\n", out);
    fputs("            chunk->next = _crx_chunk_pool;\n", out);
    fputs("            _crx_chunk_pool = chunk;\n", out);
    fputs("            _crx_chunk_pool_count++;\n", out);
    fputs("        } else {\n", out);
    fputs("            free(chunk);\n", out);
    fputs("        }\n", out);
    fputs("        chunk = next;\n", out);
    fputs("    }\n", out);
    fputs("    arena->head = NULL;\n", out);
    fputs("    CrxHeapBuf *b = arena->bufs;\n", out);
    fputs("    while (b != NULL) {\n", out);
    fputs("        CrxHeapBuf *next = b->next;\n", out);
    fputs("        free(b);\n", out);
    fputs("        b = next;\n", out);
    fputs("    }\n", out);
    fputs("    arena->bufs = NULL;\n", out);
    fputs("}\n\n", out);

    fputs("static inline void crx_arena_pool_drain(void) {\n", out);
    fputs("    CrxArenaChunk *chunk = _crx_chunk_pool;\n", out);
    fputs("    while (chunk != NULL) {\n", out);
    fputs("        CrxArenaChunk *next = chunk->next;\n", out);
    fputs("        free(chunk);\n", out);
    fputs("        chunk = next;\n", out);
    fputs("    }\n", out);
    fputs("    _crx_chunk_pool = NULL;\n", out);
    fputs("    _crx_chunk_pool_count = 0;\n", out);
    fputs("}\n\n", out);

    fputs("typedef struct {\n", out);
    fputs("    const char *data;\n", out);
    fputs("    uint64_t len;\n", out);
    fputs("} CrxString;\n\n", out);

    fputs("static inline CrxString crx_str_lit(const char *s, uint64_t len) {\n", out);
    fputs("    CrxString r = { s, len };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline bool crx_str_eq(CrxString a, CrxString b) {\n", out);
    fputs("    return a.len == b.len && (a.len == 0 || memcmp(a.data, b.data, (size_t)a.len) == 0);\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxString crx_str_concat(CrxArena *arena, CrxString a, CrxString b) {\n", out);
    fputs("    uint64_t total = a.len + b.len;\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(arena, (size_t)total + 1u);\n", out);
    fputs("    if (a.len > 0) memcpy(buf, a.data, (size_t)a.len);\n", out);
    fputs("    if (b.len > 0) memcpy(buf + a.len, b.data, (size_t)b.len);\n", out);
    fputs("    buf[total] = '\\0';\n", out);
    fputs("    CrxString r = { buf, total };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxString crx_str_join(CrxArena *arena, size_t count, const CrxString *parts) {\n", out);
    fputs("    uint64_t total = 0;\n", out);
    fputs("    for (size_t i = 0; i < count; i++) total += parts[i].len;\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(arena, (size_t)total + 1u);\n", out);
    fputs("    uint64_t off = 0;\n", out);
    fputs("    for (size_t i = 0; i < count; i++) {\n", out);
    fputs("        if (parts[i].len > 0) {\n", out);
    fputs("            memcpy(buf + off, parts[i].data, (size_t)parts[i].len);\n", out);
    fputs("            off += parts[i].len;\n", out);
    fputs("        }\n", out);
    fputs("    }\n", out);
    fputs("    buf[total] = '\\0';\n", out);
    fputs("    CrxString r = { buf, total };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline void crx_print_str(CrxString s) {\n", out);
    fputs("    if (s.len > 0) fwrite(s.data, 1, (size_t)s.len, stdout);\n", out);
    fputs("}\n\n", out);

    fputs("static inline void crx_print_u64(uint64_t v) {\n", out);
    fputs("    char tmp[24];\n", out);
    fputs("    size_t pos = sizeof(tmp);\n", out);
    fputs("    do { tmp[--pos] = (char)('0' + (v % 10u)); v /= 10u; } while (v != 0u);\n", out);
    fputs("    fwrite(tmp + pos, 1, sizeof(tmp) - pos, stdout);\n", out);
    fputs("}\n\n", out);

    fputs("static inline void crx_print_i64(int64_t v) {\n", out);
    fputs("    char tmp[24];\n", out);
    fputs("    size_t pos = sizeof(tmp);\n", out);
    fputs("    bool neg = (v < 0);\n", out);
    fputs("    uint64_t u = neg ? ((uint64_t)(-(v + 1)) + 1u) : (uint64_t)v;\n", out);
    fputs("    do { tmp[--pos] = (char)('0' + (u % 10u)); u /= 10u; } while (u != 0u);\n", out);
    fputs("    if (neg) tmp[--pos] = '-';\n", out);
    fputs("    fwrite(tmp + pos, 1, sizeof(tmp) - pos, stdout);\n", out);
    fputs("}\n\n", out);

    fputs("static inline void crx_print_f64(double v) {\n", out);
    fputs("    fprintf(stdout, \"%g\", v);\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxString crx_str_from_i64(CrxArena *arena, int64_t v) {\n", out);
    fputs("    char tmp[24];\n", out);
    fputs("    size_t pos = sizeof(tmp);\n", out);
    fputs("    bool neg = (v < 0);\n", out);
    fputs("    uint64_t u = neg ? ((uint64_t)(-(v + 1)) + 1u) : (uint64_t)v;\n", out);
    fputs("    do { tmp[--pos] = (char)('0' + (u % 10u)); u /= 10u; } while (u != 0u);\n", out);
    fputs("    if (neg) tmp[--pos] = '-';\n", out);
    fputs("    size_t n = sizeof(tmp) - pos;\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(arena, n + 1u);\n", out);
    fputs("    memcpy(buf, tmp + pos, n);\n", out);
    fputs("    buf[n] = '\\0';\n", out);
    fputs("    CrxString r = { buf, (uint64_t)n };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxString crx_str_from_u64(CrxArena *arena, uint64_t v) {\n", out);
    fputs("    char tmp[24];\n", out);
    fputs("    size_t pos = sizeof(tmp);\n", out);
    fputs("    do { tmp[--pos] = (char)('0' + (v % 10u)); v /= 10u; } while (v != 0u);\n", out);
    fputs("    size_t n = sizeof(tmp) - pos;\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(arena, n + 1u);\n", out);
    fputs("    memcpy(buf, tmp + pos, n);\n", out);
    fputs("    buf[n] = '\\0';\n", out);
    fputs("    CrxString r = { buf, (uint64_t)n };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxString crx_str_from_f64(CrxArena *arena, double v) {\n", out);
    fputs("    char tmp[64];\n", out);
    fputs("    int n = snprintf(tmp, sizeof(tmp), \"%g\", v);\n", out);
    fputs("    if (n < 0) n = 0;\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(arena, (size_t)n + 1u);\n", out);
    fputs("    memcpy(buf, tmp, (size_t)n + 1u);\n", out);
    fputs("    CrxString r = { buf, (uint64_t)n };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxString crx_str_from_bool(bool v) {\n", out);
    fputs("    return v ? crx_str_lit(\"true\", 4) : crx_str_lit(\"false\", 5);\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxString crx_str_from_char(CrxArena *arena, char c) {\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(arena, 2u);\n", out);
    fputs("    buf[0] = c; buf[1] = '\\0';\n", out);
    fputs("    CrxString r = { buf, 1 };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxString crx_str_from_ptr(CrxArena *arena, const void *p) {\n", out);
    fputs("    char tmp[32];\n", out);
    fputs("    int n = snprintf(tmp, sizeof(tmp), \"%p\", p);\n", out);
    fputs("    if (n < 0) n = 0;\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(arena, (size_t)n + 1u);\n", out);
    fputs("    memcpy(buf, tmp, (size_t)n + 1u);\n", out);
    fputs("    CrxString r = { buf, (uint64_t)n };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline uint64_t crx_hash_u64(uint64_t x) {\n", out);
    fputs("    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);\n", out);
    fputs("    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);\n", out);
    fputs("    return x ^ (x >> 31);\n", out);
    fputs("}\n\n", out);

    fputs("static inline uint64_t crx_hash_str(CrxString s) {\n", out);
    fputs("    uint64_t h = UINT64_C(14695981039346656037);\n", out);
    fputs("    for (uint64_t i = 0; i < s.len; i++) {\n", out);
    fputs("        h ^= (uint8_t)s.data[i];\n", out);
    fputs("        h *= UINT64_C(1099511628211);\n", out);
    fputs("    }\n", out);
    fputs("    return h;\n", out);
    fputs("}\n\n", out);

    // Helpers temps haute précision (utilisés par std/time via extern "C")
    fputs("int64_t crx_time_now_ns(void) {\n", out);
    fputs("    struct timespec ts;\n", out);
    fputs("    clock_gettime(CLOCK_MONOTONIC, &ts);\n", out);
    fputs("    return (int64_t)ts.tv_sec * INT64_C(1000000000) + (int64_t)ts.tv_nsec;\n", out);
    fputs("}\n\n", out);

    fputs("int64_t crx_time_now_ms(void) {\n", out);
    fputs("    return crx_time_now_ns() / INT64_C(1000000);\n", out);
    fputs("}\n\n", out);

    fputs("void crx_time_sleep_ms(int64_t ms) {\n", out);
    fputs("    if (ms <= 0) return;\n", out);
    fputs("    struct timespec req;\n", out);
    fputs("    req.tv_sec = (time_t)(ms / 1000);\n", out);
    fputs("    req.tv_nsec = (long)((ms % 1000) * 1000000);\n", out);
    fputs("    nanosleep(&req, NULL);\n", out);
    fputs("}\n\n", out);

    // Helpers PRNG xorshift64 (utilisés par std/random via extern "C")
    fputs("uint64_t crx_xorshift64(uint64_t x) {\n", out);
    fputs("    if (x == 0) x = UINT64_C(88172645463325252);\n", out);
    fputs("    x ^= x << 13;\n", out);
    fputs("    x ^= x >> 7;\n", out);
    fputs("    x ^= x << 17;\n", out);
    fputs("    return x;\n", out);
    fputs("}\n\n", out);

    fputs("double crx_u64_to_unit_f64(uint64_t x) {\n", out);
    fputs("    return (double)(x >> 11) * (1.0 / 9007199254740992.0);\n", out);
    fputs("}\n\n", out);
}

// Émet les méthodes natives de String (is_empty, contains, starts_with, ends_with,
// trim, split, parse_i32, parse_f64) et les helpers système de std/os.
static void emit_string_and_os_helpers(FILE *out) {
    fputs("// Méthodes natives de String\n", out);
    fputs("static inline bool crx_str_is_empty(CrxString s) {\n", out);
    fputs("    return s.len == 0;\n", out);
    fputs("}\n\n", out);

    fputs("static inline bool crx_str_starts_with(CrxString s, CrxString prefix) {\n", out);
    fputs("    return s.len >= prefix.len && memcmp(s.data, prefix.data, (size_t)prefix.len) == 0;\n", out);
    fputs("}\n\n", out);

    fputs("static inline bool crx_str_ends_with(CrxString s, CrxString suffix) {\n", out);
    fputs("    return s.len >= suffix.len && memcmp(s.data + (s.len - suffix.len), suffix.data, (size_t)suffix.len) == 0;\n", out);
    fputs("}\n\n", out);

    fputs("static inline bool crx_str_contains(CrxString s, CrxString sub) {\n", out);
    fputs("    if (sub.len == 0) return true;\n", out);
    fputs("    if (sub.len > s.len) return false;\n", out);
    fputs("    for (uint64_t i = 0; i <= s.len - sub.len; i++) {\n", out);
    fputs("        if (memcmp(s.data + i, sub.data, (size_t)sub.len) == 0) return true;\n", out);
    fputs("    }\n", out);
    fputs("    return false;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxString crx_str_trim(CrxArena *a, CrxString s) {\n", out);
    fputs("    uint64_t start = 0;\n", out);
    fputs("    uint64_t end = s.len;\n", out);
    fputs("    while (start < end && (s.data[start] == ' ' || s.data[start] == '\\t' || s.data[start] == '\\r' || s.data[start] == '\\n')) start++;\n", out);
    fputs("    while (end > start && (s.data[end - 1] == ' ' || s.data[end - 1] == '\\t' || s.data[end - 1] == '\\r' || s.data[end - 1] == '\\n')) end--;\n", out);
    fputs("    size_t len = (end > start) ? (size_t)(end - start) : 0u;\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(a, len + 1u);\n", out);
    fputs("    if (len > 0) memcpy(buf, s.data + start, len);\n", out);
    fputs("    buf[len] = '\\0';\n", out);
    fputs("    CrxString r = { buf, (uint64_t)len };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxList_String crx_str_split(CrxArena *a, CrxString s, CrxString sep) {\n", out);
    fputs("    CrxList_String res = crx_list_String_new();\n", out);
    fputs("    if (sep.len == 0) {\n", out);
    fputs("        for (uint64_t i = 0; i < s.len; i++) {\n", out);
    fputs("            char *buf = (char *)crx_arena_alloc(a, 2u);\n", out);
    fputs("            buf[0] = s.data[i]; buf[1] = '\\0';\n", out);
    fputs("            CrxString part = { buf, 1 };\n", out);
    fputs("            crx_list_String_push(&res, part);\n", out);
    fputs("        }\n", out);
    fputs("        return res;\n", out);
    fputs("    }\n", out);
    fputs("    uint64_t start = 0;\n", out);
    fputs("    uint64_t i = 0;\n", out);
    fputs("    while (i + sep.len <= s.len) {\n", out);
    fputs("        if (memcmp(s.data + i, sep.data, (size_t)sep.len) == 0) {\n", out);
    fputs("            uint64_t len = i - start;\n", out);
    fputs("            char *buf = (char *)crx_arena_alloc(a, (size_t)len + 1u);\n", out);
    fputs("            if (len > 0) memcpy(buf, s.data + start, (size_t)len);\n", out);
    fputs("            buf[len] = '\\0';\n", out);
    fputs("            CrxString part = { buf, len };\n", out);
    fputs("            crx_list_String_push(&res, part);\n", out);
    fputs("            i += sep.len;\n", out);
    fputs("            start = i;\n", out);
    fputs("        } else {\n", out);
    fputs("            i++;\n", out);
    fputs("        }\n", out);
    fputs("    }\n", out);
    fputs("    uint64_t tail = s.len - start;\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(a, (size_t)tail + 1u);\n", out);
    fputs("    if (tail > 0) memcpy(buf, s.data + start, (size_t)tail);\n", out);
    fputs("    buf[tail] = '\\0';\n", out);
    fputs("    CrxString last = { buf, tail };\n", out);
    fputs("    crx_list_String_push(&res, last);\n", out);
    fputs("    return res;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxRes_i32 crx_str_parse_i32(CrxString s) {\n", out);
    fputs("    if (CRX_UNLIKELY(s.len == 0)) {\n", out);
    fputs("        return (CrxRes_i32){ .ok = false, .err = crx_str_lit(\"entier i32 invalide\", 19) };\n", out);
    fputs("    }\n", out);
    fputs("    uint64_t i = 0;\n", out);
    fputs("    bool neg = false;\n", out);
    fputs("    if (s.data[0] == '-') { neg = true; i = 1; }\n", out);
    fputs("    else if (s.data[0] == '+') { i = 1; }\n", out);
    fputs("    if (CRX_UNLIKELY(i >= s.len)) {\n", out);
    fputs("        return (CrxRes_i32){ .ok = false, .err = crx_str_lit(\"entier i32 invalide\", 19) };\n", out);
    fputs("    }\n", out);
    fputs("    int64_t acc = 0;\n", out);
    fputs("    for (; i < s.len; i++) {\n", out);
    fputs("        unsigned char d = (unsigned char)(s.data[i] - '0');\n", out);
    fputs("        if (CRX_UNLIKELY(d > 9u)) {\n", out);
    fputs("            return (CrxRes_i32){ .ok = false, .err = crx_str_lit(\"entier i32 invalide\", 19) };\n", out);
    fputs("        }\n", out);
    fputs("        acc = acc * 10 + (int64_t)d;\n", out);
    fputs("        if (CRX_UNLIKELY(acc > INT64_C(2147483648))) {\n", out);
    fputs("            return (CrxRes_i32){ .ok = false, .err = crx_str_lit(\"entier i32 invalide\", 19) };\n", out);
    fputs("        }\n", out);
    fputs("    }\n", out);
    fputs("    int64_t v = neg ? -acc : acc;\n", out);
    fputs("    if (CRX_UNLIKELY(v < INT32_MIN || v > INT32_MAX)) {\n", out);
    fputs("        return (CrxRes_i32){ .ok = false, .err = crx_str_lit(\"entier i32 invalide\", 19) };\n", out);
    fputs("    }\n", out);
    fputs("    return (CrxRes_i32){ .ok = true, .value = (int32_t)v, .err = { \"\", 0 } };\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxRes_f64 crx_str_parse_f64(CrxString s) {\n", out);
    fputs("    if (s.len == 0 || s.len >= 128) {\n", out);
    fputs("        return (CrxRes_f64){ .ok = false, .err = crx_str_lit(\"flottant f64 invalide\", 21) };\n", out);
    fputs("    }\n", out);
    fputs("    char tmp[128];\n", out);
    fputs("    memcpy(tmp, s.data, (size_t)s.len);\n", out);
    fputs("    tmp[s.len] = '\\0';\n", out);
    fputs("    errno = 0;\n", out);
    fputs("    char *endp = NULL;\n", out);
    fputs("    double v = strtod(tmp, &endp);\n", out);
    fputs("    if (errno == ERANGE || endp != tmp + s.len) {\n", out);
    fputs("        return (CrxRes_f64){ .ok = false, .err = crx_str_lit(\"flottant f64 invalide\", 21) };\n", out);
    fputs("    }\n", out);
    fputs("    return (CrxRes_f64){ .ok = true, .value = v, .err = { \"\", 0 } };\n", out);
    fputs("}\n\n", out);

    // Helpers système POSIX (utilisés par std/os via extern "C")
    fputs("CrxOpt_String crx_os_env(CrxString name) {\n", out);
    fputs("    char *key = (char *)malloc((size_t)name.len + 1u);\n", out);
    fputs("    memcpy(key, name.data, (size_t)name.len);\n", out);
    fputs("    key[name.len] = '\\0';\n", out);
    fputs("    const char *val = getenv(key);\n", out);
    fputs("    free(key);\n", out);
    fputs("    if (val == NULL) return (CrxOpt_String){ .has_value = false };\n", out);
    fputs("    CrxString s = { val, (uint64_t)strlen(val) };\n", out);
    fputs("    return (CrxOpt_String){ .has_value = true, .value = s };\n", out);
    fputs("}\n\n", out);

    fputs("void crx_os_exit(int32_t code) {\n", out);
    fputs("    exit((int)code);\n", out);
    fputs("}\n\n", out);

    fputs("CrxString crx_os_cwd(void) {\n", out);
    fputs("    char tmp[4096];\n", out);
    fputs("    if (getcwd(tmp, sizeof(tmp)) == NULL) {\n", out);
    fputs("        return crx_str_lit(\"\", 0);\n", out);
    fputs("    }\n", out);
    fputs("    size_t len = strlen(tmp);\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(_crx_active_arena, len + 1u);\n", out);
    fputs("    memcpy(buf, tmp, len + 1u);\n", out);
    fputs("    CrxString r = { buf, (uint64_t)len };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("int32_t crx_os_exec(CrxString cmd) {\n", out);
    fputs("    char *c = (char *)malloc((size_t)cmd.len + 1u);\n", out);
    fputs("    memcpy(c, cmd.data, (size_t)cmd.len);\n", out);
    fputs("    c[cmd.len] = '\\0';\n", out);
    fputs("    int st = system(c);\n", out);
    fputs("    free(c);\n", out);
    fputs("    if (st == -1) return -1;\n", out);
    fputs("    if (WIFEXITED(st)) return (int32_t)WEXITSTATUS(st);\n", out);
    fputs("    return -1;\n", out);
    fputs("}\n\n", out);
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
        { "String", "CrxString" },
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
    fputs("typedef CrxString CrxError;\n", out);
    fputs("typedef struct { bool ok; CrxError err; } CrxRes_void;\n", out);
    for (size_t i = 0; i < n; i++) {
        fprintf(out, "typedef struct { bool ok; %s value; CrxError err; } CrxRes_%s;\n",
                OPT_TYPES[i].c_type, OPT_TYPES[i].suffix);
    }
    fputs("\n", out);

    fputs("// Helpers I/O natifs (`fs.read`, `fs.write`, `fs.exists`, `input`)\n", out);
    fputs("static inline CrxRes_String crx_fs_read(CrxArena *arena, CrxString path) {\n", out);
    fputs("    FILE *f = fopen(path.data, \"rb\");\n", out);
    fputs("    if (f == NULL) { CrxRes_String r = { .ok = false, .err = crx_str_lit(\"impossible d'ouvrir le fichier en lecture\", 41) }; return r; }\n", out);
    fputs("    fseek(f, 0, SEEK_END);\n", out);
    fputs("    long sz = ftell(f);\n", out);
    fputs("    if (sz < 0) { fclose(f); CrxRes_String r = { .ok = false, .err = crx_str_lit(\"erreur de lecture fichier\", 25) }; return r; }\n", out);
    fputs("    fseek(f, 0, SEEK_SET);\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(arena, (size_t)sz + 1u);\n", out);
    fputs("    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;\n", out);
    fputs("    fclose(f);\n", out);
    fputs("    buf[got] = '\\0';\n", out);
    fputs("    CrxRes_String r = { .ok = true, .value = { buf, (uint64_t)got }, .err = { \"\", 0 } };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxRes_void crx_fs_write(CrxString path, CrxString content) {\n", out);
    fputs("    FILE *f = fopen(path.data, \"wb\");\n", out);
    fputs("    if (f == NULL) { CrxRes_void r = { .ok = false, .err = crx_str_lit(\"impossible d'ouvrir le fichier en ecriture\", 42) }; return r; }\n", out);
    fputs("    if (content.len > 0 && fwrite(content.data, 1, (size_t)content.len, f) != (size_t)content.len) {\n", out);
    fputs("        fclose(f);\n", out);
    fputs("        CrxRes_void r = { .ok = false, .err = crx_str_lit(\"erreur d'ecriture fichier\", 25) }; return r;\n", out);
    fputs("    }\n", out);
    fputs("    fclose(f);\n", out);
    fputs("    CrxRes_void r = { .ok = true, .err = { \"\", 0 } };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);

    fputs("static inline bool crx_fs_exists(CrxString path) {\n", out);
    fputs("    FILE *f = fopen(path.data, \"rb\");\n", out);
    fputs("    if (f == NULL) return false;\n", out);
    fputs("    fclose(f);\n", out);
    fputs("    return true;\n", out);
    fputs("}\n\n", out);

    fputs("static inline CrxRes_String crx_input(CrxArena *arena) {\n", out);
    fputs("    size_t cap = 128, len = 0;\n", out);
    fputs("    char *tmp = (char *)malloc(cap);\n", out);
    fputs("    if (tmp == NULL) { fprintf(stderr, \"crux: out of memory\\n\"); exit(1); }\n", out);
    fputs("    int c;\n", out);
    fputs("    while ((c = fgetc(stdin)) != EOF && c != '\\n') {\n", out);
    fputs("        if (len + 1 >= cap) { cap *= 2; tmp = (char *)realloc(tmp, cap); }\n", out);
    fputs("        tmp[len++] = (char)c;\n", out);
    fputs("    }\n", out);
    fputs("    if (c == EOF && len == 0) { free(tmp); CrxRes_String r = { .ok = false, .err = crx_str_lit(\"fin d'entree (EOF)\", 18) }; return r; }\n", out);
    fputs("    if (len > 0 && tmp[len - 1] == '\\r') len--;\n", out);
    fputs("    char *buf = (char *)crx_arena_alloc(arena, len + 1u);\n", out);
    fputs("    if (len > 0) memcpy(buf, tmp, len);\n", out);
    fputs("    buf[len] = '\\0';\n", out);
    fputs("    free(tmp);\n", out);
    fputs("    CrxRes_String r = { .ok = true, .value = { buf, (uint64_t)len }, .err = { \"\", 0 } };\n", out);
    fputs("    return r;\n", out);
    fputs("}\n\n", out);
}

// =========================================================================
// Génération de `print(...)`
// =========================================================================

static void emit_expr(Codegen *cg, const Expr *expr);

// =========================================================================
// Constant Folding (repliement des expressions constantes à la compilation)
// =========================================================================

// Tente d'évaluer une expression entière constante en `int64_t` sans UB.
static bool try_fold_int(const Expr *expr, int64_t *out) {
    if (expr == NULL) return false;
    if (expr->resolved_type != NULL && expr->resolved_type->kind == STYPE_U64) {
        return false;
    }
    if (expr->kind == EXPR_INT) {
        char buf[64];
        size_t len = expr->as.literal.token.length;
        if (len == 0 || len >= sizeof(buf)) return false;
        memcpy(buf, expr->as.literal.token.start, len);
        buf[len] = '\0';
        errno = 0;
        char *endp = NULL;
        long long v = strtoll(buf, &endp, 0);
        if (errno != 0 || endp != buf + len) return false;
        *out = (int64_t)v;
        return true;
    }
    if (expr->kind == EXPR_UNARY && expr->as.unary.op == TOKEN_MINUS) {
        int64_t v = 0;
        if (!try_fold_int(expr->as.unary.operand, &v) || v == INT64_MIN) return false;
        *out = -v;
        return true;
    }
    if (expr->kind == EXPR_BINARY) {
        int64_t l = 0, r = 0;
        if (!try_fold_int(expr->as.binary.left, &l) || !try_fold_int(expr->as.binary.right, &r)) {
            return false;
        }
        switch (expr->as.binary.op) {
            case TOKEN_PLUS:
                if ((r > 0 && l > INT64_MAX - r) || (r < 0 && l < INT64_MIN - r)) return false;
                *out = l + r;
                return true;
            case TOKEN_MINUS:
                if ((r < 0 && l > INT64_MAX + r) || (r > 0 && l < INT64_MIN + r)) return false;
                *out = l - r;
                return true;
            case TOKEN_STAR: {
                __int128 prod = (__int128)l * (__int128)r;
                if (prod < INT64_MIN || prod > INT64_MAX) return false;
                *out = (int64_t)prod;
                return true;
            }
            case TOKEN_SLASH:
                if (r == 0 || (l == INT64_MIN && r == -1)) return false;
                *out = l / r;
                return true;
            case TOKEN_PERCENT:
                if (r == 0 || (l == INT64_MIN && r == -1)) return false;
                *out = l % r;
                return true;
            default:
                return false;
        }
    }
    return false;
}

// Tente d'évaluer une expression flottante constante en `double`.
static bool try_fold_float(const Expr *expr, double *out) {
    if (expr == NULL) return false;
    if (expr->kind == EXPR_FLOAT) {
        char buf[64];
        size_t len = expr->as.literal.token.length;
        if (len == 0 || len >= sizeof(buf)) return false;
        memcpy(buf, expr->as.literal.token.start, len);
        buf[len] = '\0';
        errno = 0;
        char *endp = NULL;
        double v = strtod(buf, &endp);
        if (errno != 0 || endp != buf + len) return false;
        *out = v;
        return true;
    }
    if (expr->kind == EXPR_UNARY && expr->as.unary.op == TOKEN_MINUS) {
        double v = 0.0;
        if (!try_fold_float(expr->as.unary.operand, &v)) return false;
        *out = -v;
        return true;
    }
    if (expr->kind == EXPR_BINARY) {
        double l = 0.0, r = 0.0;
        if (!try_fold_float(expr->as.binary.left, &l) || !try_fold_float(expr->as.binary.right, &r)) {
            return false;
        }
        switch (expr->as.binary.op) {
            case TOKEN_PLUS:  *out = l + r; return true;
            case TOKEN_MINUS: *out = l - r; return true;
            case TOKEN_STAR:  *out = l * r; return true;
            case TOKEN_SLASH:
                if (r == 0.0) return false;
                *out = l / r;
                return true;
            default:
                return false;
        }
    }
    return false;
}

// Tente d'évaluer une expression booléenne constante.
static bool try_fold_bool(const Expr *expr, bool *out) {
    if (expr == NULL) return false;
    if (expr->kind == EXPR_BOOL) {
        *out = (expr->as.literal.token.kind == TOKEN_TRUE);
        return true;
    }
    if (expr->kind == EXPR_UNARY && expr->as.unary.op == TOKEN_BANG) {
        bool v = false;
        if (!try_fold_bool(expr->as.unary.operand, &v)) return false;
        *out = !v;
        return true;
    }
    if (expr->kind == EXPR_BINARY) {
        TokenKind op = expr->as.binary.op;
        if (op == TOKEN_AMP_AMP || op == TOKEN_PIPE_PIPE) {
            bool l = false, r = false;
            if (!try_fold_bool(expr->as.binary.left, &l) || !try_fold_bool(expr->as.binary.right, &r)) {
                return false;
            }
            *out = (op == TOKEN_AMP_AMP) ? (l && r) : (l || r);
            return true;
        }
        int64_t li = 0, ri = 0;
        if (try_fold_int(expr->as.binary.left, &li) && try_fold_int(expr->as.binary.right, &ri)) {
            switch (op) {
                case TOKEN_EQ_EQ:   *out = (li == ri); return true;
                case TOKEN_BANG_EQ: *out = (li != ri); return true;
                case TOKEN_LT:      *out = (li < ri);  return true;
                case TOKEN_LT_EQ:   *out = (li <= ri); return true;
                case TOKEN_GT:      *out = (li > ri);  return true;
                case TOKEN_GT_EQ:   *out = (li >= ri); return true;
                default: break;
            }
        }
    }
    return false;
}
static void emit_expr_as_string(Codegen *cg, const Expr *expr);

// Émet un pointeur vers une instance de `type` pour un appel de méthode `obj.m(...)`.
static void emit_self_arg(Codegen *cg, const Expr *obj) {
    const SemaType *ot = obj->resolved_type;
    if (ot != NULL && ot->kind == STYPE_POINTER) {
        emit_expr(cg, obj);
        return;
    }
    bool is_lvalue = (obj->kind == EXPR_IDENT || obj->kind == EXPR_MEMBER ||
                      obj->kind == EXPR_INDEX ||
                      (obj->kind == EXPR_UNARY && obj->as.unary.op == TOKEN_STAR));
    if (is_lvalue) {
        fputs("&(", cg->out);
        emit_expr(cg, obj);
        fputs(")", cg->out);
    } else if (ot != NULL && ot->kind == STYPE_STRUCT) {
        // Rvalue temporaire : tableau compound literal de 1 élément qui se dégrade en pointeur
        fprintf(cg->out, "((CrxType_%.*s[]){ (", (int)ot->name_len, ot->name);
        emit_expr(cg, obj);
        fputs(") })", cg->out);
    } else {
        emit_expr(cg, obj);
    }
}

// Émet l'affichage direct d'une expression sur stdout (zéro allocation pour primitives/littéraux).
static void emit_print_part(Codegen *cg, const Expr *part) {
    const SemaType *t = (part != NULL) ? part->resolved_type : NULL;
    emit_indent(cg);
    if (t != NULL) {
        switch (t->kind) {
            case STYPE_I8:
            case STYPE_I16:
            case STYPE_I32:
            case STYPE_I64:
            case STYPE_INT_UNTYPED:
                fputs("crx_print_i64((int64_t)(", cg->out);
                emit_expr(cg, part);
                fputs("));\n", cg->out);
                return;
            case STYPE_U8:
            case STYPE_U16:
            case STYPE_U32:
            case STYPE_U64:
                fputs("crx_print_u64((uint64_t)(", cg->out);
                emit_expr(cg, part);
                fputs("));\n", cg->out);
                return;
            case STYPE_F32:
            case STYPE_F64:
            case STYPE_FLOAT_UNTYPED:
                fputs("crx_print_f64((double)(", cg->out);
                emit_expr(cg, part);
                fputs("));\n", cg->out);
                return;
            case STYPE_CHAR:
                fputs("putchar((int)(", cg->out);
                emit_expr(cg, part);
                fputs("));\n", cg->out);
                return;
            default:
                break;
        }
    }
    fputs("crx_print_str(", cg->out);
    emit_expr_as_string(cg, part);
    fputs(");\n", cg->out);
}

// Traduit un appel `print(expr)` en écriture directe sur stdout sans `\n` automatique.
static void emit_print_call(Codegen *cg, const Expr *call_expr) {
    const Expr *arg = call_expr->as.call.args[0];
    if (arg != NULL && arg->kind == EXPR_INTERP) {
        for (size_t i = 0; i < arg->as.interp.part_count; i++) {
            emit_print_part(cg, arg->as.interp.parts[i]);
        }
        return;
    }
    emit_print_part(cg, arg);
}

// =========================================================================
// Génération des Expressions et des Instructions (Statements)
// =========================================================================

static void emit_expr(Codegen *cg, const Expr *expr);

// Émet `expr` en l'enveloppant dans `CrxOpt_<T>` / `CrxRes_<T>` ou cast d'upcasting `*Enfant -> *Parent`.
static void emit_expr_for_type(Codegen *cg, const Expr *expr, const TypeExpr *expected) {
    if (expected != NULL && expected->kind == TYPE_POINTER &&
        expected->as.modifier.inner != NULL && expected->as.modifier.inner->kind == TYPE_SIMPLE) {
        Token exp_name = expected->as.modifier.inner->as.simple.name;
        if (cg_find_type(cg, exp_name.start, exp_name.length) != NULL &&
            expr->resolved_type != NULL && expr->resolved_type->kind == STYPE_POINTER &&
            expr->resolved_type->inner != NULL && expr->resolved_type->inner->kind == STYPE_STRUCT &&
            !slice_eq(exp_name.start, exp_name.length,
                      expr->resolved_type->inner->name, expr->resolved_type->inner->name_len)) {
            fprintf(cg->out, "((CrxType_%.*s *)(", (int)exp_name.length, exp_name.start);
            emit_expr(cg, expr);
            fputs("))", cg->out);
            return;
        }
    }

    if (expected != NULL && expected->kind == TYPE_OPTIONAL) {
        const TypeExpr *inner = expected->as.modifier.inner;
        if (inner != NULL && inner->kind == TYPE_POINTER) {
            // ?*T : `none` -> NULL, sinon expression directe (avec upcasting si besoin)
            if (expr->kind == EXPR_NONE) {
                fputs("NULL", cg->out);
            } else {
                emit_expr_for_type(cg, expr, inner);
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
            fputs("), .err = { \"\", 0 } })", cg->out);
            return;
        }
    }

    emit_expr(cg, expr);
}

// Émet les arguments d'un appel en complétant les paramètres manquants avec leurs valeurs par défaut.
static void emit_call_args(Codegen *cg, Expr *const *args, size_t arg_count,
                           const Param *params, size_t param_count, bool leading_comma) {
    size_t total = (params != NULL && param_count > arg_count) ? param_count : arg_count;
    for (size_t i = 0; i < total; i++) {
        if (leading_comma || i > 0) {
            fputs(", ", cg->out);
        }
        const TypeExpr *pt = (params != NULL && i < param_count) ? params[i].type : NULL;
        const Expr *arg_expr = (i < arg_count) ? args[i] : params[i].default_value;
        emit_expr_for_type(cg, arg_expr, pt);
    }
}

// Émet `expr` en l'enveloppant dans `CrxOpt_<T>` ou cast d'upcasting selon un SemaType attendu.
static void emit_expr_for_sema_type(Codegen *cg, const Expr *expr, const SemaType *expected) {
    if (expected != NULL && expected->kind == STYPE_POINTER &&
        expected->inner != NULL && expected->inner->kind == STYPE_STRUCT &&
        expr->resolved_type != NULL && expr->resolved_type->kind == STYPE_POINTER &&
        expr->resolved_type->inner != NULL && expr->resolved_type->inner->kind == STYPE_STRUCT &&
        !slice_eq(expected->inner->name, expected->inner->name_len,
                  expr->resolved_type->inner->name, expr->resolved_type->inner->name_len)) {
        fprintf(cg->out, "((CrxType_%.*s *)(",
                (int)expected->inner->name_len, expected->inner->name);
        emit_expr(cg, expr);
        fputs("))", cg->out);
        return;
    }

    if (expected != NULL && expected->kind == STYPE_OPTIONAL) {
        if (expected->inner != NULL && expected->inner->kind == STYPE_POINTER) {
            if (expr->kind == EXPR_NONE) {
                fputs("NULL", cg->out);
            } else {
                emit_expr_for_sema_type(cg, expr, expected->inner);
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

// Émet une expression quelconque convertie en `CrxString` (pour interpolation `{expr}`).
static void emit_expr_as_string(Codegen *cg, const Expr *expr) {
    const SemaType *t = (expr != NULL) ? expr->resolved_type : NULL;
    if (t == NULL) {
        fputs("crx_str_lit(\"\", 0)", cg->out);
        return;
    }
    switch (t->kind) {
        case STYPE_STRING:
        case STYPE_ERROR_VAL:
            emit_expr(cg, expr);
            break;
        case STYPE_I8:
        case STYPE_I16:
        case STYPE_I32:
        case STYPE_I64:
        case STYPE_INT_UNTYPED:
            fputs("crx_str_from_i64(_crx_active_arena, (int64_t)(", cg->out);
            emit_expr(cg, expr);
            fputs("))", cg->out);
            break;
        case STYPE_U8:
        case STYPE_U16:
        case STYPE_U32:
        case STYPE_U64:
            fputs("crx_str_from_u64(_crx_active_arena, (uint64_t)(", cg->out);
            emit_expr(cg, expr);
            fputs("))", cg->out);
            break;
        case STYPE_F32:
        case STYPE_F64:
        case STYPE_FLOAT_UNTYPED:
            fputs("crx_str_from_f64(_crx_active_arena, (double)(", cg->out);
            emit_expr(cg, expr);
            fputs("))", cg->out);
            break;
        case STYPE_BOOL:
            fputs("crx_str_from_bool(", cg->out);
            emit_expr(cg, expr);
            fputs(")", cg->out);
            break;
        case STYPE_CHAR:
            fputs("crx_str_from_char(_crx_active_arena, ", cg->out);
            emit_expr(cg, expr);
            fputs(")", cg->out);
            break;
        case STYPE_POINTER:
            fputs("crx_str_from_ptr(_crx_active_arena, (const void *)(", cg->out);
            emit_expr(cg, expr);
            fputs("))", cg->out);
            break;
        case STYPE_ENUM:
            fprintf(cg->out, "crx_enum_%.*s_to_s(", (int)t->name_len, t->name);
            emit_expr(cg, expr);
            fputs(")", cg->out);
            break;
        case STYPE_STRUCT: {
            const TypeDecl *td = cg_find_type(cg, t->name, t->name_len);
            const TypeDecl *owner = td;
            cg_find_method_in_hierarchy(cg, td, "to_s", 4, &owner);
            if (owner != NULL) {
                fprintf(cg->out, "crx_method_%.*s_to_s((CrxType_%.*s *)(",
                        (int)owner->name.length, owner->name.start,
                        (int)owner->name.length, owner->name.start);
                emit_self_arg(cg, expr);
                fputs("))", cg->out);
            }
            break;
        }
        default:
            fputs("crx_str_lit(\"<val>\", 5)", cg->out);
            break;
    }
}

// Émet le code C correspondant à une expression Crux.
static void emit_expr(Codegen *cg, const Expr *expr) {
    if (expr == NULL) {
        return;
    }

    switch (expr->kind) {
        case EXPR_INT:
        case EXPR_FLOAT:
        case EXPR_CHAR:
        case EXPR_BOOL:
        case EXPR_IDENT:
            emit_token(cg, expr->as.literal.token);
            break;

        case EXPR_STRING:
            fputs("crx_str_lit(", cg->out);
            emit_token(cg, expr->as.literal.token);
            fputs(", sizeof(", cg->out);
            emit_token(cg, expr->as.literal.token);
            fputs(") - 1)", cg->out);
            break;

        case EXPR_NONE:
            fputs("NULL", cg->out);
            break;

        case EXPR_SELF:
            fputs("self", cg->out);
            break;

        case EXPR_UNARY: {
            int64_t fi = 0;
            double ff = 0.0;
            bool fb = false;
            if (try_fold_int(expr, &fi)) {
                fprintf(cg->out, "%" PRId64, fi);
                break;
            }
            if (try_fold_float(expr, &ff)) {
                fprintf(cg->out, "%.17g", ff);
                break;
            }
            if (try_fold_bool(expr, &fb)) {
                fputs(fb ? "true" : "false", cg->out);
                break;
            }
            fputs("(", cg->out);
            fputs(c_op_str(expr->as.unary.op), cg->out);
            emit_expr(cg, expr->as.unary.operand);
            fputs(")", cg->out);
            break;
        }

        case EXPR_BINARY: {
            int64_t fi = 0;
            double ff = 0.0;
            bool fb = false;
            if (try_fold_int(expr, &fi)) {
                fprintf(cg->out, "%" PRId64, fi);
                break;
            }
            if (try_fold_float(expr, &ff)) {
                fprintf(cg->out, "%.17g", ff);
                break;
            }
            if (try_fold_bool(expr, &fb)) {
                fputs(fb ? "true" : "false", cg->out);
                break;
            }
            const SemaType *lt = expr->as.binary.left->resolved_type;
            if (lt != NULL && lt->kind == STYPE_STRING) {
                if (expr->as.binary.op == TOKEN_PLUS) {
                    fputs("crx_str_concat(_crx_active_arena, ", cg->out);
                    emit_expr(cg, expr->as.binary.left);
                    fputs(", ", cg->out);
                    emit_expr(cg, expr->as.binary.right);
                    fputs(")", cg->out);
                    break;
                }
                if (expr->as.binary.op == TOKEN_EQ_EQ) {
                    fputs("crx_str_eq(", cg->out);
                    emit_expr(cg, expr->as.binary.left);
                    fputs(", ", cg->out);
                    emit_expr(cg, expr->as.binary.right);
                    fputs(")", cg->out);
                    break;
                }
                if (expr->as.binary.op == TOKEN_BANG_EQ) {
                    fputs("(!crx_str_eq(", cg->out);
                    emit_expr(cg, expr->as.binary.left);
                    fputs(", ", cg->out);
                    emit_expr(cg, expr->as.binary.right);
                    fputs("))", cg->out);
                    break;
                }
            }
            if (lt != NULL && lt->kind == STYPE_STRUCT) {
                TokenKind op = expr->as.binary.op;
                if (op == TOKEN_EQ_EQ || op == TOKEN_BANG_EQ ||
                    op == TOKEN_LT || op == TOKEN_LT_EQ ||
                    op == TOKEN_GT || op == TOKEN_GT_EQ) {
                    const TypeDecl *td = cg_find_type(cg, lt->name, lt->name_len);
                    const TypeDecl *owner = td;
                    if ((op == TOKEN_EQ_EQ || op == TOKEN_BANG_EQ) &&
                        cg_find_method_in_hierarchy(cg, td, "eq", 2, &owner) != NULL) {
                        if (op == TOKEN_BANG_EQ) {
                            fputs("(!", cg->out);
                        }
                        fprintf(cg->out, "crx_method_%.*s_eq((CrxType_%.*s *)(",
                                (int)owner->name.length, owner->name.start,
                                (int)owner->name.length, owner->name.start);
                        emit_self_arg(cg, expr->as.binary.left);
                        fputs("), ", cg->out);
                        emit_expr(cg, expr->as.binary.right);
                        fputs(")", cg->out);
                        if (op == TOKEN_BANG_EQ) {
                            fputs(")", cg->out);
                        }
                        break;
                    }
                    if (cg_find_method_in_hierarchy(cg, td, "cmp", 3, &owner) != NULL) {
                        fprintf(cg->out, "(crx_method_%.*s_cmp((CrxType_%.*s *)(",
                                (int)owner->name.length, owner->name.start,
                                (int)owner->name.length, owner->name.start);
                        emit_self_arg(cg, expr->as.binary.left);
                        fputs("), ", cg->out);
                        emit_expr(cg, expr->as.binary.right);
                        fprintf(cg->out, ") %s 0)", c_op_str(op));
                        break;
                    }
                }
            }
            fputs("(", cg->out);
            emit_expr(cg, expr->as.binary.left);
            fprintf(cg->out, " %s ", c_op_str(expr->as.binary.op));
            emit_expr(cg, expr->as.binary.right);
            fputs(")", cg->out);
            break;
        }

        case EXPR_CALL: {
            // Appel de méthode : `fs.*`, `Type.static_m(...)`, `obj.m(...)` ou introspection
            if (expr->as.call.callee != NULL && expr->as.call.callee->kind == EXPR_MEMBER) {
                const Expr *obj = expr->as.call.callee->as.member.object;
                Token mname = expr->as.call.callee->as.member.member;
                if (obj != NULL && obj->kind == EXPR_IDENT && obj->resolved_type == NULL &&
                    slice_eq_cstr(obj->as.literal.token.start, obj->as.literal.token.length, "fs")) {
                    if (slice_eq_cstr(mname.start, mname.length, "read")) {
                        fputs("crx_fs_read(_crx_active_arena, ", cg->out);
                        emit_expr(cg, expr->as.call.args[0]);
                        fputs(")", cg->out);
                    } else if (slice_eq_cstr(mname.start, mname.length, "write")) {
                        fputs("crx_fs_write(", cg->out);
                        emit_expr(cg, expr->as.call.args[0]);
                        fputs(", ", cg->out);
                        emit_expr(cg, expr->as.call.args[1]);
                        fputs(")", cg->out);
                    } else if (slice_eq_cstr(mname.start, mname.length, "exists")) {
                        fputs("crx_fs_exists(", cg->out);
                        emit_expr(cg, expr->as.call.args[0]);
                        fputs(")", cg->out);
                    }
                    break;
                }
                const SemaType *ot = obj->resolved_type;
                const SemaType *st = (ot != NULL && ot->kind == STYPE_POINTER) ? ot->inner : ot;
                // Appels natifs sur List<T>, Stack<T>, Queue<T>
                if (st != NULL && (st->kind == STYPE_LIST || st->kind == STYPE_STACK || st->kind == STYPE_QUEUE)) {
                    const char *prefix = (st->kind == STYPE_LIST) ? "crx_list_"
                                         : (st->kind == STYPE_STACK ? "crx_stack_" : "crx_queue_");
                    fputs(prefix, cg->out);
                    emit_sema_suffix(cg, st->inner);
                    fprintf(cg->out, "_%.*s(", (int)mname.length, mname.start);
                    if (ot->kind == STYPE_POINTER) {
                        emit_expr(cg, obj);
                    } else {
                        fputs("&(", cg->out);
                        emit_expr(cg, obj);
                        fputs(")", cg->out);
                    }
                    bool is_reserve = slice_eq_cstr(mname.start, mname.length, "reserve");
                    for (size_t i = 0; i < expr->as.call.arg_count; i++) {
                        fputs(", ", cg->out);
                        if (is_reserve) {
                            fputs("(uint64_t)(", cg->out);
                            emit_expr(cg, expr->as.call.args[i]);
                            fputs(")", cg->out);
                        } else {
                            emit_expr_for_sema_type(cg, expr->as.call.args[i], st->inner);
                        }
                    }
                    fputs(")", cg->out);
                    break;
                }
                // Appels natifs sur Dict<K, V>
                if (st != NULL && st->kind == STYPE_DICT) {
                    fputs("crx_dict_", cg->out);
                    emit_sema_suffix(cg, st->inner);
                    fputs("_", cg->out);
                    emit_sema_suffix(cg, st->value_type);
                    fprintf(cg->out, "_%.*s(", (int)mname.length, mname.start);
                    if (ot->kind == STYPE_POINTER) {
                        emit_expr(cg, obj);
                    } else {
                        fputs("&(", cg->out);
                        emit_expr(cg, obj);
                        fputs(")", cg->out);
                    }
                    for (size_t i = 0; i < expr->as.call.arg_count; i++) {
                        fputs(", ", cg->out);
                        const SemaType *pt = (i == 0) ? st->inner : st->value_type;
                        emit_expr_for_sema_type(cg, expr->as.call.args[i], pt);
                    }
                    fputs(")", cg->out);
                    break;
                }
                // Appels natifs sur Set<T>
                if (st != NULL && st->kind == STYPE_SET) {
                    fputs("crx_set_", cg->out);
                    emit_sema_suffix(cg, st->inner);
                    fprintf(cg->out, "_%.*s(", (int)mname.length, mname.start);
                    if (ot->kind == STYPE_POINTER) {
                        emit_expr(cg, obj);
                    } else {
                        fputs("&(", cg->out);
                        emit_expr(cg, obj);
                        fputs(")", cg->out);
                    }
                    bool is_reserve = slice_eq_cstr(mname.start, mname.length, "reserve");
                    for (size_t i = 0; i < expr->as.call.arg_count; i++) {
                        fputs(", ", cg->out);
                        if (is_reserve) {
                            fputs("(uint64_t)(", cg->out);
                            emit_expr(cg, expr->as.call.args[i]);
                            fputs(")", cg->out);
                        } else {
                            emit_expr_for_sema_type(cg, expr->as.call.args[i], st->inner);
                        }
                    }
                    fputs(")", cg->out);
                    break;
                }
                // Appels natifs sur String (disponibles sans import)
                if (st != NULL && st->kind == STYPE_STRING) {
                    if (slice_eq_cstr(mname.start, mname.length, "is_empty")) {
                        fputs("crx_str_is_empty(", cg->out);
                        emit_expr(cg, obj);
                        fputs(")", cg->out);
                        break;
                    }
                    if (slice_eq_cstr(mname.start, mname.length, "contains") ||
                        slice_eq_cstr(mname.start, mname.length, "starts_with") ||
                        slice_eq_cstr(mname.start, mname.length, "ends_with")) {
                        fprintf(cg->out, "crx_str_%.*s(", (int)mname.length, mname.start);
                        emit_expr(cg, obj);
                        fputs(", ", cg->out);
                        emit_expr(cg, expr->as.call.args[0]);
                        fputs(")", cg->out);
                        break;
                    }
                    if (slice_eq_cstr(mname.start, mname.length, "trim")) {
                        fputs("crx_str_trim(_crx_active_arena, ", cg->out);
                        emit_expr(cg, obj);
                        fputs(")", cg->out);
                        break;
                    }
                    if (slice_eq_cstr(mname.start, mname.length, "split")) {
                        fputs("crx_str_split(_crx_active_arena, ", cg->out);
                        emit_expr(cg, obj);
                        fputs(", ", cg->out);
                        emit_expr(cg, expr->as.call.args[0]);
                        fputs(")", cg->out);
                        break;
                    }
                    if (slice_eq_cstr(mname.start, mname.length, "parse_i32")) {
                        fputs("crx_str_parse_i32(", cg->out);
                        emit_expr(cg, obj);
                        fputs(")", cg->out);
                        break;
                    }
                    if (slice_eq_cstr(mname.start, mname.length, "parse_f64")) {
                        fputs("crx_str_parse_f64(", cg->out);
                        emit_expr(cg, obj);
                        fputs(")", cg->out);
                        break;
                    }
                }
                if (st != NULL && st->kind == STYPE_STRUCT) {
                    const TypeDecl *td = cg_find_type(cg, st->name, st->name_len);
                    const TypeDecl *owner = td;
                    const MethodDecl *m = cg_find_method_in_hierarchy(cg, td, mname.start, mname.length, &owner);
                    if (m == NULL && emit_introspection_call(cg, td, mname)) {
                        break;
                    }
                    if (m != NULL && m->is_static) {
                        fprintf(cg->out, "crx_static_op_%.*s_%.*s(",
                                (int)owner->name.length, owner->name.start,
                                (int)mname.length, mname.start);
                        emit_call_args(cg, expr->as.call.args, expr->as.call.arg_count,
                                       m->op.params, m->op.param_count, false);
                        fputs(")", cg->out);
                        break;
                    }
                    fprintf(cg->out, "crx_method_%.*s_%.*s(",
                            (int)owner->name.length, owner->name.start,
                            (int)mname.length, mname.start);
                    if (owner != td) {
                        fprintf(cg->out, "(CrxType_%.*s *)(",
                                (int)owner->name.length, owner->name.start);
                        emit_self_arg(cg, obj);
                        fputs(")", cg->out);
                    } else {
                        emit_self_arg(cg, obj);
                    }
                    emit_call_args(cg, expr->as.call.args, expr->as.call.arg_count,
                                   (m != NULL) ? m->op.params : NULL,
                                   (m != NULL) ? m->op.param_count : 0, true);
                    fputs(")", cg->out);
                    break;
                }
                // Appel d'une méthode d'extension sur primitif / String / enum
                const ExtendDecl *ext = NULL;
                const MethodDecl *em = cg_find_extend_method(cg, ot, mname.start, mname.length, &ext);
                if (em != NULL && ext != NULL) {
                    fputs("crx_ext_", cg->out);
                    emit_type_suffix(cg, ext->target_type);
                    fprintf(cg->out, "_%.*s(", (int)mname.length, mname.start);
                    emit_expr(cg, obj);
                    emit_call_args(cg, expr->as.call.args, expr->as.call.arg_count,
                                   em->op.params, em->op.param_count, true);
                    fputs(")", cg->out);
                    break;
                }
            }

            // `input()` -> `crx_input(_crx_active_arena)`
            if (expr->as.call.callee != NULL && expr->as.call.callee->kind == EXPR_IDENT &&
                slice_eq_cstr(expr->as.call.callee->as.literal.token.start,
                              expr->as.call.callee->as.literal.token.length, "input") &&
                expr->as.call.arg_count == 0) {
                fputs("crx_input(_crx_active_arena)", cg->out);
                break;
            }

            // `error("msg")` renvoie directement la chaîne CrxError
            if (expr->as.call.callee != NULL && expr->as.call.callee->kind == EXPR_IDENT &&
                slice_eq_cstr(expr->as.call.callee->as.literal.token.start,
                              expr->as.call.callee->as.literal.token.length, "error") &&
                expr->as.call.arg_count == 1) {
                emit_expr(cg, expr->as.call.args[0]);
                break;
            }

            // Appel de constructeur `Player(args...)` -> `crx_new_Player(args...)`
            if (expr->as.call.callee != NULL && expr->as.call.callee->kind == EXPR_IDENT) {
                Token cname = expr->as.call.callee->as.literal.token;
                const TypeDecl *td = cg_find_type(cg, cname.start, cname.length);
                if (td != NULL) {
                    fprintf(cg->out, "crx_new_%.*s(", (int)cname.length, cname.start);
                    emit_call_args(cg, expr->as.call.args, expr->as.call.arg_count,
                                   (td->ctor != NULL) ? td->ctor->params : NULL,
                                   (td->ctor != NULL) ? td->ctor->param_count : 0, false);
                    fputs(")", cg->out);
                    break;
                }
            }

            const OpDecl *callee_op = NULL;
            if (expr->as.call.callee != NULL && expr->as.call.callee->kind == EXPR_IDENT) {
                Token name = expr->as.call.callee->as.literal.token;
                callee_op = cg_find_op(cg, name.start, name.length);
            }

            emit_expr(cg, expr->as.call.callee);
            fputs("(", cg->out);
            emit_call_args(cg, expr->as.call.args, expr->as.call.arg_count,
                           (callee_op != NULL) ? callee_op->params : NULL,
                           (callee_op != NULL) ? callee_op->param_count : 0, false);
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
            } else if (expr->as.member.object != NULL &&
                       expr->as.member.object->resolved_type != NULL &&
                       expr->as.member.object->resolved_type->kind == STYPE_STRING) {
                if (slice_eq_cstr(expr->as.member.member.start, expr->as.member.member.length, "cstr")) {
                    fputs("((uint8_t *)((", cg->out);
                    emit_expr(cg, expr->as.member.object);
                    fputs(").data))", cg->out);
                } else {
                    fputs("((", cg->out);
                    emit_expr(cg, expr->as.member.object);
                    fputs(").len)", cg->out);
                }
            } else if (expr->as.member.object != NULL &&
                       expr->as.member.object->resolved_type != NULL) {
                const SemaType *ot = expr->as.member.object->resolved_type;
                const SemaType *inner_col = (ot->kind == STYPE_POINTER) ? ot->inner : ot;
                if (inner_col != NULL &&
                    (inner_col->kind == STYPE_LIST || inner_col->kind == STYPE_STACK ||
                     inner_col->kind == STYPE_QUEUE || inner_col->kind == STYPE_DICT ||
                     inner_col->kind == STYPE_SET)) {
                    fputs("(", cg->out);
                    emit_expr(cg, expr->as.member.object);
                    fputs(ot->kind == STYPE_POINTER ? ")->len" : ").len", cg->out);
                } else if (ot->kind == STYPE_POINTER && ot->inner != NULL &&
                           ot->inner->kind == STYPE_STRUCT) {
                    fputs("(", cg->out);
                    emit_expr(cg, expr->as.member.object);
                    fputs(")->", cg->out);
                    emit_token(cg, expr->as.member.member);
                } else if (ot->kind == STYPE_STRUCT) {
                    const TypeDecl *td = cg_find_type(cg, ot->name, ot->name_len);
                    const TypeDecl *owner = td;
                    const FieldDecl *f = cg_find_field_in_hierarchy(cg, td,
                                                                    expr->as.member.member.start,
                                                                    expr->as.member.member.length,
                                                                    &owner);
                    if (f != NULL && f->is_static) {
                        fprintf(cg->out, "crx_static_%.*s_%.*s",
                                (int)owner->name.length, owner->name.start,
                                (int)expr->as.member.member.length, expr->as.member.member.start);
                    } else {
                        fputs("(", cg->out);
                        emit_expr(cg, expr->as.member.object);
                        fputs(").", cg->out);
                        emit_token(cg, expr->as.member.member);
                    }
                }
            }
            break;

        case EXPR_INDEX: {
            const Expr *target = expr->as.index_expr.target;
            const SemaType *tt = target->resolved_type;
            const SemaType *col = (tt != NULL && tt->kind == STYPE_POINTER) ? tt->inner : tt;
            if (col != NULL && col->kind == STYPE_LIST) {
                fputs("(*crx_list_", cg->out);
                emit_sema_suffix(cg, col->inner);
                fputs("_at(", cg->out);
                if (tt->kind == STYPE_POINTER) {
                    emit_expr(cg, target);
                } else {
                    fputs("&(", cg->out);
                    emit_expr(cg, target);
                    fputs(")", cg->out);
                }
                fputs(", (uint64_t)(", cg->out);
                emit_expr(cg, expr->as.index_expr.index);
                fputs(")))", cg->out);
            }
            break;
        }

        case EXPR_GENERIC_NEW: {
            const SemaType *rt = expr->resolved_type;
            if (rt != NULL && (rt->kind == STYPE_LIST || rt->kind == STYPE_STACK || rt->kind == STYPE_QUEUE)) {
                const char *prefix = (rt->kind == STYPE_LIST) ? "crx_list_"
                                     : (rt->kind == STYPE_STACK ? "crx_stack_" : "crx_queue_");
                fputs(prefix, cg->out);
                emit_sema_suffix(cg, rt->inner);
                fputs("_new()", cg->out);
            } else if (rt != NULL && rt->kind == STYPE_DICT) {
                fputs("crx_dict_", cg->out);
                emit_sema_suffix(cg, rt->inner);
                fputs("_", cg->out);
                emit_sema_suffix(cg, rt->value_type);
                fputs("_new()", cg->out);
            } else if (rt != NULL && rt->kind == STYPE_SET) {
                fputs("crx_set_", cg->out);
                emit_sema_suffix(cg, rt->inner);
                fputs("_new()", cg->out);
            }
            break;
        }

        case EXPR_INTERP: {
            size_t n = expr->as.interp.part_count;
            if (n == 0) {
                fputs("crx_str_lit(\"\", 0)", cg->out);
            } else if (n == 1) {
                emit_expr_as_string(cg, expr->as.interp.parts[0]);
            } else {
                fprintf(cg->out, "crx_str_join(_crx_active_arena, %zu, (const CrxString[]){ ", n);
                for (size_t i = 0; i < n; i++) {
                    if (i > 0) {
                        fputs(", ", cg->out);
                    }
                    emit_expr_as_string(cg, expr->as.interp.parts[i]);
                }
                fputs(" })", cg->out);
            }
            break;
        }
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

        case STMT_MEM: {
            int mem_id = cg->tmp_counter++;
            emit_indent(cg);
            fputs("{\n", cg->out);
            cg->indent++;
            cg_push_scope(cg);

            emit_indent(cg);
            fprintf(cg->out, "CrxArena _crx_mem_%d = { NULL, NULL };\n", mem_id);
            emit_indent(cg);
            fprintf(cg->out, "CrxArena *_crx_prev_%d = _crx_active_arena;\n", mem_id);
            emit_indent(cg);
            fprintf(cg->out, "_crx_active_arena = &_crx_mem_%d;\n", mem_id);

            if (cg->mem_depth < 64) {
                cg->mem_stack[cg->mem_depth++] = mem_id;
            }
            for (size_t i = 0; i < stmt->as.mem_stmt.body->as.block.count; i++) {
                emit_stmt(cg, stmt->as.mem_stmt.body->as.block.stmts[i]);
            }
            if (cg->mem_depth > 0) {
                cg->mem_depth--;
            }

            emit_indent(cg);
            fprintf(cg->out, "_crx_active_arena = _crx_prev_%d;\n", mem_id);
            emit_indent(cg);
            fprintf(cg->out, "crx_arena_free(&_crx_mem_%d);\n", mem_id);

            cg_pop_scope(cg);
            cg->indent--;
            emit_indent(cg);
            fputs("}\n", cg->out);
            break;
        }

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

        case STMT_FOR_IN: {
            int fid = cg->tmp_counter++;
            const SemaType *it_t = stmt->as.for_in.iterable->resolved_type;
            bool is_ptr = (it_t != NULL && it_t->kind == STYPE_POINTER);
            const SemaType *col = is_ptr ? it_t->inner : it_t;

            emit_indent(cg);
            fputs("{\n", cg->out);
            cg->indent++;
            cg_push_scope(cg);

            emit_indent(cg);
            emit_sema_c_type(cg, col);
            fprintf(cg->out, " _crx_it_%d = ", fid);
            if (is_ptr) {
                fputs("*((", cg->out);
                emit_expr(cg, stmt->as.for_in.iterable);
                fputs("))", cg->out);
            } else {
                emit_expr(cg, stmt->as.for_in.iterable);
            }
            fputs(";\n", cg->out);

            emit_indent(cg);
            fprintf(cg->out, "for (uint64_t _crx_idx_%d = 0; _crx_idx_%d < _crx_it_%d.len; _crx_idx_%d++) {\n",
                    fid, fid, fid, fid);
            cg->indent++;
            cg_push_scope(cg);

            emit_indent(cg);
            emit_c_type(cg, stmt->as.for_in.var_type);
            fputs(" ", cg->out);
            emit_token(cg, stmt->as.for_in.var_name);
            fprintf(cg->out, " = _crx_it_%d.data[_crx_idx_%d];\n", fid, fid);

            for (size_t s = 0; s < stmt->as.for_in.body->as.block.count; s++) {
                emit_stmt(cg, stmt->as.for_in.body->as.block.stmts[s]);
            }

            cg_pop_scope(cg);
            cg->indent--;
            emit_indent(cg);
            fputs("}\n", cg->out);

            cg_pop_scope(cg);
            cg->indent--;
            emit_indent(cg);
            fputs("}\n", cg->out);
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

        case STMT_RETURN: {
            if (cg->mem_depth > 0 || cg->in_main) {
                // Évalue d'abord la valeur de retour avant de libérer les arènes `mem` locales
                if (stmt->as.return_stmt.value != NULL) {
                    int ret_id = cg->tmp_counter++;
                    emit_indent(cg);
                    if (cg->in_main) {
                        fputs("int", cg->out);
                    } else {
                        emit_c_type(cg, cg->current_return_type);
                    }
                    fprintf(cg->out, " _crx_ret_%d = ", ret_id);
                    emit_expr_for_type(cg, stmt->as.return_stmt.value, cg->current_return_type);
                    fputs(";\n", cg->out);
                    for (int m = cg->mem_depth - 1; m >= 0; m--) {
                        int mid = cg->mem_stack[m];
                        emit_indent(cg);
                        fprintf(cg->out, "_crx_active_arena = _crx_prev_%d;\n", mid);
                        emit_indent(cg);
                        fprintf(cg->out, "crx_arena_free(&_crx_mem_%d);\n", mid);
                    }
                    if (cg->in_main) {
                        emit_indent(cg);
                        fputs("crx_arena_free(&_crx_global_arena);\n", cg->out);
                        emit_indent(cg);
                        fputs("crx_arena_pool_drain();\n", cg->out);
                    }
                    emit_indent(cg);
                    fprintf(cg->out, "return _crx_ret_%d;\n", ret_id);
                } else {
                    for (int m = cg->mem_depth - 1; m >= 0; m--) {
                        int mid = cg->mem_stack[m];
                        emit_indent(cg);
                        fprintf(cg->out, "_crx_active_arena = _crx_prev_%d;\n", mid);
                        emit_indent(cg);
                        fprintf(cg->out, "crx_arena_free(&_crx_mem_%d);\n", mid);
                    }
                    if (cg->in_main) {
                        emit_indent(cg);
                        fputs("crx_arena_free(&_crx_global_arena);\n", cg->out);
                        emit_indent(cg);
                        fputs("crx_arena_pool_drain();\n", cg->out);
                    }
                    emit_indent(cg);
                    if (cg->in_ctor) {
                        fputs("return _self_val;\n", cg->out);
                    } else if (cg->current_return_type != NULL &&
                               cg->current_return_type->kind == TYPE_FALLIBLE) {
                        fputs("return ((CrxRes_void){ .ok = true, .err = { \"\", 0 } });\n", cg->out);
                    } else {
                        fputs("return;\n", cg->out);
                    }
                }
                break;
            }
            emit_indent(cg);
            if (cg->in_ctor) {
                fputs("return _self_val;\n", cg->out);
                break;
            }
            fputs("return", cg->out);
            if (stmt->as.return_stmt.value != NULL) {
                fputs(" ", cg->out);
                emit_expr_for_type(cg, stmt->as.return_stmt.value, cg->current_return_type);
            } else if (cg->current_return_type != NULL &&
                       cg->current_return_type->kind == TYPE_FALLIBLE) {
                fputs(" ((CrxRes_void){ .ok = true, .err = { \"\", 0 } })", cg->out);
            }
            fputs(";\n", cg->out);
            break;
        }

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
                "typedef struct { bool ok; CrxEnum_%.*s value; CrxError err; } CrxRes_Enum_%.*s;\n",
                (int)en->name.length, en->name.start,
                (int)en->name.length, en->name.start);
        fprintf(out,
                "static inline CrxString crx_enum_%.*s_to_s(CrxEnum_%.*s v) {\n"
                "    switch (v) {\n",
                (int)en->name.length, en->name.start,
                (int)en->name.length, en->name.start);
        for (size_t v = 0; v < en->variant_count; v++) {
            fprintf(out,
                    "        case CrxEnum_%.*s_%.*s: return crx_str_lit(\"%.*s\", %zu);\n",
                    (int)en->name.length, en->name.start,
                    (int)en->variants[v].length, en->variants[v].start,
                    (int)en->variants[v].length, en->variants[v].start,
                    en->variants[v].length);
        }
        fputs("        default: return crx_str_lit(\"?\", 1);\n    }\n}\n\n", out);
    }
}

// Émet les `typedef struct` C11 et les helpers CrxOpt_/CrxRes_ pour chaque `type` Crux.
static void emit_type_decls(Codegen *cg) {
    const Program *program = cg->program;
    FILE *out = cg->out;
    if (program->type_count == 0) {
        return;
    }

    fputs("// Déclarations anticipées des types utilisateur\n", out);
    for (size_t i = 0; i < program->type_count; i++) {
        const TypeDecl *td = program->types[i];
        fprintf(out, "typedef struct CrxType_%.*s CrxType_%.*s;\n",
                (int)td->name.length, td->name.start,
                (int)td->name.length, td->name.start);
    }
    fputs("\n", out);

    fputs("// Définitions des structs et helpers ?T / !T pour les types utilisateur\n", out);
    for (size_t i = 0; i < program->type_count; i++) {
        const TypeDecl *td = program->types[i];
        const TypeDecl *chain[64];
        size_t depth = cg_collect_hierarchy(cg, td, chain, 64);

        fprintf(out, "struct CrxType_%.*s {\n", (int)td->name.length, td->name.start);
        size_t inst_fields = 0;
        for (size_t c = 0; c < depth; c++) {
            for (size_t f = 0; f < chain[c]->field_count; f++) {
                if (chain[c]->fields[f].is_static) {
                    continue;
                }
                fputs("    ", out);
                emit_c_type(cg, chain[c]->fields[f].type);
                fputs(" ", out);
                emit_token(cg, chain[c]->fields[f].name);
                fputs(";\n", out);
                inst_fields++;
            }
        }
        if (inst_fields == 0) {
            fputs("    int _dummy;\n", out);
        }
        fputs("};\n", out);

        // Variables globales C pour les attributs `static` de ce type
        for (size_t f = 0; f < td->field_count; f++) {
            if (!td->fields[f].is_static) {
                continue;
            }
            fputs("static ", out);
            emit_c_type(cg, td->fields[f].type);
            fprintf(out, " crx_static_%.*s_%.*s;\n",
                    (int)td->name.length, td->name.start,
                    (int)td->fields[f].name.length, td->fields[f].name.start);
        }

        fprintf(out,
                "typedef struct { bool has_value; CrxType_%.*s value; } CrxOpt_Type_%.*s;\n",
                (int)td->name.length, td->name.start,
                (int)td->name.length, td->name.start);
        fprintf(out,
                "static inline CrxType_%.*s crx_unwrap_Type_%.*s(CrxOpt_Type_%.*s opt, CrxType_%.*s fallback) {\n"
                "    return opt.has_value ? opt.value : fallback;\n"
                "}\n",
                (int)td->name.length, td->name.start,
                (int)td->name.length, td->name.start,
                (int)td->name.length, td->name.start,
                (int)td->name.length, td->name.start);
        fprintf(out,
                "typedef struct { bool ok; CrxType_%.*s value; CrxError err; } CrxRes_Type_%.*s;\n\n",
                (int)td->name.length, td->name.start,
                (int)td->name.length, td->name.start);
    }
}

// Émet la signature du constructeur `crx_new_<Nom>(...)`.
static void emit_ctor_signature(Codegen *cg, const TypeDecl *td) {
    fprintf(cg->out, "CrxType_%.*s crx_new_%.*s(",
            (int)td->name.length, td->name.start,
            (int)td->name.length, td->name.start);
    if (td->ctor == NULL || td->ctor->param_count == 0) {
        fputs("void", cg->out);
    } else {
        for (size_t i = 0; i < td->ctor->param_count; i++) {
            if (i > 0) {
                fputs(", ", cg->out);
            }
            emit_c_type(cg, td->ctor->params[i].type);
            fputs(" ", cg->out);
            emit_token(cg, td->ctor->params[i].name);
        }
    }
    fputs(")", cg->out);
}

// Émet la signature d'une méthode (instance avec `self`, ou `static` sans `self`).
static void emit_method_signature(Codegen *cg, const TypeDecl *td, const MethodDecl *m) {
    const OpDecl *op = &m->op;
    emit_c_type(cg, op->return_type);
    if (m->is_static) {
        fprintf(cg->out, " crx_static_op_%.*s_%.*s(",
                (int)td->name.length, td->name.start,
                (int)op->name.length, op->name.start);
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
        return;
    }

    fprintf(cg->out, " crx_method_%.*s_%.*s(CrxType_%.*s *self",
            (int)td->name.length, td->name.start,
            (int)op->name.length, op->name.start,
            (int)td->name.length, td->name.start);
    for (size_t i = 0; i < op->param_count; i++) {
        fputs(", ", cg->out);
        emit_c_type(cg, op->params[i].type);
        fputs(" ", cg->out);
        emit_token(cg, op->params[i].name);
    }
    fputs(")", cg->out);
}

// Émet la signature d'une méthode d'extension `crx_ext_<Suffix>_<Nom>(<Type> self, ...)`.
static void emit_extend_method_signature(Codegen *cg, const ExtendDecl *ext, const OpDecl *op) {
    emit_c_type(cg, op->return_type);
    fputs(" crx_ext_", cg->out);
    emit_type_suffix(cg, ext->target_type);
    fprintf(cg->out, "_%.*s(", (int)op->name.length, op->name.start);
    emit_c_type(cg, ext->target_type);
    fputs(" self", cg->out);
    for (size_t i = 0; i < op->param_count; i++) {
        fputs(", ", cg->out);
        emit_c_type(cg, op->params[i].type);
        fputs(" ", cg->out);
        emit_token(cg, op->params[i].name);
    }
    fputs(")", cg->out);
}

// Émet `CrxList_<suf>`, `CrxStack_<suf>` et `CrxQueue_<suf>` (allouées dans `_crx_active_arena`).
static void emit_one_collection_set(FILE *out, const char *suf, const char *c_type) {
    // List<T>
    fprintf(out, "typedef struct { %s *data; uint64_t len; uint64_t cap; } CrxList_%s;\n", c_type, suf);
    fprintf(out, "static inline CrxList_%s crx_list_%s_new(void) { CrxList_%s l = { NULL, 0, 0 }; return l; }\n",
            suf, suf, suf);
    fprintf(out,
            "static inline void crx_list_%s_push(CrxList_%s *l, %s v) {\n"
            "    if (CRX_UNLIKELY(l->len == l->cap)) {\n"
            "        uint64_t ncap = (l->cap == 0) ? 8 : l->cap * 2;\n"
            "        l->data = (%s *)crx_arena_realloc(_crx_active_arena, l->data, (size_t)ncap * sizeof(%s));\n"
            "        l->cap = ncap;\n"
            "    }\n"
            "    l->data[l->len++] = v;\n"
            "}\n",
            suf, suf, c_type, c_type, c_type);
    fprintf(out,
            "static inline CrxOpt_%s crx_list_%s_pop(CrxList_%s *l) {\n"
            "    if (l->len == 0) { CrxOpt_%s r = {0}; return r; }\n"
            "    CrxOpt_%s r = { .has_value = true, .value = l->data[--l->len] }; return r;\n"
            "}\n",
            suf, suf, suf, suf, suf);
    fprintf(out,
            "static inline CrxOpt_%s crx_list_%s_peek(const CrxList_%s *l) {\n"
            "    if (l->len == 0) { CrxOpt_%s r = {0}; return r; }\n"
            "    CrxOpt_%s r = { .has_value = true, .value = l->data[l->len - 1] }; return r;\n"
            "}\n",
            suf, suf, suf, suf, suf);
    fprintf(out, "static inline void crx_list_%s_clear(CrxList_%s *l) { l->len = 0; }\n", suf, suf);
    fprintf(out,
            "static inline void crx_list_%s_reserve(CrxList_%s *l, uint64_t ncap) {\n"
            "    if (ncap > l->cap) {\n"
            "        l->data = (%s *)crx_arena_realloc(_crx_active_arena, l->data, (size_t)ncap * sizeof(%s));\n"
            "        l->cap = ncap;\n"
            "    }\n"
            "}\n",
            suf, suf, c_type, c_type);
    fprintf(out, "static inline bool crx_list_%s_is_empty(const CrxList_%s *l) { return l->len == 0; }\n", suf, suf);
    fprintf(out,
            "static inline %s *crx_list_%s_at(CrxList_%s *l, uint64_t idx) {\n"
            "#ifndef NDEBUG\n"
            "    if (CRX_UNLIKELY(idx >= l->len)) { fprintf(stderr, \"crux: index %%\" PRIu64 \" hors bornes (len=%%\" PRIu64 \")\\n\", idx, l->len); exit(1); }\n"
            "#endif\n"
            "    return &l->data[idx];\n"
            "}\n",
            c_type, suf, suf);

    // Stack<T> (LIFO)
    fprintf(out, "typedef struct { %s *data; uint64_t len; uint64_t cap; } CrxStack_%s;\n", c_type, suf);
    fprintf(out, "static inline CrxStack_%s crx_stack_%s_new(void) { CrxStack_%s s = { NULL, 0, 0 }; return s; }\n",
            suf, suf, suf);
    fprintf(out,
            "static inline void crx_stack_%s_push(CrxStack_%s *s, %s v) {\n"
            "    if (CRX_UNLIKELY(s->len == s->cap)) {\n"
            "        uint64_t ncap = (s->cap == 0) ? 8 : s->cap * 2;\n"
            "        s->data = (%s *)crx_arena_realloc(_crx_active_arena, s->data, (size_t)ncap * sizeof(%s));\n"
            "        s->cap = ncap;\n"
            "    }\n"
            "    s->data[s->len++] = v;\n"
            "}\n",
            suf, suf, c_type, c_type, c_type);
    fprintf(out,
            "static inline CrxOpt_%s crx_stack_%s_pop(CrxStack_%s *s) {\n"
            "    if (s->len == 0) { CrxOpt_%s r = {0}; return r; }\n"
            "    CrxOpt_%s r = { .has_value = true, .value = s->data[--s->len] }; return r;\n"
            "}\n",
            suf, suf, suf, suf, suf);
    fprintf(out,
            "static inline CrxOpt_%s crx_stack_%s_peek(const CrxStack_%s *s) {\n"
            "    if (s->len == 0) { CrxOpt_%s r = {0}; return r; }\n"
            "    CrxOpt_%s r = { .has_value = true, .value = s->data[s->len - 1] }; return r;\n"
            "}\n",
            suf, suf, suf, suf, suf);
    fprintf(out, "static inline void crx_stack_%s_clear(CrxStack_%s *s) { s->len = 0; }\n", suf, suf);
    fprintf(out, "static inline bool crx_stack_%s_is_empty(const CrxStack_%s *s) { return s->len == 0; }\n", suf, suf);

    // Queue<T> (FIFO buffer circulaire O(1))
    fprintf(out, "typedef struct { %s *data; uint64_t head; uint64_t len; uint64_t cap; } CrxQueue_%s;\n", c_type, suf);
    fprintf(out, "static inline CrxQueue_%s crx_queue_%s_new(void) { CrxQueue_%s q = { NULL, 0, 0, 0 }; return q; }\n",
            suf, suf, suf);
    fprintf(out,
            "static inline void crx_queue_%s_push(CrxQueue_%s *q, %s v) {\n"
            "    if (CRX_UNLIKELY(q->len == q->cap)) {\n"
            "        uint64_t ncap = (q->cap == 0) ? 8 : q->cap * 2;\n"
            "        %s *nd = (%s *)crx_arena_realloc(_crx_active_arena, NULL, (size_t)ncap * sizeof(%s));\n"
            "        for (uint64_t i = 0; i < q->len; i++) nd[i] = q->data[(q->head + i) & (q->cap - 1)];\n"
            "        crx_arena_free_buf(q->data);\n"
            "        q->data = nd; q->head = 0; q->cap = ncap;\n"
            "    }\n"
            "    q->data[(q->head + q->len) & (q->cap - 1)] = v;\n"
            "    q->len++;\n"
            "}\n",
            suf, suf, c_type, c_type, c_type, c_type);
    fprintf(out,
            "static inline CrxOpt_%s crx_queue_%s_pop(CrxQueue_%s *q) {\n"
            "    if (q->len == 0) { CrxOpt_%s r = {0}; return r; }\n"
            "    %s v = q->data[q->head];\n"
            "    q->head = (q->head + 1) & (q->cap - 1);\n"
            "    q->len--;\n"
            "    CrxOpt_%s r = { .has_value = true, .value = v }; return r;\n"
            "}\n",
            suf, suf, suf, suf, c_type, suf);
    fprintf(out,
            "static inline CrxOpt_%s crx_queue_%s_peek(const CrxQueue_%s *q) {\n"
            "    if (q->len == 0) { CrxOpt_%s r = {0}; return r; }\n"
            "    CrxOpt_%s r = { .has_value = true, .value = q->data[q->head] }; return r;\n"
            "}\n",
            suf, suf, suf, suf, suf);
    fprintf(out, "static inline void crx_queue_%s_clear(CrxQueue_%s *q) { q->head = 0; q->len = 0; }\n", suf, suf);
    fprintf(out, "static inline bool crx_queue_%s_is_empty(const CrxQueue_%s *q) { return q->len == 0; }\n\n", suf, suf);
}

// Émet les collections génériques List/Stack/Queue pour tous les types de base, enums et types utilisateur.
static void emit_collection_decls(Codegen *cg) {
    static const struct {
        const char *suf;
        const char *c_type;
    } BASE_COLS[] = {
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
        { "String", "CrxString" },
    };

    fputs("// Collections natives (List<T>, Stack<T>, Queue<T>)\n", cg->out);
    size_t n = sizeof(BASE_COLS) / sizeof(BASE_COLS[0]);
    for (size_t i = 0; i < n; i++) {
        emit_one_collection_set(cg->out, BASE_COLS[i].suf, BASE_COLS[i].c_type);
    }
    for (size_t i = 0; i < cg->program->enum_count; i++) {
        Token en = cg->program->enums[i]->name;
        char suf[128], ctype[128];
        snprintf(suf, sizeof(suf), "Enum_%.*s", (int)en.length, en.start);
        snprintf(ctype, sizeof(ctype), "CrxEnum_%.*s", (int)en.length, en.start);
        emit_one_collection_set(cg->out, suf, ctype);
    }
    for (size_t i = 0; i < cg->program->type_count; i++) {
        Token tn = cg->program->types[i]->name;
        char suf[128], ctype[128];
        snprintf(suf, sizeof(suf), "Type_%.*s", (int)tn.length, tn.start);
        snprintf(ctype, sizeof(ctype), "CrxType_%.*s", (int)tn.length, tn.start);
        emit_one_collection_set(cg->out, suf, ctype);
    }
}

// Spécification d'une instance monomorphisée de `Dict<K, V>` ou `Set<T>`.
typedef struct {
    bool is_dict;
    char ksuf[64];
    char ktype[64];
    bool k_is_str;
    char vsuf[64];
    char vtype[64];
} HashColSpec;

// Remplit le suffixe et le type C11 correspondant à un TypeExpr simple (primitif, String, Enum, Type).
static void fill_simple_type_info(const Codegen *cg, const TypeExpr *t,
                                  char *suf, size_t suf_sz, char *ctype, size_t ctype_sz, bool *is_str) {
    if (is_str != NULL) *is_str = false;
    if (t != NULL && t->kind == TYPE_SIMPLE) {
        Token nm = t->as.simple.name;
        if (cg_is_enum_name(cg, nm.start, nm.length)) {
            snprintf(suf, suf_sz, "Enum_%.*s", (int)nm.length, nm.start);
            snprintf(ctype, ctype_sz, "CrxEnum_%.*s", (int)nm.length, nm.start);
            return;
        }
        if (cg_find_type(cg, nm.start, nm.length) != NULL) {
            snprintf(suf, suf_sz, "Type_%.*s", (int)nm.length, nm.start);
            snprintf(ctype, ctype_sz, "CrxType_%.*s", (int)nm.length, nm.start);
            return;
        }
    }
    SemaTypeKind k = type_expr_kind(t);
    snprintf(suf, suf_sz, "%s", opt_suffix(k));
    switch (k) {
        case STYPE_BOOL:   snprintf(ctype, ctype_sz, "bool"); break;
        case STYPE_CHAR:   snprintf(ctype, ctype_sz, "char"); break;
        case STYPE_I8:     snprintf(ctype, ctype_sz, "int8_t"); break;
        case STYPE_I16:    snprintf(ctype, ctype_sz, "int16_t"); break;
        case STYPE_I32:    snprintf(ctype, ctype_sz, "int32_t"); break;
        case STYPE_I64:    snprintf(ctype, ctype_sz, "int64_t"); break;
        case STYPE_U8:     snprintf(ctype, ctype_sz, "uint8_t"); break;
        case STYPE_U16:    snprintf(ctype, ctype_sz, "uint16_t"); break;
        case STYPE_U32:    snprintf(ctype, ctype_sz, "uint32_t"); break;
        case STYPE_U64:    snprintf(ctype, ctype_sz, "uint64_t"); break;
        case STYPE_F32:    snprintf(ctype, ctype_sz, "float"); break;
        case STYPE_F64:    snprintf(ctype, ctype_sz, "double"); break;
        case STYPE_STRING:
            snprintf(ctype, ctype_sz, "CrxString");
            if (is_str != NULL) *is_str = true;
            break;
        default: snprintf(ctype, ctype_sz, "int32_t"); break;
    }
}

// Ajoute une instance Dict/Set dans le tableau `specs` si elle n'y est pas déjà.
static void register_hash_type(const Codegen *cg, const TypeExpr *t,
                               HashColSpec *specs, size_t *count, size_t max_specs) {
    if (t == NULL) return;
    if (t->kind == TYPE_POINTER || t->kind == TYPE_OPTIONAL || t->kind == TYPE_FALLIBLE) {
        register_hash_type(cg, t->as.modifier.inner, specs, count, max_specs);
        return;
    }
    if (t->kind != TYPE_GENERIC) return;
    for (size_t i = 0; i < t->as.generic.arg_count; i++) {
        register_hash_type(cg, t->as.generic.type_args[i], specs, count, max_specs);
    }
    Token g = t->as.generic.name;
    HashColSpec sp;
    memset(&sp, 0, sizeof(sp));
    if (slice_eq_cstr(g.start, g.length, "Dict") && t->as.generic.arg_count == 2) {
        sp.is_dict = true;
        fill_simple_type_info(cg, t->as.generic.type_args[0], sp.ksuf, sizeof(sp.ksuf),
                              sp.ktype, sizeof(sp.ktype), &sp.k_is_str);
        fill_simple_type_info(cg, t->as.generic.type_args[1], sp.vsuf, sizeof(sp.vsuf),
                              sp.vtype, sizeof(sp.vtype), NULL);
    } else if (slice_eq_cstr(g.start, g.length, "Set") && t->as.generic.arg_count == 1) {
        sp.is_dict = false;
        fill_simple_type_info(cg, t->as.generic.type_args[0], sp.ksuf, sizeof(sp.ksuf),
                              sp.ktype, sizeof(sp.ktype), &sp.k_is_str);
    } else {
        return;
    }
    for (size_t i = 0; i < *count; i++) {
        if (specs[i].is_dict == sp.is_dict && strcmp(specs[i].ksuf, sp.ksuf) == 0 &&
            (!sp.is_dict || strcmp(specs[i].vsuf, sp.vsuf) == 0)) {
            return;
        }
    }
    if (*count < max_specs) {
        specs[(*count)++] = sp;
    }
}

static void collect_hash_in_stmt(const Codegen *cg, const Stmt *stmt,
                                 HashColSpec *specs, size_t *count, size_t max_specs);

static void collect_hash_in_expr(const Codegen *cg, const Expr *e,
                                 HashColSpec *specs, size_t *count, size_t max_specs) {
    if (e == NULL) return;
    switch (e->kind) {
        case EXPR_GENERIC_NEW:
            register_hash_type(cg, e->as.generic_new.type, specs, count, max_specs);
            break;
        case EXPR_UNARY:
            collect_hash_in_expr(cg, e->as.unary.operand, specs, count, max_specs);
            break;
        case EXPR_BINARY:
            collect_hash_in_expr(cg, e->as.binary.left, specs, count, max_specs);
            collect_hash_in_expr(cg, e->as.binary.right, specs, count, max_specs);
            break;
        case EXPR_CALL:
            collect_hash_in_expr(cg, e->as.call.callee, specs, count, max_specs);
            for (size_t i = 0; i < e->as.call.arg_count; i++) {
                collect_hash_in_expr(cg, e->as.call.args[i], specs, count, max_specs);
            }
            break;
        case EXPR_MEMBER:
            collect_hash_in_expr(cg, e->as.member.object, specs, count, max_specs);
            break;
        case EXPR_INDEX:
            collect_hash_in_expr(cg, e->as.index_expr.target, specs, count, max_specs);
            collect_hash_in_expr(cg, e->as.index_expr.index, specs, count, max_specs);
            break;
        case EXPR_OR_ELSE:
            collect_hash_in_expr(cg, e->as.or_else.optional_expr, specs, count, max_specs);
            collect_hash_in_expr(cg, e->as.or_else.fallback_expr, specs, count, max_specs);
            break;
        case EXPR_CATCH:
            collect_hash_in_expr(cg, e->as.catch_expr.fallible_expr, specs, count, max_specs);
            collect_hash_in_stmt(cg, e->as.catch_expr.handler, specs, count, max_specs);
            break;
        case EXPR_INTERP:
            for (size_t i = 0; i < e->as.interp.part_count; i++) {
                collect_hash_in_expr(cg, e->as.interp.parts[i], specs, count, max_specs);
            }
            break;
        default: break;
    }
}

static void collect_hash_in_stmt(const Codegen *cg, const Stmt *stmt,
                                 HashColSpec *specs, size_t *count, size_t max_specs) {
    if (stmt == NULL) return;
    switch (stmt->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < stmt->as.block.count; i++) {
                collect_hash_in_stmt(cg, stmt->as.block.stmts[i], specs, count, max_specs);
            }
            break;
        case STMT_MEM:
            collect_hash_in_stmt(cg, stmt->as.mem_stmt.body, specs, count, max_specs);
            break;
        case STMT_VAR_DECL:
            register_hash_type(cg, stmt->as.var_decl.type, specs, count, max_specs);
            collect_hash_in_expr(cg, stmt->as.var_decl.init, specs, count, max_specs);
            break;
        case STMT_ASSIGN:
            collect_hash_in_expr(cg, stmt->as.assign.target, specs, count, max_specs);
            collect_hash_in_expr(cg, stmt->as.assign.value, specs, count, max_specs);
            break;
        case STMT_IF:
            collect_hash_in_expr(cg, stmt->as.if_stmt.condition, specs, count, max_specs);
            collect_hash_in_stmt(cg, stmt->as.if_stmt.then_branch, specs, count, max_specs);
            collect_hash_in_stmt(cg, stmt->as.if_stmt.else_branch, specs, count, max_specs);
            break;
        case STMT_SWITCH:
            for (size_t i = 0; i < stmt->as.switch_stmt.case_count; i++) {
                collect_hash_in_stmt(cg, stmt->as.switch_stmt.cases[i].body, specs, count, max_specs);
            }
            collect_hash_in_stmt(cg, stmt->as.switch_stmt.default_body, specs, count, max_specs);
            break;
        case STMT_FOR_RANGE:
            collect_hash_in_stmt(cg, stmt->as.for_range.body, specs, count, max_specs);
            break;
        case STMT_FOR_IN:
            collect_hash_in_expr(cg, stmt->as.for_in.iterable, specs, count, max_specs);
            collect_hash_in_stmt(cg, stmt->as.for_in.body, specs, count, max_specs);
            break;
        case STMT_FOR_COND:
            collect_hash_in_stmt(cg, stmt->as.for_cond.body, specs, count, max_specs);
            break;
        case STMT_FOR_INF:
            collect_hash_in_stmt(cg, stmt->as.for_inf.body, specs, count, max_specs);
            break;
        case STMT_RETURN:
            collect_hash_in_expr(cg, stmt->as.return_stmt.value, specs, count, max_specs);
            break;
        case STMT_EXPR:
            collect_hash_in_expr(cg, stmt->as.expr_stmt.expr, specs, count, max_specs);
            break;
        default: break;
    }
}

// Émet une table de hachage `CrxDict_<KS>_<VS>` (open addressing FNV-1a/splitmix64).
static void emit_one_dict(FILE *out, const HashColSpec *sp) {
    char id[140];
    snprintf(id, sizeof(id), "%s_%s", sp->ksuf, sp->vsuf);
    const char *hash_expr = sp->k_is_str ? "crx_hash_str(k)" : "crx_hash_u64((uint64_t)(k))";
    const char *eq_expr = sp->k_is_str ? "crx_str_eq(d->keys[idx], k)" : "(d->keys[idx] == k)";

    fprintf(out, "typedef struct { uint8_t *states; %s *keys; %s *vals; uint64_t len; uint64_t cap; } CrxDict_%s;\n",
            sp->ktype, sp->vtype, id);
    fprintf(out, "static inline CrxDict_%s crx_dict_%s_new(void) { CrxDict_%s d = { NULL, NULL, NULL, 0, 0 }; return d; }\n",
            id, id, id);
    fprintf(out,
            "static inline void crx_dict_%s_set(CrxDict_%s *d, %s k, %s v) {\n"
            "    if (CRX_UNLIKELY(d->cap == 0 || (d->len + 1) * 10 >= d->cap * 7)) {\n"
            "        uint64_t ncap = (d->cap == 0) ? 16 : d->cap * 2;\n"
            "        uint8_t *ns = (uint8_t *)crx_arena_realloc(_crx_active_arena, NULL, (size_t)ncap);\n"
            "        memset(ns, 0, (size_t)ncap);\n"
            "        %s *nk = (%s *)crx_arena_realloc(_crx_active_arena, NULL, (size_t)ncap * sizeof(%s));\n"
            "        %s *nv = (%s *)crx_arena_realloc(_crx_active_arena, NULL, (size_t)ncap * sizeof(%s));\n"
            "        for (uint64_t i = 0; i < d->cap; i++) {\n"
            "            if (d->states[i] == 1) {\n"
            "                %s ok = d->keys[i];\n"
            "                uint64_t h = %s;\n"
            "                uint64_t slot = h & (ncap - 1);\n"
            "                while (ns[slot] == 1) slot = (slot + 1) & (ncap - 1);\n"
            "                ns[slot] = 1; nk[slot] = ok; nv[slot] = d->vals[i];\n"
            "            }\n"
            "        }\n"
            "        crx_arena_free_buf(d->states); crx_arena_free_buf(d->keys); crx_arena_free_buf(d->vals);\n"
            "        d->states = ns; d->keys = nk; d->vals = nv; d->cap = ncap;\n"
            "    }\n"
            "    uint64_t idx = (%s) & (d->cap - 1);\n"
            "    uint64_t first_tomb = d->cap;\n"
            "    for (;;) {\n"
            "        if (d->states[idx] == 0) {\n"
            "            uint64_t dst = (first_tomb < d->cap) ? first_tomb : idx;\n"
            "            d->states[dst] = 1; d->keys[dst] = k; d->vals[dst] = v; d->len++; return;\n"
            "        }\n"
            "        if (d->states[idx] == 2 && first_tomb == d->cap) first_tomb = idx;\n"
            "        if (d->states[idx] == 1 && %s) { d->vals[idx] = v; return; }\n"
            "        idx = (idx + 1) & (d->cap - 1);\n"
            "    }\n"
            "}\n",
            id, id, sp->ktype, sp->vtype,
            sp->ktype, sp->ktype, sp->ktype,
            sp->vtype, sp->vtype, sp->vtype,
            sp->ktype,
            sp->k_is_str ? "crx_hash_str(ok)" : "crx_hash_u64((uint64_t)(ok))",
            hash_expr, eq_expr);
    fprintf(out,
            "static inline CrxOpt_%s crx_dict_%s_get(const CrxDict_%s *d, %s k) {\n"
            "    if (d->cap == 0) { CrxOpt_%s r = {0}; return r; }\n"
            "    uint64_t idx = (%s) & (d->cap - 1);\n"
            "    for (uint64_t step = 0; step < d->cap; step++) {\n"
            "        if (d->states[idx] == 0) break;\n"
            "        if (d->states[idx] == 1 && %s) { CrxOpt_%s r = { .has_value = true, .value = d->vals[idx] }; return r; }\n"
            "        idx = (idx + 1) & (d->cap - 1);\n"
            "    }\n"
            "    CrxOpt_%s r = {0}; return r;\n"
            "}\n",
            sp->vsuf, id, id, sp->ktype, sp->vsuf, hash_expr, eq_expr, sp->vsuf, sp->vsuf);
    fprintf(out,
            "static inline bool crx_dict_%s_has(const CrxDict_%s *d, %s k) {\n"
            "    return crx_dict_%s_get(d, k).has_value;\n"
            "}\n",
            id, id, sp->ktype, id);
    fprintf(out,
            "static inline bool crx_dict_%s_remove(CrxDict_%s *d, %s k) {\n"
            "    if (d->cap == 0) return false;\n"
            "    uint64_t idx = (%s) & (d->cap - 1);\n"
            "    for (uint64_t step = 0; step < d->cap; step++) {\n"
            "        if (d->states[idx] == 0) return false;\n"
            "        if (d->states[idx] == 1 && %s) { d->states[idx] = 2; d->len--; return true; }\n"
            "        idx = (idx + 1) & (d->cap - 1);\n"
            "    }\n"
            "    return false;\n"
            "}\n",
            id, id, sp->ktype, hash_expr, eq_expr);
    fprintf(out, "static inline void crx_dict_%s_clear(CrxDict_%s *d) { if (d->cap > 0) memset(d->states, 0, (size_t)d->cap); d->len = 0; }\n", id, id);
    fprintf(out, "static inline bool crx_dict_%s_is_empty(const CrxDict_%s *d) { return d->len == 0; }\n\n", id, id);
}

// Émet un ensemble `CrxSet_<KS>` (open addressing FNV-1a/splitmix64).
static void emit_one_set(FILE *out, const HashColSpec *sp) {
    const char *id = sp->ksuf;
    const char *hash_expr = sp->k_is_str ? "crx_hash_str(k)" : "crx_hash_u64((uint64_t)(k))";
    const char *eq_expr = sp->k_is_str ? "crx_str_eq(s->keys[idx], k)" : "(s->keys[idx] == k)";

    fprintf(out, "typedef struct { uint8_t *states; %s *keys; uint64_t len; uint64_t cap; } CrxSet_%s;\n",
            sp->ktype, id);
    fprintf(out, "static inline CrxSet_%s crx_set_%s_new(void) { CrxSet_%s s = { NULL, NULL, 0, 0 }; return s; }\n",
            id, id, id);
    fprintf(out,
            "static inline bool crx_set_%s_add(CrxSet_%s *s, %s k) {\n"
            "    if (CRX_UNLIKELY(s->cap == 0 || (s->len + 1) * 10 >= s->cap * 7)) {\n"
            "        uint64_t ncap = (s->cap == 0) ? 16 : s->cap * 2;\n"
            "        uint8_t *ns = (uint8_t *)crx_arena_realloc(_crx_active_arena, NULL, (size_t)ncap);\n"
            "        memset(ns, 0, (size_t)ncap);\n"
            "        %s *nk = (%s *)crx_arena_realloc(_crx_active_arena, NULL, (size_t)ncap * sizeof(%s));\n"
            "        for (uint64_t i = 0; i < s->cap; i++) {\n"
            "            if (s->states[i] == 1) {\n"
            "                %s ok = s->keys[i];\n"
            "                uint64_t h = %s;\n"
            "                uint64_t slot = h & (ncap - 1);\n"
            "                while (ns[slot] == 1) slot = (slot + 1) & (ncap - 1);\n"
            "                ns[slot] = 1; nk[slot] = ok;\n"
            "            }\n"
            "        }\n"
            "        crx_arena_free_buf(s->states); crx_arena_free_buf(s->keys);\n"
            "        s->states = ns; s->keys = nk; s->cap = ncap;\n"
            "    }\n"
            "    uint64_t idx = (%s) & (s->cap - 1);\n"
            "    uint64_t first_tomb = s->cap;\n"
            "    for (;;) {\n"
            "        if (s->states[idx] == 0) {\n"
            "            uint64_t dst = (first_tomb < s->cap) ? first_tomb : idx;\n"
            "            s->states[dst] = 1; s->keys[dst] = k; s->len++; return true;\n"
            "        }\n"
            "        if (s->states[idx] == 2 && first_tomb == s->cap) first_tomb = idx;\n"
            "        if (s->states[idx] == 1 && %s) return false;\n"
            "        idx = (idx + 1) & (s->cap - 1);\n"
            "    }\n"
            "}\n",
            id, id, sp->ktype,
            sp->ktype, sp->ktype, sp->ktype,
            sp->ktype,
            sp->k_is_str ? "crx_hash_str(ok)" : "crx_hash_u64((uint64_t)(ok))",
            hash_expr, eq_expr);
    fprintf(out,
            "static inline bool crx_set_%s_has(const CrxSet_%s *s, %s k) {\n"
            "    if (s->cap == 0) return false;\n"
            "    uint64_t idx = (%s) & (s->cap - 1);\n"
            "    for (uint64_t step = 0; step < s->cap; step++) {\n"
            "        if (s->states[idx] == 0) return false;\n"
            "        if (s->states[idx] == 1 && %s) return true;\n"
            "        idx = (idx + 1) & (s->cap - 1);\n"
            "    }\n"
            "    return false;\n"
            "}\n",
            id, id, sp->ktype, hash_expr, eq_expr);
    fprintf(out,
            "static inline bool crx_set_%s_remove(CrxSet_%s *s, %s k) {\n"
            "    if (s->cap == 0) return false;\n"
            "    uint64_t idx = (%s) & (s->cap - 1);\n"
            "    for (uint64_t step = 0; step < s->cap; step++) {\n"
            "        if (s->states[idx] == 0) return false;\n"
            "        if (s->states[idx] == 1 && %s) { s->states[idx] = 2; s->len--; return true; }\n"
            "        idx = (idx + 1) & (s->cap - 1);\n"
            "    }\n"
            "    return false;\n"
            "}\n",
            id, id, sp->ktype, hash_expr, eq_expr);
    fprintf(out, "static inline void crx_set_%s_clear(CrxSet_%s *s) { if (s->cap > 0) memset(s->states, 0, (size_t)s->cap); s->len = 0; }\n", id, id);
    fprintf(out, "static inline bool crx_set_%s_is_empty(const CrxSet_%s *s) { return s->len == 0; }\n\n", id, id);
}

// Collecte et émet uniquement les `Dict<K, V>` et `Set<T>` utilisés dans le programme.
static void emit_hash_collection_decls(const Codegen *cg) {
    HashColSpec specs[64];
    size_t count = 0;
    const Program *p = cg->program;

    for (size_t i = 0; i < p->type_count; i++) {
        const TypeDecl *td = p->types[i];
        for (size_t f = 0; f < td->field_count; f++) {
            register_hash_type(cg, td->fields[f].type, specs, &count, 64);
        }
        if (td->ctor != NULL) {
            for (size_t k = 0; k < td->ctor->param_count; k++) {
                register_hash_type(cg, td->ctor->params[k].type, specs, &count, 64);
            }
            collect_hash_in_stmt(cg, td->ctor->body, specs, &count, 64);
        }
        for (size_t m = 0; m < td->method_count; m++) {
            register_hash_type(cg, td->methods[m].op.return_type, specs, &count, 64);
            for (size_t k = 0; k < td->methods[m].op.param_count; k++) {
                register_hash_type(cg, td->methods[m].op.params[k].type, specs, &count, 64);
            }
            collect_hash_in_stmt(cg, td->methods[m].op.body, specs, &count, 64);
        }
    }
    for (size_t i = 0; i < p->op_count; i++) {
        const OpDecl *op = p->ops[i];
        register_hash_type(cg, op->return_type, specs, &count, 64);
        for (size_t k = 0; k < op->param_count; k++) {
            register_hash_type(cg, op->params[k].type, specs, &count, 64);
        }
        collect_hash_in_stmt(cg, op->body, specs, &count, 64);
    }

    if (count > 0) {
        fputs("// Tables de hachage monomorphisées (Dict<K, V> et Set<T>)\n", cg->out);
        for (size_t i = 0; i < count; i++) {
            if (specs[i].is_dict) {
                emit_one_dict(cg->out, &specs[i]);
            } else {
                emit_one_set(cg->out, &specs[i]);
            }
        }
    }
}

// Traduit tout un Program Crux en un fichier source C11 autonome.
bool codegen_emit_c(const Program *program, FILE *out) {
    Codegen cg;
    cg.program = program;
    cg.current_return_type = NULL;
    cg.in_main = false;
    cg.in_ctor = false;
    cg.out = out;
    cg.indent = 0;
    cg.tmp_counter = 0;
    cg.mem_depth = 0;
    cg.scope = NULL;

    fputs("// Code C11 généré automatiquement par le compilateur Crux\n", out);
    fputs("#define _POSIX_C_SOURCE 200809L\n", out);
    fputs("#include <errno.h>\n", out);
    fputs("#include <inttypes.h>\n", out);
    fputs("#include <limits.h>\n", out);
    fputs("#include <stdbool.h>\n", out);
    fputs("#include <stddef.h>\n", out);
    fputs("#include <stdint.h>\n", out);
    fputs("#include <stdio.h>\n", out);
    fputs("#include <stdlib.h>\n", out);
    fputs("#include <string.h>\n", out);
    fputs("#include <sys/wait.h>\n", out);
    fputs("#include <time.h>\n", out);
    fputs("#include <unistd.h>\n\n", out);

    emit_runtime_helpers(out);
    emit_optional_helpers(out);
    emit_enum_decls(out, program);
    emit_type_decls(&cg);
    emit_collection_decls(&cg);
    emit_string_and_os_helpers(out);
    emit_hash_collection_decls(&cg);

    // 1. Prototypes des constructeurs, méthodes et fonctions (hors main)
    for (size_t i = 0; i < program->type_count; i++) {
        const TypeDecl *td = program->types[i];
        fputs("static inline ", out);
        emit_ctor_signature(&cg, td);
        fputs(";\n", out);
        for (size_t m = 0; m < td->method_count; m++) {
            fputs("static inline ", out);
            emit_method_signature(&cg, td, &td->methods[m]);
            fputs(";\n", out);
        }
    }
    for (size_t i = 0; i < program->extend_count; i++) {
        const ExtendDecl *ext = program->extends[i];
        if (cg_is_struct_extend(&cg, ext)) {
            continue;
        }
        for (size_t m = 0; m < ext->method_count; m++) {
            fputs("static inline ", out);
            emit_extend_method_signature(&cg, ext, &ext->methods[m].op);
            fputs(";\n", out);
        }
    }
    for (size_t i = 0; i < program->op_count; i++) {
        if (!is_main_op(program->ops[i])) {
            if (program->ops[i]->is_extern) {
                fputs("extern ", out);
            } else {
                fputs("static inline ", out);
            }
            emit_op_signature(&cg, program->ops[i]);
            fputs(";\n", out);
        }
    }
    fputs("\n", out);

    // 1b. Définitions des constructeurs et méthodes de chaque `type`
    for (size_t i = 0; i < program->type_count; i++) {
        const TypeDecl *td = program->types[i];

        // Constructeur `crx_new_<Nom>`
        cg.current_return_type = NULL;
        cg.in_main = false;
        cg.in_ctor = true;
        cg.mem_depth = 0;
        fputs("static inline ", out);
        emit_ctor_signature(&cg, td);
        fputs(" {\n", out);
        cg.indent = 1;
        cg_push_scope(&cg);
        emit_indent(&cg);
        fprintf(out, "CrxType_%.*s _self_val = {0};\n", (int)td->name.length, td->name.start);
        emit_indent(&cg);
        fprintf(out, "CrxType_%.*s *self = &_self_val;\n", (int)td->name.length, td->name.start);
        emit_indent(&cg);
        fputs("(void)self;\n", out);
        const TypeDecl *chain[64];
        size_t depth = cg_collect_hierarchy(&cg, td, chain, 64);
        for (size_t c = 0; c < depth; c++) {
            for (size_t f = 0; f < chain[c]->field_count; f++) {
                if (!chain[c]->fields[f].is_static && chain[c]->fields[f].default_init != NULL) {
                    emit_indent(&cg);
                    fputs("self->", out);
                    emit_token(&cg, chain[c]->fields[f].name);
                    fputs(" = ", out);
                    emit_expr_for_type(&cg, chain[c]->fields[f].default_init, chain[c]->fields[f].type);
                    fputs(";\n", out);
                }
            }
        }
        if (td->ctor != NULL) {
            for (size_t s = 0; s < td->ctor->body->as.block.count; s++) {
                emit_stmt(&cg, td->ctor->body->as.block.stmts[s]);
            }
        }
        emit_indent(&cg);
        fputs("return _self_val;\n", out);
        cg_pop_scope(&cg);
        cg.indent = 0;
        cg.in_ctor = false;
        fputs("}\n\n", out);

        // Méthodes d'instance et méthodes `static`
        for (size_t m = 0; m < td->method_count; m++) {
            const MethodDecl *md = &td->methods[m];
            const OpDecl *op = &md->op;
            cg.current_return_type = op->return_type;
            cg.in_main = false;
            cg.in_ctor = false;
            cg.mem_depth = 0;
            fputs("static inline ", out);
            emit_method_signature(&cg, td, md);
            fputs(" {\n", out);
            cg.indent = 1;
            cg_push_scope(&cg);
            if (!md->is_static) {
                emit_indent(&cg);
                fputs("(void)self;\n", out);
            }
            for (size_t s = 0; s < op->body->as.block.count; s++) {
                emit_stmt(&cg, op->body->as.block.stmts[s]);
            }
            cg_pop_scope(&cg);
            cg.indent = 0;
            fputs("}\n\n", out);
        }
    }

    // 1c. Définitions des méthodes d'extension sur primitifs / String / enum
    for (size_t i = 0; i < program->extend_count; i++) {
        const ExtendDecl *ext = program->extends[i];
        if (cg_is_struct_extend(&cg, ext)) {
            continue;
        }
        for (size_t m = 0; m < ext->method_count; m++) {
            const OpDecl *op = &ext->methods[m].op;
            cg.current_return_type = op->return_type;
            cg.in_main = false;
            cg.in_ctor = false;
            cg.mem_depth = 0;
            fputs("static inline ", out);
            emit_extend_method_signature(&cg, ext, op);
            fputs(" {\n", out);
            cg.indent = 1;
            cg_push_scope(&cg);
            emit_indent(&cg);
            fputs("(void)self;\n", out);
            for (size_t s = 0; s < op->body->as.block.count; s++) {
                emit_stmt(&cg, op->body->as.block.stmts[s]);
            }
            cg_pop_scope(&cg);
            cg.indent = 0;
            fputs("}\n\n", out);
        }
    }

    // 2. Définitions complètes de chaque fonction `op` (hors `extern "C"`)
    for (size_t i = 0; i < program->op_count; i++) {
        const OpDecl *op = program->ops[i];
        if (op->is_extern || op->body == NULL) {
            continue;
        }
        cg.current_return_type = op->return_type;
        cg.in_main = is_main_op(op);
        cg.mem_depth = 0;
        if (!cg.in_main) {
            fputs("static inline ", out);
        }
        emit_op_signature(&cg, op);
        fputs(" {\n", out);

        cg.indent = 1;
        cg_push_scope(&cg);

        if (cg.in_main) {
            emit_indent(&cg);
            fputs("(void)_crx_active_arena;\n", out);
            if (op->param_count == 1) {
                // Construit la vraie `List<String> args` à partir de `argc`/`argv`
                emit_indent(&cg);
                fputs("CrxList_String ", out);
                emit_token(&cg, op->params[0].name);
                fputs(" = crx_list_String_new();\n", out);
                emit_indent(&cg);
                fputs("for (int _crx_argi = 0; _crx_argi < argc; _crx_argi++) {\n", out);
                emit_indent(&cg);
                fputs("    crx_list_String_push(&", out);
                emit_token(&cg, op->params[0].name);
                fputs(", crx_str_lit(argv[_crx_argi], (uint64_t)strlen(argv[_crx_argi])));\n", out);
                emit_indent(&cg);
                fputs("}\n", out);
                emit_indent(&cg);
                fputs("(void)", out);
                emit_token(&cg, op->params[0].name);
                fputs(";\n", out);
            } else {
                emit_indent(&cg);
                fputs("(void)argc;\n", out);
                emit_indent(&cg);
                fputs("(void)argv;\n", out);
            }
            // Initialisation des attributs `static` de tous les `type`
            for (size_t t = 0; t < program->type_count; t++) {
                const TypeDecl *td = program->types[t];
                for (size_t f = 0; f < td->field_count; f++) {
                    if (td->fields[f].is_static && td->fields[f].default_init != NULL) {
                        emit_indent(&cg);
                        fprintf(out, "crx_static_%.*s_%.*s = ",
                                (int)td->name.length, td->name.start,
                                (int)td->fields[f].name.length, td->fields[f].name.start);
                        emit_expr_for_type(&cg, td->fields[f].default_init, td->fields[f].type);
                        fputs(";\n", out);
                    }
                }
            }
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
