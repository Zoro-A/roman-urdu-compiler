# PART 2 — AST, Semantic Analysis (with Type Checking) and the Interpreter (Phase 1)

**Owner:** Member 2
**Files you must know line by line:**

| File | Lines | What it is |
| --- | --- | --- |
| `include/ast.h` | 100 | `AstKind`, `AstType`, `AstOp`, the tagged-union `struct Ast`, prototypes |
| `src/ast.c` | 553 | node constructors, `ast_append`, `ast_free`, and the whole interpreter |
| `include/semantic.h` | 9 | `int semantic_check(Ast *program);` |
| `src/semantic.c` | 339 | symbol table, type checking, function checking, return-path checking |

**One level deep:** the parser (Part 1) calls your `ast_*` constructors in its actions;
`main.c: load_program()` calls `semantic_check()` then either `interpret()` (yours) or
`emit_llvm_ir()` (Part 3). Codegen reads your `Ast` structs **and the `node->type` values your
checker wrote**. Read `00-project-overview.md` first.

> Updated for the current code (types, arrays, functions). Every message and output quoted here
> was checked against the real binary.

---

## A. Theory you must be able to explain

### A1. AST vs parse tree
- A **parse tree** has one node per grammar symbol, including punctuation (`(`, `)`, `kardo`) and
  helper non-terminals (`block`, `optional_else`, `scalar_type`, `argument_list`).
- An **AST** keeps only what matters for meaning: `if (cond) then else`, `call name args`,
  `decl type name value`. Parentheses vanish (the tree shape already encodes grouping), `kardo`
  vanishes, `block` becomes a plain statement list, `scalar_type` becomes a field.

### A2. Tagged union
`struct Ast` = a **tag** (`kind`) + a **union** (`as`) where only the member that matches the tag is
valid. Saves memory (one node type for everything) but the programmer must always switch on `kind`
before touching `as`. Reading the wrong member is undefined behaviour and the compiler cannot warn.

### A3. Symbol tables and scope
- **Symbol table** = mapping name → information. We have three, all singly linked lists with
  newest-first insertion and linear search (O(n), fine for small programs):
  - `Name` in `semantic.c` (name, type, array size) — compile-time;
  - `Symbol` in `ast.c` (name, type, current value, array items) — run time;
  - `Variable` in `codegen.c` (Part 3).
- **Scope rules of our language:**
  - one **global** scope (top-level declarations);
  - one flat **function** scope per call (parameters + locals declared at the top level of the body);
  - **no block scope**: declarations inside `agar`/`warna`/`jabtak` are rejected;
  - **no shadowing**: a parameter or local cannot reuse a global's or function's name;
  - **static (lexical) scoping**: a function sees its own locals + globals, never its caller's locals.

### A4. Type checking
- **Static typing**: every variable has a declared type; every expression's type is computed
  before running (`check_expression` returns it and stores it in `node->type`). This is a
  **synthesized attribute**: a node's type is computed from its children's types.
- **Type equivalence by name** (the `AstType` enum): two types are compatible only if equal…
- …except one **implicit widening conversion (coercion)**: `adad` or `harf` can go where an
  `ishariya` is expected (`assignable()`). The back ends then insert the conversion
  (interpreter: `float_value(value.integer)`; codegen: `sitofp`).
- **Operator typing rules** (the "type system"):

| Operator | Operand rule | Result |
| --- | --- | --- |
| `+ - * /` | both numeric (`adad`, `harf`, `ishariya`) | `ishariya` if either side is `ishariya`, else `adad` |
| `%` | both `adad` | `adad` |
| `< <= > >=` | both numeric | `muntaqi` |
| `== !=` | both numeric, **or** both the same type (`jumla`/`jumla`, `muntaqi`/`muntaqi`) | `muntaqi` |
| `&& \|\|` | each `muntaqi` or `adad` | `muntaqi` |
| `!` | `muntaqi` or `adad` | `muntaqi` |
| unary `-` | numeric | `ishariya` if operand is `ishariya`, else `adad` |
| `v[i]` | `v` is an array, `i` is `adad` | `adad` |
| call `f(...)` | args assignable to params, same count | the function's return type |

### A5. Static vs dynamic semantics
- **Static** (checked before running, by `semantic.c`): declarations, types, argument counts,
  return paths, placement of functions/declarations.
- **Dynamic** (only knowable while running, by the interpreter or the generated IR): division
  or modulo by zero, array index out of bounds, recursion depth (interpreter only).

### A6. Interpreter vs compiler
- **Interpreter** (Phase 1): walks the AST and computes values directly, no code is generated.
  Easy to write and debug; slower (re-examines the tree every time a loop body runs).
- **Compiler** (Phase 2, Part 3): translates the AST once to LLVM IR → native code.
- Ours is an **AST-walking interpreter** with a **tagged runtime value** (`RuntimeValue` carries its
  own type, like a dynamic language's value), and **activation records** (a fresh `Runtime frame`
  per function call).

### A7. Short-circuit evaluation
`a && b`: if `a` is false, `b` is never evaluated. `a || b`: if `a` is true, `b` is never evaluated.
Needed for safety: `agar (zero && (10 / zero))` must not divide by zero
(`tests/programs/short_circuit.ru`).

---

## B. Line-by-line walkthrough

### B1. `include/ast.h`

```c
typedef enum {
    AST_INT, AST_FLOAT, AST_CHAR, AST_STRING, AST_BOOL,    // literals
    AST_VAR, AST_INDEX,                                    // variable read, array read v[i]
    AST_BINARY, AST_UNARY,                                 // operators
    AST_DECL, AST_ASSIGN,                                  // typed declaration, assignment
    AST_ARRAY_DECL, AST_ARRAY_ASSIGN,                      // fehrist v[N] (= {...}), v[i] = x
    AST_PARAM, AST_FUNCTION, AST_CALL,                     // functions
    AST_PRINT_EXPR, AST_PRINT_STRING,                      // dikhao (PRINT_STRING is now unused)
    AST_IF, AST_WHILE, AST_RETURN
} AstKind;                                                 // 21 kinds

typedef enum {
    TYPE_INT, TYPE_CHAR, TYPE_STRING, TYPE_FLOAT, TYPE_BOOL, TYPE_ARRAY, TYPE_VOID
} AstType;
```
**`TYPE_INT` is 0** — important: `calloc` zero-fills, so every new node starts with
`type = TYPE_INT`. That is why `ast_integer` does not set a type but `ast_float` must.

