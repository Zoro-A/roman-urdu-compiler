# PART 3 — LLVM IR Code Generation (Phase 2), AOT Build, and Testing

**Owner:** Member 3
**Files you must know line by line:**

| File | Lines | What it is |
| --- | --- | --- |
| `include/codegen.h` | 10 | `int emit_llvm_ir(FILE *output, Ast *program);` |
| `src/codegen.c` | 759 | AST → LLVM IR text (globals, functions, arrays, floats, strings) |
| `tests/run_tests.sh` | 164 | 37 end-to-end checks of both modes |
| `tests/programs/*.ru` | — | test inputs (good and bad programs) |
| `Dockerfile`, `.dockerignore`, `.gitattributes` | — | reproducible Arch Linux build |

**One level deep:**
- The `Ast` struct and its kind → union-member table (`include/ast.h`, Part 2 doc B1).
- The semantic checker fills `node->type` for every expression, and you rely on it everywhere.
- `main.c: build_executable()` (Part 1) writes your IR to a `mkstemp` temp file and runs `clang -Wno-override-module -x ir tmp -o out`.

Read `00-project-overview.md` first.

> Updated for the current code. **All IR in this document is real output** of
> `./bin/roman-urdu compile …` (Ubuntu 24.04, clang 18). Every listing was compiled and run, and
> every "what breaks" row was tested by actually changing a copy of `codegen.c`.

---

## A. Theory you must be able to explain

### A1. What LLVM IR is
- LLVM IR is a typed, low-level, **target-independent** intermediate representation: a kind of portable assembly.
- We write it as **text** (`.ll`). Clang/LLVM then optimises it, selects instructions, allocates registers and emits object code for the host CPU.
- **Why LLVM IR and not x86 assembly?**
  - It is portable (x86, ARM …).
  - The optimiser comes for free.
  - We don't have to write register allocation or a calling convention.
  - The output is readable, so it is easy to check.
- **AOT vs JIT:**
  - We compile **ahead of time**: `clang` produces an executable file.
  - A JIT would compile in memory at run time. `lli program.ll` can JIT-run our IR without any change to the generator.

### A2. Structure of a module
```
; comment
declare i32 @printf(ptr, ...)          ; external C functions we call
@.fmt.int = private unnamed_addr constant [4 x i8] c"%d\0A\00"   ; global constant data
@v_x = global i32 0                    ; a global variable (our top-level variables)
define i32 @main() { ... }             ; function definitions
define i32 @f_jama(i32 %p_a, i32 %p_b) { ... }
```
- `@name` is global (functions, global variables, constants). `%name` is local to a function.
- Types we use:

  | Type | Used for |
  | --- | --- |
  | `i1` | comparison results |
  | `i8` | bytes of strings |
  | `i32` | `adad`, `harf`, `muntaqi` |
  | `double` | `ishariya` |
  | `ptr` | `jumla`, and every address |
  | `[N x i32]` | `fehrist` |
  | `void` | `khali` |

- `private` means the symbol is not visible outside this module. `unnamed_addr` means the address itself doesn't matter, so constants can be merged.

### A3. SSA, basic blocks, terminators, CFG
- **SSA (Static Single Assignment):** every `%name` is assigned exactly once. That is why we create a fresh temporary `%tN` for every intermediate result.
- A **basic block** is a label, then straight-line instructions, then exactly **one terminator** (`br`, `ret`, `unreachable`).
  - In the text format, an instruction written after a terminator simply starts a new *unnamed* block.
  - A label written while the current block has no terminator is a parse error.
- The blocks and the `br` edges form the **control-flow graph** (CFG).
- The first block of a function is `entry`.

### A4. Variables: memory form (`alloca`/`load`/`store`) and globals
- SSA values can't be reassigned, but our variables change (`x = x + 1`). So each variable lives in **memory**: every read is a `load` and every write is a `store`.
- **Top-level variables become LLVM globals** `@v_name`.
  - Functions must be able to read and write them; an `alloca` in `@main` would be invisible to `@f_…`.
  - They are created zero-filled: `global i32 0`, `global double 0.0`, `global ptr null`, `global [3 x i32] zeroinitializer`.
  - The real initial value is **stored by `@main` at the point of the declaration**.
- **Parameters and locals become `alloca`s** in the function's `entry` block, named `%v_name`.
  - Incoming parameter values arrive as `%p_name` and are stored into `%v_name` straight away.
  - This makes parameters ordinary, assignable variables.
- Clang's **mem2reg** pass later turns these allocas into SSA registers and phi nodes.

### A5. Phi nodes
- Example: `%t4 = phi i1 [ %t3, %bool.rhs.0 ], [ false, %bool.short.1 ]` means:
  - if we arrived from `bool.rhs.0`, the value is `%t3`;
  - if we arrived from `bool.short.1`, the value is `false`.
- `&&` and `||` need a phi because their result comes from two different paths.
- Each `[value, block]` pair must name an **actual predecessor block**.

### A6. Instruction mapping (our three-address code)
| Source | IR |
| --- | --- |
| int `+ - *` | `add`/`sub`/`mul i32` |
| float `+ - *` | `fadd`/`fsub`/`fmul double` |
| int `/ %` | `sdiv`/`srem i32` (signed) after a zero check |
| float `/` | `fdiv double` after `fcmp oeq … 0.0` check |
| int/char/bool compare | `icmp slt/sle/sgt/sge/eq/ne i32` + `zext i1 → i32` |
| float compare | `fcmp olt/ole/ogt/oge/oeq/one double` + `zext` |
| `jumla == jumla` | `call i32 @strcmp(ptr, ptr)` + `icmp eq/ne` + `zext` |
| int → float | `sitofp i32 … to double` |
| unary `-` | `sub i32 0, x` / `fsub double 0.0, x` |
| `!x` | `icmp eq i32 x, 0` + `zext` |
| `v[i]` | bounds check + `getelementptr [N x i32], ptr @v_v, i32 0, i32 i` + `load` |
| call | `call <ret> @f_name(<type> arg, …)` |
| `dikhao` | `call i32 (ptr, ...) @printf(ptr @.fmt.X, <type> value)` |

### A7. Clang does not verify `-x ir` input
- Clang's internal command line for our build contains `-disable-llvm-verifier`.
  - So IR that is **invalid** (for example a phi naming a wrong predecessor) is not rejected cleanly: clang may crash, or produce a program with undefined behaviour.
- To check IR properly, run `llvm-as-18 file.ll -o /dev/null` or `opt-18 -passes=verify file.ll`.
  - These print messages like `PHI node entries do not match predecessors!`.
- That is why the generator must be careful to emit valid IR every time.

---

## B. Line-by-line walkthrough of `src/codegen.c`

### B1. Data structures
```c
struct Variable {
    const char *name;     // borrowed from the AST
    AstType type;         // declared type (TYPE_ARRAY for fehrist)
    int size;             // array length
    Variable *next;
};
struct StringConstant {
    Ast *node;            // the AST_STRING node it belongs to (identity, not text)
    int id;               // N in @.str.N
    size_t length;        // bytes including the final \0
    StringConstant *next;
};
typedef struct {
    FILE *output;
    Variable *variables;  // globals (top-level declarations)
    Variable *locals;     // params + locals of the function being generated
    StringConstant *strings;
    Ast *program;         // to find functions
    AstType return_type;  // of the function being generated (TYPE_INT for @main)
    int in_function;      // 1 → add_variable puts names into `locals`
    int next_temporary;   // %tN counter
    int next_label;       // block-label counter
    char current_block[64]; // name of the block we are currently writing into
    int failed;
} Generator;
typedef struct {
    char text[32];        // an operand as text: "42", "%t7", "@.str.0", "2.50000000000000000e+00"
} Value;
```
**A `Value` is just text:** an immediate number, a temporary, or a global. Literals never emit an instruction; they are used directly as operands.

