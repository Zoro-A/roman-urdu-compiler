// Creates and frees AST nodes; also executes programs in interpreter mode.
#include "ast.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Symbol Symbol;
typedef struct {
    AstType type;
    int integer;
    double floating;
    const char *string;
} RuntimeValue;
struct Symbol {
    char *name;
    AstType type;
    RuntimeValue value;
    int *items;
    int size;
    Symbol *next;
};

typedef struct {
    Symbol *symbols;
    Symbol *globals;
    Ast *program;
    AstType return_type;
    int depth;
    int failed;
    int returned;
    RuntimeValue return_value;
} Runtime;

static Ast *new_ast(AstKind kind) {
    Ast *node = calloc(1, sizeof(*node));
    if (!node) {
        fputs("fatal: out of memory\n", stderr);
        exit(2);
    }
    node->kind = kind;
    return node;
}

Ast *ast_integer(int value) {
    Ast *node = new_ast(AST_INT);
    node->as.integer = value;
    return node;
}

Ast *ast_float(double value) {
    Ast *node = new_ast(AST_FLOAT);
    node->type = TYPE_FLOAT;
    node->as.floating = value;
    return node;
}

Ast *ast_char(int value) {
    Ast *node = new_ast(AST_CHAR);
    node->type = TYPE_CHAR;
    node->as.integer = value;
    return node;
}

Ast *ast_string(char *value) {
    Ast *node = new_ast(AST_STRING);
    node->type = TYPE_STRING;
    node->as.string = value;
    return node;
}

Ast *ast_bool(int value) {
    Ast *node = new_ast(AST_BOOL);
    node->type = TYPE_BOOL;
    node->as.integer = value;
    return node;
}

Ast *ast_variable(char *name) {
    Ast *node = new_ast(AST_VAR);
    node->as.name = name;
    return node;
}

Ast *ast_index(char *name, Ast *index) {
    Ast *node = new_ast(AST_INDEX);
    node->as.indexed.name = name;
    node->as.indexed.index = index;
    return node;
}

Ast *ast_array_decl(char *name, int size, Ast *values) {
    Ast *node = new_ast(AST_ARRAY_DECL);
    node->type = TYPE_ARRAY;
    node->as.array.name = name;
    node->as.array.size = size;
    node->as.array.values = values;
    return node;
}

Ast *ast_array_assign(char *name, Ast *index, Ast *value) {
    Ast *node = new_ast(AST_ARRAY_ASSIGN);
    node->as.array_assignment.name = name;
    node->as.array_assignment.index = index;
    node->as.array_assignment.value = value;
    return node;
}

Ast *ast_param(AstType type, char *name) {
    Ast *node = new_ast(AST_PARAM);
    node->as.binding.name = name;
    node->as.binding.type = type;
    return node;
}

Ast *ast_function(AstType type, char *name, Ast *params, Ast *body) {
    Ast *node = new_ast(AST_FUNCTION);
    node->as.function.name = name;
    node->as.function.return_type = type;
    node->as.function.params = params;
    node->as.function.body = body;
    return node;
}

Ast *ast_call(char *name, Ast *args) {
    Ast *node = new_ast(AST_CALL);
    node->as.call.name = name;
    node->as.call.args = args;
    return node;
}

Ast *ast_binary(AstOp op, Ast *left, Ast *right) {
    Ast *node = new_ast(AST_BINARY);
    node->as.operation.op = op;
    node->as.operation.left = left;
    node->as.operation.right = right;
    return node;
}

Ast *ast_unary(AstOp op, Ast *operand) {
    Ast *node = new_ast(AST_UNARY);
    node->as.operation.op = op;
    node->as.operation.left = operand;
    return node;
}

Ast *ast_binding(AstKind kind, char *name, Ast *value) {
    Ast *node = new_ast(kind);
    node->as.binding.name = name;
    node->as.binding.value = value;
    node->as.binding.type = TYPE_INT;
    return node;
}

