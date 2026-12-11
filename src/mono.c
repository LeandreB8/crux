#include "mono.h"
#include "diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *filename;
    Arena *arena;
    TypeDecl **gen_types;
    size_t gen_type_count;
    OpDecl **gen_ops;
    size_t gen_op_count;
    TypeDecl **inst_types;
    size_t inst_type_count;
    size_t inst_type_cap;
    OpDecl **inst_ops;
    size_t inst_op_count;
    size_t inst_op_cap;
    bool had_error;
} MonoState;

// Compares two token slices for exact equality.
static bool tok_eq(Token a, Token b) {
    return a.length == b.length && memcmp(a.start, b.start, a.length) == 0;
}

// Compares a token slice against a NUL-terminated C string.
static bool tok_eq_cstr(Token t, const char *s) {
    size_t slen = strlen(s);
    return t.length == slen && memcmp(t.start, s, slen) == 0;
}

// Creates a synthetic identifier token stored inside `arena`.
static Token make_ident_token(Arena *arena, const char *name, int line, int col) {
    size_t len = strlen(name);
    char *copy = (char *)arena_alloc(arena, len + 1);
    memcpy(copy, name, len + 1);
    Token tok;
    tok.kind = TOKEN_IDENT;
    tok.start = copy;
    tok.length = len;
    tok.line = line;
    tok.col = col;
    return tok;
}

// Appends a C string safely into a fixed-size mangling buffer.
static void mangle_append(char *buf, size_t cap, size_t *pos, const char *s, size_t len) {
    if (*pos + len >= cap) {
        if (*pos < cap - 1) {
            size_t avail = cap - 1 - *pos;
            memcpy(buf + *pos, s, avail);
            *pos += avail;
        }
    } else {
        memcpy(buf + *pos, s, len);
        *pos += len;
    }
    buf[*pos] = '\0';
}

// Appends a deterministic mangled representation of `t` into `buf`.
static void mangle_type_expr(const TypeExpr *t, char *buf, size_t cap, size_t *pos) {
    if (t == NULL) {
        mangle_append(buf, cap, pos, "unknown", 7);
        return;
    }
    switch (t->kind) {
        case TYPE_SIMPLE:
            mangle_append(buf, cap, pos, t->as.simple.name.start, t->as.simple.name.length);
            break;
        case TYPE_POINTER:
            mangle_append(buf, cap, pos, "ptr_", 4);
            mangle_type_expr(t->as.modifier.inner, buf, cap, pos);
            break;
        case TYPE_OPTIONAL:
            mangle_append(buf, cap, pos, "opt_", 4);
            mangle_type_expr(t->as.modifier.inner, buf, cap, pos);
            break;
        case TYPE_FALLIBLE:
            mangle_append(buf, cap, pos, "err_", 4);
            mangle_type_expr(t->as.modifier.inner, buf, cap, pos);
            break;
        case TYPE_GENERIC:
            mangle_append(buf, cap, pos, t->as.generic.name.start, t->as.generic.name.length);
            for (size_t i = 0; i < t->as.generic.arg_count; i++) {
                mangle_append(buf, cap, pos, "__", 2);
                mangle_type_expr(t->as.generic.type_args[i], buf, cap, pos);
            }
            break;
        case TYPE_FUNC:
            mangle_append(buf, cap, pos, "fn_", 3);
            mangle_type_expr(t->as.func.return_type, buf, cap, pos);
            for (size_t i = 0; i < t->as.func.param_count; i++) {
                mangle_append(buf, cap, pos, "_", 1);
                mangle_type_expr(t->as.func.param_types[i], buf, cap, pos);
            }
            break;
    }
}

// Builds a mangled name such as `Box__i32` or `Pair__String__i32`.
static void build_mangled_name(Token base, TypeExpr *const *args, size_t arg_count,
                               char *buf, size_t cap) {
    size_t pos = 0;
    buf[0] = '\0';
    mangle_append(buf, cap, &pos, base.start, base.length);
    for (size_t i = 0; i < arg_count; i++) {
        mangle_append(buf, cap, &pos, "__", 2);
        mangle_type_expr(args[i], buf, cap, &pos);
    }
}

// Looks up a generic TypeDecl template by name.
static TypeDecl *find_gen_type(MonoState *m, Token name) {
    for (size_t i = 0; i < m->gen_type_count; i++) {
        if (tok_eq(m->gen_types[i]->name, name)) {
            return m->gen_types[i];
        }
    }
    return NULL;
}

