%code requires {
#include "ast.h"
}

%{
#include <stdio.h>
#include <stdlib.h>
#include "ast.h"
#include "frontend.h"

extern FILE *yyin;
extern int yylineno;
int yylex(void);
int yyparse(void);
void yyrestart(FILE *input);
void yyerror(const char *message);
static Ast *program_root;
%}

%define parse.error detailed

%union {
    int integer;
    double floating;
    char *text;
    AstType type;
    Ast *node;
    Ast *root;
}

%token <integer> NUMBER
%token <integer> CHARACTER
%token <floating> FLOAT_NUMBER
%token <text> IDENTIFIER STRING
%token ADAD HARF JUMLA ISHARIYA MUNTAQI FEHRIST KHALI SACH JHOOT
%token AGAR WARNA JABTAK DIKHAO WAPIS KARDO
%token LE GE EQ NE AND OR INVALID
%type <root> program
%type <node> statement_list statement block optional_else expression
%type <node> expression_list argument_list parameter_list parameter
%type <type> scalar_type

%destructor { free($$); } <text>
%destructor { ast_free($$); } <node>

%left OR
%left AND
%left EQ NE
%left '<' '>' LE GE
%left '+' '-'
%left '*' '/' '%'
%precedence '!' UMINUS

%%

program:
    statement_list { program_root = $1; $$ = $1; }
;

statement_list:
    %empty { $$ = NULL; }
  | statement_list statement { $$ = ast_append($1, $2); }
;

statement:
    scalar_type IDENTIFIER '=' expression KARDO { $$ = ast_typed_binding($1, $2, $4); }
  | scalar_type IDENTIFIER '(' parameter_list ')' block { $$ = ast_function($1, $2, $4, $6); }
  | IDENTIFIER '=' expression KARDO { $$ = ast_binding(AST_ASSIGN, $1, $3); }
  | FEHRIST IDENTIFIER '[' NUMBER ']' KARDO { $$ = ast_array_decl($2, $4, NULL); }
  | FEHRIST IDENTIFIER '[' NUMBER ']' '=' '{' expression_list '}' KARDO { $$ = ast_array_decl($2, $4, $8); }
  | IDENTIFIER '[' expression ']' '=' expression KARDO { $$ = ast_array_assign($1, $3, $6); }
  | IDENTIFIER '(' argument_list ')' KARDO { $$ = ast_call($1, $3); }
  | DIKHAO '(' expression_list ')' KARDO { $$ = ast_expression_statement(AST_PRINT_EXPR, $3); }
  | AGAR '(' expression ')' block optional_else { $$ = ast_if($3, $5, $6); }
  | JABTAK '(' expression ')' block { $$ = ast_while($3, $5); }
  | WAPIS expression KARDO { $$ = ast_expression_statement(AST_RETURN, $2); }
  | WAPIS KARDO { $$ = ast_expression_statement(AST_RETURN, NULL); }
;

scalar_type:
    ADAD { $$ = TYPE_INT; }
  | HARF { $$ = TYPE_CHAR; }
  | JUMLA { $$ = TYPE_STRING; }
  | ISHARIYA { $$ = TYPE_FLOAT; }
  | MUNTAQI { $$ = TYPE_BOOL; }
  | KHALI { $$ = TYPE_VOID; }
;

expression_list:
    expression { $$ = $1; }
  | expression_list ',' expression { $$ = ast_append($1, $3); }
;

argument_list:
    %empty { $$ = NULL; }
  | expression_list { $$ = $1; }
;

parameter_list:
    %empty { $$ = NULL; }
  | parameter { $$ = $1; }
  | parameter_list ',' parameter { $$ = ast_append($1, $3); }
;

parameter:
    scalar_type IDENTIFIER { $$ = ast_param($1, $2); }
;

block:
    '{' statement_list '}' { $$ = $2; }
;

optional_else:
    %empty { $$ = NULL; }
  | WARNA block { $$ = $2; }
;

expression:
    NUMBER { $$ = ast_integer($1); }
  | FLOAT_NUMBER { $$ = ast_float($1); }
  | CHARACTER { $$ = ast_char($1); }
  | STRING { $$ = ast_string($1); }
  | SACH { $$ = ast_bool(1); }
  | JHOOT { $$ = ast_bool(0); }
  | IDENTIFIER { $$ = ast_variable($1); }
  | IDENTIFIER '[' expression ']' { $$ = ast_index($1, $3); }
  | IDENTIFIER '(' argument_list ')' { $$ = ast_call($1, $3); }
  | '(' expression ')' { $$ = $2; }
  | expression '+' expression { $$ = ast_binary(OP_ADD, $1, $3); }
  | expression '-' expression { $$ = ast_binary(OP_SUB, $1, $3); }
  | expression '*' expression { $$ = ast_binary(OP_MUL, $1, $3); }
  | expression '/' expression { $$ = ast_binary(OP_DIV, $1, $3); }
  | expression '%' expression { $$ = ast_binary(OP_MOD, $1, $3); }
  | expression '<' expression { $$ = ast_binary(OP_LT, $1, $3); }
  | expression LE expression { $$ = ast_binary(OP_LE, $1, $3); }
  | expression '>' expression { $$ = ast_binary(OP_GT, $1, $3); }
  | expression GE expression { $$ = ast_binary(OP_GE, $1, $3); }
  | expression EQ expression { $$ = ast_binary(OP_EQ, $1, $3); }
  | expression NE expression { $$ = ast_binary(OP_NE, $1, $3); }
  | expression AND expression { $$ = ast_binary(OP_AND, $1, $3); }
  | expression OR expression { $$ = ast_binary(OP_OR, $1, $3); }
  | '-' expression %prec UMINUS { $$ = ast_unary(OP_NEG, $2); }
  | '!' expression { $$ = ast_unary(OP_NOT, $2); }
;

%%

void yyerror(const char *message) {
    fprintf(stderr, "line %d: %s\n", yylineno, message);
}

int parse_program(FILE *input, Ast **program) {
    int result;
    if (!input || !program) return 1;
    program_root = NULL;
    *program = NULL;
    yylineno = 1;
    yyin = input;
    yyrestart(input);
    result = yyparse();
    if (result != 0) {
        ast_free(program_root);
        program_root = NULL;
        return 1;
    }
    *program = program_root;
    program_root = NULL;
    return 0;
}