```c
typedef enum { OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_LT, OP_LE, OP_GT, OP_GE,
               OP_EQ, OP_NE, OP_AND, OP_OR, OP_NEG, OP_NOT } AstOp;

struct Ast {
    AstKind kind;      // the tag
    AstType type;      // expression result type — WRITTEN BY semantic.c (literals: by the constructor)
    Ast *next;         // next statement / next argument / next parameter / next array initialiser
    union {
        int integer;                                                     // AST_INT, AST_CHAR (code), AST_BOOL (0/1)
        double floating;                                                 // AST_FLOAT
        char *name;                                                      // AST_VAR
        char *string;                                                    // AST_STRING, AST_PRINT_STRING
        struct { char *name; Ast *index; } indexed;                      // AST_INDEX
        struct { char *name; Ast *index; Ast *value; } array_assignment; // AST_ARRAY_ASSIGN
        struct { char *name; int size; Ast *values; } array;             // AST_ARRAY_DECL
        struct { char *name; AstType return_type; Ast *params; Ast *body; } function; // AST_FUNCTION
        struct { char *name; Ast *args; } call;                          // AST_CALL
        struct { AstOp op; Ast *left; Ast *right; } operation;           // AST_BINARY, AST_UNARY (left only)
        struct { char *name; Ast *value; AstType type; } binding;        // AST_DECL, AST_ASSIGN, AST_PARAM (no value)
        struct { Ast *condition; Ast *then_branch; Ast *else_branch; } conditional; // AST_IF
        struct { Ast *condition; Ast *body; } loop;                      // AST_WHILE
        Ast *expression;                                                 // AST_PRINT_EXPR, AST_RETURN (NULL = "wapis kardo")
    } as;
};
```
**Two different "type" fields — know the difference:**
- `node->type` = the type of the *value an expression produces* (set by the checker).
- `node->as.binding.type` = the *declared* type of a variable or parameter (set by the parser
  through `ast_typed_binding` / `ast_param`). `node->as.function.return_type` = declared return type.

**Kind → union member table (memorise; Part 3 relies on it too):**

| Kind | Member(s) used |
| --- | --- |
| `AST_INT`, `AST_CHAR`, `AST_BOOL` | `as.integer` |
| `AST_FLOAT` | `as.floating` |
| `AST_STRING` | `as.string` |
| `AST_VAR` | `as.name` |
| `AST_INDEX` | `as.indexed.name`, `as.indexed.index` |
| `AST_BINARY` | `as.operation.op/left/right` |
| `AST_UNARY` | `as.operation.op/left` (right unused) |
| `AST_DECL`, `AST_ASSIGN` | `as.binding.name/value/type` |
| `AST_PARAM` | `as.binding.name/type` |
| `AST_ARRAY_DECL` | `as.array.name/size/values` |
| `AST_ARRAY_ASSIGN` | `as.array_assignment.name/index/value` |
| `AST_FUNCTION` | `as.function.name/return_type/params/body` |
| `AST_CALL` | `as.call.name/args` |
| `AST_PRINT_EXPR`, `AST_RETURN` | `as.expression` |
| `AST_IF` | `as.conditional.condition/then_branch/else_branch` |
| `AST_WHILE` | `as.loop.condition/body` |

### B2. `src/ast.c` — constructors

```c
static Ast *new_ast(AstKind kind) {
    Ast *node = calloc(1, sizeof(*node));   // calloc: all fields 0/NULL → next = NULL, type = TYPE_INT
    if (!node) {
        fputs("fatal: out of memory\n", stderr);
        exit(2);
    }
    node->kind = kind;
    return node;
}
```
Every constructor = `new_ast(kind)` + fill the right union member. The ones to know:
```c
Ast *ast_float(double value)  { node = new_ast(AST_FLOAT); node->type = TYPE_FLOAT; node->as.floating = value; }
Ast *ast_char(int value)      { node = new_ast(AST_CHAR);  node->type = TYPE_CHAR;  node->as.integer = value; }
Ast *ast_string(char *value)  { node = new_ast(AST_STRING); node->type = TYPE_STRING; node->as.string = value; }
Ast *ast_bool(int value)      { node = new_ast(AST_BOOL);  node->type = TYPE_BOOL;  node->as.integer = value; }
Ast *ast_array_decl(char *name, int size, Ast *values) {
    node = new_ast(AST_ARRAY_DECL); node->type = TYPE_ARRAY;
    node->as.array.name = name; node->as.array.size = size; node->as.array.values = values; }
Ast *ast_param(AstType type, char *name) {
    node = new_ast(AST_PARAM); node->as.binding.name = name; node->as.binding.type = type; }
Ast *ast_function(AstType type, char *name, Ast *params, Ast *body) {
    node = new_ast(AST_FUNCTION);
    node->as.function.name = name; node->as.function.return_type = type;
    node->as.function.params = params; node->as.function.body = body; }
Ast *ast_call(char *name, Ast *args) { node = new_ast(AST_CALL); node->as.call.name = name; node->as.call.args = args; }
Ast *ast_unary(AstOp op, Ast *operand) { ... node->as.operation.left = operand; }   // operand goes in LEFT
Ast *ast_binding(AstKind kind, char *name, Ast *value) {
    Ast *node = new_ast(kind);
    node->as.binding.name = name;
    node->as.binding.value = value;
    node->as.binding.type = TYPE_INT;       // default (used for AST_ASSIGN, which has no declared type)
    return node;
}
Ast *ast_typed_binding(AstType type, char *name, Ast *value) {
    Ast *node = ast_binding(AST_DECL, name, value);   // reuse, then override the type
    node->as.binding.type = type;
    return node;
}
```

```c
Ast *ast_append(Ast *list, Ast *node) {
    Ast *tail;
    if (!list) return node;                              // first element: node IS the list
    for (tail = list; tail->next; tail = tail->next) {}  // walk to the last element
    tail->next = node;
    return list;                                         // head never changes
}
```
Used for statements, arguments, parameters and array initialisers. O(n) per append → O(n²) to
build a list of n items (a tail pointer would make it O(1)).

**Memory ownership:** the lexer `malloc`s every name/string; the parser passes the pointer into the
node; the **node owns it** and `ast_free` frees it. Symbol tables (`Name`, `Symbol`) and
`RuntimeValue.string` only **borrow** those pointers — so `interpret()` and `semantic_check()` must
never free names.

```c
void ast_free(Ast *node) {
    Ast *next;
    while (node) {                       // iterate along `next` (no deep recursion on long lists)
        next = node->next;               // save BEFORE free(node)
        switch (node->kind) {
            case AST_VAR:          free(node->as.name); break;
            case AST_INDEX:        free(node->as.indexed.name); ast_free(node->as.indexed.index); break;
            case AST_ARRAY_DECL:   free(node->as.array.name); ast_free(node->as.array.values); break;
            case AST_ARRAY_ASSIGN: free(node->as.array_assignment.name);
                                   ast_free(node->as.array_assignment.index);
                                   ast_free(node->as.array_assignment.value); break;
            case AST_PARAM:        free(node->as.binding.name); break;
            case AST_FUNCTION:     free(node->as.function.name);
                                   ast_free(node->as.function.params);
                                   ast_free(node->as.function.body); break;
            case AST_CALL:         free(node->as.call.name); ast_free(node->as.call.args); break;
            case AST_BINARY:       ast_free(node->as.operation.left); ast_free(node->as.operation.right); break;
            case AST_UNARY:        ast_free(node->as.operation.left); break;
            case AST_DECL:
            case AST_ASSIGN:       free(node->as.binding.name); ast_free(node->as.binding.value); break;
            case AST_PRINT_EXPR:
            case AST_RETURN:       ast_free(node->as.expression); break;      // NULL for "wapis kardo" — ast_free(NULL) is a no-op
            case AST_PRINT_STRING:
            case AST_STRING:       free(node->as.string); break;
            case AST_IF:           ast_free(...condition); ast_free(...then_branch); ast_free(...else_branch); break;
            case AST_WHILE:        ast_free(...condition); ast_free(...body); break;
            case AST_INT: case AST_FLOAT: case AST_CHAR: case AST_BOOL: break;   // nothing on the heap
        }
        free(node);
        node = next;
    }
}
```
All 21 kinds are listed and there is no `default`, so `-Wall` (`-Wswitch`) would warn if a new kind
were added to the enum but forgotten here.