// Looks up a generic OpDecl template by name.
static OpDecl *find_gen_op(MonoState *m, Token name) {
    for (size_t i = 0; i < m->gen_op_count; i++) {
        if (tok_eq(m->gen_ops[i]->name, name)) {
            return m->gen_ops[i];
        }
    }
    return NULL;
}

// Checks whether a concrete type with `mangled` name already exists.
static bool has_inst_type(MonoState *m, const char *mangled) {
    for (size_t i = 0; i < m->inst_type_count; i++) {
        if (tok_eq_cstr(m->inst_types[i]->name, mangled)) {
            return true;
        }
    }
    return false;
}

// Checks whether a concrete op with `mangled` name already exists.
static bool has_inst_op(MonoState *m, const char *mangled) {
    for (size_t i = 0; i < m->inst_op_count; i++) {
        if (tok_eq_cstr(m->inst_ops[i]->name, mangled)) {
            return true;
        }
    }
    return false;
}

// =========================================================================
// Deep AST cloning with type parameter substitution (`T` -> concrete TypeExpr)
// =========================================================================

static TypeExpr *clone_type_expr(Arena *arena, const TypeExpr *t,
                                 const Token *tparams, TypeExpr *const *targs, size_t tcount);
static Expr *clone_expr(Arena *arena, const Expr *e,
                        const Token *tparams, TypeExpr *const *targs, size_t tcount);
static Stmt *clone_stmt(Arena *arena, const Stmt *s,
                        const Token *tparams, TypeExpr *const *targs, size_t tcount);

// Deep-clones a TypeExpr, substituting any matching type parameter with its concrete arg.
static TypeExpr *clone_type_expr(Arena *arena, const TypeExpr *t,
                                 const Token *tparams, TypeExpr *const *targs, size_t tcount) {
    if (t == NULL) {
        return NULL;
    }
    if (t->kind == TYPE_SIMPLE) {
        for (size_t i = 0; i < tcount; i++) {
            if (tok_eq(t->as.simple.name, tparams[i])) {
                return clone_type_expr(arena, targs[i], NULL, NULL, 0);
            }
        }
        TypeExpr *copy = (TypeExpr *)arena_alloc(arena, sizeof(TypeExpr));
        *copy = *t;
        return copy;
    }

    TypeExpr *copy = (TypeExpr *)arena_alloc(arena, sizeof(TypeExpr));
    *copy = *t;
    if (t->kind == TYPE_POINTER || t->kind == TYPE_OPTIONAL || t->kind == TYPE_FALLIBLE) {
        copy->as.modifier.inner = clone_type_expr(arena, t->as.modifier.inner, tparams, targs, tcount);
    } else if (t->kind == TYPE_GENERIC) {
        size_t n = t->as.generic.arg_count;
        if (n > 0) {
            copy->as.generic.type_args = (TypeExpr **)arena_alloc(arena, n * sizeof(TypeExpr *));
            for (size_t i = 0; i < n; i++) {
                copy->as.generic.type_args[i] = clone_type_expr(arena, t->as.generic.type_args[i],
                                                           tparams, targs, tcount);
            }
        }
    } else if (t->kind == TYPE_FUNC) {
        copy->as.func.return_type = clone_type_expr(arena, t->as.func.return_type, tparams, targs, tcount);
        size_t n = t->as.func.param_count;
        if (n > 0) {
            copy->as.func.param_types = (TypeExpr **)arena_alloc(arena, n * sizeof(TypeExpr *));
            for (size_t i = 0; i < n; i++) {
                copy->as.func.param_types[i] = clone_type_expr(arena, t->as.func.param_types[i],
                                                               tparams, targs, tcount);
            }
        }
    }
    return copy;
}

