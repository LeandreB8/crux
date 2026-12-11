#include "ast.h"

#include <stdio.h>

static void print_stmt(const Stmt *stmt, int indent);

// Prints `indent` levels of spaces (2 spaces per level).
static void print_indent(int indent) {
    for (int i = 0; i < indent; i++) {
        printf("  ");
    }
}

// Prints a Token using its source slice (no null terminator required).
static void print_token(Token tok) {
    printf("%.*s", (int)tok.length, tok.start);
}

// Prints a syntactic type (e.g. *i32, ?i32, !String, List<String>).
static void print_type(const TypeExpr *type) {
    if (type == NULL) {
        printf("<null-type>");
        return;
    }

    switch (type->kind) {
        case TYPE_SIMPLE:
            print_token(type->as.simple.name);
            break;
        case TYPE_GENERIC:
            print_token(type->as.generic.name);
            printf("<");
            for (size_t i = 0; i < type->as.generic.arg_count; i++) {
                if (i > 0) {
                    printf(", ");
                }
                print_type(type->as.generic.type_args[i]);
            }
            printf(">");
            break;
        case TYPE_POINTER:
            printf("*");
            print_type(type->as.modifier.inner);
            break;
        case TYPE_OPTIONAL:
            printf("?");
            print_type(type->as.modifier.inner);
            break;
        case TYPE_FALLIBLE:
            printf("!");
            print_type(type->as.modifier.inner);
            break;
        case TYPE_FUNC:
            printf("op ");
            print_type(type->as.func.return_type);
            printf("(");
            for (size_t i = 0; i < type->as.func.param_count; i++) {
                if (i > 0) {
                    printf(", ");
                }
                print_type(type->as.func.param_types[i]);
            }
            printf(")");
            break;
    }
}

// Recursively prints an expression with indentation.
static void print_expr(const Expr *expr, int indent) {
    if (expr == NULL) {
        print_indent(indent);
        printf("<null-expr>\n");
        return;
    }

    print_indent(indent);
    switch (expr->kind) {
        case EXPR_INT:
            printf("IntLit(");
            print_token(expr->as.literal.token);
            printf(")\n");
            break;
        case EXPR_FLOAT:
            printf("FloatLit(");
            print_token(expr->as.literal.token);
            printf(")\n");
            break;
        case EXPR_STRING:
            printf("StringLit(");
            print_token(expr->as.literal.token);
            printf(")\n");
            break;
        case EXPR_CHAR:
            printf("CharLit(");
            print_token(expr->as.literal.token);
            printf(")\n");
            break;
        case EXPR_BOOL:
            printf("BoolLit(");
            print_token(expr->as.literal.token);
            printf(")\n");
            break;
        case EXPR_NONE:
            printf("NoneLit\n");
            break;
        case EXPR_SELF:
            printf("Self\n");
            break;
        case EXPR_IDENT:
            printf("Ident(");
            print_token(expr->as.literal.token);
            printf(")\n");
            break;
        case EXPR_UNARY:
            printf("Unary(%s)\n", token_kind_name(expr->as.unary.op));
            print_expr(expr->as.unary.operand, indent + 1);
            break;
        case EXPR_BINARY:
            printf("Binary(%s)\n", token_kind_name(expr->as.binary.op));
            print_expr(expr->as.binary.left, indent + 1);
            print_expr(expr->as.binary.right, indent + 1);
            break;
        case EXPR_CALL:
            printf("Call\n");
            print_expr(expr->as.call.callee, indent + 1);
            for (size_t i = 0; i < expr->as.call.arg_count; i++) {
                print_expr(expr->as.call.args[i], indent + 1);
            }
            break;
        case EXPR_CAST:
            printf("Cast(");
            print_type(expr->as.cast.target_type);
            printf(")\n");
            print_expr(expr->as.cast.expr, indent + 1);
            break;
        case EXPR_OR_ELSE:
            printf("OrElse\n");
            print_expr(expr->as.or_else.optional_expr, indent + 1);
            print_expr(expr->as.or_else.fallback_expr, indent + 1);
            break;
        case EXPR_CATCH:
            printf("Catch(");
            print_token(expr->as.catch_expr.err_name);
            printf(")\n");
            print_expr(expr->as.catch_expr.fallible_expr, indent + 1);
            break;
        case EXPR_MEMBER:
            printf("Member(.");
            print_token(expr->as.member.member);
            printf(")\n");
            print_expr(expr->as.member.object, indent + 1);
            break;
        case EXPR_INDEX:
            printf("Index\n");
            print_expr(expr->as.index_expr.target, indent + 1);
            print_expr(expr->as.index_expr.index, indent + 1);
            break;
        case EXPR_GENERIC_NEW:
            printf("GenericNew(");
            print_type(expr->as.generic_new.type);
            printf(")\n");
            break;
        case EXPR_INTERP:
            printf("Interp (%zu parts)\n", expr->as.interp.part_count);
            for (size_t i = 0; i < expr->as.interp.part_count; i++) {
                print_expr(expr->as.interp.parts[i], indent + 1);
            }
            break;
        case EXPR_LAMBDA:
            printf("Lambda op ");
            print_type(expr->as.lambda.return_type);
            printf("(%zu params)\n", expr->as.lambda.param_count);
            print_stmt(expr->as.lambda.body, indent + 1);
            break;
    }
}

