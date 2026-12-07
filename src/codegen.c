// Converts AST into LLVM IR.
#include "codegen.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Variable Variable;
typedef struct StringConstant StringConstant;

struct Variable {
    const char *name;
    AstType type;
    int size;
    Variable *next;
};

struct StringConstant {
    Ast *node;
    int id;
    size_t length;
    StringConstant *next;
};

typedef struct {
    FILE *output;
    Variable *variables;
    Variable *locals;
    StringConstant *strings;
    Ast *program;
    AstType return_type;
    int in_function;
    int next_temporary;
    int next_label;
    char current_block[64];
    int failed;
} Generator;

typedef struct {
    char text[32];
} Value;

static void codegen_error(Generator *generator, const char *format, ...) {
    va_list arguments;
    if (generator->failed) return;
    fputs("code generation error: ", stderr);
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    fputc('\n', stderr);
    generator->failed = 1;
}

static Variable *find_variable(Generator *generator, const char *name) {
    Variable *variable;
    for (variable = generator->locals; variable; variable = variable->next) {
        if (strcmp(variable->name, name) == 0) return variable;
    }
    for (variable = generator->variables; variable; variable = variable->next) {
        if (strcmp(variable->name, name) == 0) return variable;
    }
    return NULL;
}

static void add_variable(Generator *generator, const char *name, AstType type, int size) {
    Variable *variable;
    Variable **tail = generator->in_function ? &generator->locals : &generator->variables;
    if (find_variable(generator, name)) {
        codegen_error(generator, "variable already declared: %s", name);
        return;
    }
    variable = calloc(1, sizeof(*variable));
    if (!variable) { codegen_error(generator, "out of memory"); return; }
    variable->name = name;
    variable->type = type;
    variable->size = size;
    while (*tail) tail = &(*tail)->next;
    *tail = variable;
}

static void free_variables(Variable **list) {
    while (*list) {
        Variable *next = (*list)->next;
        free(*list);
        *list = next;
    }
}

static char variable_prefix(Generator *generator, const char *name) {
    Variable *variable;
    for (variable = generator->locals; variable; variable = variable->next)
        if (strcmp(variable->name, name) == 0) return '%';
    return '@';
}

static void add_string(Generator *generator, Ast *node) {
    StringConstant *string = calloc(1, sizeof(*string));
    StringConstant **tail;
    if (!string) { codegen_error(generator, "out of memory"); return; }
    string->node = node;
    string->length = strlen(node->as.string) + 1;
    tail = &generator->strings;
    while (*tail) tail = &(*tail)->next;
    if (generator->strings) {
        StringConstant *last = generator->strings;
        while (last->next) last = last->next;
        string->id = last->id + 1;
    }
    *tail = string;
}

static void collect_expression(Generator *generator, Ast *expression) {
    if (!expression) return;
    switch (expression->kind) {
        case AST_STRING: add_string(generator, expression); break;
        case AST_UNARY: collect_expression(generator, expression->as.operation.left); break;
        case AST_BINARY:
            collect_expression(generator, expression->as.operation.left);
            collect_expression(generator, expression->as.operation.right);
            break;
        case AST_INDEX: collect_expression(generator, expression->as.indexed.index); break;
        case AST_CALL: {
            Ast *arg;
            for (arg = expression->as.call.args; arg; arg = arg->next)
                collect_expression(generator, arg);
            break;
        }
        default: break;
    }
}