// Deep-clones an Expr node and substitutes type parameters in embedded TypeExprs.
static Expr *clone_expr(Arena *arena, const Expr *e,
                        const Token *tparams, TypeExpr *const *targs, size_t tcount) {
    if (e == NULL) {
        return NULL;
    }
    Expr *copy = (Expr *)arena_alloc(arena, sizeof(Expr));
    *copy = *e;
    copy->resolved_type = NULL;

    switch (e->kind) {
        case EXPR_INT:
        case EXPR_FLOAT:
        case EXPR_STRING:
        case EXPR_CHAR:
        case EXPR_BOOL:
        case EXPR_NONE:
        case EXPR_SELF:
        case EXPR_IDENT:
            break;
        case EXPR_UNARY:
            copy->as.unary.operand = clone_expr(arena, e->as.unary.operand, tparams, targs, tcount);
            break;
        case EXPR_BINARY:
            copy->as.binary.left = clone_expr(arena, e->as.binary.left, tparams, targs, tcount);
            copy->as.binary.right = clone_expr(arena, e->as.binary.right, tparams, targs, tcount);
            break;
        case EXPR_CALL:
            copy->as.call.callee = clone_expr(arena, e->as.call.callee, tparams, targs, tcount);
            if (e->as.call.type_arg_count > 0) {
                size_t n = e->as.call.type_arg_count;
                copy->as.call.type_args = (TypeExpr **)arena_alloc(arena, n * sizeof(TypeExpr *));
                for (size_t i = 0; i < n; i++) {
                    copy->as.call.type_args[i] = clone_type_expr(arena, e->as.call.type_args[i],
                                                                 tparams, targs, tcount);
                }
            }
            if (e->as.call.arg_count > 0) {
                size_t n = e->as.call.arg_count;
                copy->as.call.args = (Expr **)arena_alloc(arena, n * sizeof(Expr *));
                for (size_t i = 0; i < n; i++) {
                    copy->as.call.args[i] = clone_expr(arena, e->as.call.args[i], tparams, targs, tcount);
                }
            }
            break;
        case EXPR_CAST:
            copy->as.cast.target_type = clone_type_expr(arena, e->as.cast.target_type, tparams, targs, tcount);
            copy->as.cast.expr = clone_expr(arena, e->as.cast.expr, tparams, targs, tcount);
            break;
        case EXPR_OR_ELSE:
            copy->as.or_else.optional_expr = clone_expr(arena, e->as.or_else.optional_expr, tparams, targs, tcount);
            copy->as.or_else.fallback_expr = clone_expr(arena, e->as.or_else.fallback_expr, tparams, targs, tcount);
            break;
        case EXPR_CATCH:
            copy->as.catch_expr.fallible_expr = clone_expr(arena, e->as.catch_expr.fallible_expr, tparams, targs, tcount);
            copy->as.catch_expr.handler = clone_stmt(arena, e->as.catch_expr.handler, tparams, targs, tcount);
            break;
        case EXPR_MEMBER:
            copy->as.member.object = clone_expr(arena, e->as.member.object, tparams, targs, tcount);
            break;
        case EXPR_INDEX:
            copy->as.index_expr.target = clone_expr(arena, e->as.index_expr.target, tparams, targs, tcount);
            copy->as.index_expr.index = clone_expr(arena, e->as.index_expr.index, tparams, targs, tcount);
            break;
        case EXPR_GENERIC_NEW:
            copy->as.generic_new.type = clone_type_expr(arena, e->as.generic_new.type, tparams, targs, tcount);
            break;
        case EXPR_INTERP:
            if (e->as.interp.part_count > 0) {
                size_t n = e->as.interp.part_count;
                copy->as.interp.parts = (Expr **)arena_alloc(arena, n * sizeof(Expr *));
                for (size_t i = 0; i < n; i++) {
                    copy->as.interp.parts[i] = clone_expr(arena, e->as.interp.parts[i], tparams, targs, tcount);
                }
            }
            break;
        case EXPR_LAMBDA:
            copy->as.lambda.return_type = clone_type_expr(arena, e->as.lambda.return_type, tparams, targs, tcount);
            if (e->as.lambda.param_count > 0) {
                size_t n = e->as.lambda.param_count;
                copy->as.lambda.params = (Param *)arena_alloc(arena, n * sizeof(Param));
                for (size_t i = 0; i < n; i++) {
                    copy->as.lambda.params[i] = e->as.lambda.params[i];
                    copy->as.lambda.params[i].type = clone_type_expr(arena, e->as.lambda.params[i].type,
                                                                     tparams, targs, tcount);
                    copy->as.lambda.params[i].default_value = clone_expr(arena, e->as.lambda.params[i].default_value,
                                                                         tparams, targs, tcount);
                }
            }
            copy->as.lambda.body = clone_stmt(arena, e->as.lambda.body, tparams, targs, tcount);
            break;
    }
    return copy;
}

