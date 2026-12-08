#ifndef CRUX_AST_H
#define CRUX_AST_H

#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct TypeExpr TypeExpr;
typedef struct Expr Expr;
typedef struct Stmt Stmt;

// Type résolu par l'analyseur sémantique (sema.c) et annoté sur chaque Expr.
typedef enum {
    RTYPE_ERROR = 0,    // Sentinel pour éviter les erreurs en cascade
    RTYPE_VOID,
    RTYPE_BOOL,
    RTYPE_CHAR,
    RTYPE_I8,
    RTYPE_I16,
    RTYPE_I32,
    RTYPE_I64,
    RTYPE_U8,
    RTYPE_U16,
    RTYPE_U32,
    RTYPE_U64,
    RTYPE_F32,
    RTYPE_F64,
    RTYPE_STRING,
    RTYPE_LIST_STRING,  // Utilisé pour `List<String> args` de main en v0.1
    RTYPE_INT_UNTYPED,  // Littéral entier (ex: 42), s'adapte à tout type entier
    RTYPE_FLOAT_UNTYPED // Littéral flottant (ex: 3.14), s'adapte à f32 ou f64
} ResolvedType;

// =========================================================================
// Types syntaxiques (ex: i32, *i32, ?i32, !String, List<String>)
// =========================================================================

typedef enum {
    TYPE_SIMPLE,    // i32, f64, void, String, Player...
    TYPE_GENERIC,   // List<String>, Map<String, i32>
    TYPE_POINTER,   // *T
    TYPE_OPTIONAL,  // ?T
    TYPE_FALLIBLE   // !T
} TypeExprKind;

struct TypeExpr {
    TypeExprKind kind;
    int line;
    int col;
    union {
        struct { Token name; } simple;
        struct {
            Token name;
            TypeExpr **type_args;
            size_t arg_count;
        } generic;
        struct { TypeExpr *inner; } modifier; // utilisé pour *, ?, !
    } as;
};

// =========================================================================
// Expressions (tout ce qui produit une valeur)
// =========================================================================

typedef enum {
    EXPR_INT,
    EXPR_FLOAT,
    EXPR_STRING,
    EXPR_CHAR,
    EXPR_BOOL,
    EXPR_NONE,
    EXPR_IDENT,
    EXPR_UNARY,     // -x, !flag, *ptr, &x
    EXPR_BINARY,    // a + b, x == 42, a && b
    EXPR_CALL,      // add(x, y), print("salut\n")
    EXPR_CAST       // f64(x), i32(y)
} ExprKind;

struct Expr {
    ExprKind kind;
    ResolvedType resolved_type; // Rempli par sema.c lors de l'analyse sémantique
    int line;
    int col;
    union {
        struct { Token token; } literal;
        struct { TokenKind op; Expr *operand; } unary;
        struct { TokenKind op; Expr *left; Expr *right; } binary;
        struct {
            Expr *callee;
            Expr **args;
            size_t arg_count;
        } call;
        struct {
            TypeExpr *target_type;
            Expr *expr;
        } cast;
    } as;
};

// =========================================================================
// Instructions / Statements (tout ce qui exécute une action)
// =========================================================================

typedef enum {
    STMT_BLOCK,     // { stmt1; stmt2; ... }
    STMT_VAR_DECL,  // var i32 x = 10  /  const f64 PI = 3.14
    STMT_ASSIGN,    // x = 5, x += 1
    STMT_IF,        // if (cond) { ... } else { ... }
    STMT_FOR_RANGE, // for (i32 i in 0..10) { ... }
    STMT_FOR_COND,  // for (cond) { ... }
    STMT_FOR_INF,   // for () { ... }
    STMT_RETURN,    // return expr  /  return
    STMT_BREAK,     // break
    STMT_CONTINUE,  // continue
    STMT_EXPR       // print("ok\n"), foo(1, 2)
} StmtKind;

struct Stmt {
    StmtKind kind;
    int line;
    int col;
    union {
        struct {
            Stmt **stmts;
            size_t count;
        } block;

        struct {
            bool is_const;
            TypeExpr *type;
            Token name;
            Expr *init; // peut être NULL si non initialisée
        } var_decl;

        struct {
            Token target;
            TokenKind op; // TOKEN_EQ, TOKEN_PLUS_EQ, TOKEN_MINUS_EQ, ...
            Expr *value;
        } assign;

        struct {
            Expr *condition;
            Stmt *then_branch;
            Stmt *else_branch; // NULL s'il n'y a pas de else
        } if_stmt;

        struct {
            TypeExpr *var_type;
            Token var_name;
            Expr *start;
            Expr *end;
            Stmt *body;
        } for_range;

        struct {
            Expr *condition;
            Stmt *body;
        } for_cond;

        struct {
            Stmt *body;
        } for_inf;

        struct {
            Expr *value; // NULL pour `return` sans valeur (void)
        } return_stmt;

        struct {
            Expr *expr;
        } expr_stmt;
    } as;
};

// =========================================================================
// Déclarations au niveau fichier (`op`) et Programme complet
// =========================================================================

typedef struct {
    TypeExpr *type;
    Token name;
} Param;

typedef struct {
    TypeExpr *return_type;
    Token name;
    Param *params;
    size_t param_count;
    Stmt *body;
    int line;
    int col;
} OpDecl;

typedef struct {
    OpDecl **ops;
    size_t op_count;
} Program;

// Affiche tout l'AST d'un programme de manière indentée dans la console (debug).
void ast_print_program(const Program *program);

#endif // CRUX_AST_H