static void collect_program(Generator *generator, Ast *statement) {
    Ast *item;
    while (statement && !generator->failed) {
        switch (statement->kind) {
            case AST_FUNCTION: {
                Ast *param;
                generator->in_function = 1;
                for (param = statement->as.function.params; param; param = param->next)
                    add_variable(generator, param->as.binding.name, param->as.binding.type, 0);
                collect_program(generator, statement->as.function.body);
                free_variables(&generator->locals);
                generator->in_function = 0;
                break;
            }
            case AST_DECL:
                add_variable(generator, statement->as.binding.name, statement->as.binding.type, 0);
                collect_expression(generator, statement->as.binding.value);
                break;
            case AST_ARRAY_DECL:
                add_variable(generator, statement->as.array.name, TYPE_ARRAY, statement->as.array.size);
                for (item = statement->as.array.values; item; item = item->next) collect_expression(generator, item);
                break;
            case AST_ASSIGN:
                collect_expression(generator, statement->as.binding.value);
                break;
            case AST_ARRAY_ASSIGN:
                collect_expression(generator, statement->as.array_assignment.index);
                collect_expression(generator, statement->as.array_assignment.value);
                break;
            case AST_PRINT_EXPR:
                for (item = statement->as.expression; item; item = item->next) collect_expression(generator, item);
                break;
            case AST_RETURN:
                collect_expression(generator, statement->as.expression);
                break;
            case AST_CALL:
                collect_expression(generator, statement);
                break;
            case AST_IF:
                collect_expression(generator, statement->as.conditional.condition);
                collect_program(generator, statement->as.conditional.then_branch);
                collect_program(generator, statement->as.conditional.else_branch);
                break;
            case AST_WHILE:
                collect_expression(generator, statement->as.loop.condition);
                collect_program(generator, statement->as.loop.body);
                break;
            default:
                break;
        }
        statement = statement->next;
    }
}

static int temporary(Generator *generator) {
    return generator->next_temporary++;
}

static int label(Generator *generator) {
    return generator->next_label++;
}

static void begin_block(Generator *generator, const char *prefix, int number) {
    snprintf(generator->current_block, sizeof(generator->current_block),
             "%s.%d", prefix, number);
    fprintf(generator->output, "\n%s:\n", generator->current_block);
}

static Value immediate(int integer) {
    Value value;
    snprintf(value.text, sizeof(value.text), "%d", integer);
    return value;
}

static Value register_value(int number) {
    Value value;
    snprintf(value.text, sizeof(value.text), "%%t%d", number);
    return value;
}

static StringConstant *find_string(Generator *generator, Ast *node);
static Value emit_expression(Generator *generator, Ast *expression);

static Ast *find_function(Generator *generator, const char *name) {
    Ast *node;
    for (node = generator->program; node; node = node->next)
        if (node->kind == AST_FUNCTION && strcmp(node->as.function.name, name) == 0)
            return node;
    return NULL;
}

static const char *llvm_type(AstType type) {
    if (type == TYPE_VOID) return "void";
    if (type == TYPE_FLOAT) return "double";
    if (type == TYPE_STRING) return "ptr";
    return "i32";
}

static Value as_float(Generator *generator, Value value, AstType type) {
    int id;
    if (type == TYPE_FLOAT) return value;
    id = temporary(generator);
    fprintf(generator->output, "  %%t%d = sitofp i32 %s to double\n", id, value.text);
    return register_value(id);
}

static Value array_pointer(Generator *generator, const char *name, Ast *index) {
    Variable *variable = find_variable(generator, name);
    Value offset = emit_expression(generator, index);
    int low, high, valid, bad, good, address;
    if (!variable || variable->type != TYPE_ARRAY) {
        codegen_error(generator, "undefined array: %s", name);
        return immediate(0);
    }
    low = temporary(generator);
    high = temporary(generator);
    valid = temporary(generator);
    bad = label(generator);
    good = label(generator);
    fprintf(generator->output, "  %%t%d = icmp sge i32 %s, 0\n", low, offset.text);
    fprintf(generator->output, "  %%t%d = icmp slt i32 %s, %d\n", high, offset.text, variable->size);
    fprintf(generator->output, "  %%t%d = and i1 %%t%d, %%t%d\n", valid, low, high);
    fprintf(generator->output, "  br i1 %%t%d, label %%array.ok.%d, label %%array.bad.%d\n", valid, good, bad);
    begin_block(generator, "array.bad", bad);
    fputs("  call i32 (ptr, ...) @printf(ptr @.err.bounds)\n  call void @exit(i32 1)\n  unreachable\n", generator->output);
    begin_block(generator, "array.ok", good);
    address = temporary(generator);
    fprintf(generator->output, "  %%t%d = getelementptr [%d x i32], ptr %cv_%s, i32 0, i32 %s\n",
            address, variable->size, variable_prefix(generator, name), name, offset.text);
    return register_value(address);
}