// Deep-clones a Stmt node and substitutes type parameters in all nested types.
static Stmt *clone_stmt(Arena *arena, const Stmt *s,
                        const Token *tparams, TypeExpr *const *targs, size_t tcount) {
    if (s == NULL) {
        return NULL;
    }
    Stmt *copy = (Stmt *)arena_alloc(arena, sizeof(Stmt));
    *copy = *s;

    switch (s->kind) {
        case STMT_BLOCK:
        case STMT_MEM:
            if (s->as.block.count > 0) {
                size_t n = s->as.block.count;
                copy->as.block.stmts = (Stmt **)arena_alloc(arena, n * sizeof(Stmt *));
                for (size_t i = 0; i < n; i++) {
                    copy->as.block.stmts[i] = clone_stmt(arena, s->as.block.stmts[i], tparams, targs, tcount);
                }
            }
            break;
        case STMT_VAR_DECL:
            copy->as.var_decl.type = clone_type_expr(arena, s->as.var_decl.type, tparams, targs, tcount);
            copy->as.var_decl.init = clone_expr(arena, s->as.var_decl.init, tparams, targs, tcount);
            break;
        case STMT_ASSIGN:
            copy->as.assign.target = clone_expr(arena, s->as.assign.target, tparams, targs, tcount);
            copy->as.assign.value = clone_expr(arena, s->as.assign.value, tparams, targs, tcount);
            break;
        case STMT_IF:
            copy->as.if_stmt.condition = clone_expr(arena, s->as.if_stmt.condition, tparams, targs, tcount);
            copy->as.if_stmt.then_branch = clone_stmt(arena, s->as.if_stmt.then_branch, tparams, targs, tcount);
            copy->as.if_stmt.else_branch = clone_stmt(arena, s->as.if_stmt.else_branch, tparams, targs, tcount);
            break;
        case STMT_SWITCH:
            copy->as.switch_stmt.subject = clone_expr(arena, s->as.switch_stmt.subject, tparams, targs, tcount);
            if (s->as.switch_stmt.case_count > 0) {
                size_t n = s->as.switch_stmt.case_count;
                copy->as.switch_stmt.cases = (SwitchCase *)arena_alloc(arena, n * sizeof(SwitchCase));
                for (size_t i = 0; i < n; i++) {
                    copy->as.switch_stmt.cases[i] = s->as.switch_stmt.cases[i];
                    copy->as.switch_stmt.cases[i].value = clone_expr(arena, s->as.switch_stmt.cases[i].value,
                                                                     tparams, targs, tcount);
                    copy->as.switch_stmt.cases[i].body = clone_stmt(arena, s->as.switch_stmt.cases[i].body,
                                                                    tparams, targs, tcount);
                }
            }
            copy->as.switch_stmt.default_body = clone_stmt(arena, s->as.switch_stmt.default_body, tparams, targs, tcount);
            break;
        case STMT_FOR_RANGE:
            copy->as.for_range.var_type = clone_type_expr(arena, s->as.for_range.var_type, tparams, targs, tcount);
            copy->as.for_range.start = clone_expr(arena, s->as.for_range.start, tparams, targs, tcount);
            copy->as.for_range.end = clone_expr(arena, s->as.for_range.end, tparams, targs, tcount);
            copy->as.for_range.body = clone_stmt(arena, s->as.for_range.body, tparams, targs, tcount);
            break;
        case STMT_FOR_IN:
            copy->as.for_in.var_type = clone_type_expr(arena, s->as.for_in.var_type, tparams, targs, tcount);
            copy->as.for_in.iterable = clone_expr(arena, s->as.for_in.iterable, tparams, targs, tcount);
            copy->as.for_in.body = clone_stmt(arena, s->as.for_in.body, tparams, targs, tcount);
            break;
        case STMT_FOR_COND:
            copy->as.for_cond.condition = clone_expr(arena, s->as.for_cond.condition, tparams, targs, tcount);
            copy->as.for_cond.body = clone_stmt(arena, s->as.for_cond.body, tparams, targs, tcount);
            break;
        case STMT_FOR_INF:
            copy->as.for_inf.body = clone_stmt(arena, s->as.for_inf.body, tparams, targs, tcount);
            break;
        case STMT_RETURN:
            copy->as.return_stmt.value = clone_expr(arena, s->as.return_stmt.value, tparams, targs, tcount);
            break;
        case STMT_BREAK:
        case STMT_CONTINUE:
            break;
        case STMT_EXPR:
            copy->as.expr_stmt.expr = clone_expr(arena, s->as.expr_stmt.expr, tparams, targs, tcount);
            break;
    }
    return copy;
}

// Deep-clones a parameter list with type parameter substitution.
static Param *clone_params(Arena *arena, const Param *params, size_t count,
                           const Token *tparams, TypeExpr *const *targs, size_t tcount) {
    if (count == 0) {
        return NULL;
    }
    Param *copy = (Param *)arena_alloc(arena, count * sizeof(Param));
    for (size_t i = 0; i < count; i++) {
        copy[i] = params[i];
        copy[i].type = clone_type_expr(arena, params[i].type, tparams, targs, tcount);
        copy[i].default_value = clone_expr(arena, params[i].default_value, tparams, targs, tcount);
    }
    return copy;
}