Ast *ast_typed_binding(AstType type, char *name, Ast *value) {
    Ast *node = ast_binding(AST_DECL, name, value);
    node->as.binding.type = type;
    return node;
}

Ast *ast_expression_statement(AstKind kind, Ast *expression) {
    Ast *node = new_ast(kind);
    node->as.expression = expression;
    return node;
}

Ast *ast_print_string(char *text) {
    Ast *node = new_ast(AST_PRINT_STRING);
    node->as.string = text;
    return node;
}

Ast *ast_if(Ast *condition, Ast *then_branch, Ast *else_branch) {
    Ast *node = new_ast(AST_IF);
    node->as.conditional.condition = condition;
    node->as.conditional.then_branch = then_branch;
    node->as.conditional.else_branch = else_branch;
    return node;
}

Ast *ast_while(Ast *condition, Ast *body) {
    Ast *node = new_ast(AST_WHILE);
    node->as.loop.condition = condition;
    node->as.loop.body = body;
    return node;
}

Ast *ast_append(Ast *list, Ast *node) {
    Ast *tail;
    if (!list) return node;
    for (tail = list; tail->next; tail = tail->next) {}
    tail->next = node;
    return list;
}

void ast_free(Ast *node) {
    Ast *next;
    while (node) {
        next = node->next;
        switch (node->kind) {
            case AST_VAR:
                free(node->as.name);
                break;
            case AST_INDEX:
                free(node->as.indexed.name);
                ast_free(node->as.indexed.index);
                break;
            case AST_ARRAY_DECL:
                free(node->as.array.name);
                ast_free(node->as.array.values);
                break;
            case AST_ARRAY_ASSIGN:
                free(node->as.array_assignment.name);
                ast_free(node->as.array_assignment.index);
                ast_free(node->as.array_assignment.value);
                break;
            case AST_PARAM:
                free(node->as.binding.name);
                break;
            case AST_FUNCTION:
                free(node->as.function.name);
                ast_free(node->as.function.params);
                ast_free(node->as.function.body);
                break;
            case AST_CALL:
                free(node->as.call.name);
                ast_free(node->as.call.args);
                break;
            case AST_BINARY:
                ast_free(node->as.operation.left);
                ast_free(node->as.operation.right);
                break;
            case AST_UNARY:
                ast_free(node->as.operation.left);
                break;
            case AST_DECL:
            case AST_ASSIGN:
                free(node->as.binding.name);
                ast_free(node->as.binding.value);
                break;
            case AST_PRINT_EXPR:
            case AST_RETURN:
                ast_free(node->as.expression);
                break;
            case AST_PRINT_STRING:
            case AST_STRING:
                free(node->as.string);
                break;
            case AST_IF:
                ast_free(node->as.conditional.condition);
                ast_free(node->as.conditional.then_branch);
                ast_free(node->as.conditional.else_branch);
                break;
            case AST_WHILE:
                ast_free(node->as.loop.condition);
                ast_free(node->as.loop.body);
                break;
            case AST_INT:
            case AST_FLOAT:
            case AST_CHAR:
            case AST_BOOL:
                break;
        }
        free(node);
        node = next;
    }
}

static Symbol *find_symbol(Runtime *runtime, const char *name) {
    Symbol *symbol;
    for (symbol = runtime->symbols; symbol; symbol = symbol->next) {
        if (strcmp(symbol->name, name) == 0) return symbol;
    }
    for (symbol = runtime->globals; symbol; symbol = symbol->next) {
        if (strcmp(symbol->name, name) == 0) return symbol;
    }
    return NULL;
}

static int runtime_error(Runtime *runtime, const char *message, const char *name) {
    fprintf(stderr, "runtime error: %s%s%s\n", message, name ? " " : "", name ? name : "");
    runtime->failed = 1;
    return 0;
}

static RuntimeValue int_value(int integer, AstType type) {
    RuntimeValue value = {0};
    value.type = type;
    value.integer = integer;
    return value;
}