static Value emit_expression(Generator *generator, Ast *expression) {
    Value left = immediate(0);
    Value right;
    int first;
    int second;
    const char *instruction = NULL;
    if (generator->failed) return left;
    switch (expression->kind) {
        case AST_INT:
        case AST_CHAR:
        case AST_BOOL:
            return immediate(expression->as.integer);
        case AST_FLOAT:
            snprintf(left.text, sizeof(left.text), "%.17e", expression->as.floating);
            return left;
        case AST_STRING: {
            StringConstant *string = find_string(generator, expression);
            if (!string) { codegen_error(generator, "missing string constant"); return left; }
            snprintf(left.text, sizeof(left.text), "@.str.%d", string->id);
            return left;
        }
        case AST_VAR:
            if (!find_variable(generator, expression->as.name)) {
                codegen_error(generator, "undefined variable: %s", expression->as.name);
                return left;
            }
            first = temporary(generator);
            fprintf(generator->output, "  %%t%d = load %s, ptr %cv_%s\n", first,
                    llvm_type(expression->type), variable_prefix(generator, expression->as.name), expression->as.name);
            return register_value(first);
        case AST_CALL: {
            Ast *function = find_function(generator, expression->as.call.name);
            Ast *arg, *param;
            Value *arguments;
            int count = 0, index = 0;
            if (!function) { codegen_error(generator, "undefined function: %s", expression->as.call.name); return left; }
            for (arg = expression->as.call.args; arg; arg = arg->next) ++count;
            arguments = count ? calloc((size_t)count, sizeof(*arguments)) : NULL;
            if (count && !arguments) { codegen_error(generator, "out of memory"); return left; }
            param = function->as.function.params;
            for (arg = expression->as.call.args; arg; arg = arg->next) {
                arguments[index] = emit_expression(generator, arg);
                if (param && param->as.binding.type == TYPE_FLOAT && arg->type != TYPE_FLOAT)
                    arguments[index] = as_float(generator, arguments[index], arg->type);
                if (param) param = param->next;
                ++index;
            }
            first = temporary(generator);
            if (expression->type == TYPE_VOID)
                fprintf(generator->output, "  call void @f_%s(", expression->as.call.name);
            else
                fprintf(generator->output, "  %%t%d = call %s @f_%s(", first,
                        llvm_type(expression->type), expression->as.call.name);
            param = function->as.function.params;
            for (index = 0; index < count; ++index) {
                fprintf(generator->output, "%s%s %s", index ? ", " : "",
                        llvm_type(param->as.binding.type), arguments[index].text);
                param = param->next;
            }
            fputs(")\n", generator->output);
            free(arguments);
            return register_value(first);
        }
        case AST_INDEX:
            left = array_pointer(generator, expression->as.indexed.name, expression->as.indexed.index);
            first = temporary(generator);
            fprintf(generator->output, "  %%t%d = load i32, ptr %s\n", first, left.text);
            return register_value(first);
        case AST_UNARY:
            left = emit_expression(generator, expression->as.operation.left);
            first = temporary(generator);
            if (expression->as.operation.op == OP_NEG) {
                if (expression->type == TYPE_FLOAT)
                    fprintf(generator->output, "  %%t%d = fsub double 0.0, %s\n", first, left.text);
                else
                    fprintf(generator->output, "  %%t%d = sub i32 0, %s\n", first, left.text);
                return register_value(first);
            }
            fprintf(generator->output, "  %%t%d = icmp eq i32 %s, 0\n", first, left.text);
            second = temporary(generator);
            fprintf(generator->output, "  %%t%d = zext i1 %%t%d to i32\n", second, first);
            return register_value(second);
        case AST_BINARY: {
            AstOp operation = expression->as.operation.op;
            left = emit_expression(generator, expression->as.operation.left);
            if (operation == OP_AND || operation == OP_OR) {
                int rhs_label = label(generator);
                int short_label = label(generator);
                int end_label = label(generator);
                int combined;
                int widened;
                char rhs_block[64];
                first = temporary(generator);
                fprintf(generator->output, "  %%t%d = icmp ne i32 %s, 0\n", first, left.text);
                if (operation == OP_AND) {
                    fprintf(generator->output,
                            "  br i1 %%t%d, label %%bool.rhs.%d, label %%bool.short.%d\n",
                            first, rhs_label, short_label);
                } else {
                    fprintf(generator->output,
                            "  br i1 %%t%d, label %%bool.short.%d, label %%bool.rhs.%d\n",
                            first, short_label, rhs_label);
                }
                begin_block(generator, "bool.rhs", rhs_label);
                right = emit_expression(generator, expression->as.operation.right);
                second = temporary(generator);
                fprintf(generator->output, "  %%t%d = icmp ne i32 %s, 0\n", second, right.text);
                snprintf(rhs_block, sizeof(rhs_block), "%s", generator->current_block);
                fprintf(generator->output, "  br label %%bool.end.%d\n", end_label);
                begin_block(generator, "bool.short", short_label);
                fprintf(generator->output, "  br label %%bool.end.%d\n", end_label);
                begin_block(generator, "bool.end", end_label);
                combined = temporary(generator);
                fprintf(generator->output,
                        "  %%t%d = phi i1 [ %%t%d, %%%s ], [ %s, %%bool.short.%d ]\n",
                        combined, second, rhs_block,
                        operation == OP_AND ? "false" : "true", short_label);
                widened = temporary(generator);
                fprintf(generator->output, "  %%t%d = zext i1 %%t%d to i32\n", widened, combined);
                return register_value(widened);
            }

            right = emit_expression(generator, expression->as.operation.right);
            if (expression->as.operation.left->type == TYPE_STRING) {
                first = temporary(generator);
                fprintf(generator->output, "  %%t%d = call i32 @strcmp(ptr %s, ptr %s)\n",
                        first, left.text, right.text);
                second = temporary(generator);
                fprintf(generator->output, "  %%t%d = icmp %s i32 %%t%d, 0\n", second,
                        operation == OP_EQ ? "eq" : "ne", first);
                first = temporary(generator);
                fprintf(generator->output, "  %%t%d = zext i1 %%t%d to i32\n", first, second);
                return register_value(first);
            }
            if (expression->as.operation.left->type == TYPE_FLOAT ||
                expression->as.operation.right->type == TYPE_FLOAT) {
                left = as_float(generator, left, expression->as.operation.left->type);
                right = as_float(generator, right, expression->as.operation.right->type);
            }
            if (operation == OP_DIV || operation == OP_MOD) {
                int zero_test = temporary(generator);
                int zero_label = label(generator);
                int ok_label = label(generator);
                if (expression->type == TYPE_FLOAT)
                    fprintf(generator->output, "  %%t%d = fcmp oeq double %s, 0.0\n", zero_test, right.text);
                else
                    fprintf(generator->output, "  %%t%d = icmp eq i32 %s, 0\n", zero_test, right.text);
                fprintf(generator->output,
                        "  br i1 %%t%d, label %%arith.zero.%d, label %%arith.ok.%d\n",
                        zero_test, zero_label, ok_label);
                begin_block(generator, "arith.zero", zero_label);
                fprintf(generator->output,
                        "  call i32 (ptr, ...) @printf(ptr @.err.%s)\n",
                        operation == OP_DIV ? "division" : "modulo");
                fputs("  call void @exit(i32 1)\n  unreachable\n", generator->output);
                begin_block(generator, "arith.ok", ok_label);
                first = temporary(generator);
                fprintf(generator->output, "  %%t%d = %s %s %s, %s\n", first,
                        expression->type == TYPE_FLOAT ? "fdiv" : operation == OP_DIV ? "sdiv" : "srem",
                        llvm_type(expression->type), left.text, right.text);
                return register_value(first);
            }

            switch (operation) {
                case OP_ADD: instruction = "add"; break;
                case OP_SUB: instruction = "sub"; break;
                case OP_MUL: instruction = "mul"; break;
                default: break;
            }
            if (instruction) {
                first = temporary(generator);
                fprintf(generator->output, "  %%t%d = %s%s %s %s, %s\n", first,
                        expression->type == TYPE_FLOAT ? "f" : "", instruction,
                        llvm_type(expression->type), left.text, right.text);
                return register_value(first);
            }
            switch (operation) {
                case OP_LT: instruction = "slt"; break;
                case OP_LE: instruction = "sle"; break;
                case OP_GT: instruction = "sgt"; break;
                case OP_GE: instruction = "sge"; break;
                case OP_EQ: instruction = "eq"; break;
                case OP_NE: instruction = "ne"; break;
                default: codegen_error(generator, "invalid binary operator"); return left;
            }
            first = temporary(generator);
            if (expression->as.operation.left->type == TYPE_FLOAT ||
                expression->as.operation.right->type == TYPE_FLOAT) {
                const char *predicate = operation == OP_LT ? "olt" : operation == OP_LE ? "ole" :
                    operation == OP_GT ? "ogt" : operation == OP_GE ? "oge" :
                    operation == OP_EQ ? "oeq" : "one";
                fprintf(generator->output, "  %%t%d = fcmp %s double %s, %s\n", first, predicate, left.text, right.text);
            } else {
                fprintf(generator->output, "  %%t%d = icmp %s i32 %s, %s\n", first, instruction, left.text, right.text);
            }
            second = temporary(generator);
            fprintf(generator->output, "  %%t%d = zext i1 %%t%d to i32\n", second, first);
            return register_value(second);
        }
        default:
            codegen_error(generator, "invalid expression node");
            return left;
    }
}