### B3. `src/ast.c` — the interpreter's data structures

```c
typedef struct {
    AstType type;          // which of the fields below is meaningful
    int integer;           // adad, harf (code), muntaqi (0/1)
    double floating;       // ishariya
    const char *string;    // jumla — points INTO the AST (borrowed, never freed here)
} RuntimeValue;            // a tagged runtime value

struct Symbol {
    char *name;            // borrowed from the AST
    AstType type;          // declared type (TYPE_ARRAY for fehrist)
    RuntimeValue value;    // current value (scalars)
    int *items;            // array storage (calloc'd, owned by the symbol)
    int size;              // array length
    Symbol *next;
};

typedef struct {
    Symbol *symbols;       // this scope's variables (top level: the globals; in a call: params + locals)
    Symbol *globals;       // NULL at top level; in a call frame: pointer to the global list
    Ast *program;          // whole program, to look up functions by name
    AstType return_type;   // declared return type of the running function (TYPE_INT = 0 at top level)
    int depth;             // call depth (0 at top level)
    int failed;            // a runtime error happened → stop everything
    int returned;          // a wapis ran → stop this frame
    RuntimeValue return_value;
} Runtime;                 // one Runtime = one activation record
```

```c
static Symbol *find_symbol(Runtime *runtime, const char *name) {
    Symbol *symbol;
    for (symbol = runtime->symbols; symbol; symbol = symbol->next) {   // 1) locals / current scope
        if (strcmp(symbol->name, name) == 0) return symbol;
    }
    for (symbol = runtime->globals; symbol; symbol = symbol->next) {   // 2) globals (only inside a call)
        if (strcmp(symbol->name, name) == 0) return symbol;
    }
    return NULL;
}

static int runtime_error(Runtime *runtime, const char *message, const char *name) {
    fprintf(stderr, "runtime error: %s%s%s\n", message, name ? " " : "", name ? name : "");
    runtime->failed = 1;
    return 0;
}

static RuntimeValue int_value(int integer, AstType type) { RuntimeValue value = {0}; value.type = type; value.integer = integer; return value; }
static RuntimeValue float_value(double floating)         { RuntimeValue value = {0}; value.type = TYPE_FLOAT; value.floating = floating; return value; }
static double as_double(RuntimeValue value) { return value.type == TYPE_FLOAT ? value.floating : value.integer; }
static int truth(RuntimeValue value)        { return value.type == TYPE_FLOAT ? value.floating != 0 : value.integer != 0; }

static void free_symbols(Symbol *symbol) {
    while (symbol) {
        Symbol *next = symbol->next;
        free(symbol->items);     // array storage (free(NULL) is fine for scalars)
        free(symbol);            // NOT symbol->name — that belongs to the AST
        symbol = next;
    }
}
```

### B4. `call_function` — how a function call runs (activation records)

```c
static RuntimeValue call_function(Runtime *runtime, Ast *call) {
    Ast *function, *param, *arg;
    Runtime frame = {0};                                  // NEW activation record, on the C stack
    RuntimeValue value = int_value(0, TYPE_INT);
    Symbol *symbol;
    for (function = runtime->program; function; function = function->next)          // 1) look up by name
        if (function->kind == AST_FUNCTION && strcmp(function->as.function.name, call->as.call.name) == 0)
            break;
    if (!function || runtime->depth >= 128) {                                         // 2) safety limits
        runtime_error(runtime, function ? "function call depth exceeded" : "undefined function", call->as.call.name);
        return value;
    }
    frame.program = runtime->program;
    frame.return_type = function->as.function.return_type;
    frame.globals = runtime->globals ? runtime->globals : runtime->symbols;          // 3) static scoping
    frame.depth = runtime->depth + 1;
    param = function->as.function.params;
    arg = call->as.call.args;
    while (param && arg && !runtime->failed) {                                        // 4) bind parameters
        value = evaluate(runtime, arg);                   // argument evaluated in the CALLER's scope
        if (runtime->failed) break;
        symbol = calloc(1, sizeof(*symbol));
        if (!symbol) { runtime_error(runtime, "out of memory", NULL); break; }
        symbol->name = param->as.binding.name;
        symbol->type = param->as.binding.type;
        symbol->value = symbol->type == TYPE_FLOAT && value.type != TYPE_FLOAT
            ? float_value(value.integer) : value;          // widen adad/harf → ishariya
        symbol->next = frame.symbols;
        frame.symbols = symbol;
        param = param->next;
        arg = arg->next;
    }
    if (!runtime->failed) execute_list(&frame, function->as.function.body);           // 5) run the body
    if (frame.failed) runtime->failed = 1;                                            // 6) propagate errors
    value = frame.returned ? frame.return_value : int_value(0, function->as.function.return_type); // khali without wapis
    free_symbols(frame.symbols);                                                      // 7) pop the frame
    return value;
}
```
Key points:
- **Call by value**: the argument's value is copied into a new `Symbol` in the callee's frame.
- **Static scoping** in one line: `frame.globals = runtime->globals ? runtime->globals : runtime->symbols;`
  - caller is top level → its `symbols` *are* the globals;
  - caller is a function → pass on the same `globals` pointer.
  - So a callee never sees its caller's locals.
- **Recursion** works because each call gets its own `frame` (its own `symbols` list) on the C stack.
- **Depth limit 128**: protects the C stack. `down(200)` → `runtime error: function call depth
  exceeded down` (exit 1), while the native build prints `200` (no limit there).
- **Known limitation (snapshot):** `frame.globals` points at the global list *as it is at the time
  of the call*. Globals are pushed at the head, so a global declared **later** in the file than the
  call is invisible: a function that reads it gives `runtime error: undefined variable g`. The
  semantic checker accepts this program, and the native build prints `0` instead.
- `"undefined function"` can never fire after semantic checking — it is defensive.

### B5. `evaluate` — computing an expression

```c
static RuntimeValue evaluate(Runtime *runtime, Ast *expression) {
    RuntimeValue left, right;
    Symbol *symbol;
    AstOp op;
    double a, b;
    if (runtime->failed) return int_value(0, TYPE_INT);         // after an error, do nothing
    switch (expression->kind) {
        case AST_INT: return int_value(expression->as.integer, TYPE_INT);
        case AST_CHAR: return int_value(expression->as.integer, TYPE_CHAR);
        case AST_BOOL: return int_value(expression->as.integer, TYPE_BOOL);
        case AST_FLOAT: return float_value(expression->as.floating);
        case AST_STRING: {
            RuntimeValue value = {0};
            value.type = TYPE_STRING;
            value.string = expression->as.string;               // borrow the AST's text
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
            if (op == OP_AND && !truth(left)) return int_value(0, TYPE_BOOL);     // short-circuit &&
            if (op == OP_OR && truth(left)) return int_value(1, TYPE_BOOL);       // short-circuit ||
            right = evaluate(runtime, expression->as.operation.right);
            if (runtime->failed) return int_value(0, TYPE_INT);
            if (op == OP_AND) return int_value(truth(right), TYPE_BOOL);          // left was true
            if (op == OP_OR) return int_value(truth(right), TYPE_BOOL);           // left was false
            if (left.type == TYPE_STRING && right.type == TYPE_STRING) {          // jumla == / !=
                int comparison = strcmp(left.string, right.string);
                return int_value(op == OP_EQ ? comparison == 0 : comparison != 0, TYPE_BOOL);
            }
            a = as_double(left);                                                  // numbers as double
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
```
Key points:
- **`expression->type` decides int vs float arithmetic.** It was written by the semantic checker.
  That is why `ishariya q = 7 / 2` gives `3`: the `/` node's type is `TYPE_INT` (both operands
  `adad`), so integer division runs; only afterwards is `3` widened to `3.0`.