static RuntimeValue float_value(double floating) {
    RuntimeValue value = {0};
    value.type = TYPE_FLOAT;
    value.floating = floating;
    return value;
}

static double as_double(RuntimeValue value) {
    return value.type == TYPE_FLOAT ? value.floating : value.integer;
}

static int truth(RuntimeValue value) {
    return value.type == TYPE_FLOAT ? value.floating != 0 : value.integer != 0;
}

static void execute_list(Runtime *runtime, Ast *statement);
static RuntimeValue evaluate(Runtime *runtime, Ast *expression);

static void free_symbols(Symbol *symbol) {
    while (symbol) {
        Symbol *next = symbol->next;
        free(symbol->items);
        free(symbol);
        symbol = next;
    }
}

static RuntimeValue call_function(Runtime *runtime, Ast *call) {
    Ast *function, *param, *arg;
    Runtime frame = {0};
    RuntimeValue value = int_value(0, TYPE_INT);
    Symbol *symbol;
    for (function = runtime->program; function; function = function->next)
        if (function->kind == AST_FUNCTION && strcmp(function->as.function.name, call->as.call.name) == 0)
            break;
    if (!function || runtime->depth >= 128) {
        runtime_error(runtime, function ? "function call depth exceeded" : "undefined function", call->as.call.name);
        return value;
    }
    frame.program = runtime->program;
    frame.return_type = function->as.function.return_type;
    frame.globals = runtime->globals ? runtime->globals : runtime->symbols;
    frame.depth = runtime->depth + 1;
    param = function->as.function.params;
    arg = call->as.call.args;
    while (param && arg && !runtime->failed) {
        value = evaluate(runtime, arg);
        if (runtime->failed) break;
        symbol = calloc(1, sizeof(*symbol));
        if (!symbol) { runtime_error(runtime, "out of memory", NULL); break; }
        symbol->name = param->as.binding.name;
        symbol->type = param->as.binding.type;
        symbol->value = symbol->type == TYPE_FLOAT && value.type != TYPE_FLOAT
            ? float_value(value.integer) : value;
        symbol->next = frame.symbols;
        frame.symbols = symbol;
        param = param->next;
        arg = arg->next;
    }
    if (!runtime->failed) execute_list(&frame, function->as.function.body);
    if (frame.failed) runtime->failed = 1;
    value = frame.returned ? frame.return_value : int_value(0, function->as.function.return_type);
    free_symbols(frame.symbols);
    return value;
}