static StringConstant *find_string(Generator *generator, Ast *node) {
    StringConstant *string;
    for (string = generator->strings; string; string = string->next) {
        if (string->node == node) return string;
    }
    return NULL;
}

static int emit_statements(Generator *generator, Ast *statement) {
    Value value;
    int condition;
    int then_label;
    int else_label;
    int end_label;
    int then_terminated;
    int else_terminated;
    Variable *variable;
    Ast *item;
    int index;
    while (statement && !generator->failed) {
        switch (statement->kind) {
            case AST_FUNCTION:
                break;
            case AST_CALL:
                emit_expression(generator, statement);
                break;
            case AST_DECL:
            case AST_ASSIGN:
                variable = find_variable(generator, statement->as.binding.name);
                if (!variable) {
                    codegen_error(generator, "undefined variable: %s", statement->as.binding.name);
                    return 0;
                }
                value = emit_expression(generator, statement->as.binding.value);
                if (variable->type == TYPE_FLOAT && statement->as.binding.value->type != TYPE_FLOAT)
                    value = as_float(generator, value, statement->as.binding.value->type);
                fprintf(generator->output, "  store %s %s, ptr %cv_%s\n",
                        llvm_type(variable->type), value.text,
                        variable_prefix(generator, statement->as.binding.name), statement->as.binding.name);
                break;
            case AST_ARRAY_DECL:
                fprintf(generator->output, "  store [%d x i32] zeroinitializer, ptr %cv_%s\n",
                        statement->as.array.size, variable_prefix(generator, statement->as.array.name), statement->as.array.name);
                index = 0;
                for (item = statement->as.array.values; item; item = item->next) {
                    int address = temporary(generator);
                    value = emit_expression(generator, item);
                    fprintf(generator->output, "  %%t%d = getelementptr [%d x i32], ptr %cv_%s, i32 0, i32 %d\n",
                            address, statement->as.array.size, variable_prefix(generator, statement->as.array.name),
                            statement->as.array.name, index++);
                    fprintf(generator->output, "  store i32 %s, ptr %%t%d\n", value.text, address);
                }
                break;
            case AST_ARRAY_ASSIGN:
                value = array_pointer(generator, statement->as.array_assignment.name,
                                      statement->as.array_assignment.index);
                {
                    Value element = emit_expression(generator, statement->as.array_assignment.value);
                    fprintf(generator->output, "  store i32 %s, ptr %s\n", element.text, value.text);
                }
                break;
            case AST_PRINT_EXPR:
                if (!statement->as.expression->next) {         /* one value: printf("%d\n", v) */
                    value = emit_expression(generator, statement->as.expression);
                    fprintf(generator->output,
                            "  call i32 (ptr, ...) @printf(ptr @.fmt.%s, %s %s)\n",
                            statement->as.expression->type == TYPE_STRING ? "str" :
                            statement->as.expression->type == TYPE_CHAR ? "char" :
                            statement->as.expression->type == TYPE_FLOAT ? "float" : "int",
                            llvm_type(statement->as.expression->type), value.text);
                    break;
                }
                {                                              /* several values: a b c\n */
                    Value *values;
                    int count = 0;
                    for (item = statement->as.expression; item; item = item->next) ++count;
                    values = calloc((size_t)count, sizeof(*values));
                    if (!values) {
                        codegen_error(generator, "out of memory");
                        return 0;
                    }
                    index = 0;                                 /* evaluate every value first */
                    for (item = statement->as.expression; item; item = item->next)
                        values[index++] = emit_expression(generator, item);
                    index = 0;                                 /* then print them */
                    for (item = statement->as.expression; item; item = item->next, ++index) {
                        if (index) fputs("  call i32 (ptr, ...) @printf(ptr @.fmt.space)\n", generator->output);
                        fprintf(generator->output,
                                "  call i32 (ptr, ...) @printf(ptr @.fmt.%s.part, %s %s)\n",
                                item->type == TYPE_STRING ? "str" :
                                item->type == TYPE_CHAR ? "char" :
                                item->type == TYPE_FLOAT ? "float" : "int",
                                llvm_type(item->type), values[index].text);
                    }
                    fputs("  call i32 (ptr, ...) @printf(ptr @.fmt.newline)\n", generator->output);
                    free(values);
                }
                break;
            case AST_IF:
                value = emit_expression(generator, statement->as.conditional.condition);
                condition = temporary(generator);
                then_label = label(generator);
                else_label = label(generator);
                end_label = label(generator);
                fprintf(generator->output, "  %%t%d = icmp ne i32 %s, 0\n", condition, value.text);
                fprintf(generator->output, "  br i1 %%t%d, label %%if.then.%d, label %%if.else.%d\n",
                        condition, then_label, else_label);
                begin_block(generator, "if.then", then_label);
                then_terminated = emit_statements(generator, statement->as.conditional.then_branch);
                if (!then_terminated) fprintf(generator->output, "  br label %%if.end.%d\n", end_label);
                begin_block(generator, "if.else", else_label);
                else_terminated = emit_statements(generator, statement->as.conditional.else_branch);
                if (!else_terminated) fprintf(generator->output, "  br label %%if.end.%d\n", end_label);
                if (then_terminated && else_terminated && statement->as.conditional.else_branch) return 1;
                begin_block(generator, "if.end", end_label);
                break;
            case AST_WHILE:
                then_label = label(generator);
                else_label = label(generator);
                end_label = label(generator);
                fprintf(generator->output, "  br label %%while.cond.%d\n", then_label);
                begin_block(generator, "while.cond", then_label);
                value = emit_expression(generator, statement->as.loop.condition);
                condition = temporary(generator);
                fprintf(generator->output, "  %%t%d = icmp ne i32 %s, 0\n", condition, value.text);
                fprintf(generator->output, "  br i1 %%t%d, label %%while.body.%d, label %%while.end.%d\n",
                        condition, else_label, end_label);
                begin_block(generator, "while.body", else_label);
                if (!emit_statements(generator, statement->as.loop.body)) {
                    fprintf(generator->output, "  br label %%while.cond.%d\n", then_label);
                }
                begin_block(generator, "while.end", end_label);
                break;
            case AST_RETURN:
                if (!statement->as.expression) {
                    fputs("  ret void\n", generator->output);
                    return 1;
                }
                value = emit_expression(generator, statement->as.expression);
                if (generator->return_type == TYPE_FLOAT && statement->as.expression->type != TYPE_FLOAT)
                    value = as_float(generator, value, statement->as.expression->type);
                fprintf(generator->output, "  ret %s %s\n", llvm_type(generator->return_type), value.text);
                return 1;
            default:
                codegen_error(generator, "invalid statement node");
                return 0;
        }
        statement = statement->next;
    }
    return 0;
}