// Instantiates a concrete TypeDecl from a generic template if not already created.
static Token instantiate_type(MonoState *m, TypeDecl *tpl,
                              TypeExpr *const *targs, size_t tcount,
                              int line, int col) {
    char mangled[256];
    build_mangled_name(tpl->name, targs, tcount, mangled, sizeof(mangled));
    Token tok = make_ident_token(m->arena, mangled, line, col);
    if (has_inst_type(m, mangled)) {
        return tok;
    }

    TypeDecl *inst = (TypeDecl *)arena_alloc(m->arena, sizeof(TypeDecl));
    *inst = *tpl;
    inst->name = tok;
    inst->type_params = NULL;
    inst->type_param_count = 0;

    if (tpl->field_count > 0) {
        inst->fields = (FieldDecl *)arena_alloc(m->arena, tpl->field_count * sizeof(FieldDecl));
        for (size_t i = 0; i < tpl->field_count; i++) {
            inst->fields[i] = tpl->fields[i];
            inst->fields[i].type = clone_type_expr(m->arena, tpl->fields[i].type,
                                                   tpl->type_params, targs, tcount);
            inst->fields[i].default_init = clone_expr(m->arena, tpl->fields[i].default_init,
                                                      tpl->type_params, targs, tcount);
        }
    }
    if (tpl->ctor != NULL) {
        inst->ctor = (CtorDecl *)arena_alloc(m->arena, sizeof(CtorDecl));
        *inst->ctor = *tpl->ctor;
        inst->ctor->params = clone_params(m->arena, tpl->ctor->params, tpl->ctor->param_count,
                                          tpl->type_params, targs, tcount);
        inst->ctor->body = clone_stmt(m->arena, tpl->ctor->body,
                                      tpl->type_params, targs, tcount);
    }
    if (tpl->method_count > 0) {
        inst->methods = (MethodDecl *)arena_alloc(m->arena, tpl->method_count * sizeof(MethodDecl));
        for (size_t i = 0; i < tpl->method_count; i++) {
            inst->methods[i] = tpl->methods[i];
            inst->methods[i].op.type_params = NULL;
            inst->methods[i].op.type_param_count = 0;
            inst->methods[i].op.return_type = clone_type_expr(m->arena, tpl->methods[i].op.return_type,
                                                              tpl->type_params, targs, tcount);
            inst->methods[i].op.params = clone_params(m->arena, tpl->methods[i].op.params,
                                                      tpl->methods[i].op.param_count,
                                                      tpl->type_params, targs, tcount);
            inst->methods[i].op.body = clone_stmt(m->arena, tpl->methods[i].op.body,
                                                  tpl->type_params, targs, tcount);
        }
    }

    if (m->inst_type_count == m->inst_type_cap) {
        m->inst_type_cap = (m->inst_type_cap == 0) ? 8 : m->inst_type_cap * 2;
        m->inst_types = (TypeDecl **)realloc(m->inst_types, m->inst_type_cap * sizeof(TypeDecl *));
    }
    m->inst_types[m->inst_type_count++] = inst;
    return tok;
}

// Instantiates a concrete OpDecl from a generic function template if not already created.
static Token instantiate_op(MonoState *m, OpDecl *tpl,
                            TypeExpr *const *targs, size_t tcount,
                            int line, int col) {
    char mangled[256];
    build_mangled_name(tpl->name, targs, tcount, mangled, sizeof(mangled));
    Token tok = make_ident_token(m->arena, mangled, line, col);
    if (has_inst_op(m, mangled)) {
        return tok;
    }

    OpDecl *inst = (OpDecl *)arena_alloc(m->arena, sizeof(OpDecl));
    *inst = *tpl;
    inst->name = tok;
    inst->type_params = NULL;
    inst->type_param_count = 0;
    inst->return_type = clone_type_expr(m->arena, tpl->return_type,
                                        tpl->type_params, targs, tcount);
    inst->params = clone_params(m->arena, tpl->params, tpl->param_count,
                                tpl->type_params, targs, tcount);
    inst->body = clone_stmt(m->arena, tpl->body,
                            tpl->type_params, targs, tcount);

    if (m->inst_op_count == m->inst_op_cap) {
        m->inst_op_cap = (m->inst_op_cap == 0) ? 8 : m->inst_op_cap * 2;
        m->inst_ops = (OpDecl **)realloc(m->inst_ops, m->inst_op_cap * sizeof(OpDecl *));
    }
    m->inst_ops[m->inst_op_count++] = inst;
    return tok;
}

// =========================================================================
// AST rewriting pass: instantiate generics on demand and rewrite references
// =========================================================================

static void mono_walk_type(MonoState *m, TypeExpr *t);
static void mono_walk_expr(MonoState *m, Expr *e);
static void mono_walk_stmt(MonoState *m, Stmt *s);