- **Comparisons always use doubles** (`a`, `b`): an `int` or `char` converts to `double` exactly, so
  `3 chota hay 3.5` and `'A' barabar 65` both work with one code path.
- **The zero check uses `b == 0`** on the double, so it catches `1.5 / 0.0` too (verified:
  `runtime error: division by zero`). C itself would give `inf` for float division by zero — we
  chose to make it an error like the integer case.
- **Not checked:** `INT_MIN / -1` (SIGFPE crash, exit 136) and integer overflow (C signed overflow
  is undefined behaviour; in practice it wraps: `2147483647 + 1` prints `-2147483648`).
- **`if (runtime->failed) return …` after each operand** stops evaluation as soon as an error
  happened, so only one error message is printed.

### B6. `execute_list` — running statements

```c
static void execute_list(Runtime *runtime, Ast *statement) {
    RuntimeValue value;
    Symbol *symbol;
    Ast *item;
    int index;
    while (statement && !runtime->failed && !runtime->returned) {
        switch (statement->kind) {
            case AST_FUNCTION:
                break;                                    // a definition does nothing when reached
            case AST_CALL:
                call_function(runtime, statement);        // call statement: result discarded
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
                        symbol->value = float_value(symbol->value.integer);          // widen
                } else {
                    symbol->name = statement->as.array.name;
                    symbol->type = TYPE_ARRAY;
                    symbol->size = statement->as.array.size;
                    symbol->items = calloc((size_t)symbol->size, sizeof(int));        // zero-filled
                    if (!symbol->items) { free(symbol); runtime_error(runtime, "out of memory", NULL); break; }
                    index = 0;
                    for (item = statement->as.array.values; item && !runtime->failed; item = item->next)
                        symbol->items[index++] = evaluate(runtime, item).integer;     // initialisers in order
                }
                symbol->next = runtime->symbols;          // push at the head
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
            case AST_PRINT_EXPR: {                             // dikhao(a, b, c): one or more values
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
                        else printf("%d", value.integer);   // adad and muntaqi (1/0)
                    }
                    putchar('\n');
                }
                free(values);
                break;
            }
            case AST_PRINT_STRING:
                puts(statement->as.string);               // dead code: the parser no longer creates it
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
                    : int_value(0, TYPE_VOID);            // "wapis kardo"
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
```
Key points:
- **How `wapis` stops everything:** it sets `runtime->returned = 1`. Every enclosing
  `execute_list` / `while` of the **same frame** checks `!runtime->returned`, so the loops unwind.
  A `wapis` in a *function* sets the flag in that call's `frame` only; the caller continues.
- `%g` prints `3.75`, `3.5`, `0.333333`; a float holding 3 prints `3` (not `3.000000`).
- `puts` adds the newline for strings; the other formats contain `\n`.
- `AST_FUNCTION: break;` — definitions are not "executed"; `call_function` finds them by name.
  That is why a function can be called before its definition.

```c
int interpret(Ast *program) {
    Runtime runtime = {0};                 // top-level frame: globals = NULL, return_type = TYPE_INT (0)
    runtime.program = program;
    execute_list(&runtime, program);
    free_symbols(runtime.symbols);
    return runtime.failed ? 1 : runtime.return_value.integer;   // exit code
}
```

### B7. `src/semantic.c`

```c
struct Name { const char *text; AstType type; int size; Name *next; };   // compile-time symbol
typedef struct {
    Name *names;          // globals, then (temporarily) one function's params + locals on top
    Ast *program;         // to find functions
    AstType return_type;  // of the function being checked
    int in_function;      // 1 while checking a function body
    int failed;           // first error seen → stop
} Checker;

static Ast *find_function(Checker *checker, const char *text) {      // scan top-level list
    Ast *node;
    for (node = checker->program; node; node = node->next)
        if (node->kind == AST_FUNCTION && strcmp(node->as.function.name, text) == 0)
            return node;
    return NULL;
}

static Name *find_name(Checker *checker, const char *text) { ... linear search of checker->names ... }

static void semantic_error(Checker *checker, const char *message, const char *name) {
    if (checker->failed) return;                         // report only the FIRST error
    fprintf(stderr, "semantic error: %s%s%s\n", message, name ? " " : "", name ? name : "");
    checker->failed = 1;
}

static void add_name(Checker *checker, const char *text, AstType type, int size) {
    Name *name;
    if (find_name(checker, text) || find_function(checker, text)) {   // no duplicates, no shadowing,
        semantic_error(checker, "variable already declared", text);  // no variable named like a function
        return;
    }
    name = malloc(sizeof(*name));
    if (!name) { semantic_error(checker, "out of memory", NULL); return; }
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
```

```c
static AstType check_call(Checker *checker, Ast *call, int allow_void) {
    Ast *function = find_function(checker, call->as.call.name);
    Ast *param, *arg;
    if (!function) {
        semantic_error(checker, "undefined function", call->as.call.name);
        return TYPE_VOID;
    }
    param = function->as.function.params;
    arg = call->as.call.args;
    while (param && arg && !checker->failed) {                    // walk both lists together
        if (!assignable(param->as.binding.type, check_expression(checker, arg)) && !checker->failed)
            semantic_error(checker, "incompatible function argument", call->as.call.name);
        param = param->next;
        arg = arg->next;
    }
    if ((param || arg) && !checker->failed)                       // one list longer than the other
        semantic_error(checker, "wrong number of function arguments", call->as.call.name);
    call->type = function->as.function.return_type;
    if (call->type == TYPE_VOID && !allow_void && !checker->failed)
        semantic_error(checker, "khali function cannot be used as a value", call->as.call.name);
    return call->type;
}
```
`allow_void` is 1 only for a **call statement** (`show() kardo`) and 0 inside expressions
(`adad r = show()`, `dikhao(show())`).