static void emit_escaped_string(FILE *output, const char *text) {
    const unsigned char *character = (const unsigned char *)text;
    while (*character) {
        if (*character >= 32 && *character <= 126 && *character != '"' && *character != '\\') {
            fputc(*character, output);
        } else {
            fprintf(output, "\\%02X", *character);
        }
        ++character;
    }
    fputs("\\00", output);
}

static void free_generator(Generator *generator) {
    free_variables(&generator->locals);
    free_variables(&generator->variables);
    while (generator->strings) {
        StringConstant *next = generator->strings->next;
        free(generator->strings);
        generator->strings = next;
    }
}

static void collect_locals(Generator *generator, Ast *statement) {
    while (statement && !generator->failed) {
        switch (statement->kind) {
            case AST_DECL:
                add_variable(generator, statement->as.binding.name, statement->as.binding.type, 0);
                break;
            case AST_ARRAY_DECL:
                add_variable(generator, statement->as.array.name, TYPE_ARRAY, statement->as.array.size);
                break;
            case AST_IF:
                collect_locals(generator, statement->as.conditional.then_branch);
                collect_locals(generator, statement->as.conditional.else_branch);
                break;
            case AST_WHILE:
                collect_locals(generator, statement->as.loop.body);
                break;
            default: break;
        }
        statement = statement->next;
    }
}