static RuntimeValue evaluate(Runtime *runtime, Ast *expression) {
    RuntimeValue left, right;
    Symbol *symbol;
    AstOp op;
    double a, b;
    if (runtime->failed) return int_value(0, TYPE_INT);
    switch (expression->kind) {
        case AST_INT: return int_value(expression->as.integer, TYPE_INT);
        case AST_CHAR: return int_value(expression->as.integer, TYPE_CHAR);
        case AST_BOOL: return int_value(expression->as.integer, TYPE_BOOL);
        case AST_FLOAT: return float_value(expression->as.floating);
        case AST_STRING: {
            RuntimeValue value = {0};
            value.type = TYPE_STRING;
            value.string = expression->as.string;
            return value;
        }
        case AST_VAR:
            symbol = find_symbol(runtime, expression->as.name);
            if (symbol) return symbol->value;
            runtime_error(runtime, "undefined variable", expression->as.name);
            return int_value(0, TYPE_INT);
        case AST_CALL:
            return call_function(runtime, expression);
        case AST_INDEX:
            symbol = find_symbol(runtime, expression->as.indexed.name);
            left = evaluate(runtime, expression->as.indexed.index);
            if (!runtime->failed && symbol && left.integer >= 0 && left.integer < symbol->size)
                return int_value(symbol->items[left.integer], TYPE_INT);
            if (!runtime->failed) runtime_error(runtime, "array index out of bounds", expression->as.indexed.name);
            return int_value(0, TYPE_INT);
        case AST_UNARY:
            left = evaluate(runtime, expression->as.operation.left);
            if (expression->as.operation.op == OP_NOT) return int_value(!truth(left), TYPE_BOOL);
            return left.type == TYPE_FLOAT ? float_value(-left.floating) : int_value(-left.integer, TYPE_INT);
        case AST_BINARY:
            op = expression->as.operation.op;
            left = evaluate(runtime, expression->as.operation.left);
            if (runtime->failed) return int_value(0, TYPE_INT);
            if (op == OP_AND && !truth(left)) return int_value(0, TYPE_BOOL);
            if (op == OP_OR && truth(left)) return int_value(1, TYPE_BOOL);
            right = evaluate(runtime, expression->as.operation.right);
            if (runtime->failed) return int_value(0, TYPE_INT);
            if (op == OP_AND) return int_value(truth(right), TYPE_BOOL);
            if (op == OP_OR) return int_value(truth(right), TYPE_BOOL);
            if (left.type == TYPE_STRING && right.type == TYPE_STRING) {
                int comparison = strcmp(left.string, right.string);
                return int_value(op == OP_EQ ? comparison == 0 : comparison != 0, TYPE_BOOL);
            }
            a = as_double(left);
            b = as_double(right);
            if ((op == OP_DIV || op == OP_MOD) && b == 0) {
                runtime_error(runtime, op == OP_DIV ? "division by zero" : "modulo by zero", NULL);
                return int_value(0, TYPE_INT);
            }
            switch (op) {
                case OP_ADD: return expression->type == TYPE_FLOAT ? float_value(a + b) : int_value(left.integer + right.integer, TYPE_INT);
                case OP_SUB: return expression->type == TYPE_FLOAT ? float_value(a - b) : int_value(left.integer - right.integer, TYPE_INT);
                case OP_MUL: return expression->type == TYPE_FLOAT ? float_value(a * b) : int_value(left.integer * right.integer, TYPE_INT);
                case OP_DIV: return expression->type == TYPE_FLOAT ? float_value(a / b) : int_value(left.integer / right.integer, TYPE_INT);
                case OP_MOD: return int_value(left.integer % right.integer, TYPE_INT);
                case OP_LT: return int_value(a < b, TYPE_BOOL);
                case OP_LE: return int_value(a <= b, TYPE_BOOL);
                case OP_GT: return int_value(a > b, TYPE_BOOL);
                case OP_GE: return int_value(a >= b, TYPE_BOOL);
                case OP_EQ: return int_value(a == b, TYPE_BOOL);
                case OP_NE: return int_value(a != b, TYPE_BOOL);
                default: runtime_error(runtime, "invalid binary operator", NULL); return int_value(0, TYPE_INT);
            }
        default:
            runtime_error(runtime, "invalid expression", NULL);
            return int_value(0, TYPE_INT);
    }
}