```c
static AstType check_expression(Checker *checker, Ast *expression) {
    AstType left, right;
    Name *name;
    AstOp op;
    if (!expression || checker->failed) return TYPE_VOID;
    switch (expression->kind) {
        case AST_INT:    expression->type = TYPE_INT; break;
        case AST_FLOAT:  expression->type = TYPE_FLOAT; break;
        case AST_CHAR:   expression->type = TYPE_CHAR; break;
        case AST_STRING: expression->type = TYPE_STRING; break;
        case AST_BOOL:   expression->type = TYPE_BOOL; break;
        case AST_VAR:
            name = find_name(checker, expression->as.name);
            if (!name) {
                semantic_error(checker, "variable used before declaration", expression->as.name);
            } else if (name->type == TYPE_ARRAY) {
                semantic_error(checker, "array needs an index", expression->as.name);
            } else expression->type = name->type;                    // the variable's declared type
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
            } else {                                               // + - * /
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
```
- This is a **post-order** traversal: children first, then the node's own type from theirs.
- `harf + adad` → `TYPE_INT` (`'A' + 1` prints `66`); `-'A'` → `TYPE_INT`.
- `muntaqi == adad` → rejected (`sach barabar 1` → `comparison has incompatible types`) because
  `muntaqi` is not numeric and the types differ.

```c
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
                break;                                             // body is checked later (phase 3)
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
                if (!checker->failed) add_name(checker, statement->as.binding.name, type, 0);   // AFTER the value
                break;
            case AST_ARRAY_DECL:
                if (!top_level) { semantic_error(... "variable declarations are only allowed at top level" ...); break; }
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
                if (!name) { semantic_error(checker, "variable assigned before declaration", statement->as.binding.name); break; }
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
            case AST_PRINT_EXPR:                                   // check every value in dikhao(a, b, c)
                for (value = statement->as.expression; value && !checker->failed; value = value->next)
                    check_expression(checker, value);
                break;
            case AST_CALL:
                check_call(checker, statement, 1);                 // a khali call is fine as a statement
                break;
            case AST_RETURN:
                if (!statement->as.expression) {                   // "wapis kardo"
                    if (!checker->in_function || checker->return_type != TYPE_VOID)
                        semantic_error(checker, "wapis needs a return value", NULL);
                } else if (checker->in_function) {
                    if (checker->return_type == TYPE_VOID)
                        semantic_error(checker, "khali function cannot return a value", NULL);
                    else if (!assignable(checker->return_type,
                                         check_expression(checker, statement->as.expression)) && !checker->failed)
                        semantic_error(checker, "incompatible return type", NULL);
                } else if (check_expression(checker, statement->as.expression) != TYPE_INT && !checker->failed) {
                    semantic_error(checker, "wapis needs adad", NULL);   // top level: becomes the exit code
                }
                break;
            case AST_PRINT_STRING:
                break;
            case AST_IF:
                type = check_expression(checker, statement->as.conditional.condition);
                if (type != TYPE_INT && type != TYPE_BOOL && !checker->failed)
                    semantic_error(checker, "condition needs adad or muntaqi", NULL);
                check_statements(checker, statement->as.conditional.then_branch, 0);   // nested: top_level = 0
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
```

```c
static int always_returns(Ast *statement) {
    for (; statement; statement = statement->next) {
        if (statement->kind == AST_RETURN) return 1;                        // a wapis at this level
        if (statement->kind == AST_IF && statement->as.conditional.else_branch &&
            always_returns(statement->as.conditional.then_branch) &&
            always_returns(statement->as.conditional.else_branch)) return 1; // both branches return
    }
    return 0;
}
```
A simple, **conservative** control-flow check: a `jabtak` never counts (its body may run zero
times), so `adad f() { jabtak (1) { wapis 1 kardo } }` is rejected with
`function needs a return value f` even though it would always return (verified).

```c
int semantic_check(Ast *program) {
    Checker checker = {0};
    Ast *node, *previous, *param;
    Name *global_names;
    Name *next;
    checker.program = program;
    // PHASE 1: function signatures
    for (node = program; node && !checker.failed; node = node->next) {
        if (node->kind != AST_FUNCTION) continue;
        for (previous = program; previous != node; previous = previous->next)        // earlier function with same name?
            if (previous->kind == AST_FUNCTION &&
                strcmp(previous->as.function.name, node->as.function.name) == 0) {
                semantic_error(&checker, "function already declared", node->as.function.name);
                break;
            }
        for (param = node->as.function.params; param && !checker.failed; param = param->next)
            if (param->as.binding.type == TYPE_VOID)
                semantic_error(&checker, "khali cannot be a parameter type", param->as.binding.name);
    }
    // PHASE 2: all top-level statements, in order (builds the global names)
    check_statements(&checker, program, 1);
    global_names = checker.names;
    // PHASE 3: each function body, with ALL globals visible
    for (node = program; node && !checker.failed; node = node->next) {
        if (node->kind != AST_FUNCTION) continue;
        checker.in_function = 1;
        checker.return_type = node->as.function.return_type;
        for (param = node->as.function.params; param && !checker.failed; param = param->next)
            add_name(&checker, param->as.binding.name, param->as.binding.type, 0);
        if (!checker.failed) check_statements(&checker, node->as.function.body, 1);  // locals allowed at the body's top level
        if (!checker.failed && checker.return_type != TYPE_VOID &&
            !always_returns(node->as.function.body))
            semantic_error(&checker, "function needs a return value", node->as.function.name);
        while (checker.names != global_names) {          // pop this function's params + locals
            next = checker.names->next;
            free(checker.names);
            checker.names = next;
        }
        checker.in_function = 0;
    }
    while (checker.names) {                              // free the globals
        next = checker.names->next;
        free(checker.names);
        checker.names = next;
    }
    return checker.failed ? 1 : 0;
}
```
Why three phases?
- **Phase 1** makes duplicate functions and `khali` parameters errors before anything else.
- **Phase 2** checks the "main program" in source order, so use-before-declare is detected for
  globals. Calls are checked with `find_function`, which scans the **whole** list → a function may
  be called **before** its definition and functions may call each other (mutual recursion) — no
  prototypes needed.
- **Phase 3** checks bodies after all globals are known. Because `checker.names` is a stack,
  "popping back to `global_names`" removes exactly that function's params and locals → two
  functions may both have a local `t` (verified: `a() + b()` prints `3`).
- Consequence: a body may use a global declared later in the file than the function — accepted
  statically, but see the interpreter "snapshot" limitation in B4.

Why are declarations only allowed at the top level of the program / of a function body?
1. The language has **no block scope**; one flat list per scope keeps all three symbol tables simple.
2. A declaration inside `jabtak` would run on every iteration → "already declared" on the second pass.
3. A declaration inside `agar` would make the variable exist only on some paths.
4. Codegen can allocate every variable once (`@v_x` global or one `alloca` in the entry block).

---

## C. Worked traces

### C1. Type annotation of `ishariya r = n / 2 + 0.5 kardo` (with `adad n = 7`)
```
AST_DECL r (binding.type = TYPE_FLOAT)
  └── AST_BINARY OP_ADD                 type = FLOAT  (right side is FLOAT)
        ├── AST_BINARY OP_DIV           type = INT    (n: INT, 2: INT)
        │     ├── AST_VAR n             type = INT    (from Name "n")
        │     └── AST_INT 2             type = INT
        └── AST_FLOAT 0.5               type = FLOAT
assignable(FLOAT, FLOAT) → OK
```
Run: `7 / 2` → integer division (node type INT) → `3`; `3 + 0.5` (node type FLOAT) → `3.5`.