### B2. Helpers
```c
static void codegen_error(Generator *generator, const char *format, ...) {   // printf-style, first error only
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
    for (variable = generator->locals; variable; variable = variable->next) {          // locals first
        if (strcmp(variable->name, name) == 0) return variable;
    }
    for (variable = generator->variables; variable; variable = variable->next) {       // then globals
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
    while (*tail) tail = &(*tail)->next;       // append at the END → source order in the output
    *tail = variable;
}

static void free_variables(Variable **list) {
    while (*list) {
        Variable *next = (*list)->next;
        free(*list);
        *list = next;                          // leaves the list head NULL
    }
}

static char variable_prefix(Generator *generator, const char *name) {
    Variable *variable;
    for (variable = generator->locals; variable; variable = variable->next)
        if (strcmp(variable->name, name) == 0) return '%';    // local → %v_x
    return '@';                                               // global → @v_x
}
```
The `Variable **tail` (pointer to pointer) lets one loop append to either list, including an empty one.

```c
static void add_string(Generator *generator, Ast *node) {
    StringConstant *string = calloc(1, sizeof(*string));
    StringConstant **tail;
    if (!string) { codegen_error(generator, "out of memory"); return; }
    string->node = node;
    string->length = strlen(node->as.string) + 1;          // +1 for the \00 terminator
    tail = &generator->strings;
    while (*tail) tail = &(*tail)->next;
    if (generator->strings) {                              // id = last id + 1 (first is 0, from calloc)
        StringConstant *last = generator->strings;
        while (last->next) last = last->next;
        string->id = last->id + 1;
    }
    *tail = string;
}
```

### B3. The pre-pass: `collect_expression` / `collect_program`
LLVM needs every global (strings, global variables) defined at module level, and our generator writes the module top to bottom in one go. So before printing anything, we walk the whole program once to find:
- every **string literal** (`AST_STRING`), which becomes `@.str.N`;
- every **top-level variable**, which becomes `@v_name`.
```c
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
                generator->in_function = 1;                       // params/locals go to `locals` …
                for (param = statement->as.function.params; param; param = param->next)
                    add_variable(generator, param->as.binding.name, param->as.binding.type, 0);
                collect_program(generator, statement->as.function.body);   // … strings inside the body are collected
                free_variables(&generator->locals);               // … and the locals are thrown away again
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
            case AST_PRINT_EXPR:                                  // every value of dikhao(a, b, c)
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
```
- Strings are numbered in the order this walk meets them. In `functions.ru` the only literal is `"Salam"` inside `greeting`, so it becomes `@.str.0`.
- Inside a function body `in_function` is 1, so local `AST_DECL`s go to `locals` (then freed) and **not** to the globals.
- A string is found later by **node identity**: `find_string` compares `string->node == node`. So two identical literals get two separate constants. This is simple and always correct.

### B4. Counters, blocks, types
```c
static int temporary(Generator *generator) { return generator->next_temporary++; }   // %t0, %t1, ...
static int label(Generator *generator)     { return generator->next_label++; }       // if.then.0, ...

static void begin_block(Generator *generator, const char *prefix, int number) {
    snprintf(generator->current_block, sizeof(generator->current_block),
             "%s.%d", prefix, number);
    fprintf(generator->output, "\n%s:\n", generator->current_block);     // e.g. "\nwhile.cond.0:\n"
}

static Value immediate(int integer) {
    Value value;
    snprintf(value.text, sizeof(value.text), "%d", integer);
    return value;
}

static Value register_value(int number) {
    Value value;
    snprintf(value.text, sizeof(value.text), "%%t%d", number);         // %% → a literal %
    return value;
}

static Ast *find_function(Generator *generator, const char *name) {    // only top-level AST_FUNCTION nodes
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
    return "i32";                         // adad, harf, muntaqi (and arrays' element type)
}

static Value as_float(Generator *generator, Value value, AstType type) {
    int id;
    if (type == TYPE_FLOAT) return value;                               // already a double
    id = temporary(generator);
    fprintf(generator->output, "  %%t%d = sitofp i32 %s to double\n", id, value.text);   // signed int → float
    return register_value(id);
}
```
- **Both counters are reset to 0 at the start of every function** (in `emit_function`). Each function therefore has its own `%t0`, `if.then.0` …, which is allowed because local names are per function in LLVM.
- Labels are allocated **before** the jumps that use them are printed. That is how we avoid back-patching.
- `harf` and `muntaqi` are `i32` too. This is the simplest choice, and `printf("%c")` takes an int anyway.

### B5. `array_pointer`: bounds-checked address of `v[i]`
```c
static Value array_pointer(Generator *generator, const char *name, Ast *index) {
    Variable *variable = find_variable(generator, name);
    Value offset = emit_expression(generator, index);                 // the index value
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
    fprintf(generator->output, "  %%t%d = icmp sge i32 %s, 0\n", low, offset.text);             // i >= 0
    fprintf(generator->output, "  %%t%d = icmp slt i32 %s, %d\n", high, offset.text, variable->size); // i < N
    fprintf(generator->output, "  %%t%d = and i1 %%t%d, %%t%d\n", valid, low, high);
    fprintf(generator->output, "  br i1 %%t%d, label %%array.ok.%d, label %%array.bad.%d\n", valid, good, bad);
    begin_block(generator, "array.bad", bad);
    fputs("  call i32 (ptr, ...) @printf(ptr @.err.bounds)\n  call void @exit(i32 1)\n  unreachable\n", generator->output);
    begin_block(generator, "array.ok", good);
    address = temporary(generator);
    fprintf(generator->output, "  %%t%d = getelementptr [%d x i32], ptr %cv_%s, i32 0, i32 %s\n",
            address, variable->size, variable_prefix(generator, name), name, offset.text);
    return register_value(address);                                    // a ptr to the element
}
```
- `getelementptr [N x i32], ptr @v_v, i32 0, i32 i`:
  - the first index, `0`, steps through the pointer to "the array object itself";
  - the second index, `i`, selects element `i`.
