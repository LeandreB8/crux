#ifndef CRUX_AST_H
#define CRUX_AST_H

#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct TypeExpr TypeExpr;
typedef struct Expr Expr;
typedef struct Stmt Stmt;
typedef struct SemaType SemaType;

// Catégorie d'un type résolu par l'analyseur sémantique (sema.c).
typedef enum {
    STYPE_ERROR = 0,    // Sentinel pour éviter les erreurs en cascade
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
    STYPE_INT_UNTYPED,  // Littéral entier (ex: 42), s'adapte à tout type entier
    STYPE_FLOAT_UNTYPED,// Littéral flottant (ex: 3.14), s'adapte à f32 ou f64
    STYPE_NONE,         // Littéral `none`, compatible uniquement avec ?T
    STYPE_ERROR_VAL,    // Valeur d'erreur (`error("...")` ou variable `err` d'un catch)
    STYPE_POINTER,      // *T (inner pointe vers T)
    STYPE_OPTIONAL,     // ?T (inner pointe vers T)
    STYPE_FALLIBLE,     // !T (inner pointe vers T)
    STYPE_LIST,         // List<T> (inner pointe vers T)
    STYPE_STACK,        // Stack<T> (inner pointe vers T)
    STYPE_QUEUE,        // Queue<T> (inner pointe vers T)
    STYPE_DICT,         // Dict<K, V> (inner = K, value_type = V)
    STYPE_SET,          // Set<T> (inner = T)
    STYPE_ENUM,         // Type énumération nommé (ex: State)
    STYPE_STRUCT        // Type struct/classe nommé (ex: Player)
} SemaTypeKind;

// Type résolu récursif (ex: *i32 -> { STYPE_POINTER, inner: STYPE_I32 }).
struct SemaType {
    SemaTypeKind kind;
    SemaType *inner;
    SemaType *value_type; // Second paramètre générique pour Dict<K, V>
    const char *name;     // Nom du type pour STYPE_ENUM / STYPE_STRUCT (pointe dans le source)
    size_t name_len;
};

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
    EXPR_SELF,      // self (référence à l'instance courante dans une méthode/constructeur)
    EXPR_IDENT,
    EXPR_UNARY,     // -x, !flag, *ptr, &x
    EXPR_BINARY,    // a + b, x == 42, a && b
    EXPR_CALL,      // add(x, y), print("salut\n")
    EXPR_CAST,      // f64(x), i32(y)
    EXPR_OR_ELSE,   // maybe else 42 (déballage sûr d'un ?T)
    EXPR_CATCH,     // divide(a, b) catch err { ... } (gestion d'erreur !T)
    EXPR_MEMBER,    // State.Idle, p.name (accès membre / variante d'enum)
    EXPR_INDEX,     // list[i] (indexation d'une collection)
    EXPR_GENERIC_NEW, // List<i32>(), Stack<String>(), Queue<i32>()
    EXPR_INTERP     // "Score: {a + b}\n" (chaîne interpolée)
} ExprKind;

struct Expr {
    ExprKind kind;
    SemaType *resolved_type; // Rempli par sema.c lors de l'analyse sémantique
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
    } as;
};

// =========================================================================
// Instructions / Statements (tout ce qui exécute une action)
// =========================================================================

typedef enum {
    STMT_BLOCK,     // { stmt1; stmt2; ... }
    STMT_MEM,       // mem { ... } (bloc d'arène mémoire)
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

// Une branche `case valeur { ... }` dans une instruction `switch`.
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
            Expr *init; // peut être NULL si non initialisée
        } var_decl;

        struct {
            Expr *target; // Identifiant (x) ou déréférencement (*ptr)
            TokenKind op; // TOKEN_EQ, TOKEN_PLUS_EQ, TOKEN_MINUS_EQ, ...
            Expr *value;
        } assign;

        struct {
            Expr *condition;
            Stmt *then_branch;
            Stmt *else_branch; // NULL s'il n'y a pas de else
        } if_stmt;

        struct {
            Expr *subject;
            SwitchCase *cases;
            size_t case_count;
            Stmt *default_body; // NULL s'il n'y a pas de default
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
            Expr *value; // NULL pour `return` sans valeur (void)
        } return_stmt;

        struct {
            Expr *expr;
        } expr_stmt;
    } as;
};

// =========================================================================
// Déclarations au niveau fichier (`enum`, `type`, `op`) et Programme complet
// =========================================================================

typedef struct {
    Token name;
    Token *variants;
    size_t variant_count;
    int line;
    int col;
} EnumDecl;

typedef struct {
    TypeExpr *type;
    Token name;
    Expr *default_value; // NULL si paramètre obligatoire
} Param;

typedef struct {
    TypeExpr *return_type;
    Token name;
    Param *params;
    size_t param_count;
    Stmt *body;     // NULL si `is_extern == true`
    bool is_extern; // true pour un prototype dans `extern "C" { ... }`
    int line;
    int col;
} OpDecl;

// Attribut d'un `type` : `[+|-] [static] var|const Type nom [= expr]`
typedef struct {
    bool is_public;
    bool is_static;
    bool is_const;
    TypeExpr *type;
    Token name;
    Expr *default_init; // NULL si pas de valeur par défaut
    int line;
    int col;
} FieldDecl;

// Méthode d'un `type` : `[+|-] [static] op TypeRetour nom(...) { ... }`
typedef struct {
    bool is_public;
    bool is_static;
    OpDecl op;
} MethodDecl;

// Constructeur d'un `type` : `Nom(Type p1, ...) { ... }`
typedef struct {
    Param *params;
    size_t param_count;
    Stmt *body;
    int line;
    int col;
} CtorDecl;

// Déclaration d'un mixin : `mixin Nom { champs, méthodes }`
typedef struct {
    Token name;
    FieldDecl *fields;
    size_t field_count;
    MethodDecl *methods;
    size_t method_count;
    int line;
    int col;
} MixinDecl;

// Déclaration d'une classe/struct : `type Nom [: Parent] { ... }`
typedef struct {
    Token name;
    bool has_parent;
    Token parent_name;
    Token *uses;
    size_t use_count;
    bool is_equatable;   // Activé par `use Equatable` ou `use Comparable` (Sema)
    bool is_comparable;  // Activé par `use Comparable` (Sema)
    FieldDecl *fields;
    size_t field_count;
    CtorDecl *ctor; // NULL si pas de constructeur explicite
    MethodDecl *methods;
    size_t method_count;
    int line;
    int col;
} TypeDecl;

// Déclaration d'une extension de type : `extend i32 { +op bool is_even() { ... } }`
typedef struct {
    TypeExpr *target_type;
    MethodDecl *methods;
    size_t method_count;
    int line;
    int col;
} ExtendDecl;

// Déclaration d'import de module : `import "math.crx"` ou `import math`
typedef struct {
    Token path;
    bool is_string; // true si `"math.crx"`, false si identifiant `math`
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

// Affiche tout l'AST d'un programme de manière indentée dans la console (debug).
void ast_print_program(const Program *program);

#endif // CRUX_AST_H