### C2. Interpreter trace of `factorial(3)` from `examples/functions.ru`
```text
adad factorial(adad n) {
    agar (n chota barabar 1) { wapis 1 kardo }
    wapis n * factorial(n - 1) kardo
}
```
| Depth | Frame symbols | What happens | Returns |
| --- | --- | --- | --- |
| 0 | globals (`base`) | `dikhao(factorial(3))` → `call_function` | |
| 1 | `n=3` | `3 <= 1` false; evaluate `n * factorial(n-1)`: left `3`, then call | |
| 2 | `n=2` | `2 <= 1` false; `2 * factorial(1)` | |
| 3 | `n=1` | `1 <= 1` true → `wapis 1` sets `frame.returned` | `1` |
| 2 | `n=2` | `2 * 1` → `wapis 2` | `2` |
| 1 | `n=3` | `3 * 2` → `wapis 6` | `6` |
Each frame is a separate `Runtime frame` on the C stack, so the three `n` symbols never collide.
Each frame's `globals` is the top-level symbol list, so all of them could read `base`.

---

## D. "Write the missing line" drills

1. `new_ast` — the allocation and the kind line.
   <details><summary>answer</summary>

   `Ast *node = calloc(1, sizeof(*node));` … `node->kind = kind;`
   </details>
2. `ast_float` body (3 lines between `new_ast` and `return`).
   <details><summary>answer</summary>

   `Ast *node = new_ast(AST_FLOAT); node->type = TYPE_FLOAT; node->as.floating = value;`
   </details>
3. `ast_typed_binding` body.
   <details><summary>answer</summary>

   ```c
   Ast *node = ast_binding(AST_DECL, name, value);
   node->as.binding.type = type;
   return node;
   ```
   </details>
4. `ast_function` — the four field assignments.
   <details><summary>answer</summary>

   ```c
   node->as.function.name = name;
   node->as.function.return_type = type;
   node->as.function.params = params;
   node->as.function.body = body;
   ```
   </details>
5. `ast_append` (whole function).
   <details><summary>answer</summary>

   ```c
   Ast *tail;
   if (!list) return node;
   for (tail = list; tail->next; tail = tail->next) {}
   tail->next = node;
   return list;
   ```
   </details>
6. `ast_free`: the first line inside the `while`, the `AST_FUNCTION` case, and the last two lines.
   <details><summary>answer</summary>

   `next = node->next;` … `free(node->as.function.name); ast_free(node->as.function.params); ast_free(node->as.function.body);` … `free(node); node = next;`
   </details>
7. `ast_free`: the `AST_ARRAY_ASSIGN` case and the `AST_PRINT_STRING`/`AST_STRING` case.
   <details><summary>answer</summary>

   ```c
   case AST_ARRAY_ASSIGN:
       free(node->as.array_assignment.name);
       ast_free(node->as.array_assignment.index);
       ast_free(node->as.array_assignment.value);
       break;
   case AST_PRINT_STRING:
   case AST_STRING:
       free(node->as.string);
       break;
   ```
   </details>
8. `find_symbol` — both loops.
   <details><summary>answer</summary>

   ```c
   for (symbol = runtime->symbols; symbol; symbol = symbol->next) {
       if (strcmp(symbol->name, name) == 0) return symbol;
   }
   for (symbol = runtime->globals; symbol; symbol = symbol->next) {
       if (strcmp(symbol->name, name) == 0) return symbol;
   }
   return NULL;
   ```
   </details>
9. `runtime_error` body. → `fprintf(stderr, "runtime error: %s%s%s\n", message, name ? " " : "", name ? name : ""); runtime->failed = 1; return 0;`
10. `as_double` and `truth` bodies.
    <details><summary>answer</summary>

    `return value.type == TYPE_FLOAT ? value.floating : value.integer;`
    `return value.type == TYPE_FLOAT ? value.floating != 0 : value.integer != 0;`
    </details>
11. `call_function`: the depth/undefined check.
    <details><summary>answer</summary>

    ```c
    if (!function || runtime->depth >= 128) {
        runtime_error(runtime, function ? "function call depth exceeded" : "undefined function", call->as.call.name);
        return value;
    }
    ```
    </details>
12. `call_function`: the four `frame.` setup lines.
    <details><summary>answer</summary>

    ```c
    frame.program = runtime->program;
    frame.return_type = function->as.function.return_type;
    frame.globals = runtime->globals ? runtime->globals : runtime->symbols;
    frame.depth = runtime->depth + 1;
    ```
    </details>
13. `call_function`: the parameter value with widening.
    <details><summary>answer</summary>

    ```c
    symbol->value = symbol->type == TYPE_FLOAT && value.type != TYPE_FLOAT
        ? float_value(value.integer) : value;
    ```
    </details>
14. `call_function`: the last four lines before `return value;`.
    <details><summary>answer</summary>

    ```c
    if (!runtime->failed) execute_list(&frame, function->as.function.body);
    if (frame.failed) runtime->failed = 1;
    value = frame.returned ? frame.return_value : int_value(0, function->as.function.return_type);
    free_symbols(frame.symbols);
    ```
    </details>
15. `evaluate`: the two short-circuit lines.
    <details><summary>answer</summary>

    ```c
    if (op == OP_AND && !truth(left)) return int_value(0, TYPE_BOOL);
    if (op == OP_OR && truth(left)) return int_value(1, TYPE_BOOL);
    ```
    </details>
16. `evaluate`: the string comparison block.
    <details><summary>answer</summary>

    ```c
    if (left.type == TYPE_STRING && right.type == TYPE_STRING) {
        int comparison = strcmp(left.string, right.string);
        return int_value(op == OP_EQ ? comparison == 0 : comparison != 0, TYPE_BOOL);
    }
    ```
    </details>
17. `evaluate`: the zero check.
    <details><summary>answer</summary>

    ```c
    if ((op == OP_DIV || op == OP_MOD) && b == 0) {
        runtime_error(runtime, op == OP_DIV ? "division by zero" : "modulo by zero", NULL);
        return int_value(0, TYPE_INT);
    }
    ```
    </details>
18. `evaluate`: the `OP_ADD`, `OP_DIV` and `OP_MOD` cases.
    <details><summary>answer</summary>

    ```c
    case OP_ADD: return expression->type == TYPE_FLOAT ? float_value(a + b) : int_value(left.integer + right.integer, TYPE_INT);
    case OP_DIV: return expression->type == TYPE_FLOAT ? float_value(a / b) : int_value(left.integer / right.integer, TYPE_INT);
    case OP_MOD: return int_value(left.integer % right.integer, TYPE_INT);
    ```
    </details>
19. `evaluate`: the `AST_INDEX` case.
    <details><summary>answer</summary>

    ```c
    symbol = find_symbol(runtime, expression->as.indexed.name);
    left = evaluate(runtime, expression->as.indexed.index);
    if (!runtime->failed && symbol && left.integer >= 0 && left.integer < symbol->size)
        return int_value(symbol->items[left.integer], TYPE_INT);
    if (!runtime->failed) runtime_error(runtime, "array index out of bounds", expression->as.indexed.name);
    return int_value(0, TYPE_INT);
    ```
    </details>