static void emit_function(Generator *generator, Ast *function) {
    Ast *param;
    Variable *variable;
    int terminated;
    generator->in_function = 1;
    generator->return_type = function->as.function.return_type;
    generator->next_temporary = 0;
    generator->next_label = 0;
    for (param = function->as.function.params; param; param = param->next)
        add_variable(generator, param->as.binding.name, param->as.binding.type, 0);
    collect_locals(generator, function->as.function.body);
    if (generator->failed) return;
    fprintf(generator->output, "\ndefine %s @f_%s(",
            llvm_type(generator->return_type), function->as.function.name);
    for (param = function->as.function.params; param; param = param->next)
        fprintf(generator->output, "%s%s %%p_%s", param == function->as.function.params ? "" : ", ",
                llvm_type(param->as.binding.type), param->as.binding.name);
    fputs(") {\nentry:\n", generator->output);
    snprintf(generator->current_block, sizeof(generator->current_block), "entry");
    for (variable = generator->locals; variable; variable = variable->next) {
        if (variable->type == TYPE_ARRAY)
            fprintf(generator->output, "  %%v_%s = alloca [%d x i32]\n", variable->name, variable->size);
        else
            fprintf(generator->output, "  %%v_%s = alloca %s\n", variable->name, llvm_type(variable->type));
    }
    for (param = function->as.function.params; param; param = param->next)
        fprintf(generator->output, "  store %s %%p_%s, ptr %%v_%s\n",
                llvm_type(param->as.binding.type), param->as.binding.name, param->as.binding.name);
    terminated = emit_statements(generator, function->as.function.body);
    if (!terminated && !generator->failed) {
        if (generator->return_type == TYPE_VOID) fputs("  ret void\n", generator->output);
        else fprintf(generator->output, "  ret %s %s\n", llvm_type(generator->return_type),
                     generator->return_type == TYPE_STRING ? "null" :
                     generator->return_type == TYPE_FLOAT ? "0.0" : "0");
    }
    fputs("}\n", generator->output);
    free_variables(&generator->locals);
    generator->in_function = 0;
}