// Recursively prints a statement with indentation.
static void print_stmt(const Stmt *stmt, int indent) {
    if (stmt == NULL) {
        return;
    }

    print_indent(indent);
    switch (stmt->kind) {
        case STMT_BLOCK:
            printf("Block (%zu stmts)\n", stmt->as.block.count);
            for (size_t i = 0; i < stmt->as.block.count; i++) {
                print_stmt(stmt->as.block.stmts[i], indent + 1);
            }
            break;

        case STMT_MEM:
            printf("Mem\n");
            print_stmt(stmt->as.mem_stmt.body, indent + 1);
            break;

        case STMT_VAR_DECL:
            printf("%s ", stmt->as.var_decl.is_const ? "ConstDecl" : "VarDecl");
            print_type(stmt->as.var_decl.type);
            printf(" ");
            print_token(stmt->as.var_decl.name);
            printf("\n");
            if (stmt->as.var_decl.init != NULL) {
                print_expr(stmt->as.var_decl.init, indent + 1);
            }
            break;

        case STMT_ASSIGN:
            printf("Assign(%s)\n", token_kind_name(stmt->as.assign.op));
            print_expr(stmt->as.assign.target, indent + 1);
            print_expr(stmt->as.assign.value, indent + 1);
            break;

        case STMT_IF:
            printf("If\n");
            print_indent(indent + 1);
            printf("Cond:\n");
            print_expr(stmt->as.if_stmt.condition, indent + 2);
            print_indent(indent + 1);
            printf("Then:\n");
            print_stmt(stmt->as.if_stmt.then_branch, indent + 2);
            if (stmt->as.if_stmt.else_branch != NULL) {
                print_indent(indent + 1);
                printf("Else:\n");
                print_stmt(stmt->as.if_stmt.else_branch, indent + 2);
            }
            break;

        case STMT_SWITCH:
            printf("Switch (%zu cases)\n", stmt->as.switch_stmt.case_count);
            print_indent(indent + 1);
            printf("Subject:\n");
            print_expr(stmt->as.switch_stmt.subject, indent + 2);
            for (size_t i = 0; i < stmt->as.switch_stmt.case_count; i++) {
                print_indent(indent + 1);
                printf("Case:\n");
                print_expr(stmt->as.switch_stmt.cases[i].value, indent + 2);
                print_stmt(stmt->as.switch_stmt.cases[i].body, indent + 2);
            }
            if (stmt->as.switch_stmt.default_body != NULL) {
                print_indent(indent + 1);
                printf("Default:\n");
                print_stmt(stmt->as.switch_stmt.default_body, indent + 2);
            }
            break;

        case STMT_FOR_RANGE:
            printf("ForRange(");
            print_type(stmt->as.for_range.var_type);
            printf(" ");
            print_token(stmt->as.for_range.var_name);
            printf(")\n");
            print_indent(indent + 1);
            printf("Start:\n");
            print_expr(stmt->as.for_range.start, indent + 2);
            print_indent(indent + 1);
            printf("End:\n");
            print_expr(stmt->as.for_range.end, indent + 2);
            print_stmt(stmt->as.for_range.body, indent + 1);
            break;

        case STMT_FOR_IN:
            printf("ForIn(");
            print_type(stmt->as.for_in.var_type);
            printf(" ");
            print_token(stmt->as.for_in.var_name);
            printf(")\n");
            print_expr(stmt->as.for_in.iterable, indent + 1);
            print_stmt(stmt->as.for_in.body, indent + 1);
            break;

        case STMT_FOR_COND:
            printf("ForCond\n");
            print_expr(stmt->as.for_cond.condition, indent + 1);
            print_stmt(stmt->as.for_cond.body, indent + 1);
            break;

        case STMT_FOR_INF:
            printf("ForInf\n");
            print_stmt(stmt->as.for_inf.body, indent + 1);
            break;

        case STMT_RETURN:
            printf("Return\n");
            if (stmt->as.return_stmt.value != NULL) {
                print_expr(stmt->as.return_stmt.value, indent + 1);
            }
            break;

        case STMT_BREAK:
            printf("Break\n");
            break;

        case STMT_CONTINUE:
            printf("Continue\n");
            break;

        case STMT_EXPR:
            printf("ExprStmt\n");
            print_expr(stmt->as.expr_stmt.expr, indent + 1);
            break;
    }
}