20. `evaluate`: the `AST_UNARY` case.
    <details><summary>answer</summary>

    ```c
    left = evaluate(runtime, expression->as.operation.left);
    if (expression->as.operation.op == OP_NOT) return int_value(!truth(left), TYPE_BOOL);
    return left.type == TYPE_FLOAT ? float_value(-left.floating) : int_value(-left.integer, TYPE_INT);
    ```
    </details>
21. `execute_list`: the `while` header.
    → `while (statement && !runtime->failed && !runtime->returned) {`
22. `execute_list`: the array-declaration branch (from `symbol->name =` to the initialiser loop).
    <details><summary>answer</summary>

    ```c
    symbol->name = statement->as.array.name;
    symbol->type = TYPE_ARRAY;
    symbol->size = statement->as.array.size;
    symbol->items = calloc((size_t)symbol->size, sizeof(int));
    if (!symbol->items) { free(symbol); runtime_error(runtime, "out of memory", NULL); break; }
    index = 0;
    for (item = statement->as.array.values; item && !runtime->failed; item = item->next)
        symbol->items[index++] = evaluate(runtime, item).integer;
    ```
    </details>
23. `execute_list`: the two lines that push a new symbol.
    → `symbol->next = runtime->symbols;` `runtime->symbols = symbol;`
24. `execute_list`: the `AST_PRINT_EXPR` printing loop (after all values were evaluated).
    <details><summary>answer</summary>

    ```c
    for (index = 0; index < count; ++index) {
        value = values[index];
        if (index) putchar(' ');
        if (value.type == TYPE_STRING) fputs(value.string, stdout);
        else if (value.type == TYPE_CHAR) putchar(value.integer);
        else if (value.type == TYPE_FLOAT) printf("%g", value.floating);
        else printf("%d", value.integer);
    }
    putchar('\n');
    ```
    Why evaluate everything first? `dikhao("pehle", 10 / z)` with `z = 0` must print only the
    error, not `pehle` followed by an error on the same line (tested: both modes print only
    `runtime error: division by zero`).
    </details>
25. `execute_list`: the `AST_WHILE` case.
    <details><summary>answer</summary>

    ```c
    while (!runtime->failed && !runtime->returned && truth(evaluate(runtime, statement->as.loop.condition))) {
        execute_list(runtime, statement->as.loop.body);
    }
    ```
    </details>
26. `execute_list`: the `AST_RETURN` case.
    <details><summary>answer</summary>

    ```c
    runtime->return_value = statement->as.expression
        ? evaluate(runtime, statement->as.expression)
        : int_value(0, TYPE_VOID);
    if (runtime->return_type == TYPE_FLOAT && runtime->return_value.type != TYPE_FLOAT)
        runtime->return_value = float_value(runtime->return_value.integer);
    runtime->returned = !runtime->failed;
    ```
    </details>
27. `interpret` (whole function).
    <details><summary>answer</summary>

    ```c
    Runtime runtime = {0};
    runtime.program = program;
    execute_list(&runtime, program);
    free_symbols(runtime.symbols);
    return runtime.failed ? 1 : runtime.return_value.integer;
    ```
    </details>
28. `add_name`: the duplicate check. → `if (find_name(checker, text) || find_function(checker, text)) { semantic_error(checker, "variable already declared", text); return; }`
29. `numeric` and `assignable` bodies.
    <details><summary>answer</summary>

    ```c
    return type == TYPE_INT || type == TYPE_CHAR || type == TYPE_FLOAT;
    return target == source || (target == TYPE_FLOAT &&
           (source == TYPE_INT || source == TYPE_CHAR));
    ```
    </details>
30. `check_call`: the argument loop and the count check.
    <details><summary>answer</summary>

    ```c
    while (param && arg && !checker->failed) {
        if (!assignable(param->as.binding.type, check_expression(checker, arg)) && !checker->failed)
            semantic_error(checker, "incompatible function argument", call->as.call.name);
        param = param->next;
        arg = arg->next;
    }
    if ((param || arg) && !checker->failed)
        semantic_error(checker, "wrong number of function arguments", call->as.call.name);
    ```
    </details>
31. `check_call`: the last three statements.
    <details><summary>answer</summary>

    ```c
    call->type = function->as.function.return_type;
    if (call->type == TYPE_VOID && !allow_void && !checker->failed)
        semantic_error(checker, "khali function cannot be used as a value", call->as.call.name);
    return call->type;
    ```
    </details>
32. `check_expression`: the `AST_VAR` case.
    <details><summary>answer</summary>

    ```c
    name = find_name(checker, expression->as.name);
    if (!name) {
        semantic_error(checker, "variable used before declaration", expression->as.name);
    } else if (name->type == TYPE_ARRAY) {
        semantic_error(checker, "array needs an index", expression->as.name);
    } else expression->type = name->type;
    break;
    ```
    </details>
33. `check_expression`: the unary result-type line. → `expression->type = op == OP_NOT ? TYPE_BOOL : left == TYPE_FLOAT ? TYPE_FLOAT : TYPE_INT;`
34. `check_expression`: the `==`/`!=` branch and the arithmetic `else` branch.
    <details><summary>answer</summary>

    ```c
    } else if (op == OP_EQ || op == OP_NE) {
        if (!(numeric(left) && numeric(right)) && left != right)
            semantic_error(checker, "comparison has incompatible types", NULL);
        expression->type = TYPE_BOOL;
    ...
    } else {
        if (!numeric(left) || !numeric(right))
            semantic_error(checker, "arithmetic needs numbers", NULL);
        expression->type = left == TYPE_FLOAT || right == TYPE_FLOAT ? TYPE_FLOAT : TYPE_INT;
    }
    ```
    </details>
35. `check_statements`: the `AST_DECL` case (whole — answer in B7).
36. `check_statements`: the `AST_RETURN` case (whole — three branches; answer in B7).
37. `always_returns` (whole function).
    <details><summary>answer</summary>

    ```c
    for (; statement; statement = statement->next) {
        if (statement->kind == AST_RETURN) return 1;
        if (statement->kind == AST_IF && statement->as.conditional.else_branch &&
            always_returns(statement->as.conditional.then_branch) &&
            always_returns(statement->as.conditional.else_branch)) return 1;
    }
    return 0;
    ```
    </details>
38. `semantic_check`: the function-body loop body (phase 3).
    <details><summary>answer</summary>

    ```c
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
    ```
    </details>

### "What breaks if this line is removed?"

