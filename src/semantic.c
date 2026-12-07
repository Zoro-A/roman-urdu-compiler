// Checks declarations, types, function calls, and return paths.
#include "semantic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Name Name;
struct Name {
    const char *text;
    AstType type;
    int size;
    Name *next;
};

typedef struct {
    Name *names;
    Ast *program;
    AstType return_type;
    int in_function;
    int failed;
} Checker;

static Ast *find_function(Checker *checker, const char *text) {
    Ast *node;
    for (node = checker->program; node; node = node->next)
        if (node->kind == AST_FUNCTION && strcmp(node->as.function.name, text) == 0)
            return node;
    return NULL;
}

static Name *find_name(Checker *checker, const char *text) {
    Name *name;
    for (name = checker->names; name; name = name->next) {
        if (strcmp(name->text, text) == 0) return name;
    }
    return NULL;
}

static void semantic_error(Checker *checker, const char *message, const char *name) {
    if (checker->failed) return;
    fprintf(stderr, "semantic error: %s%s%s\n", message,
            name ? " " : "", name ? name : "");
    checker->failed = 1;
}

static void add_name(Checker *checker, const char *text, AstType type, int size) {
    Name *name;
    if (find_name(checker, text) || find_function(checker, text)) {
        semantic_error(checker, "variable already declared", text);
        return;
    }
    name = malloc(sizeof(*name));
    if (!name) {
        semantic_error(checker, "out of memory", NULL);
        return;
    }
    name->text = text;
    name->type = type;
    name->size = size;
    name->next = checker->names;
    checker->names = name;
}

static int numeric(AstType type) {
    return type == TYPE_INT || type == TYPE_CHAR || type == TYPE_FLOAT;
}

static int assignable(AstType target, AstType source) {
    return target == source || (target == TYPE_FLOAT &&
           (source == TYPE_INT || source == TYPE_CHAR));
}

static AstType check_expression(Checker *checker, Ast *expression);

static AstType check_call(Checker *checker, Ast *call, int allow_void) {
    Ast *function = find_function(checker, call->as.call.name);
    Ast *param, *arg;
    if (!function) {
        semantic_error(checker, "undefined function", call->as.call.name);
        return TYPE_VOID;
    }
    param = function->as.function.params;
    arg = call->as.call.args;
    while (param && arg && !checker->failed) {
        if (!assignable(param->as.binding.type, check_expression(checker, arg)) && !checker->failed)
            semantic_error(checker, "incompatible function argument", call->as.call.name);
        param = param->next;
        arg = arg->next;
    }
    if ((param || arg) && !checker->failed)
        semantic_error(checker, "wrong number of function arguments", call->as.call.name);
    call->type = function->as.function.return_type;
    if (call->type == TYPE_VOID && !allow_void && !checker->failed)
        semantic_error(checker, "khali function cannot be used as a value", call->as.call.name);
    return call->type;
}