// Prints an `enum` declaration and its variants.
static void print_enum_decl(const EnumDecl *en, int indent) {
    print_indent(indent);
    printf("EnumDecl ");
    print_token(en->name);
    printf(" { ");
    for (size_t i = 0; i < en->variant_count; i++) {
        if (i > 0) {
            printf(", ");
        }
        print_token(en->variants[i]);
    }
    printf(" }\n");
}

// Prints the signature and body of an `op` declaration.
static void print_op_decl(const OpDecl *op, int indent) {
    print_indent(indent);
    printf("%s ", op->is_extern ? "ExternOpDecl" : "OpDecl");
    print_type(op->return_type);
    printf(" ");
    print_token(op->name);
    printf("(");
    for (size_t i = 0; i < op->param_count; i++) {
        if (i > 0) {
            printf(", ");
        }
        print_type(op->params[i].type);
        printf(" ");
        print_token(op->params[i].name);
        if (op->params[i].default_value != NULL) {
            printf(" = <default>");
        }
    }
    printf(")\n");
    if (op->body != NULL) {
        print_stmt(op->body, indent + 1);
    }
}

// Prints a `mixin` declaration (fields and methods).
static void print_mixin_decl(const MixinDecl *mx, int indent) {
    print_indent(indent);
    printf("MixinDecl ");
    print_token(mx->name);
    printf(" (%zu fields, %zu methods)\n", mx->field_count, mx->method_count);
    for (size_t i = 0; i < mx->field_count; i++) {
        const FieldDecl *f = &mx->fields[i];
        print_indent(indent + 1);
        printf("%c%s%s ", f->is_public ? '+' : '-',
               f->is_static ? "static " : "",
               f->is_const ? "const" : "var");
        print_type(f->type);
        printf(" ");
        print_token(f->name);
        printf("\n");
    }
    for (size_t i = 0; i < mx->method_count; i++) {
        print_op_decl(&mx->methods[i].op, indent + 1);
    }
}

// Prints a `type` declaration (fields, constructor, methods).
static void print_type_decl(const TypeDecl *td, int indent) {
    print_indent(indent);
    printf("TypeDecl ");
    print_token(td->name);
    if (td->has_parent) {
        printf(" : ");
        print_token(td->parent_name);
    }
    printf(" (%zu fields, %zu methods)\n", td->field_count, td->method_count);
    for (size_t i = 0; i < td->field_count; i++) {
        const FieldDecl *f = &td->fields[i];
        print_indent(indent + 1);
        printf("%c%s%s ", f->is_public ? '+' : '-',
               f->is_static ? "static " : "",
               f->is_const ? "const" : "var");
        print_type(f->type);
        printf(" ");
        print_token(f->name);
        printf("\n");
    }
    if (td->ctor != NULL) {
        print_indent(indent + 1);
        printf("Ctor (%zu params)\n", td->ctor->param_count);
        print_stmt(td->ctor->body, indent + 2);
    }
    for (size_t i = 0; i < td->method_count; i++) {
        print_op_decl(&td->methods[i].op, indent + 1);
    }
}

// Prints an `extend Type { ... }` extension declaration.
static void print_extend_decl(const ExtendDecl *ext, int indent) {
    print_indent(indent);
    printf("ExtendDecl ");
    print_type(ext->target_type);
    printf(" (%zu methods)\n", ext->method_count);
    for (size_t i = 0; i < ext->method_count; i++) {
        print_op_decl(&ext->methods[i].op, indent + 1);
    }
}

// Prints the full AST of a Crux program.
void ast_print_program(const Program *program) {
    if (program->enum_count > 0 || program->mixin_count > 0 ||
        program->type_count > 0 || program->extend_count > 0 || program->import_count > 0) {
        printf("Program (%zu imports, %zu enums, %zu mixins, %zu types, %zu extends, %zu ops)\n",
               program->import_count, program->enum_count, program->mixin_count,
               program->type_count, program->extend_count, program->op_count);
    } else {
        printf("Program (%zu ops)\n", program->op_count);
    }
    for (size_t i = 0; i < program->import_count; i++) {
        print_indent(1);
        printf("Import ");
        print_token(program->imports[i].path);
        printf("\n");
    }
    for (size_t i = 0; i < program->enum_count; i++) {
        print_enum_decl(program->enums[i], 1);
    }
    for (size_t i = 0; i < program->mixin_count; i++) {
        print_mixin_decl(program->mixins[i], 1);
    }
    for (size_t i = 0; i < program->type_count; i++) {
        print_type_decl(program->types[i], 1);
    }
    for (size_t i = 0; i < program->extend_count; i++) {
        print_extend_decl(program->extends[i], 1);
    }
    for (size_t i = 0; i < program->op_count; i++) {
        print_op_decl(program->ops[i], 1);
    }
}