int emit_llvm_ir(FILE *output, Ast *program) {
    Generator generator = {0};
    Variable *variable;
    StringConstant *string;
    Ast *function;
    int terminated;
    generator.output = output;
    generator.program = program;
    generator.return_type = TYPE_INT;
    collect_program(&generator, program);
    if (generator.failed) { free_generator(&generator); return 1; }

    fputs("; Generated by Roman Urdu Compiler\n", output);
    fputs("declare i32 @printf(ptr, ...)\n", output);
    fputs("declare i32 @strcmp(ptr, ptr)\n", output);
    fputs("declare void @exit(i32)\n\n", output);
    fputs("@.fmt.int = private unnamed_addr constant [4 x i8] c\"%d\\0A\\00\"\n", output);
    fputs("@.fmt.str = private unnamed_addr constant [4 x i8] c\"%s\\0A\\00\"\n", output);
    fputs("@.fmt.char = private unnamed_addr constant [4 x i8] c\"%c\\0A\\00\"\n", output);
    fputs("@.fmt.float = private unnamed_addr constant [4 x i8] c\"%g\\0A\\00\"\n", output);
    fputs("@.fmt.int.part = private unnamed_addr constant [3 x i8] c\"%d\\00\"\n", output);
    fputs("@.fmt.str.part = private unnamed_addr constant [3 x i8] c\"%s\\00\"\n", output);
    fputs("@.fmt.char.part = private unnamed_addr constant [3 x i8] c\"%c\\00\"\n", output);
    fputs("@.fmt.float.part = private unnamed_addr constant [3 x i8] c\"%g\\00\"\n", output);
    fputs("@.fmt.space = private unnamed_addr constant [2 x i8] c\" \\00\"\n", output);
    fputs("@.fmt.newline = private unnamed_addr constant [2 x i8] c\"\\0A\\00\"\n", output);
    fputs("@.err.division = private unnamed_addr constant [33 x i8] c\"runtime error: division by zero\\0A\\00\"\n", output);
    fputs("@.err.modulo = private unnamed_addr constant [31 x i8] c\"runtime error: modulo by zero\\0A\\00\"\n", output);
    fputs("@.err.bounds = private unnamed_addr constant [42 x i8] c\"runtime error: array index out of bounds\\0A\\00\"\n", output);
    for (string = generator.strings; string; string = string->next) {
        fprintf(output, "@.str.%d = private unnamed_addr constant [%zu x i8] c\"", string->id, string->length);
        emit_escaped_string(output, string->node->as.string);
        fputs("\"\n", output);
    }
    for (variable = generator.variables; variable; variable = variable->next) {
        if (variable->type == TYPE_ARRAY)
            fprintf(output, "@v_%s = global [%d x i32] zeroinitializer\n", variable->name, variable->size);
        else
            fprintf(output, "@v_%s = global %s %s\n", variable->name, llvm_type(variable->type),
                    variable->type == TYPE_STRING ? "null" : variable->type == TYPE_FLOAT ? "0.0" : "0");
    }
    fputs("\ndefine i32 @main() {\nentry:\n", output);
    snprintf(generator.current_block, sizeof(generator.current_block), "entry");
    terminated = emit_statements(&generator, program);
    if (!terminated && !generator.failed) fputs("  ret i32 0\n", output);
    fputs("}\n", output);
    for (function = program; function && !generator.failed; function = function->next)
        if (function->kind == AST_FUNCTION) emit_function(&generator, function);
    if (ferror(output)) codegen_error(&generator, "could not write LLVM IR");
    free_generator(&generator);
    return generator.failed ? 1 : 0;
}