- GEP only **computes an address**. `load` and `store` are what access memory.
- `unreachable` after `exit` tells LLVM that control never continues. It is also the block's terminator.
- The native message has no array name (the interpreter's message has one). This is a known difference.

### B6. `emit_expression`: returns the `Value` holding the result
```c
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
            return immediate(expression->as.integer);       // 42, 65 for 'A', 1 for sach
        case AST_FLOAT:
            snprintf(left.text, sizeof(left.text), "%.17e", expression->as.floating);   // 3.75 → 3.75000000000000000e+00
            return left;
        case AST_STRING: {
            StringConstant *string = find_string(generator, expression);
            if (!string) { codegen_error(generator, "missing string constant"); return left; }
            snprintf(left.text, sizeof(left.text), "@.str.%d", string->id);               // a ptr to the constant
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
```
- `%.17e` prints a double with 17 significant digits. That is enough to round-trip any `double` exactly, and LLVM accepts this decimal exponent form.
- The load type comes from `expression->type`, which the semantic checker wrote.

```c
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
            for (arg = expression->as.call.args; arg; arg = arg->next) {      // 1) evaluate all arguments first
                arguments[index] = emit_expression(generator, arg);
                if (param && param->as.binding.type == TYPE_FLOAT && arg->type != TYPE_FLOAT)
                    arguments[index] = as_float(generator, arguments[index], arg->type);   // widen
                if (param) param = param->next;
                ++index;
            }
            first = temporary(generator);
            if (expression->type == TYPE_VOID)
                fprintf(generator->output, "  call void @f_%s(", expression->as.call.name);   // no result name
            else
                fprintf(generator->output, "  %%t%d = call %s @f_%s(", first,
                        llvm_type(expression->type), expression->as.call.name);
            param = function->as.function.params;
            for (index = 0; index < count; ++index) {                         // 2) then print the call line
                fprintf(generator->output, "%s%s %s", index ? ", " : "",
                        llvm_type(param->as.binding.type), arguments[index].text);
                param = param->next;
            }
            fputs(")\n", generator->output);
            free(arguments);
            return register_value(first);
        }
```
- **Why store the argument Values in an array?** Evaluating an argument may print instructions (loads, adds …). Those must all come *before* the `call` line, so we cannot print the call while we are still evaluating.
- A `void` call gets no `%tN =`, because LLVM forbids naming a void result.
  - The temporary number is still consumed. That is harmless, because `%tN` are *named* values and gaps are allowed.
- **The `@f_` prefix** on every user function means a Roman Urdu function called `main`, `printf` or `exit` can never collide with `@main` or the C library.

```c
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
            fprintf(generator->output, "  %%t%d = icmp eq i32 %s, 0\n", first, left.text);   // !x  ==  (x == 0)
            second = temporary(generator);
            fprintf(generator->output, "  %%t%d = zext i1 %%t%d to i32\n", second, first);
            return register_value(second);
```

**`&&` / `||` with short-circuit and a phi:**
```c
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
                            first, rhs_label, short_label);                 // true → evaluate right
                } else {
                    fprintf(generator->output,
                            "  br i1 %%t%d, label %%bool.short.%d, label %%bool.rhs.%d\n",
                            first, short_label, rhs_label);                 // true → skip right
                }
                begin_block(generator, "bool.rhs", rhs_label);
                right = emit_expression(generator, expression->as.operation.right);
                second = temporary(generator);
                fprintf(generator->output, "  %%t%d = icmp ne i32 %s, 0\n", second, right.text);
                snprintf(rhs_block, sizeof(rhs_block), "%s", generator->current_block);   // AFTER the right operand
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
```
**Why is `rhs_block` copied from `current_block` *after* emitting the right operand?**
- The right operand can create blocks of its own:
  - `a && (10 / b)` adds `arith.zero`/`arith.ok`;
  - `a && v[i]` adds `array.bad`/`array.ok`;
  - `a && (b || c)` adds its own `bool.*` blocks.
- The phi must name the block that actually jumps to `bool.end`. That is the **last** block of the right operand, not `bool.rhs.N`.
- Tested on `a && (10 / b)` with `bool.rhs.N` hard-coded:
  - `llvm-as` reports "PHI node entries do not match predecessors!";
  - `clang -x ir` (no verifier) **crashed**.

**Strings, float promotion, division:**
```c
            right = emit_expression(generator, expression->as.operation.right);
            if (expression->as.operation.left->type == TYPE_STRING) {                    // jumla == / !=
                first = temporary(generator);
                fprintf(generator->output, "  %%t%d = call i32 @strcmp(ptr %s, ptr %s)\n", first, left.text, right.text);
                second = temporary(generator);
                fprintf(generator->output, "  %%t%d = icmp %s i32 %%t%d, 0\n", second, operation == OP_EQ ? "eq" : "ne", first);
                first = temporary(generator);
                fprintf(generator->output, "  %%t%d = zext i1 %%t%d to i32\n", first, second);
                return register_value(first);
            }
            if (expression->as.operation.left->type == TYPE_FLOAT ||
                expression->as.operation.right->type == TYPE_FLOAT) {                     // mixed → both double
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
                fprintf(generator->output, "  br i1 %%t%d, label %%arith.zero.%d, label %%arith.ok.%d\n",
                        zero_test, zero_label, ok_label);
                begin_block(generator, "arith.zero", zero_label);
                fprintf(generator->output, "  call i32 (ptr, ...) @printf(ptr @.err.%s)\n",
                        operation == OP_DIV ? "division" : "modulo");
                fputs("  call void @exit(i32 1)\n  unreachable\n", generator->output);
                begin_block(generator, "arith.ok", ok_label);
                first = temporary(generator);
                fprintf(generator->output, "  %%t%d = %s %s %s, %s\n", first,
                        expression->type == TYPE_FLOAT ? "fdiv" : operation == OP_DIV ? "sdiv" : "srem",
                        llvm_type(expression->type), left.text, right.text);
                return register_value(first);
            }
```
- Short-circuit is only for `&&`/`||`. For strings and arithmetic the right operand is emitted normally, before any check.
- `strcmp` returns 0 when the strings are equal.
- **Why `sdiv`/`srem` and not `udiv`/`urem`?** Our integers are signed. Tested: with `udiv`, `(0 - 7) / 2` printed `2147483644` instead of `-3`.
- **Why `fcmp oeq`?** `o` means *ordered*: the result is false if either operand is NaN. We treat `x / 0.0` as an error, like integer division, instead of producing `inf`.
- There is no constant folding: `value / 2` with a float `value` emits `sitofp i32 2 to double`.

**Arithmetic and comparisons:**
```c
            switch (operation) {
                case OP_ADD: instruction = "add"; break;
                case OP_SUB: instruction = "sub"; break;
                case OP_MUL: instruction = "mul"; break;
                default: break;
            }
            if (instruction) {
                first = temporary(generator);
                fprintf(generator->output, "  %%t%d = %s%s %s %s, %s\n", first,
                        expression->type == TYPE_FLOAT ? "f" : "", instruction,          // add → fadd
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
            fprintf(generator->output, "  %%t%d = zext i1 %%t%d to i32\n", second, first);   // i1 → i32 (0/1)
            return register_value(second);
```
- Comparisons produce `i1`. Our language stores booleans as `i32`, so we `zext` (zero-extend).
- The `f` prefix trick: `fadd`, `fsub` and `fmul` are the float versions of `add`, `sub` and `mul`.

### B7. `emit_statements`: returns 1 if the list ended with a terminator
```c
    while (statement && !generator->failed) {
        switch (statement->kind) {
            case AST_FUNCTION:
                break;                                    // functions are emitted separately, after @main
            case AST_CALL:
                emit_expression(generator, statement);    // call statement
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
                                      statement->as.array_assignment.index);      // index + bounds check FIRST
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
```
- **`dikhao` with one value** uses the old single `printf` with a `\n` format, so its IR is unchanged.
  **With several values** (`dikhao("Factorial ye ha", factorial)`), all values are evaluated first
  (same reason as call arguments: their instructions must come before the `printf`s, and an error in
  a later value must stop the line before anything is printed). Then one `printf` per value uses the
  `.part` formats (no newline), `@.fmt.space` goes between them, and `@.fmt.newline` ends the line.
- Array initialiser indices are **literals 0, 1, 2 …**, and the checker guarantees `count ≤ size`. So no bounds check is needed there.
- `store [N x i32] zeroinitializer` resets the array every time the declaration runs (once, at top level).
- For a **variadic** function such as `printf`, the call must spell out the function type: `call i32 (ptr, ...) @printf(...)`.

```c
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
                then_label = label(generator);      // reused variable names: cond
                else_label = label(generator);      //                        body
                end_label = label(generator);       //                        end
                fprintf(generator->output, "  br label %%while.cond.%d\n", then_label);
                begin_block(generator, "while.cond", then_label);
                value = emit_expression(generator, statement->as.loop.condition);
                condition = temporary(generator);
                fprintf(generator->output, "  %%t%d = icmp ne i32 %s, 0\n", condition, value.text);
                fprintf(generator->output, "  br i1 %%t%d, label %%while.body.%d, label %%while.end.%d\n",
                        condition, else_label, end_label);
                begin_block(generator, "while.body", else_label);
                if (!emit_statements(generator, statement->as.loop.body)) {
                    fprintf(generator->output, "  br label %%while.cond.%d\n", then_label);   // back edge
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
```
- `if.else.N` is **always** emitted, even without `warna`; then it just jumps to `if.end`. This is simpler than special-casing it, and the optimiser deletes the empty block.
- If a branch ended with `ret`, no `br` is added after it.
  - Without this check the output is still accepted: the stray `br` just starts a new unnamed, dead block.
  - The check keeps the IR clean.
- If **both** branches returned and there is an `else`, `if.end` would have no predecessors. We return 1 so the caller knows the list is terminated and doesn't add a `br` or a default `ret`.
- **`AST_RETURN` returns 1 immediately**, so statements written after `wapis` in the same list are never emitted; they are dead code.
  - Tested: with the `return 1` removed, the dead code is emitted into an unnamed block. The IR still verifies, and the output is unchanged.
- **`while.cond` is entered by an explicit `br`**, because the previous block needs a terminator (LLVM has no fall-through between blocks). The condition is re-evaluated on every iteration through the back edge.

### B8. Output helpers, functions, and the driver
```c
static void emit_escaped_string(FILE *output, const char *text) {
    const unsigned char *character = (const unsigned char *)text;
    while (*character) {
        if (*character >= 32 && *character <= 126 && *character != '"' && *character != '\\') {
            fputc(*character, output);                     // printable ASCII as-is
        } else {
            fprintf(output, "\\%02X", *character);         // everything else as \XX hex: \0A, \09, \22
        }
        ++character;
    }
    fputs("\\00", output);                                  // C strings need the terminator
}

static void collect_locals(Generator *generator, Ast *statement) {      // locals of one function body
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
    generator->next_temporary = 0;                       // fresh %t0 …
    generator->next_label = 0;                           // fresh if.then.0 …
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
    for (variable = generator->locals; variable; variable = variable->next) {           // ALL allocas in entry
        if (variable->type == TYPE_ARRAY)
            fprintf(generator->output, "  %%v_%s = alloca [%d x i32]\n", variable->name, variable->size);
        else
            fprintf(generator->output, "  %%v_%s = alloca %s\n", variable->name, llvm_type(variable->type));
    }
    for (param = function->as.function.params; param; param = param->next)              // copy params into their slots
        fprintf(generator->output, "  store %s %%p_%s, ptr %%v_%s\n",
                llvm_type(param->as.binding.type), param->as.binding.name, param->as.binding.name);
    terminated = emit_statements(generator, function->as.function.body);
    if (!terminated && !generator->failed) {                                             // safety-net terminator
        if (generator->return_type == TYPE_VOID) fputs("  ret void\n", generator->output);
        else fprintf(generator->output, "  ret %s %s\n", llvm_type(generator->return_type),
                     generator->return_type == TYPE_STRING ? "null" :
                     generator->return_type == TYPE_FLOAT ? "0.0" : "0");
    }
    fputs("}\n", generator->output);
    free_variables(&generator->locals);
    generator->in_function = 0;
}
```
- **Why are all the allocas in `entry`?** An `alloca` inside a loop would allocate new stack space on every iteration. Allocas in the entry block are also the ones `mem2reg` promotes to registers.
- **Why both `%p_x` and `%v_x`?** Parameters are SSA values, so they are read-only. Storing them into an `alloca` makes them assignable like any other variable.
- The default `ret` is the implicit return of a `khali` function. For other types, the semantic checker already guarantees a `wapis` on every path, so here it is only a safety net.

```c
int emit_llvm_ir(FILE *output, Ast *program) {
    Generator generator = {0};
    Variable *variable;
    StringConstant *string;
    Ast *function;
    int terminated;
    generator.output = output;
    generator.program = program;
    generator.return_type = TYPE_INT;                     // @main returns i32
    collect_program(&generator, program);                 // PASS 1: strings + globals
    if (generator.failed) { free_generator(&generator); return 1; }

    fputs("; Generated by Roman Urdu Compiler\n", output);
    fputs("declare i32 @printf(ptr, ...)\n", output);
    fputs("declare i32 @strcmp(ptr, ptr)\n", output);
    fputs("declare void @exit(i32)\n\n", output);
    fputs("@.fmt.int = private unnamed_addr constant [4 x i8] c\"%d\\0A\\00\"\n", output);
    fputs("@.fmt.str = private unnamed_addr constant [4 x i8] c\"%s\\0A\\00\"\n", output);
    fputs("@.fmt.char = private unnamed_addr constant [4 x i8] c\"%c\\0A\\00\"\n", output);
    fputs("@.fmt.float = private unnamed_addr constant [4 x i8] c\"%g\\0A\\00\"\n", output);
    fputs("@.fmt.int.part = private unnamed_addr constant [3 x i8] c\"%d\\00\"\n", output);     // no newline:
    fputs("@.fmt.str.part = private unnamed_addr constant [3 x i8] c\"%s\\00\"\n", output);     // used by
    fputs("@.fmt.char.part = private unnamed_addr constant [3 x i8] c\"%c\\00\"\n", output);    // dikhao(a, b)
    fputs("@.fmt.float.part = private unnamed_addr constant [3 x i8] c\"%g\\00\"\n", output);
    fputs("@.fmt.space = private unnamed_addr constant [2 x i8] c\" \\00\"\n", output);
    fputs("@.fmt.newline = private unnamed_addr constant [2 x i8] c\"\\0A\\00\"\n", output);
    fputs("@.err.division = private unnamed_addr constant [33 x i8] c\"runtime error: division by zero\\0A\\00\"\n", output);
    fputs("@.err.modulo = private unnamed_addr constant [31 x i8] c\"runtime error: modulo by zero\\0A\\00\"\n", output);
    fputs("@.err.bounds = private unnamed_addr constant [42 x i8] c\"runtime error: array index out of bounds\\0A\\00\"\n", output);
    for (string = generator.strings; string; string = string->next) {                 // @.str.N
        fprintf(output, "@.str.%d = private unnamed_addr constant [%zu x i8] c\"", string->id, string->length);
        emit_escaped_string(output, string->node->as.string);
        fputs("\"\n", output);
    }
    for (variable = generator.variables; variable; variable = variable->next) {       // @v_name globals
        if (variable->type == TYPE_ARRAY)
            fprintf(output, "@v_%s = global [%d x i32] zeroinitializer\n", variable->name, variable->size);
        else
            fprintf(output, "@v_%s = global %s %s\n", variable->name, llvm_type(variable->type),
                    variable->type == TYPE_STRING ? "null" : variable->type == TYPE_FLOAT ? "0.0" : "0");
    }
    fputs("\ndefine i32 @main() {\nentry:\n", output);                                  // PASS 2: @main
    snprintf(generator.current_block, sizeof(generator.current_block), "entry");
    terminated = emit_statements(&generator, program);
    if (!terminated && !generator.failed) fputs("  ret i32 0\n", output);               // implicit wapis 0
    fputs("}\n", output);
    for (function = program; function && !generator.failed; function = function->next)  // then every @f_
        if (function->kind == AST_FUNCTION) emit_function(&generator, function);
    if (ferror(output)) codegen_error(&generator, "could not write LLVM IR");
    free_generator(&generator);
    return generator.failed ? 1 : 0;
}
```
**Byte counts (count them on paper):**
- `%d\n\0` = 4 bytes, so `[4 x i8]` (same for `%s`, `%c` and `%g`).
- The `.part` formats have no newline: `%d\0` = **3** bytes. `" \0"` and `"\n\0"` = **2** bytes.
- `runtime error: division by zero` = 15 + 16 = 31 characters, + `\n` + `\0` = **33**.
- `runtime error: modulo by zero` = 15 + 14 = 29, + 2 = **31**.
- `runtime error: array index out of bounds` = 15 + 25 = 40, + 2 = **42**.
- `@.str.N` is `strlen + 1` (no newline; `printf("%s\n")` adds it). So `"Salam"` is `[6 x i8]`.

In the C source, `%%` prints `%`, and `\\0A` prints the two characters `\0A`, which LLVM reads as one byte, 0x0A (newline).

---

## C. Real IR traces (copied from `compile` output)

### C1. `examples/factorial.ru` (globals + while loop + a two-value `dikhao`)
```llvm
@.str.0 = private unnamed_addr constant [16 x i8] c"Factorial ye ha\00"
@v_n = global i32 0
@v_factorial = global i32 0

define i32 @main() {
entry:
  store i32 5, ptr @v_n
  store i32 1, ptr @v_factorial
  br label %while.cond.0

while.cond.0:
  %t0 = load i32, ptr @v_n
  %t1 = icmp sgt i32 %t0, 1
  %t2 = zext i1 %t1 to i32
  %t3 = icmp ne i32 %t2, 0
  br i1 %t3, label %while.body.1, label %while.end.2

while.body.1:
  %t4 = load i32, ptr @v_factorial
  %t5 = load i32, ptr @v_n
  %t6 = mul i32 %t4, %t5
  store i32 %t6, ptr @v_factorial
  %t7 = load i32, ptr @v_n
  %t8 = sub i32 %t7, 1
  store i32 %t8, ptr @v_n
  br label %while.cond.0

while.end.2:
  %t9 = load i32, ptr @v_factorial
  call i32 (ptr, ...) @printf(ptr @.fmt.str.part, ptr @.str.0)     ; dikhao("Factorial ye ha", factorial)
  call i32 (ptr, ...) @printf(ptr @.fmt.space)
  call i32 (ptr, ...) @printf(ptr @.fmt.int.part, i32 %t9)
  call i32 (ptr, ...) @printf(ptr @.fmt.newline)
  ret i32 0
}
```
CFG: `entry → while.cond.0 ⇄ while.body.1`, and `while.cond.0 → while.end.2`. The final `ret i32 0` comes from the program's own `wapis 0`.
Output: `Factorial ye ha 120`. `"Factorial ye ha"` is 15 characters + `\0` = `[16 x i8]`.

### C2. Short-circuit: `adad a = 1 kardo  adad b = 0 kardo  dikhao(a && b) kardo`
```llvm
entry:
  store i32 1, ptr @v_a
  store i32 0, ptr @v_b
  %t0 = load i32, ptr @v_a
  %t1 = icmp ne i32 %t0, 0
  br i1 %t1, label %bool.rhs.0, label %bool.short.1

bool.rhs.0:
  %t2 = load i32, ptr @v_b
  %t3 = icmp ne i32 %t2, 0
  br label %bool.end.2

bool.short.1:
  br label %bool.end.2

bool.end.2:
  %t4 = phi i1 [ %t3, %bool.rhs.0 ], [ false, %bool.short.1 ]
  %t5 = zext i1 %t4 to i32
  call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %t5)
  ret i32 0
```
For `||`, the `br` targets are swapped and the phi constant is `true`.

### C3. Division: `adad zero = 0 kardo  dikhao(10 / zero) kardo`
```llvm
entry:
  store i32 0, ptr @v_zero
  %t0 = load i32, ptr @v_zero
  %t1 = icmp eq i32 %t0, 0
  br i1 %t1, label %arith.zero.0, label %arith.ok.1

arith.zero.0:
  call i32 (ptr, ...) @printf(ptr @.err.division)
  call void @exit(i32 1)
  unreachable

arith.ok.1:
  %t2 = sdiv i32 10, %t0
  call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %t2)
  ret i32 0
```
Note that `10` stays an immediate: `AST_INT` never emits an instruction.

### C4. `examples/functions.ru` (functions, recursion, float, string, khali)
```llvm
@.str.0 = private unnamed_addr constant [6 x i8] c"Salam\00"
@v_base = global i32 0

define i32 @main() {
entry:
  store i32 2, ptr @v_base
  %t0 = load i32, ptr @v_base
  %t1 = call i32 @f_jama(i32 %t0, i32 3)
  call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %t1)
  %t2 = call i32 @f_factorial(i32 5)
  call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %t2)
  %t3 = sitofp i32 7 to double                 ; half(7): adad argument → ishariya parameter
  %t4 = call double @f_half(double %t3)
  call i32 (ptr, ...) @printf(ptr @.fmt.float, double %t4)
  %t5 = call ptr @f_greeting()
  call void @f_announce(ptr %t5)               ; khali call: no %t =
  ret i32 0
}

define i32 @f_jama(i32 %p_a, i32 %p_b) {
entry:
  %v_a = alloca i32
  %v_b = alloca i32
  %v_result = alloca i32                       ; local `result`, also in entry
  store i32 %p_a, ptr %v_a
  store i32 %p_b, ptr %v_b
  %t0 = load i32, ptr %v_a
  %t1 = load i32, ptr %v_b
  %t2 = add i32 %t0, %t1
  store i32 %t2, ptr %v_result
  %t3 = load i32, ptr %v_result
  ret i32 %t3
}

define i32 @f_factorial(i32 %p_n) {
entry:
  %v_n = alloca i32
  store i32 %p_n, ptr %v_n
  %t0 = load i32, ptr %v_n
  %t1 = icmp sle i32 %t0, 1
  %t2 = zext i1 %t1 to i32
  %t3 = icmp ne i32 %t2, 0
  br i1 %t3, label %if.then.0, label %if.else.1

if.then.0:
  ret i32 1                                    ; then-branch terminated → no "br label %if.end.2"

if.else.1:
  br label %if.end.2

if.end.2:
  %t4 = load i32, ptr %v_n
  %t5 = load i32, ptr %v_n
  %t6 = sub i32 %t5, 1
  %t7 = call i32 @f_factorial(i32 %t6)         ; recursion = an ordinary call
  %t8 = mul i32 %t4, %t7
  ret i32 %t8
}

define double @f_half(double %p_value) {
entry:
  %v_value = alloca double
  store double %p_value, ptr %v_value
  %t0 = load double, ptr %v_value
  %t1 = sitofp i32 2 to double
  %t2 = fcmp oeq double %t1, 0.0
  br i1 %t2, label %arith.zero.0, label %arith.ok.1

arith.zero.0:
  call i32 (ptr, ...) @printf(ptr @.err.division)
  call void @exit(i32 1)
  unreachable

arith.ok.1:
  %t3 = fdiv double %t0, %t1
  ret double %t3
}

define ptr @f_greeting() {
entry:
  ret ptr @.str.0
}

define void @f_announce(ptr %p_text) {
entry:
  %v_text = alloca ptr
  store ptr %p_text, ptr %v_text
  %t0 = load ptr, ptr %v_text
  call i32 (ptr, ...) @printf(ptr @.fmt.str, ptr %t0)
  ret void                                     ; from "wapis kardo"
}
```
Output: `5`, `120`, `3.5`, `Salam`. Every function restarts at `%t0` and at label number 0.

### C5. Arrays: `fehrist v[2] = {4, 6} kardo` … `total = v[0] + v[1] kardo`
```llvm
@v_total = global i32 0
@v_v = global [2 x i32] zeroinitializer
...
  store [2 x i32] zeroinitializer, ptr @v_v
  %t0 = getelementptr [2 x i32], ptr @v_v, i32 0, i32 0
  store i32 4, ptr %t0
  %t1 = getelementptr [2 x i32], ptr @v_v, i32 0, i32 1
  store i32 6, ptr %t1
  %t2 = icmp sge i32 0, 0                      ; v[0]: bounds check even for a constant index
  %t3 = icmp slt i32 0, 2
  %t4 = and i1 %t2, %t3
  br i1 %t4, label %array.ok.1, label %array.bad.0

array.bad.0:
  call i32 (ptr, ...) @printf(ptr @.err.bounds)
  call void @exit(i32 1)
  unreachable

array.ok.1:
  %t5 = getelementptr [2 x i32], ptr @v_v, i32 0, i32 0
  %t6 = load i32, ptr %t5
  ... same for v[1] with array.bad.2 / array.ok.3 ...
  %t12 = add i32 %t6, %t11
  store i32 %t12, ptr @v_total
```

---

## D. Testing: `tests/run_tests.sh` (37 checks)

```sh
#!/bin/sh
set -eu                    # -e: stop on the first failing command; -u: error on unset variables
mkdir -p build/tests

fail() { printf 'FAILED: %s\n' "$1" >&2; exit 1; }

expect_output() {          # label, expected text, command...
    label=$1; expected=$2; shift 2
    set +e                 # allow the command to fail so we can capture its status
    actual=$("$@" 2>&1)    # stdout + stderr
    status=$?
    set -e
    [ "$status" -eq 0 ] || fail "$label exited with $status: $actual"
    [ "$actual" = "$expected" ] || fail "$label output mismatch: $actual"
}

expect_failure() {         # must exit non-zero AND the output must CONTAIN the expected text
    ...
    [ "$status" -ne 0 ] || fail "$label unexpectedly succeeded"
    case "$actual" in *"$expected"*) ;; *) fail "$label missing expected error '$expected': $actual" ;; esac
}

compile_and_check() {      # Phase 2 path, done by hand: compile → clang → run → compare
    name=$1; source=$2; expected=$3
    bin/roman-urdu compile "$source" "build/tests/$name.ll"
    clang -Wno-override-module "build/tests/$name.ll" -o "build/tests/$name"
    expect_output "compiler $name" "$expected" "build/tests/$name"
}
```
- `shift 2` removes the label and the expected text, so `"$@"` is exactly the command to run.
- `set +e` … `set -e`: with `-e` active, a failing command inside `$( )` would abort the script before we could check its status.
- `2>&1` merges the error output. That lets `expect_failure` match messages from stderr (interpreter) and stdout (native runtime errors) the same way.

What the 37 checks cover:

| Group | Checks |
| --- | --- |
| Interpreter, correct output (9) | demo, factorial, comparisons, short circuit, datatypes, typed operations, functions, function types, print many |
| Compiler via `compile` + `clang` (8) | demo, factorial, comparisons, datatypes, typed operations, functions, function types, print many |
| `build` command (1) | short circuit |
| Semantic errors (11) | use before declaration ×2 (interpret + compile), assignment before declaration, duplicate, nested declaration, incompatible type, void variable, wrong function arguments, void function as value, void function inside `dikhao(…)`, missing function return |
| Lexer/parser errors (2) | syntax error, integer overflow (literal out of range) |
| Runtime errors (6) | division by zero ×2, modulo by zero ×2, array bounds ×2 (interpreter + native each) |

The same expected strings are used for both modes. So every program that appears in both groups **proves that the interpreter and the compiler agree**.

**Dockerfile**
```dockerfile
FROM archlinux:latest
RUN pacman -Syu --noconfirm --needed base-devel flex bison clang ca-certificates \
    && pacman -Scc --noconfirm          # clean package cache → smaller image
WORKDIR /project
COPY . .
RUN make clean && make test             # the image only builds if all tests pass
CMD ["make", "demo"]                    # default when you `docker run`
```
- `.dockerignore` (`.git bin build tmp output`) keeps local build products out of the image.
- `.gitattributes`:
  - `* text=auto eol=lf` keeps LF line endings even when files are checked out on Windows. Otherwise `run_tests.sh` would fail inside Linux/Docker with `$'\r': command not found`.
  - `*.pdf binary` stops Git from touching PDF line endings.

**Running it yourself:** on this laptop, run `wsl -d pdc`, then `cd "/mnt/d/Compiler Construction Project/roman-urdu-compiler" && make test`. It ends with `all tests passed`.

---

## E. "Write the missing line" drills

1. The three `declare` lines.
   <details><summary>answer</summary>

   ```c
   fputs("declare i32 @printf(ptr, ...)\n", output);
   fputs("declare i32 @strcmp(ptr, ptr)\n", output);
   fputs("declare void @exit(i32)\n\n", output);
   ```
   </details>
2. The `@.fmt.float` line and the `@.err.bounds` line (C source, with escaping).
   <details><summary>answer</summary>

   ```c
   fputs("@.fmt.float = private unnamed_addr constant [4 x i8] c\"%g\\0A\\00\"\n", output);
   fputs("@.err.bounds = private unnamed_addr constant [42 x i8] c\"runtime error: array index out of bounds\\0A\\00\"\n", output);
   ```
   </details>
3. The global-variable loop in `emit_llvm_ir`.
   <details><summary>answer</summary>

   ```c
   for (variable = generator.variables; variable; variable = variable->next) {
       if (variable->type == TYPE_ARRAY)
           fprintf(output, "@v_%s = global [%d x i32] zeroinitializer\n", variable->name, variable->size);
       else
           fprintf(output, "@v_%s = global %s %s\n", variable->name, llvm_type(variable->type),
                   variable->type == TYPE_STRING ? "null" : variable->type == TYPE_FLOAT ? "0.0" : "0");
   }
   ```
   </details>
4. `llvm_type` (whole).
   <details><summary>answer</summary>

   ```c
   if (type == TYPE_VOID) return "void";
   if (type == TYPE_FLOAT) return "double";
   if (type == TYPE_STRING) return "ptr";
   return "i32";
   ```
   </details>
5. `as_float` (whole).
   <details><summary>answer</summary>

   ```c
   int id;
   if (type == TYPE_FLOAT) return value;
   id = temporary(generator);
   fprintf(generator->output, "  %%t%d = sitofp i32 %s to double\n", id, value.text);
   return register_value(id);
   ```
   </details>
6. `variable_prefix` (whole). Answer: loop over `locals`; `return '%';` on a match, otherwise `return '@';`.
7. `add_variable`: the `tail` line. Answer: `Variable **tail = generator->in_function ? &generator->locals : &generator->variables;`
8. `add_string`: the length line. Answer: `string->length = strlen(node->as.string) + 1;`
9. `begin_block` (whole).
   <details><summary>answer</summary>

   ```c
   snprintf(generator->current_block, sizeof(generator->current_block), "%s.%d", prefix, number);
   fprintf(generator->output, "\n%s:\n", generator->current_block);
   ```
   </details>
10. The `AST_VAR` load line. Answer: `fprintf(generator->output, "  %%t%d = load %s, ptr %cv_%s\n", first, llvm_type(expression->type), variable_prefix(generator, expression->as.name), expression->as.name);`
11. The float literal line. Answer: `snprintf(left.text, sizeof(left.text), "%.17e", expression->as.floating);`
12. `array_pointer`: the three compare/and lines and the `br`.
    <details><summary>answer</summary>

    ```c
    fprintf(generator->output, "  %%t%d = icmp sge i32 %s, 0\n", low, offset.text);
    fprintf(generator->output, "  %%t%d = icmp slt i32 %s, %d\n", high, offset.text, variable->size);
    fprintf(generator->output, "  %%t%d = and i1 %%t%d, %%t%d\n", valid, low, high);
    fprintf(generator->output, "  br i1 %%t%d, label %%array.ok.%d, label %%array.bad.%d\n", valid, good, bad);
    ```
    </details>
13. `array_pointer`: the `getelementptr` line.
    Answer: `fprintf(generator->output, "  %%t%d = getelementptr [%d x i32], ptr %cv_%s, i32 0, i32 %s\n", address, variable->size, variable_prefix(generator, name), name, offset.text);`
14. Call: the widening line inside the argument loop.
    Answer: `if (param && param->as.binding.type == TYPE_FLOAT && arg->type != TYPE_FLOAT) arguments[index] = as_float(generator, arguments[index], arg->type);`
15. Call: the two `fprintf`s that start the call line (void and non-void).
    <details><summary>answer</summary>

    ```c
    if (expression->type == TYPE_VOID)
        fprintf(generator->output, "  call void @f_%s(", expression->as.call.name);
    else
        fprintf(generator->output, "  %%t%d = call %s @f_%s(", first,
                llvm_type(expression->type), expression->as.call.name);
    ```
    </details>
16. Call: the argument-printing line. Answer: `fprintf(generator->output, "%s%s %s", index ? ", " : "", llvm_type(param->as.binding.type), arguments[index].text);`
17. Unary minus (both branches).
    <details><summary>answer</summary>

    ```c
    if (expression->type == TYPE_FLOAT)
        fprintf(generator->output, "  %%t%d = fsub double 0.0, %s\n", first, left.text);
    else
        fprintf(generator->output, "  %%t%d = sub i32 0, %s\n", first, left.text);
    ```
    </details>
18. `!x`: the two lines. Answer: `icmp eq i32 %s, 0`, then `zext i1 %%t%d to i32`.
19. `&&`/`||`: the two `br` lines, the `rhs_block` line, and the phi `fprintf`.
    <details><summary>answer</summary>

    ```c
    "  br i1 %%t%d, label %%bool.rhs.%d, label %%bool.short.%d\n"   // AND
    "  br i1 %%t%d, label %%bool.short.%d, label %%bool.rhs.%d\n"   // OR
    snprintf(rhs_block, sizeof(rhs_block), "%s", generator->current_block);
    fprintf(generator->output, "  %%t%d = phi i1 [ %%t%d, %%%s ], [ %s, %%bool.short.%d ]\n",
            combined, second, rhs_block, operation == OP_AND ? "false" : "true", short_label);
    ```
    </details>
20. String comparison: the `strcmp` call line. Answer: `fprintf(generator->output, "  %%t%d = call i32 @strcmp(ptr %s, ptr %s)\n", first, left.text, right.text);`
21. The float-promotion `if`.
    <details><summary>answer</summary>

    ```c
    if (expression->as.operation.left->type == TYPE_FLOAT ||
        expression->as.operation.right->type == TYPE_FLOAT) {
        left = as_float(generator, left, expression->as.operation.left->type);
        right = as_float(generator, right, expression->as.operation.right->type);
    }
    ```
    </details>
22. Zero check: the two compare lines and the `br`.
    <details><summary>answer</summary>

    ```c
    if (expression->type == TYPE_FLOAT)
        fprintf(generator->output, "  %%t%d = fcmp oeq double %s, 0.0\n", zero_test, right.text);
    else
        fprintf(generator->output, "  %%t%d = icmp eq i32 %s, 0\n", zero_test, right.text);
    fprintf(generator->output, "  br i1 %%t%d, label %%arith.zero.%d, label %%arith.ok.%d\n", zero_test, zero_label, ok_label);
    ```
    </details>
23. The `exit` + `unreachable` line. Answer: `fputs("  call void @exit(i32 1)\n  unreachable\n", generator->output);`
24. The division instruction line.
    Answer: `fprintf(generator->output, "  %%t%d = %s %s %s, %s\n", first, expression->type == TYPE_FLOAT ? "fdiv" : operation == OP_DIV ? "sdiv" : "srem", llvm_type(expression->type), left.text, right.text);`
25. The arithmetic line with the `f` prefix.
    Answer: `fprintf(generator->output, "  %%t%d = %s%s %s %s, %s\n", first, expression->type == TYPE_FLOAT ? "f" : "", instruction, llvm_type(expression->type), left.text, right.text);`
26. The six icmp predicates and the six fcmp predicates. Answer: `slt sle sgt sge eq ne` and `olt ole ogt oge oeq one`.
27. The `store` line for DECL/ASSIGN.
    Answer: `fprintf(generator->output, "  store %s %s, ptr %cv_%s\n", llvm_type(variable->type), value.text, variable_prefix(generator, statement->as.binding.name), statement->as.binding.name);`
28. The array-declaration `zeroinitializer` store.
    Answer: `fprintf(generator->output, "  store [%d x i32] zeroinitializer, ptr %cv_%s\n", statement->as.array.size, variable_prefix(generator, statement->as.array.name), statement->as.array.name);`
29. The `printf` call for `dikhao`, including the format choice (see B7).
30. The `AST_IF` terminated logic (3 lines).
    <details><summary>answer</summary>

    ```c
    if (!then_terminated) fprintf(generator->output, "  br label %%if.end.%d\n", end_label);
    if (!else_terminated) fprintf(generator->output, "  br label %%if.end.%d\n", end_label);
    if (then_terminated && else_terminated && statement->as.conditional.else_branch) return 1;
    ```
    </details>
31. The whole `AST_WHILE` case (see B7).
32. The whole `AST_RETURN` case (see B7).
33. `emit_function`: the `define` line, the parameter loop, the alloca loop, and the parameter stores (see B8).
34. `emit_function`: the default-return block (see B8).
35. `emit_escaped_string`: the condition. Answer: `if (*character >= 32 && *character <= 126 && *character != '"' && *character != '\\') {`
36. `emit_llvm_ir`: the lines that open and close `@main`.
    <details><summary>answer</summary>

    ```c
    fputs("\ndefine i32 @main() {\nentry:\n", output);
    snprintf(generator.current_block, sizeof(generator.current_block), "entry");
    terminated = emit_statements(&generator, program);
    if (!terminated && !generator.failed) fputs("  ret i32 0\n", output);
    fputs("}\n", output);
    ```
    </details>

### "What breaks if this line is removed?" (each row tested on a copy of `codegen.c`)

| Removed / changed | Tested effect |
| --- | --- |
| `collect_program(&generator, program);` | `code generation error: undefined variable: n` (factorial.ru); no globals or strings are known |
| `+ 1` in `add_string` | clang: `constant expression type mismatch: got type '[6 x i8]' but expected '[5 x i8]'` |
| `rhs_block` taken as `"bool.rhs.N"` instead of `current_block` | `a && (10 / b)`: clang **crashes** (stack dump); `llvm-as`: `PHI node entries do not match predecessors!` |
| the back-edge `br label %while.cond.N` | clang: `expected instruction opcode` at `while.end.2:`, because the body block has no terminator |
| `unreachable` after `exit` | clang: `expected instruction opcode` at `arith.ok.1:` |
| `ret i32 0` default in `@main` (program without `wapis`) | `llvm-as`: `expected instruction opcode` at the closing `}` |
| the `as_float` widening in calls | clang: `integer constant must have integer type` for `call double @f_half(double 7)` |
| `sdiv` → `udiv` | `(0 - 7) / 2` prints `2147483644` instead of `-3` |
| the `if (!then_terminated)` check | **still works.** The `br` after `ret` starts a new unnamed dead block, which is valid IR |
| `return 1;` after `ret` in `AST_RETURN` | **still works.** The code after `wapis` goes into an unnamed dead block; output unchanged |
| `next_temporary = 0; next_label = 0;` in `emit_function` | **still works.** Numbering just continues from `@main` (`%t6` …); it is cosmetic |

Know the last three: the examiner may expect you to say "invalid IR", but the real answer is that the text parser starts a new unnamed block.

---

## F. Viva questions with answers (rapid fire)

1. *What is LLVM IR?* A typed, SSA, target-independent intermediate language. We print it as text.
2. *Why generate text and not use the LLVM C++ API?* No library dependency, and text is easy to read, test and debug. `clang` does the rest.
3. *What is SSA? Where do you see it?* Each value is assigned once: every result gets a new `%tN`.
4. *Then how do variables change?* They live in memory (`@v_x` globals or `alloca` slots). `store` writes and `load` reads.
5. *Why are top-level variables globals and not allocas?* Functions must access them, and an alloca in `@main` is invisible to other functions.
6. *Why `%p_x` and `%v_x` for a parameter?* `%p_x` is the incoming SSA value. It is stored into the alloca `%v_x` so it can be reassigned.
7. *What is a basic block / terminator?* Straight-line code that ends in exactly one `br`/`ret`/`unreachable`.
8. *Why is there always an `if.else` block?* It keeps the code simpler. When there is no `warna`, the block just branches to `if.end`.
9. *What is a phi node and why do you need one?* It chooses a value according to the predecessor block. `&&`/`||` results come from two paths.
10. *Why capture `rhs_block` after emitting the right operand?* The right operand may create blocks, and the phi needs the real predecessor.
11. *How do you print?* `call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %tN)`. The format is chosen by the expression type (`int`, `str`, `char` or `float`).
12. *How is a boolean printed?* It is an `i32` 0/1 printed with `%d`.
13. *How is a float literal written in IR?* As `%.17e` text, e.g. `3.75000000000000000e+00`.
14. *How is int converted to float?* With `sitofp i32 … to double` (signed int to floating point).
15. *Which comparison predicates are used for floats, and why `o`?* `olt ole ogt oge oeq one`. They are ordered, so the result is false if a NaN is involved.
16. *How are strings compared?* `call i32 @strcmp(...)`, then `icmp eq/ne … 0`.
17. *How do arrays work?* As a `[N x i32]` global or alloca. `getelementptr … i32 0, i32 i` gets the element's address, after a bounds check.
18. *What does `getelementptr` do?* Only address arithmetic; it never touches memory.
19. *Why `i32 0` as the first GEP index?* It steps through the pointer to the array object; the second index picks the element.
20. *How is a function generated?* `define <ret> @f_name(<type> %p_…)`, then an `entry` block with all allocas, the parameter stores, the body, and a safety `ret`.
21. *How is recursion handled?* It is just `call @f_factorial` inside `@f_factorial`; the CPU stack handles the frames. There is no depth limit natively (the interpreter stops at 128).
22. *Why the `@f_` prefix?* To avoid clashes with `@main`, `@printf`, `@exit` and `@strcmp`.
23. *Why are temporaries and labels reset per function?* Local names are per function in LLVM, and resetting keeps the output readable. It isn't required (tested).
24. *Why must the call line be printed after all arguments are evaluated?* Evaluating the arguments prints instructions that must come first.
25. *Why `call void` without `%t =`?* LLVM forbids naming a void value.
26. *What happens to code after `wapis`?* It is not emitted: `AST_RETURN` returns 1 and `emit_statements` stops the list.
27. *Why `unreachable` after `exit`?* It tells LLVM that control never returns, and it terminates the block. Without it, clang reports a parse error at the next label.
28. *Why `sdiv` and not `udiv`?* Our integers are signed: `-7 / 2 = -3`.
29. *Is `INT_MIN / -1` handled?* No. It raises SIGFPE (exit 136), the same as in the interpreter.
30. *Is overflow handled?* No. `add` without `nsw` wraps: `2147483647 + 1` = `-2147483648`.
31. *Where do native runtime errors go?* To stdout via `printf` (the interpreter uses stderr). The native array message has no array name.
32. *Where do the byte counts 33/31/42 come from?* Message length + `\n` + `\0`.
33. *What does `-Wno-override-module` do?* Our IR has no `target triple`. Clang sets the host's triple and would otherwise warn about it.
34. *What does `-x ir` do?* It tells clang that the temp file (which has no `.ll` extension) is LLVM IR.
35. *Does clang check our IR?* Not fully. Clang runs with `-disable-llvm-verifier`, so use `llvm-as` or `opt -passes=verify` to validate.
36. *What does `set -eu` do in the tests?* Stop on the first error, and treat unset variables as errors.
37. *How do the tests prove both modes agree?* They use the same expected output string for the interpreter and for the compiled program.
38. *What does `mem2reg` do?* It promotes allocas to SSA registers and inserts phi nodes (clang `-O1` and above).
39. *What would an optimiser do with `if.else.1: br label %if.end.2`?* Merge or remove the empty block (simplifycfg).
40. *JIT?* `lli program.ll` would JIT-execute our IR. We chose AOT with clang.

---

## G. Live-coding tasks to rehearse

1. **Send native runtime errors to stderr.**
   - Declare `@stderr = external global ptr` and `declare i32 @fprintf(ptr, ptr, ...)`.
   - In the error blocks, emit `%e = load ptr, ptr @stderr`, then `call i32 (ptr, ptr, ...) @fprintf(ptr %e, ptr @.err.division)`.
2. **Check `INT_MIN / -1`.** In the integer division path, also test `left == -2147483648 && right == -1` (`icmp eq` twice + `and i1`) and branch to an error block.
3. **Add the array name to the native bounds message.** Emit one error string per array (`@.err.bounds.v`) and use it in `array_pointer`.
4. **Add a target triple.** Print `target triple = "x86_64-pc-linux-gnu"` after the comment line. Then `-Wno-override-module` is no longer needed on that host.
5. **Add a `dikhao` without a newline.** Create new format constants without `\0A`, e.g. `[3 x i8] c"%d\00"`.
6. **Constant-fold `AST_INT op AST_INT`.** In `AST_BINARY`, if both children are `AST_INT` and the operator is `+ - *`, return `immediate(a op b)` without emitting an instruction.

To practise:
- Edit a copy of the code and run `make test` in WSL (`wsl -d pdc`).
- Read the `.ll` file, and check it with `llvm-as-18 file.ll -o /dev/null`.