// Rewrites user generic TypeExprs (e.g. `Box<i32>`) into concrete TYPE_SIMPLE (`Box__i32`).
static void mono_walk_type(MonoState *m, TypeExpr *t) {
    if (t == NULL) {
        return;
    }
    if (t->kind == TYPE_POINTER || t->kind == TYPE_OPTIONAL || t->kind == TYPE_FALLIBLE) {
        mono_walk_type(m, t->as.modifier.inner);
        return;
    }
    if (t->kind == TYPE_FUNC) {
        mono_walk_type(m, t->as.func.return_type);
        for (size_t i = 0; i < t->as.func.param_count; i++) {
            mono_walk_type(m, t->as.func.param_types[i]);
        }
        return;
    }
    if (t->kind != TYPE_GENERIC) {
        return;
    }
    for (size_t i = 0; i < t->as.generic.arg_count; i++) {
        mono_walk_type(m, t->as.generic.type_args[i]);
    }
    TypeDecl *tpl = find_gen_type(m, t->as.generic.name);
    if (tpl == NULL) {
        // Built-in generic collection (List, Dict, Set, Stack, Queue) or unknown type (handled by sema).
        return;
    }
    if (t->as.generic.arg_count != tpl->type_param_count) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "generic type '%.*s' expects %zu type argument(s), got %zu",
                 (int)tpl->name.length, tpl->name.start,
                 tpl->type_param_count, t->as.generic.arg_count);
        diag_report(DIAG_ERROR, m->filename, t->line, t->col,
                    (int)t->as.generic.name.length, msg, NULL);
        m->had_error = true;
        return;
    }
    Token mangled_tok = instantiate_type(m, tpl, t->as.generic.type_args, t->as.generic.arg_count,
                                         t->line, t->col);
    t->kind = TYPE_SIMPLE;
    t->as.simple.name = mangled_tok;
}

// Rewrites generic calls/constructors and nested types inside an expression.
static void mono_walk_expr(MonoState *m, Expr *e) {
    if (e == NULL) {
        return;
    }
    switch (e->kind) {
        case EXPR_INT:
        case EXPR_FLOAT:
        case EXPR_STRING:
        case EXPR_CHAR:
        case EXPR_BOOL:
        case EXPR_NONE:
        case EXPR_SELF:
        case EXPR_IDENT:
            break;
        case EXPR_UNARY:
            mono_walk_expr(m, e->as.unary.operand);
            break;
        case EXPR_BINARY:
            mono_walk_expr(m, e->as.binary.left);
            mono_walk_expr(m, e->as.binary.right);
            break;
        case EXPR_CALL:
            for (size_t i = 0; i < e->as.call.type_arg_count; i++) {
                mono_walk_type(m, e->as.call.type_args[i]);
            }
            for (size_t i = 0; i < e->as.call.arg_count; i++) {
                mono_walk_expr(m, e->as.call.args[i]);
            }
            if (e->as.call.type_arg_count > 0 &&
                e->as.call.callee != NULL &&
                e->as.call.callee->kind == EXPR_IDENT) {
                Token cname = e->as.call.callee->as.literal.token;
                TypeDecl *gt = find_gen_type(m, cname);
                OpDecl *go = find_gen_op(m, cname);
                if (gt != NULL) {
                    if (e->as.call.type_arg_count != gt->type_param_count) {
                        char msg[256];
                        snprintf(msg, sizeof(msg),
                                 "generic type '%.*s' expects %zu type argument(s), got %zu",
                                 (int)cname.length, cname.start,
                                 gt->type_param_count, e->as.call.type_arg_count);
                        diag_report(DIAG_ERROR, m->filename, cname.line, cname.col,
                                    (int)cname.length, msg, NULL);
                        m->had_error = true;
                    } else {
                        e->as.call.callee->as.literal.token =
                            instantiate_type(m, gt, e->as.call.type_args,
                                             e->as.call.type_arg_count, cname.line, cname.col);
                    }
                    e->as.call.type_args = NULL;
                    e->as.call.type_arg_count = 0;
                } else if (go != NULL) {
                    if (e->as.call.type_arg_count != go->type_param_count) {
                        char msg[256];
                        snprintf(msg, sizeof(msg),
                                 "generic function '%.*s' expects %zu type argument(s), got %zu",
                                 (int)cname.length, cname.start,
                                 go->type_param_count, e->as.call.type_arg_count);
                        diag_report(DIAG_ERROR, m->filename, cname.line, cname.col,
                                    (int)cname.length, msg, NULL);
                        m->had_error = true;
                    } else {
                        e->as.call.callee->as.literal.token =
                            instantiate_op(m, go, e->as.call.type_args,
                                           e->as.call.type_arg_count, cname.line, cname.col);
                    }
                    e->as.call.type_args = NULL;
                    e->as.call.type_arg_count = 0;
                } else {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             "'%.*s' is not a generic type or function",
                             (int)cname.length, cname.start);
                    diag_report(DIAG_ERROR, m->filename, cname.line, cname.col,
                                (int)cname.length, msg, NULL);
                    m->had_error = true;
                    e->as.call.type_args = NULL;
                    e->as.call.type_arg_count = 0;
                }
            } else {
                mono_walk_expr(m, e->as.call.callee);
            }
            break;
        case EXPR_CAST:
            mono_walk_type(m, e->as.cast.target_type);
            mono_walk_expr(m, e->as.cast.expr);
            break;
        case EXPR_OR_ELSE:
            mono_walk_expr(m, e->as.or_else.optional_expr);
            mono_walk_expr(m, e->as.or_else.fallback_expr);
            break;
        case EXPR_CATCH:
            mono_walk_expr(m, e->as.catch_expr.fallible_expr);
            mono_walk_stmt(m, e->as.catch_expr.handler);
            break;
        case EXPR_MEMBER:
            mono_walk_expr(m, e->as.member.object);
            break;
        case EXPR_INDEX:
            mono_walk_expr(m, e->as.index_expr.target);
            mono_walk_expr(m, e->as.index_expr.index);
            break;
        case EXPR_GENERIC_NEW:
            mono_walk_type(m, e->as.generic_new.type);
            break;
        case EXPR_INTERP:
            for (size_t i = 0; i < e->as.interp.part_count; i++) {
                mono_walk_expr(m, e->as.interp.parts[i]);
            }
            break;
        case EXPR_LAMBDA:
            mono_walk_type(m, e->as.lambda.return_type);
            for (size_t i = 0; i < e->as.lambda.param_count; i++) {
                mono_walk_type(m, e->as.lambda.params[i].type);
                mono_walk_expr(m, e->as.lambda.params[i].default_value);
            }
            mono_walk_stmt(m, e->as.lambda.body);
            break;
    }
}

