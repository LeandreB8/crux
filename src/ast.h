#ifndef CRUX_AST_H
#define CRUX_AST_H

#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct TypeExpr TypeExpr;
typedef struct Expr Expr;
typedef struct Stmt Stmt;
typedef struct Param Param;
typedef struct SemaType SemaType;

// Kind of a type resolved by the semantic analyzer (sema.c).
typedef enum {
    STYPE_ERROR = 0,    // Sentinel to avoid cascading errors
    STYPE_VOID,
    STYPE_BOOL,
    STYPE_CHAR,
    STYPE_I8,
    STYPE_I16,
    STYPE_I32,
    STYPE_I64,
    STYPE_U8,
    STYPE_U16,
    STYPE_U32,
    STYPE_U64,
    STYPE_F32,
    STYPE_F64,
    STYPE_STRING,
    STYPE_INT_UNTYPED,  // Integer literal (e.g. 42), adapts to any integer type
    STYPE_FLOAT_UNTYPED,// Float literal (e.g. 3.14), adapts to f32 or f64
    STYPE_NONE,         // `none` literal, compatible only with ?T
    STYPE_ERROR_VAL,    // Error value (`error("...")` or `err` variable in a catch)
    STYPE_POINTER,      // *T (inner points to T)
    STYPE_OPTIONAL,     // ?T (inner points to T)
    STYPE_FALLIBLE,     // !T (inner points to T)
    STYPE_LIST,         // List<T> (inner points to T)
    STYPE_STACK,        // Stack<T> (inner points to T)
    STYPE_QUEUE,        // Queue<T> (inner points to T)
    STYPE_DICT,         // Dict<K, V> (inner = K, value_type = V)
    STYPE_SET,          // Set<T> (inner = T)
    STYPE_ENUM,         // Named enum type (e.g. State)
    STYPE_STRUCT,       // Named struct/class type (e.g. Player)
    STYPE_FUNC          // Function type (e.g. op i32(i32))
} SemaTypeKind;

// Recursive resolved type (e.g. *i32 -> { STYPE_POINTER, inner: STYPE_I32 }).
struct SemaType {
    SemaTypeKind kind;
    SemaType *inner;      // Inner type for *T/?T/!T/List/etc., or return type for STYPE_FUNC
    SemaType *value_type; // Second generic parameter for Dict<K, V>
    SemaType **param_types; // Parameter types for STYPE_FUNC
    size_t param_count;     // Parameter count for STYPE_FUNC
    const char *name;     // Type name for STYPE_ENUM / STYPE_STRUCT (points into source)
    size_t name_len;
};

// =========================================================================
// Syntactic types (e.g. i32, *i32, ?i32, !String, List<String>)
// =========================================================================

typedef enum {
    TYPE_SIMPLE,    // i32, f64, void, String, Player...
    TYPE_GENERIC,   // List<String>, Map<String, i32>
    TYPE_POINTER,   // *T
    TYPE_OPTIONAL,  // ?T
    TYPE_FALLIBLE,  // !T
    TYPE_FUNC       // op Ret(P1, P2)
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
        struct { TypeExpr *inner; } modifier; // used for *, ?, !
        struct {
            TypeExpr *return_type;
            TypeExpr **param_types;
            size_t param_count;
        } func;
    } as;
};

// =========================================================================
// Expressions (everything that produces a value)
// =========================================================================

typedef enum {
    EXPR_INT,
    EXPR_FLOAT,
    EXPR_STRING,
    EXPR_CHAR,
    EXPR_BOOL,
    EXPR_NONE,
    EXPR_SELF,      // self (reference to the current instance in a method/constructor)
    EXPR_IDENT,
    EXPR_UNARY,     // -x, !flag, *ptr, &x
    EXPR_BINARY,    // a + b, x == 42, a && b
    EXPR_CALL,      // add(x, y), print("salut\n")
    EXPR_CAST,      // f64(x), i32(y)
    EXPR_OR_ELSE,   // maybe else 42 (safe unwrapping of a ?T)
    EXPR_CATCH,     // divide(a, b) catch err { ... } (!T error handling)
    EXPR_MEMBER,    // State.Idle, p.name (member access / enum variant)
    EXPR_INDEX,     // list[i] (collection indexing)
    EXPR_GENERIC_NEW, // List<i32>(), Stack<String>(), Queue<i32>()
    EXPR_INTERP,    // "Score: {a + b}\n" (interpolated string)
    EXPR_LAMBDA     // op i32(i32 n) { return n * 2 }
} ExprKind;

struct Expr {
    ExprKind kind;
    SemaType *resolved_type; // Populated by sema.c during semantic analysis
    int line;
    int col;
    union {
        struct { Token token; } literal;
        struct { TokenKind op; Expr *operand; } unary;
        struct { TokenKind op; Expr *left; Expr *right; } binary;
        struct {
            Expr *callee;
            TypeExpr **type_args;
            size_t type_arg_count;
            Expr **args;
            size_t arg_count;
        } call;
        struct {
            TypeExpr *target_type;
            Expr *expr;
        } cast;
        struct {
            Expr *optional_expr;
            Expr *fallback_expr;
        } or_else;
        struct {
            Expr *fallible_expr;
            Token err_name;
            Stmt *handler;
        } catch_expr;
        struct {
            Expr *object;
            Token member;
        } member;
        struct {
            Expr *target;
            Expr *index;
        } index_expr;
        struct {
            TypeExpr *type;
        } generic_new;
        struct {
            Expr **parts;
            size_t part_count;
        } interp;
        struct {
            TypeExpr *return_type;
            Param *params;
            size_t param_count;
            Stmt *body;
            int lambda_id; // Assigned by codegen when lifting to a static C function
        } lambda;
    } as;
};