static AstType check_expression(Checker *checker, Ast *expression) {
    AstType left, right;
    Name *name;
    AstOp op;
    if (!expression || checker->failed) return TYPE_VOID;
    switch (expression->kind) {
        case AST_INT:
            expression->type = TYPE_INT; break;
        case AST_FLOAT:
            expression->type = TYPE_FLOAT; break;
        case AST_CHAR:
            expression->type = TYPE_CHAR; break;
        case AST_STRING:
            expression->type = TYPE_STRING; break;
        case AST_BOOL:
            expression->type = TYPE_BOOL; break;
        case AST_VAR:
            name = find_name(checker, expression->as.name);
            if (!name) {
                semantic_error(checker, "variable used before declaration", expression->as.name);
            } else if (name->type == TYPE_ARRAY) {
                semantic_error(checker, "array needs an index", expression->as.name);
            } else expression->type = name->type;
            break;
        case AST_CALL:
            return check_call(checker, expression, 0);
        case AST_INDEX:
            name = find_name(checker, expression->as.indexed.name);
            if (!name) semantic_error(checker, "variable used before declaration", expression->as.indexed.name);
            else if (name->type != TYPE_ARRAY) semantic_error(checker, "variable is not an array", expression->as.indexed.name);
            if (check_expression(checker, expression->as.indexed.index) != TYPE_INT && !checker->failed)
                semantic_error(checker, "array index must be adad", NULL);
            expression->type = TYPE_INT;
            break;
        case AST_UNARY:
            left = check_expression(checker, expression->as.operation.left);
            op = expression->as.operation.op;
            if (!checker->failed && op == OP_NEG && !numeric(left))
                semantic_error(checker, "negation needs a number", NULL);
            if (!checker->failed && op == OP_NOT && left != TYPE_BOOL && left != TYPE_INT)
                semantic_error(checker, "logical not needs muntaqi or adad", NULL);
            expression->type = op == OP_NOT ? TYPE_BOOL : left == TYPE_FLOAT ? TYPE_FLOAT : TYPE_INT;
            break;
        case AST_BINARY:
            left = check_expression(checker, expression->as.operation.left);
            right = check_expression(checker, expression->as.operation.right);
            op = expression->as.operation.op;
            if (checker->failed) break;
            if (op == OP_AND || op == OP_OR) {
                if ((left != TYPE_BOOL && left != TYPE_INT) ||
                    (right != TYPE_BOOL && right != TYPE_INT))
                    semantic_error(checker, "logical operators need muntaqi or adad", NULL);
                expression->type = TYPE_BOOL;
            } else if (op == OP_EQ || op == OP_NE) {
                if (!(numeric(left) && numeric(right)) && left != right)
                    semantic_error(checker, "comparison has incompatible types", NULL);
                expression->type = TYPE_BOOL;
            } else if (op == OP_LT || op == OP_LE || op == OP_GT || op == OP_GE) {
                if (!numeric(left) || !numeric(right))
                    semantic_error(checker, "ordered comparison needs numbers", NULL);
                expression->type = TYPE_BOOL;
            } else if (op == OP_MOD) {
                if (left != TYPE_INT || right != TYPE_INT)
                    semantic_error(checker, "modulo needs adad operands", NULL);
                expression->type = TYPE_INT;
            } else {
                if (!numeric(left) || !numeric(right))
                    semantic_error(checker, "arithmetic needs numbers", NULL);
                expression->type = left == TYPE_FLOAT || right == TYPE_FLOAT ? TYPE_FLOAT : TYPE_INT;
            }
            break;
        default:
            semantic_error(checker, "invalid expression", NULL);
            break;
    }
    return expression->type;
}

static void check_statements(Checker *checker, Ast *statement, int top_level) {
    Name *name;
    Ast *value;
    AstType type;
    int count;
    while (statement && !checker->failed) {
        switch (statement->kind) {
            case AST_FUNCTION:
                if (checker->in_function || !top_level)
                    semantic_error(checker, "functions are only allowed at top level", statement->as.function.name);
                break;
            case AST_DECL:
                if (!top_level) {
                    semantic_error(checker, "variable declarations are only allowed at top level",
                                   statement->as.binding.name);
                    break;
                }
                type = statement->as.binding.type;
                if (type == TYPE_VOID) {
                    semantic_error(checker, "khali cannot be a variable type", statement->as.binding.name);
                    break;
                }
                if (!assignable(type, check_expression(checker, statement->as.binding.value)) && !checker->failed)
                    semantic_error(checker, "incompatible declaration type", statement->as.binding.name);
                if (!checker->failed) add_name(checker, statement->as.binding.name, type, 0);
                break;
            case AST_ARRAY_DECL:
                if (!top_level) {
                    semantic_error(checker, "variable declarations are only allowed at top level", statement->as.array.name);
                    break;
                }
                if (statement->as.array.size <= 0) {
                    semantic_error(checker, "array size must be positive", statement->as.array.name);
                    break;
                }
                count = 0;
                for (value = statement->as.array.values; value; value = value->next) {
                    if (check_expression(checker, value) != TYPE_INT && !checker->failed)
                        semantic_error(checker, "array initializer needs adad values", statement->as.array.name);
                    ++count;
                }
                if (count > statement->as.array.size)
                    semantic_error(checker, "too many array initializers", statement->as.array.name);
                if (!checker->failed) add_name(checker, statement->as.array.name, TYPE_ARRAY, statement->as.array.size);
                break;
            case AST_ASSIGN:
                name = find_name(checker, statement->as.binding.name);
                if (!name) {
                    semantic_error(checker, "variable assigned before declaration",
                                   statement->as.binding.name);
                    break;
                }
                if (!assignable(name->type, check_expression(checker, statement->as.binding.value)) && !checker->failed)
                    semantic_error(checker, "incompatible assignment type", statement->as.binding.name);
                break;
            case AST_ARRAY_ASSIGN:
                name = find_name(checker, statement->as.array_assignment.name);
                if (!name) semantic_error(checker, "variable assigned before declaration", statement->as.array_assignment.name);
                else if (name->type != TYPE_ARRAY) semantic_error(checker, "variable is not an array", statement->as.array_assignment.name);
                if (check_expression(checker, statement->as.array_assignment.index) != TYPE_INT && !checker->failed)
                    semantic_error(checker, "array index must be adad", NULL);
                if (check_expression(checker, statement->as.array_assignment.value) != TYPE_INT && !checker->failed)
                    semantic_error(checker, "array element must be adad", NULL);
                break;
            case AST_PRINT_EXPR:
                for (value = statement->as.expression; value && !checker->failed; value = value->next)
                    check_expression(checker, value);
                break;
            case AST_CALL:
                check_call(checker, statement, 1);
                break;
            case AST_RETURN:
                if (!statement->as.expression) {
                    if (!checker->in_function || checker->return_type != TYPE_VOID)
                        semantic_error(checker, "wapis needs a return value", NULL);
                } else if (checker->in_function) {
                    if (checker->return_type == TYPE_VOID)
                        semantic_error(checker, "khali function cannot return a value", NULL);
                    else if (!assignable(checker->return_type,
                                         check_expression(checker, statement->as.expression)) && !checker->failed)
                        semantic_error(checker, "incompatible return type", NULL);
                } else if (check_expression(checker, statement->as.expression) != TYPE_INT && !checker->failed) {
                    semantic_error(checker, "wapis needs adad", NULL);
                }
                break;
            case AST_PRINT_STRING:
                break;
            case AST_IF:
                type = check_expression(checker, statement->as.conditional.condition);
                if (type != TYPE_INT && type != TYPE_BOOL && !checker->failed)
                    semantic_error(checker, "condition needs adad or muntaqi", NULL);
                check_statements(checker, statement->as.conditional.then_branch, 0);
                check_statements(checker, statement->as.conditional.else_branch, 0);
                break;
            case AST_WHILE:
                type = check_expression(checker, statement->as.loop.condition);
                if (type != TYPE_INT && type != TYPE_BOOL && !checker->failed)
                    semantic_error(checker, "condition needs adad or muntaqi", NULL);
                check_statements(checker, statement->as.loop.body, 0);
                break;
            default:
                semantic_error(checker, "invalid statement", NULL);
                break;
        }
        statement = statement->next;
    }
}