// Rewrites all types and expressions inside a statement.
static void mono_walk_stmt(MonoState *m, Stmt *s) {
    if (s == NULL) {
        return;
    }
    switch (s->kind) {
        case STMT_BLOCK:
        case STMT_MEM:
            for (size_t i = 0; i < s->as.block.count; i++) {
                mono_walk_stmt(m, s->as.block.stmts[i]);
            }
            break;
        case STMT_VAR_DECL:
            mono_walk_type(m, s->as.var_decl.type);
            mono_walk_expr(m, s->as.var_decl.init);
            break;
        case STMT_ASSIGN:
            mono_walk_expr(m, s->as.assign.target);
            mono_walk_expr(m, s->as.assign.value);
            break;
        case STMT_IF:
            mono_walk_expr(m, s->as.if_stmt.condition);
            mono_walk_stmt(m, s->as.if_stmt.then_branch);
            mono_walk_stmt(m, s->as.if_stmt.else_branch);
            break;
        case STMT_SWITCH:
            mono_walk_expr(m, s->as.switch_stmt.subject);
            for (size_t i = 0; i < s->as.switch_stmt.case_count; i++) {
                mono_walk_expr(m, s->as.switch_stmt.cases[i].value);
                mono_walk_stmt(m, s->as.switch_stmt.cases[i].body);
            }
            mono_walk_stmt(m, s->as.switch_stmt.default_body);
            break;
        case STMT_FOR_RANGE:
            mono_walk_type(m, s->as.for_range.var_type);
            mono_walk_expr(m, s->as.for_range.start);
            mono_walk_expr(m, s->as.for_range.end);
            mono_walk_stmt(m, s->as.for_range.body);
            break;
        case STMT_FOR_IN:
            mono_walk_type(m, s->as.for_in.var_type);
            mono_walk_expr(m, s->as.for_in.iterable);
            mono_walk_stmt(m, s->as.for_in.body);
            break;
        case STMT_FOR_COND:
            mono_walk_expr(m, s->as.for_cond.condition);
            mono_walk_stmt(m, s->as.for_cond.body);
            break;
        case STMT_FOR_INF:
            mono_walk_stmt(m, s->as.for_inf.body);
            break;
        case STMT_RETURN:
            mono_walk_expr(m, s->as.return_stmt.value);
            break;
        case STMT_BREAK:
        case STMT_CONTINUE:
            break;
        case STMT_EXPR:
            mono_walk_expr(m, s->as.expr_stmt.expr);
            break;
    }
}