// =========================================================================
// Statements (everything that performs an action)
// =========================================================================

typedef enum {
    STMT_BLOCK,     // { stmt1; stmt2; ... }
    STMT_MEM,       // mem { ... } (memory arena block)
    STMT_VAR_DECL,  // var i32 x = 10  /  const f64 PI = 3.14
    STMT_ASSIGN,    // x = 5, x += 1
    STMT_IF,        // if (cond) { ... } else { ... }
    STMT_SWITCH,    // switch (expr) { case v { ... } default { ... } }
    STMT_FOR_RANGE, // for (i32 i in 0..10) { ... }
    STMT_FOR_IN,    // for (String arg in args) { ... }
    STMT_FOR_COND,  // for (cond) { ... }
    STMT_FOR_INF,   // for () { ... }
    STMT_RETURN,    // return expr  /  return
    STMT_BREAK,     // break
    STMT_CONTINUE,  // continue
    STMT_EXPR       // print("ok\n"), foo(1, 2)
} StmtKind;

// A `case value { ... }` branch inside a `switch` statement.
typedef struct {
    Expr *value;
    Stmt *body;
    int line;
    int col;
} SwitchCase;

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
            Stmt *body; // STMT_BLOCK
        } mem_stmt;

        struct {
            bool is_const;
            TypeExpr *type;
            Token name;
            Expr *init; // may be NULL if uninitialized
        } var_decl;

        struct {
            Expr *target; // Identifier (x) or dereference (*ptr)
            TokenKind op; // TOKEN_EQ, TOKEN_PLUS_EQ, TOKEN_MINUS_EQ, ...
            Expr *value;
        } assign;

        struct {
            Expr *condition;
            Stmt *then_branch;
            Stmt *else_branch; // NULL if there is no else
        } if_stmt;

        struct {
            Expr *subject;
            SwitchCase *cases;
            size_t case_count;
            Stmt *default_body; // NULL if there is no default
        } switch_stmt;

        struct {
            TypeExpr *var_type;
            Token var_name;
            Expr *start;
            Expr *end;
            Stmt *body;
        } for_range;

        struct {
            TypeExpr *var_type;
            Token var_name;
            Expr *iterable;
            Stmt *body;
        } for_in;

        struct {
            Expr *condition;
            Stmt *body;
        } for_cond;

        struct {
            Stmt *body;
        } for_inf;

        struct {
            Expr *value; // NULL for `return` without a value (void)
        } return_stmt;

        struct {
            Expr *expr;
        } expr_stmt;
    } as;
};

// =========================================================================
// Top-level declarations (`enum`, `type`, `op`) and full Program
// =========================================================================

typedef struct {
    Token name;
    Token *variants;
    size_t variant_count;
    int line;
    int col;
} EnumDecl;

struct Param {
    TypeExpr *type;
    Token name;
    Expr *default_value; // NULL if required parameter
};

typedef struct {
    TypeExpr *return_type;
    Token name;
    Token *type_params;
    size_t type_param_count;
    Param *params;
    size_t param_count;
    Stmt *body;     // NULL if `is_extern == true`
    bool is_extern; // true for a prototype inside `extern "C" { ... }`
    int line;
    int col;
} OpDecl;

// Field of a `type`: `[+|-] [static] var|const Type name [= expr]`
typedef struct {
    bool is_public;
    bool is_static;
    bool is_const;
    TypeExpr *type;
    Token name;
    Expr *default_init; // NULL if no default value
    int line;
    int col;
} FieldDecl;

// Method of a `type`: `[+|-] [static] op ReturnType name(...) { ... }`
typedef struct {
    bool is_public;
    bool is_static;
    OpDecl op;
} MethodDecl;

// Constructor of a `type`: `Name(Type p1, ...) { ... }`
typedef struct {
    Param *params;
    size_t param_count;
    Stmt *body;
    int line;
    int col;
} CtorDecl;

// Mixin declaration: `mixin Name { fields, methods }`
typedef struct {
    Token name;
    FieldDecl *fields;
    size_t field_count;
    MethodDecl *methods;
    size_t method_count;
    int line;
    int col;
} MixinDecl;

// Class/struct declaration: `type Name[<T, ...>] [: Parent] { ... }`
typedef struct {
    Token name;
    Token *type_params;
    size_t type_param_count;
    bool has_parent;
    Token parent_name;
    Token *uses;
    size_t use_count;
    bool is_equatable;   // Enabled by `use Equatable` or `use Comparable` (Sema)
    bool is_comparable;  // Enabled by `use Comparable` (Sema)
    FieldDecl *fields;
    size_t field_count;
    CtorDecl *ctor; // NULL if no explicit constructor
    MethodDecl *methods;
    size_t method_count;
    int line;
    int col;
} TypeDecl;

// Type extension declaration: `extend i32 { +op bool is_even() { ... } }`
typedef struct {
    TypeExpr *target_type;
    MethodDecl *methods;
    size_t method_count;
    int line;
    int col;
} ExtendDecl;

// Module import declaration: `import "math.crx"` or `import math`
typedef struct {
    Token path;
    bool is_string; // true if `"math.crx"`, false if identifier `math`
    int line;
    int col;
} ImportDecl;

typedef struct {
    ImportDecl *imports;
    size_t import_count;
    EnumDecl **enums;
    size_t enum_count;
    MixinDecl **mixins;
    size_t mixin_count;
    TypeDecl **types;
    size_t type_count;
    ExtendDecl **extends;
    size_t extend_count;
    OpDecl **ops;
    size_t op_count;
} Program;

// Prints the full program AST with indentation to stdout (debug).
void ast_print_program(const Program *program);

#endif // CRUX_AST_H
