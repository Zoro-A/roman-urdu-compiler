#ifndef ROMAN_URDU_AST_H
#define ROMAN_URDU_AST_H

typedef enum {
    AST_INT,
    AST_FLOAT,
    AST_CHAR,
    AST_STRING,
    AST_BOOL,
    AST_VAR,
    AST_INDEX,
    AST_BINARY,
    AST_UNARY,
    AST_DECL,
    AST_ASSIGN,
    AST_ARRAY_DECL,
    AST_ARRAY_ASSIGN,
    AST_PARAM,
    AST_FUNCTION,
    AST_CALL,
    AST_PRINT_EXPR,
    AST_PRINT_STRING,
    AST_IF,
    AST_WHILE,
    AST_RETURN
} AstKind;

typedef enum {
    TYPE_INT, TYPE_CHAR, TYPE_STRING, TYPE_FLOAT, TYPE_BOOL, TYPE_ARRAY, TYPE_VOID
} AstType;

typedef enum {
    OP_ADD,
    OP_SUB,
    OP_MUL,
    OP_DIV,
    OP_MOD,
    OP_LT,
    OP_LE,
    OP_GT,
    OP_GE,
    OP_EQ,
    OP_NE,
    OP_AND,
    OP_OR,
    OP_NEG,
    OP_NOT
} AstOp;

typedef struct Ast Ast;

struct Ast {
    AstKind kind;
    AstType type;
    Ast *next;
    union {
        int integer;
        double floating;
        char *name;
        char *string;
        struct { char *name; Ast *index; } indexed;
        struct { char *name; Ast *index; Ast *value; } array_assignment;
        struct { char *name; int size; Ast *values; } array;
        struct { char *name; AstType return_type; Ast *params; Ast *body; } function;
        struct { char *name; Ast *args; } call;
        struct { AstOp op; Ast *left; Ast *right; } operation;
        struct { char *name; Ast *value; AstType type; } binding;
        struct { Ast *condition; Ast *then_branch; Ast *else_branch; } conditional;
        struct { Ast *condition; Ast *body; } loop;
        Ast *expression;
    } as;
};

Ast *ast_integer(int value);
Ast *ast_float(double value);
Ast *ast_char(int value);
Ast *ast_string(char *value);
Ast *ast_bool(int value);
Ast *ast_variable(char *name);
Ast *ast_index(char *name, Ast *index);
Ast *ast_array_decl(char *name, int size, Ast *values);
Ast *ast_array_assign(char *name, Ast *index, Ast *value);
Ast *ast_param(AstType type, char *name);
Ast *ast_function(AstType type, char *name, Ast *params, Ast *body);
Ast *ast_call(char *name, Ast *args);
Ast *ast_binary(AstOp op, Ast *left, Ast *right);
Ast *ast_unary(AstOp op, Ast *operand);
Ast *ast_binding(AstKind kind, char *name, Ast *value);
Ast *ast_typed_binding(AstType type, char *name, Ast *value);
Ast *ast_expression_statement(AstKind kind, Ast *expression);
Ast *ast_print_string(char *text);
Ast *ast_if(Ast *condition, Ast *then_branch, Ast *else_branch);
Ast *ast_while(Ast *condition, Ast *body);
Ast *ast_append(Ast *list, Ast *node);
void ast_free(Ast *node);

int interpret(Ast *program);

#endif