static int always_returns(Ast *statement) {
    for (; statement; statement = statement->next) {
        if (statement->kind == AST_RETURN) return 1;
        if (statement->kind == AST_IF && statement->as.conditional.else_branch &&
            always_returns(statement->as.conditional.then_branch) &&
            always_returns(statement->as.conditional.else_branch)) return 1;
    }
    return 0;
}

int semantic_check(Ast *program) {
    Checker checker = {0};
    Ast *node, *previous, *param;
    Name *global_names;
    Name *next;
    checker.program = program;
    for (node = program; node && !checker.failed; node = node->next) {
        if (node->kind != AST_FUNCTION) continue;
        for (previous = program; previous != node; previous = previous->next)
            if (previous->kind == AST_FUNCTION &&
                strcmp(previous->as.function.name, node->as.function.name) == 0) {
                semantic_error(&checker, "function already declared", node->as.function.name);
                break;
            }
        for (param = node->as.function.params; param && !checker.failed; param = param->next)
            if (param->as.binding.type == TYPE_VOID)
                semantic_error(&checker, "khali cannot be a parameter type", param->as.binding.name);
    }
    check_statements(&checker, program, 1);
    global_names = checker.names;
    for (node = program; node && !checker.failed; node = node->next) {
        if (node->kind != AST_FUNCTION) continue;
        checker.in_function = 1;
        checker.return_type = node->as.function.return_type;
        for (param = node->as.function.params; param && !checker.failed; param = param->next)
            add_name(&checker, param->as.binding.name, param->as.binding.type, 0);
        if (!checker.failed) check_statements(&checker, node->as.function.body, 1);
        if (!checker.failed && checker.return_type != TYPE_VOID &&
            !always_returns(node->as.function.body))
            semantic_error(&checker, "function needs a return value", node->as.function.name);
        while (checker.names != global_names) {
            next = checker.names->next;
            free(checker.names);
            checker.names = next;
        }
        checker.in_function = 0;
    }
    while (checker.names) {
        next = checker.names->next;
        free(checker.names);
        checker.names = next;
    }
    return checker.failed ? 1 : 0;
}