static void execute_list(Runtime *runtime, Ast *statement) {
    RuntimeValue value;
    Symbol *symbol;
    Ast *item;
    int index;
    while (statement && !runtime->failed && !runtime->returned) {
        switch (statement->kind) {
            case AST_FUNCTION:
                break;
            case AST_CALL:
                call_function(runtime, statement);
                break;
            case AST_DECL:
            case AST_ARRAY_DECL:
                if (find_symbol(runtime, statement->kind == AST_DECL ? statement->as.binding.name : statement->as.array.name)) {
                    runtime_error(runtime, "variable already declared", statement->kind == AST_DECL ? statement->as.binding.name : statement->as.array.name);
                    break;
                }
                symbol = calloc(1, sizeof(*symbol));
                if (!symbol) { runtime_error(runtime, "out of memory", NULL); break; }
                if (statement->kind == AST_DECL) {
                    symbol->name = statement->as.binding.name;
                    symbol->type = statement->as.binding.type;
                    symbol->value = evaluate(runtime, statement->as.binding.value);
                    if (symbol->type == TYPE_FLOAT && symbol->value.type != TYPE_FLOAT)
                        symbol->value = float_value(symbol->value.integer);
                } else {
                    symbol->name = statement->as.array.name;
                    symbol->type = TYPE_ARRAY;
                    symbol->size = statement->as.array.size;
                    symbol->items = calloc((size_t)symbol->size, sizeof(int));
                    if (!symbol->items) { free(symbol); runtime_error(runtime, "out of memory", NULL); break; }
                    index = 0;
                    for (item = statement->as.array.values; item && !runtime->failed; item = item->next)
                        symbol->items[index++] = evaluate(runtime, item).integer;
                }
                symbol->next = runtime->symbols;
                runtime->symbols = symbol;
                break;
            case AST_ASSIGN:
                symbol = find_symbol(runtime, statement->as.binding.name);
                if (!symbol) { runtime_error(runtime, "undefined variable", statement->as.binding.name); break; }
                symbol->value = evaluate(runtime, statement->as.binding.value);
                if (symbol->type == TYPE_FLOAT && symbol->value.type != TYPE_FLOAT)
                    symbol->value = float_value(symbol->value.integer);
                break;
            case AST_ARRAY_ASSIGN:
                symbol = find_symbol(runtime, statement->as.array_assignment.name);
                value = evaluate(runtime, statement->as.array_assignment.index);
                index = value.integer;
                if (runtime->failed) break;
                if (!symbol || index < 0 || index >= symbol->size) {
                    runtime_error(runtime, "array index out of bounds", statement->as.array_assignment.name);
                    break;
                }
                symbol->items[index] = evaluate(runtime, statement->as.array_assignment.value).integer;
                break;
            case AST_PRINT_EXPR: {
                RuntimeValue *values;
                int count = 0;
                for (item = statement->as.expression; item; item = item->next) ++count;
                values = calloc((size_t)count, sizeof(*values));
                if (!values) {
                    runtime_error(runtime, "out of memory", NULL);
                    break;
                }
                index = 0;                                     /* evaluate every value first */
                for (item = statement->as.expression; item && !runtime->failed; item = item->next)
                    values[index++] = evaluate(runtime, item);
                if (!runtime->failed) {                        /* then print them, space-separated */
                    for (index = 0; index < count; ++index) {
                        value = values[index];
                        if (index) putchar(' ');
                        if (value.type == TYPE_STRING) fputs(value.string, stdout);
                        else if (value.type == TYPE_CHAR) putchar(value.integer);
                        else if (value.type == TYPE_FLOAT) printf("%g", value.floating);
                        else printf("%d", value.integer);
                    }
                    putchar('\n');
                }
                free(values);
                break;
            }
            case AST_PRINT_STRING:
                puts(statement->as.string);
                break;
            case AST_IF:
                value = evaluate(runtime, statement->as.conditional.condition);
                if (truth(value)) execute_list(runtime, statement->as.conditional.then_branch);
                else execute_list(runtime, statement->as.conditional.else_branch);
                break;
            case AST_WHILE:
                while (!runtime->failed && !runtime->returned && truth(evaluate(runtime, statement->as.loop.condition))) {
                    execute_list(runtime, statement->as.loop.body);
                }
                break;
            case AST_RETURN:
                runtime->return_value = statement->as.expression
                    ? evaluate(runtime, statement->as.expression)
                    : int_value(0, TYPE_VOID);
                if (runtime->return_type == TYPE_FLOAT && runtime->return_value.type != TYPE_FLOAT)
                    runtime->return_value = float_value(runtime->return_value.integer);
                runtime->returned = !runtime->failed;
                break;
            default:
                runtime_error(runtime, "invalid statement", NULL);
                break;
        }
        statement = statement->next;
    }
}

int interpret(Ast *program) {
    Runtime runtime = {0};
    runtime.program = program;
    execute_list(&runtime, program);
    free_symbols(runtime.symbols);
    return runtime.failed ? 1 : runtime.return_value.integer;
}