// Walks a parameter list and rewrites any generic types or default values.
static void mono_walk_params(MonoState *m, Param *params, size_t count) {
    for (size_t i = 0; i < count; i++) {
        mono_walk_type(m, params[i].type);
        mono_walk_expr(m, params[i].default_value);
    }
}

// Walks a concrete OpDecl and rewrites any generic references inside it.
static void mono_walk_op(MonoState *m, OpDecl *op) {
    mono_walk_type(m, op->return_type);
    mono_walk_params(m, op->params, op->param_count);
    mono_walk_stmt(m, op->body);
}

// Walks a concrete TypeDecl and rewrites any generic references inside it.
static void mono_walk_type_decl(MonoState *m, TypeDecl *td) {
    for (size_t i = 0; i < td->field_count; i++) {
        mono_walk_type(m, td->fields[i].type);
        mono_walk_expr(m, td->fields[i].default_init);
    }
    if (td->ctor != NULL) {
        mono_walk_params(m, td->ctor->params, td->ctor->param_count);
        mono_walk_stmt(m, td->ctor->body);
    }
    for (size_t i = 0; i < td->method_count; i++) {
        mono_walk_op(m, &td->methods[i].op);
    }
}

// Monomorphizes all user-defined generic types and functions in `program`.
bool mono_program(const char *filename, Program *program, Arena *arena) {
    if (program == NULL) {
        return true;
    }

    MonoState m;
    memset(&m, 0, sizeof(m));
    m.filename = filename;
    m.arena = arena;

    // Partition types into generic templates vs concrete declarations.
    if (program->type_count > 0) {
        m.gen_types = (TypeDecl **)malloc(program->type_count * sizeof(TypeDecl *));
        m.inst_type_cap = program->type_count;
        m.inst_types = (TypeDecl **)malloc(m.inst_type_cap * sizeof(TypeDecl *));
        for (size_t i = 0; i < program->type_count; i++) {
            TypeDecl *td = program->types[i];
            if (td->type_param_count > 0) {
                m.gen_types[m.gen_type_count++] = td;
            } else {
                m.inst_types[m.inst_type_count++] = td;
            }
        }
    }

    // Partition ops into generic templates vs concrete declarations.
    if (program->op_count > 0) {
        m.gen_ops = (OpDecl **)malloc(program->op_count * sizeof(OpDecl *));
        m.inst_op_cap = program->op_count;
        m.inst_ops = (OpDecl **)malloc(m.inst_op_cap * sizeof(OpDecl *));
        for (size_t i = 0; i < program->op_count; i++) {
            OpDecl *op = program->ops[i];
            if (op->type_param_count > 0) {
                m.gen_ops[m.gen_op_count++] = op;
            } else {
                m.inst_ops[m.inst_op_count++] = op;
            }
        }
    }

    // Walk extend declarations once.
    for (size_t i = 0; i < program->extend_count; i++) {
        mono_walk_type(&m, program->extends[i]->target_type);
        for (size_t j = 0; j < program->extends[i]->method_count; j++) {
            mono_walk_op(&m, &program->extends[i]->methods[j].op);
        }
    }

    // Fixed-point worklist: keep walking newly instantiated types and ops
    // until no new generic instantiations are discovered.
    size_t type_cursor = 0;
    size_t op_cursor = 0;
    while (type_cursor < m.inst_type_count || op_cursor < m.inst_op_count) {
        while (type_cursor < m.inst_type_count) {
            mono_walk_type_decl(&m, m.inst_types[type_cursor++]);
        }
        while (op_cursor < m.inst_op_count) {
            mono_walk_op(&m, m.inst_ops[op_cursor++]);
        }
    }

    // Replace program's type and op lists with the concrete monomorphized sets.
    program->type_count = m.inst_type_count;
    if (m.inst_type_count > 0) {
        program->types = (TypeDecl **)arena_alloc(arena, m.inst_type_count * sizeof(TypeDecl *));
        memcpy(program->types, m.inst_types, m.inst_type_count * sizeof(TypeDecl *));
    } else {
        program->types = NULL;
    }

    program->op_count = m.inst_op_count;
    if (m.inst_op_count > 0) {
        program->ops = (OpDecl **)arena_alloc(arena, m.inst_op_count * sizeof(OpDecl *));
        memcpy(program->ops, m.inst_ops, m.inst_op_count * sizeof(OpDecl *));
    } else {
        program->ops = NULL;
    }

    free(m.gen_types);
    free(m.gen_ops);
    free(m.inst_types);
    free(m.inst_ops);
    return !m.had_error;
}