| Removed / changed | Effect |
| --- | --- |
| `node->type = TYPE_FLOAT;` in `ast_float` | Nothing visible: `check_expression` sets `AST_FLOAT`'s type again. (The constructor type is a convenience; the checker is the source of truth.) |
| `next = node->next;` in `ast_free` | `node->next` is read after `free(node)` → use-after-free |
| `free(symbol->items);` in `free_symbols` | memory leak of every array (no visible output change) |
| `frame.globals = …` line | functions cannot see any global → `runtime error: undefined variable counter` |
| `frame.depth = runtime->depth + 1;` | every frame keeps depth 0 (from `= {0}`) → the 128 limit never triggers → very deep recursion overflows the C stack (segfault) |
| `if (frame.failed) runtime->failed = 1;` | an error inside a function is printed but the program continues and may exit 0 |
| float widening in `call_function` | `half(7)` would put an int into a float param; `value / 2` is typed FLOAT so `as_double` still gives `3.5`, but `dikhao(value)` inside would print via `%d` (wrong type tag) |
| the two short-circuit lines | `zero && (10 / zero)` evaluates the right side → `runtime error: division by zero` (test fails) |
| the zero check | C division by zero → SIGFPE crash (exit 136) for ints; `inf` for floats |
| `!runtime->returned` in the `while` header of `execute_list` | statements after `wapis` keep running |
| `runtime->returned = !runtime->failed;` | `wapis` never stops anything; functions return 0/default |
| `AST_FUNCTION: break;` | falls to `default` → `runtime error: invalid statement` for every program with a function |
| `find_function` in `add_name` | `adad f = 2` next to function `f` would be accepted |
| `if (!checker.failed) add_name(...)` moved before `check_expression` in `AST_DECL` | `adad x = x kardo` would be accepted (reads an uninitialised x) |
| `check_statements(..., 0)` → `1` for `agar` branches | declarations inside `agar` accepted → interpreter "already declared" on loops, codegen still allocates once → modes disagree |
| `always_returns` check | `functions_missing_return.ru` accepted; interpreter returns 0, native returns `0` from the default `ret` |
| popping names back to `global_names` | the second function's local `t` → `variable already declared t` |
| `call->type = …` in `check_call` | every call keeps type 0 (`adad`) and `check_call` returns it → calls to non-`adad` functions fail type checking (`jumla g = greeting()` → `incompatible declaration type g`) and `khali` calls are no longer caught |

---

## E. Viva questions with answers (rapid fire)

**AST**
1. *Why a tagged union?* — One node type, small memory; `kind` says which union member is valid.
2. *Why `calloc` in `new_ast`?* — Zero-fills: `next = NULL`, pointers NULL, `type = TYPE_INT` (0).
3. *Why does `ast_integer` not set `type` but `ast_float` does?* — `TYPE_INT` is 0, already set by `calloc`.
4. *How are function parameters stored?* — As `AST_PARAM` nodes (binding name + type) linked by `next`.
5. *Why is `ast_free` iterative over `next` but recursive into children?* — Long statement lists would otherwise recurse deeply; children are shallow.
6. *Who owns name strings?* — The AST node; the lexer mallocs them, `ast_free` frees them. Symbol tables only borrow.
7. *Why must `interpret()`/`semantic_check()` not free names?* — `ast_free` would free them again → double free.
8. *Is `AST_PRINT_STRING` used?* — No, the parser stopped creating it when strings became expressions. Dead code kept in `ast_free`/`interpret`.
9. *Difference between `node->type` and `as.binding.type`?* — Result type of an expression (filled by the checker) vs declared type of a variable/parameter.

**Semantic analysis**
10. *What does the semantic checker check?* — Declare-before-use, no duplicates, placement of declarations/functions, all type rules, call argument count and types, `khali` rules, every path returns, top-level `wapis` is `adad`.
11. *Why check the initialiser before `add_name`?* — So `adad x = x kardo` is "used before declaration".
12. *Why only the first error?* — `semantic_error` returns early once `failed` is set; later errors are often cascades of the first.
13. *What implicit conversions exist?* — Only `adad`/`harf` → `ishariya` (`assignable`). No narrowing, no bool↔int.
14. *Type of `'A' + 1`? Of `2 + 0.5`? Of `3 chota hay 4`?* — `adad` (66), `ishariya` (2.5), `muntaqi` (1).
15. *Can you compare strings?* — Only `==`/`!=` (`strcmp`); `<` is `ordered comparison needs numbers`.
16. *Can a condition be a float?* — No: `condition needs adad or muntaqi`.
17. *How can a function be called before it is defined?* — `find_function` scans the whole top-level list; bodies are checked in phase 3.
18. *Why can't a parameter be named like a global?* — `add_name` finds the global → `variable already declared x` (no shadowing).
19. *How does the checker know a function returns on all paths?* — `always_returns`: a `wapis` at that level, or an `agar` with `warna` where both branches always return. Loops never count (conservative).
20. *What does `allow_void` do?* — Lets a `khali` call be a statement but not a value.
21. *How are a function's locals removed after checking it?* — `checker.names` is a stack; pop until it equals `global_names`.
22. *Where is `node->type` used later?* — Interpreter: int vs float arithmetic. Codegen: LLVM types (`i32`/`double`/`ptr`), `fadd` vs `add`, printf format, `sitofp`.
23. *Why is semantic analysis a separate pass from parsing?* — The grammar stays simple (no types in it), errors are clearer, and both back ends share one checker.

**Interpreter**
24. *What is `RuntimeValue`?* — A tagged value: type + int/double/string field.
25. *How are function calls implemented?* — `call_function`: new `Runtime frame`, params bound by value, body run with `execute_list(&frame, …)`, frame freed.
26. *Static or dynamic scoping?* — Static: `frame.globals` is always the global list, never the caller's locals.
27. *How does recursion work?* — Each call has its own frame on the C stack; C recursion mirrors language recursion.
28. *Why the 128 limit?* — Protect the C stack from overflow; error `function call depth exceeded`.
29. *What does a `khali` function return?* — `int_value(0, TYPE_VOID)` for `wapis kardo`, or `int_value(0, return_type)` if it ends without `wapis`; the value is never used.
30. *How does `wapis` inside a loop inside a function stop?* — Sets `frame.returned`; the loops of that frame check it.
31. *What is printed for `muntaqi`?* — `1`/`0` via `%d`. For `ishariya`: `%g` (`3.75`, `0.333333`).
32. *What if a global is declared after a call that reads it?* — Semantic accepts; interpreter: `runtime error: undefined variable g` (frame's global snapshot); native prints `0`. Known limitation.
33. *Exit code?* — `failed ? 1 : runtime.return_value.integer`.
34. *Where can runtime errors happen?* — Division/modulo by zero, array out of bounds, call depth; (undefined variable/function only in the late-global case or defensively).
35. *Is `1.5 / 0.0` an error?* — Yes: `b == 0` is checked on the double, so both modes print `runtime error: division by zero`.

---

## F. Live-coding tasks to rehearse

1. **Report all semantic errors, not just the first.** Remove the early `return` in `semantic_error`
   (keep setting `failed`) and remove the `!checker->failed` guards that stop traversal.
2. **Allow `muntaqi b = 1`.** Extend `assignable`: `|| (target == TYPE_BOOL && source == TYPE_INT)`.
3. **Add a warning for unused variables.** Add `int used;` to `Name`, set it in the `AST_VAR` case,
   and print a warning for names with `used == 0` before freeing them.
4. **Raise the recursion limit to 1000.** Change `runtime->depth >= 128` → `>= 1000` (and accept the
   C-stack risk).
5. **Fix the late-global problem.** Instead of copying the global list head into the frame (a
   snapshot), store a pointer to the top-level `Runtime` in every frame (e.g. `Runtime *top;`) and
   let `find_symbol` search `runtime->top->symbols` at lookup time, so globals declared after the
   call become visible. (Semantic + native already behave that way.)
6. **Add `OP_POW` to the interpreter.** New enum value, `check_expression` treats it like `*`, and
   `evaluate` computes it with a loop (int) or `pow` (float, link `-lm`).
