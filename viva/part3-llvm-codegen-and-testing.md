# PART 3 — LLVM IR Code Generation (Phase 2), AOT Build and Testing

**Owner:** Member 3
**Files you must know line by line:**

| File | Lines | What it is |
| --- | --- | --- |
| `include/codegen.h` | 10 | `emit_llvm_ir()` prototype |
| `src/codegen.c` | 404 | Walks the AST and prints textual LLVM IR |
| `tests/run_tests.sh` | 101 | End-to-end tests of both modes (19 checks) |
| `tests/programs/*.ru` | 9 files | Positive and negative test programs |
| `Dockerfile`, `.dockerignore`, `.gitattributes` | small | Reproducible Arch Linux build/test |

**You must also be able to explain (one level deep):** the `Ast` struct and its `kind → union member`
table (Part 2, `include/ast.h`) because codegen reads it everywhere, and how
`main.c: build_executable()` (Part 1) writes your IR to a temp file and runs
`clang -x ir`. Read `00-project-overview.md` first.

How to use this document: theory (A) → line-by-line with the source open (B) → the IR traces (C)
→ drills with the answers covered (D) → rapid-fire Q&A (E) → live-coding rehearsals (F).

---

## A. Theory you must be able to explain

### A1. What LLVM IR is
- LLVM IR is a **typed, low-level, target-independent intermediate representation**, written in
  **SSA form** (Static Single Assignment): every virtual register (`%t3`) is assigned **exactly once**.
- It looks like assembly for an imaginary machine with infinite registers. Clang/LLVM then does
  instruction selection, register allocation, and produces real x86-64/ARM machine code.
- **Why generate LLVM IR instead of assembly?** Portability (one back end for all CPUs),
  free optimisations (`-O2`), no register allocation or calling conventions to write ourselves.
- We emit IR as **plain text** with `fprintf` (a `.ll` file). Alternative: the LLVM C/C++ API
  (`LLVMBuildAdd` …). Text needs no LLVM library linked into our compiler — only the `clang` command.

### A2. Structure of an LLVM module
```
declare i32 @printf(ptr, ...)            ; external function (from libc)
@.str.0 = private unnamed_addr constant [11 x i8] c"y bara hai\00"   ; global constant
define i32 @main() {                     ; function definition
entry:                                   ; first basic block
  %v_x = alloca i32                      ; stack slot
  store i32 10, ptr %v_x
  ...
  ret i32 0                              ; terminator
}
```
- `@name` = global (functions, constants); `%name` = local (registers, stack slots, labels).
- **Basic block** = a label followed by straight-line instructions that **must end with exactly one
  terminator** (`br`, `ret`, `unreachable`). Nothing may follow a terminator in the same block.
- **Control-flow graph (CFG)**: blocks are nodes, `br` edges connect them.
- `i32` 32-bit int, `i1` boolean (1 bit), `i8` byte, `ptr` opaque pointer (LLVM ≥ 15).

### A3. Variables: `alloca` / `load` / `store` (memory form)
- SSA registers can't be reassigned, but Roman Urdu variables change (`i = i + 1`).
  Solution (the same one Clang uses at `-O0`): give each variable a **stack slot** with `alloca`,
  and read/write it with `load`/`store`. Only the temporaries `%tN` are SSA.
- LLVM's **`mem2reg`** optimisation later turns those allocas into pure SSA registers with
  **phi** nodes — but only for allocas in the **entry block**, which is one reason we put all
  allocas there.

### A4. Phi nodes
- `%x = phi i1 [ %a, %blockA ], [ false, %blockB ]` = "x is `%a` if we arrived from `blockA`,
  `false` if we arrived from `blockB`". This is how SSA merges values from different paths.
- Used here for **short-circuit `&&` / `||`**. The listed blocks must be the **actual
  predecessor blocks** — that's why the generator tracks `current_block`.

### A5. Three-address code / instruction selection mapping

| Roman Urdu AST | LLVM instruction |
| --- | --- |
| `OP_ADD / SUB / MUL` | `add` / `sub` / `mul` `i32` |
| `OP_DIV / MOD` | zero check + `sdiv` / `srem` (signed) |
| `OP_LT LE GT GE EQ NE` | `icmp slt / sle / sgt / sge / eq / ne` → `i1`, then `zext` to `i32` |
| `OP_NEG` | `sub i32 0, x` |
| `OP_NOT` | `icmp eq i32 x, 0` → `zext` |
| `OP_AND / OR` | conditional branches + `phi i1` → `zext` |
| `dikhao(e)` | `call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 e)` |
| `dikhao("s")` | `call ... @printf(ptr @.fmt.str, ptr @.str.N)` |
| `agar` | `icmp ne` + `br i1` + blocks `if.then.N / if.else.N / if.end.N` |
| `jabtak` | blocks `while.cond.N / while.body.N / while.end.N` with a back edge |
| `wapis e` | `ret i32 e` |

`s` = **signed** comparisons/division (our ints are signed). Unsigned would be `ult`, `udiv`.

### A6. AOT vs JIT
- **AOT (ahead of time)** — what we do: IR → `clang` → native executable on disk, run later.
- **JIT** — compile IR to machine code in memory at run time and execute immediately (e.g. `lli file.ll`,
  or LLVM ORC API). The proposal mentioned JIT; the delivered Phase 2 is AOT. You can still demo
  JIT-style execution of our IR with `lli build/demo.ll` if the `llvm` package is installed.

---

## B. Line-by-line walkthrough of `src/codegen.c`

### B1. Data structures
```c
struct Variable { const char *name; Variable *next; };          // declared variables (borrowed names)
struct StringConstant { Ast *node; int id; size_t length; StringConstant *next; };  // one per dikhao("...")

typedef struct {
    FILE *output;              // where IR text goes (file, temp file, or stdout)
    Variable *variables;
    StringConstant *strings;
    int next_temporary;        // counter for %t0, %t1, ...
    int next_label;            // counter for if.then.0, while.cond.3, ...
    char current_block[64];    // NAME OF THE BLOCK WE ARE CURRENTLY EMITTING INTO (for phi)
    int failed;
} Generator;

typedef struct { char text[32]; } Value;   // an operand as TEXT: "42" (immediate) or "%t7" (register)
```
**Why is `Value` a string?** An expression's result is either a constant or a register; storing the
textual operand lets us paste it straight into the next instruction (`add i32 %t3, 1`) — no need
to put constants into registers first.

### B2. Helpers
```c
static void codegen_error(Generator *generator, const char *format, ...) {  // printf-style, variadic
    va_list arguments;
    if (generator->failed) return;            // first error only
    fputs("code generation error: ", stderr);
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    fputc('\n', stderr);
    generator->failed = 1;
}

static Variable *find_variable(...)            // linear search, strcmp
static void add_variable(Generator *generator, const char *name) {
    ... duplicate check → codegen_error ...
    variable = calloc(1, sizeof(*variable));
    variable->name = name;
    tail = &generator->variables;              // pointer-to-pointer: append at TAIL
    while (*tail) tail = &(*tail)->next;
    *tail = variable;                          // keeps declaration order → allocas appear in source order
}
```
`Variable **tail` trick: walk a pointer to the `next` field itself, so the empty-list case needs no
special `if`.

```c
static void add_string(Generator *generator, Ast *node) {
    StringConstant *string = calloc(1, sizeof(*string));
    ...
    string->node = node;
    string->length = strlen(node->as.string) + 1;     // +1 for the \00 terminator
    tail = &generator->strings;
    while (*tail) tail = &(*tail)->next;
    if (generator->strings) {                          // id = last id + 1 (first string gets id 0 from calloc)
        StringConstant *last = generator->strings;
        while (last->next) last = last->next;
        string->id = last->id + 1;
    }
    *tail = string;
}
```

### B3. The pre-pass: `collect_program`
```c
static void collect_program(Generator *generator, Ast *statement) {
    while (statement && !generator->failed) {
        switch (statement->kind) {
            case AST_DECL:         add_variable(generator, statement->as.binding.name); break;
            case AST_PRINT_STRING: add_string(generator, statement); break;
            case AST_IF:   collect_program(generator, statement->as.conditional.then_branch);
                           collect_program(generator, statement->as.conditional.else_branch); break;
            case AST_WHILE: collect_program(generator, statement->as.loop.body); break;
            default: break;
        }
        statement = statement->next;
    }
}
```
**Why two passes?** (Very likely question.)
1. **String constants are globals** and must be written **before** `define i32 @main()`, but we write
   the file top-to-bottom in one go — so we must know every string first.
2. **All `alloca`s go in the `entry` block**: if an `alloca` were inside a loop body it would grab new
   stack space every iteration, and `mem2reg` only promotes entry-block allocas.

### B4. Counters and blocks
```c
static int temporary(Generator *g) { return g->next_temporary++; }   // %t0, %t1, ... never reused
static int label(Generator *g)     { return g->next_label++; }       // unique label numbers

static void begin_block(Generator *generator, const char *prefix, int number) {
    snprintf(generator->current_block, sizeof(generator->current_block), "%s.%d", prefix, number);
    fprintf(generator->output, "\n%s:\n", generator->current_block);   // prints e.g. "\nwhile.cond.3:\n"
}
static Value immediate(int integer)  { snprintf(value.text, ..., "%d", integer); }   // "42"
static Value register_value(int n)   { snprintf(value.text, ..., "%%t%d", n); }      // "%t7"  (%% prints one %)
```
**Why named temporaries `%t7` instead of LLVM's numbered `%7`?** Numbered values must be strictly
sequential in definition order across the whole function (and unnamed blocks also consume numbers).
Named values have no such rule, so we never have to worry about ordering.
**Why the `%v_` prefix for variables?** So a Roman Urdu variable called `t1` becomes `%v_t1` and can't
clash with temporary `%t1`.

### B5. `emit_expression` — returns the `Value` holding the result
```c
case AST_INT:
    return immediate(expression->as.integer);                 // no instruction at all

case AST_VAR:
    if (!find_variable(...)) { codegen_error(...undefined variable...); return left; }
    first = temporary(generator);
    fprintf(out, "  %%t%d = load i32, ptr %%v_%s\n", first, expression->as.name);
    return register_value(first);

case AST_UNARY:
    left = emit_expression(generator, expression->as.operation.left);
    first = temporary(generator);
    if (op == OP_NEG) {
        fprintf(out, "  %%t%d = sub i32 0, %s\n", first, left.text);         // -x  ==  0 - x
        return register_value(first);
    }
    fprintf(out, "  %%t%d = icmp eq i32 %s, 0\n", first, left.text);         // !x  ==  (x == 0)
    second = temporary(generator);
    fprintf(out, "  %%t%d = zext i1 %%t%d to i32\n", second, first);         // i1 → i32 (0/1)
    return register_value(second);
```

**Short-circuit `&&` / `||`** (the hardest part — learn it cold):
```c
left = emit_expression(generator, expression->as.operation.left);       // left evaluated in current block
if (operation == OP_AND || operation == OP_OR) {
    int rhs_label = label(generator);
    int short_label = label(generator);
    int end_label = label(generator);
    ...
    first = temporary(generator);
    fprintf(out, "  %%t%d = icmp ne i32 %s, 0\n", first, left.text);   // left as i1
    if (operation == OP_AND)       // true → must check rhs; false → short-circuit (result false)
        fprintf(out, "  br i1 %%t%d, label %%bool.rhs.%d, label %%bool.short.%d\n", first, rhs_label, short_label);
    else                           // OR: true → short-circuit (result true); false → check rhs
        fprintf(out, "  br i1 %%t%d, label %%bool.short.%d, label %%bool.rhs.%d\n", first, short_label, rhs_label);

    begin_block(generator, "bool.rhs", rhs_label);
    right = emit_expression(generator, expression->as.operation.right);   // MAY CREATE MORE BLOCKS!
    second = temporary(generator);
    fprintf(out, "  %%t%d = icmp ne i32 %s, 0\n", second, right.text);
    snprintf(rhs_block, sizeof(rhs_block), "%s", generator->current_block);  // REAL predecessor of end
    fprintf(out, "  br label %%bool.end.%d\n", end_label);

    begin_block(generator, "bool.short", short_label);
    fprintf(out, "  br label %%bool.end.%d\n", end_label);

    begin_block(generator, "bool.end", end_label);
    combined = temporary(generator);
    fprintf(out, "  %%t%d = phi i1 [ %%t%d, %%%s ], [ %s, %%bool.short.%d ]\n",
            combined, second, rhs_block, operation == OP_AND ? "false" : "true", short_label);
    widened = temporary(generator);
    fprintf(out, "  %%t%d = zext i1 %%t%d to i32\n", widened, combined);
    return register_value(widened);
}
```
**THE key question: why `rhs_block` = `current_block` instead of just `bool.rhs.N`?**
Because the right operand can itself contain `&&`, `||`, `/` or `%`, which open **new blocks**
(`bool.end.M`, `arith.ok.K`). Then the branch to `bool.end.N` is emitted from that *last* block,
not from `bool.rhs.N`. A phi must name the real predecessor or LLVM rejects the IR
("PHI node entries do not match predecessors"). Example: `a && (10 / b)` — the `br` to `bool.end`
comes from `arith.ok.K`.

**Why the extra `bool.short.N` block (that only jumps)?** It gives the "short-circuited" edge a
known block name to put in the phi, with the constant `false` (AND) or `true` (OR).

**Division / modulo with a run-time zero check:**
```c
right = emit_expression(generator, expression->as.operation.right);
if (operation == OP_DIV || operation == OP_MOD) {
    int zero_test = temporary(generator);
    int zero_label = label(generator);
    int ok_label = label(generator);
    fprintf(out, "  %%t%d = icmp eq i32 %s, 0\n", zero_test, right.text);
    fprintf(out, "  br i1 %%t%d, label %%arith.zero.%d, label %%arith.ok.%d\n", zero_test, zero_label, ok_label);
    begin_block(generator, "arith.zero", zero_label);
    fprintf(out, "  call i32 (ptr, ...) @printf(ptr @.err.%s)\n", operation == OP_DIV ? "division" : "modulo");
    fputs("  call void @exit(i32 1)\n  unreachable\n", out);
    begin_block(generator, "arith.ok", ok_label);
    first = temporary(generator);
    fprintf(out, "  %%t%d = %s i32 %s, %s\n", first, operation == OP_DIV ? "sdiv" : "srem", left.text, right.text);
    return register_value(first);
}
```
- `sdiv` by zero is **undefined behaviour** in LLVM (and traps on x86) — so we test first.
- `exit` never returns, but LLVM still requires the block to end with a terminator → `unreachable`.
- `exit(1)` (not `ret`) because we may be deep inside an expression; `exit` also flushes `printf` buffers.

**Arithmetic and comparisons:**
```c
switch (operation) { case OP_ADD: instruction = "add"; ... "sub" ... "mul" }
if (instruction) { first = temporary(); fprintf("  %%t%d = %s i32 %s, %s\n", first, instruction, left.text, right.text); return register_value(first); }
switch (operation) { OP_LT:"slt" OP_LE:"sle" OP_GT:"sgt" OP_GE:"sge" OP_EQ:"eq" OP_NE:"ne"; default: codegen_error(...) }
first = temporary();  fprintf("  %%t%d = icmp %s i32 %s, %s\n", ...);
second = temporary(); fprintf("  %%t%d = zext i1 %%t%d to i32\n", second, first);
return register_value(second);
```
`icmp` produces `i1`; our language's values are all `i32`, so we **zero-extend** (`zext`) to 0/1.

### B6. `emit_statements` — returns 1 if the list ended with a terminator (`ret`)
```c
case AST_DECL:
case AST_ASSIGN:                                  // both are just a store (alloca already made)
    if (!find_variable(...)) { codegen_error(...); return 0; }
    value = emit_expression(generator, statement->as.binding.value);
    fprintf(out, "  store i32 %s, ptr %%v_%s\n", value.text, statement->as.binding.name);
    break;

case AST_PRINT_EXPR:
    value = emit_expression(generator, statement->as.expression);
    fprintf(out, "  call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %s)\n", value.text);
    break;

case AST_PRINT_STRING:
    string = find_string(generator, statement);          // look up by AST NODE POINTER
    if (!string) { codegen_error(generator, "missing string constant"); return 0; }
    fprintf(out, "  call i32 (ptr, ...) @printf(ptr @.fmt.str, ptr @.str.%d)\n", string->id);
    break;
```
**Why print strings with `"%s\n"` and not pass the string itself as the format?** A user string
containing `%d` would be interpreted by `printf` as a format directive (format-string bug).

```c
case AST_IF:
    value = emit_expression(generator, statement->as.conditional.condition);
    condition = temporary(generator);
    then_label = label(generator); else_label = label(generator); end_label = label(generator);
    fprintf(out, "  %%t%d = icmp ne i32 %s, 0\n", condition, value.text);        // i32 → i1
    fprintf(out, "  br i1 %%t%d, label %%if.then.%d, label %%if.else.%d\n", condition, then_label, else_label);
    begin_block(generator, "if.then", then_label);
    then_terminated = emit_statements(generator, statement->as.conditional.then_branch);
    if (!then_terminated) fprintf(out, "  br label %%if.end.%d\n", end_label);
    begin_block(generator, "if.else", else_label);                                 // emitted even with no warna
    else_terminated = emit_statements(generator, statement->as.conditional.else_branch);
    if (!else_terminated) fprintf(out, "  br label %%if.end.%d\n", end_label);
    if (then_terminated && else_terminated && statement->as.conditional.else_branch) return 1;
    begin_block(generator, "if.end", end_label);
    break;
```
- Labels are allocated **before** emitting the jump that uses them (forward references are fine in
  LLVM because labels are names, so no back-patching is needed).
- `if (!then_terminated)` — after a `ret` in the branch we must **not** add a `br` (two terminators).
- **If both branches `ret`,** the `if.end` block would have no predecessors and the remaining
  statements are dead → return 1 ("this list is terminated") and emit nothing more.

```c
case AST_WHILE:
    then_label = label(); else_label = label(); end_label = label();   // reused as cond / body / end
    fprintf(out, "  br label %%while.cond.%d\n", then_label);           // a block can't "fall through": explicit br
    begin_block(generator, "while.cond", then_label);
    value = emit_expression(generator, statement->as.loop.condition);
    condition = temporary(generator);
    fprintf(out, "  %%t%d = icmp ne i32 %s, 0\n", condition, value.text);
    fprintf(out, "  br i1 %%t%d, label %%while.body.%d, label %%while.end.%d\n", condition, else_label, end_label);
    begin_block(generator, "while.body", else_label);
    if (!emit_statements(generator, statement->as.loop.body))
        fprintf(out, "  br label %%while.cond.%d\n", then_label);       // BACK EDGE
    begin_block(generator, "while.end", end_label);
    break;

case AST_RETURN:
    value = emit_expression(generator, statement->as.expression);
    fprintf(out, "  ret i32 %s\n", value.text);
    return 1;                                     // terminator: stop emitting this list
```
**Why does the loop need `br label %while.cond` before the label?** In LLVM, the previous block
must end with a terminator; control never "falls through" into the next label.

### B7. Strings and the driver function
```c
static void emit_escaped_string(FILE *output, const char *text) {
    const unsigned char *character = (const unsigned char *)text;   // unsigned: bytes ≥128 print correctly as hex
    while (*character) {
        if (*character >= 32 && *character <= 126 && *character != '"' && *character != '\\')
            fputc(*character, output);                    // printable ASCII as-is
        else
            fprintf(output, "\\%02X", *character);        // otherwise \XX hex: newline → \0A, " → \22
        ++character;
    }
    fputs("\\00", output);                                // C-string terminator
}
```
The array length `[N x i8]` counts **bytes**, not characters typed: `\0A` is 1 byte.

```c
int emit_llvm_ir(FILE *output, Ast *program) {
    Generator generator = {0};
    ...
    generator.output = output;
    collect_program(&generator, program);                         // PASS 1
    if (generator.failed) { free_generator(&generator); return 1; }

    fputs("; Generated by Roman Urdu Compiler\n", output);
    fputs("declare i32 @printf(ptr, ...)\n", output);             // libc, variadic
    fputs("declare void @exit(i32)\n\n", output);
    fputs("@.fmt.int = private unnamed_addr constant [4 x i8] c\"%d\\0A\\00\"\n", output);
    fputs("@.fmt.str = private unnamed_addr constant [4 x i8] c\"%s\\0A\\00\"\n", output);
    fputs("@.err.division = private unnamed_addr constant [33 x i8] c\"runtime error: division by zero\\0A\\00\"\n", output);
    fputs("@.err.modulo = private unnamed_addr constant [31 x i8] c\"runtime error: modulo by zero\\0A\\00\"\n", output);
    for (string = generator.strings; string; string = string->next) {
        fprintf(output, "@.str.%d = private unnamed_addr constant [%zu x i8] c\"", string->id, string->length);
        emit_escaped_string(output, string->node->as.string);
        fputs("\"\n", output);
    }
    fputs("\ndefine i32 @main() {\nentry:\n", output);
    snprintf(generator.current_block, sizeof(generator.current_block), "entry");   // phi may reference entry
    for (variable = generator.variables; variable; variable = variable->next)
        fprintf(output, "  %%v_%s = alloca i32\n", variable->name);
    terminated = emit_statements(&generator, program);           // PASS 2
    if (!terminated && !generator.failed) fputs("  ret i32 0\n", output);   // implicit wapis 0
    fputs("}\n", output);
    if (ferror(output)) codegen_error(&generator, "could not write LLVM IR");
    free_generator(&generator);
    return generator.failed ? 1 : 0;
}
```
**Byte counts (they WILL delete one of these lines):**
- `"%d\n\0"` = `%`, `d`, newline, NUL = **4**.
- `"runtime error: division by zero"` = 15 + 16 = 31 chars, + `\n` + `\0` = **33**.
- `"runtime error: modulo by zero"` = 15 + 14 = 29, + 2 = **31**.

Keyword meanings: `private` = not exported from the object file; `unnamed_addr` = the address
isn't significant, so identical constants may be merged; `constant` = read-only memory.
`c"..."` = byte-string literal; `\0A` = hex escape.

`%zu` = `printf` format for `size_t`. `%%` inside a C format string prints a single `%`, so
`"%%v_%s"` produces `%v_x`.

---

## C. Complete IR traces (hand-traced from `codegen.c`)

### C1. `examples/demo.ru`
```text
adad x = 10 kardo
adad y = 20 kardo
agar (x chota hay y) { dikhao("y bara hai") kardo } warna { dikhao("x bara ya barabar hai") kardo }
adad jama = 0 kardo
adad i = 1 kardo
jabtak (i chota barabar 5) { jama = jama + i kardo   i = i + 1 kardo }
dikhao("1 se 5 tak jama:") kardo
dikhao(jama) kardo
wapis 0 kardo
```
Generated IR (`./bin/roman-urdu compile examples/demo.ru`):
```llvm
; Generated by Roman Urdu Compiler
declare i32 @printf(ptr, ...)
declare void @exit(i32)

@.fmt.int = private unnamed_addr constant [4 x i8] c"%d\0A\00"
@.fmt.str = private unnamed_addr constant [4 x i8] c"%s\0A\00"
@.err.division = private unnamed_addr constant [33 x i8] c"runtime error: division by zero\0A\00"
@.err.modulo = private unnamed_addr constant [31 x i8] c"runtime error: modulo by zero\0A\00"
@.str.0 = private unnamed_addr constant [11 x i8] c"y bara hai\00"
@.str.1 = private unnamed_addr constant [22 x i8] c"x bara ya barabar hai\00"
@.str.2 = private unnamed_addr constant [17 x i8] c"1 se 5 tak jama:\00"

define i32 @main() {
entry:
  %v_x = alloca i32
  %v_y = alloca i32
  %v_jama = alloca i32
  %v_i = alloca i32
  store i32 10, ptr %v_x
  store i32 20, ptr %v_y
  %t0 = load i32, ptr %v_x
  %t1 = load i32, ptr %v_y
  %t2 = icmp slt i32 %t0, %t1
  %t3 = zext i1 %t2 to i32
  %t4 = icmp ne i32 %t3, 0
  br i1 %t4, label %if.then.0, label %if.else.1

if.then.0:
  call i32 (ptr, ...) @printf(ptr @.fmt.str, ptr @.str.0)
  br label %if.end.2

if.else.1:
  call i32 (ptr, ...) @printf(ptr @.fmt.str, ptr @.str.1)
  br label %if.end.2

if.end.2:
  store i32 0, ptr %v_jama
  store i32 1, ptr %v_i
  br label %while.cond.3

while.cond.3:
  %t5 = load i32, ptr %v_i
  %t6 = icmp sle i32 %t5, 5
  %t7 = zext i1 %t6 to i32
  %t8 = icmp ne i32 %t7, 0
  br i1 %t8, label %while.body.4, label %while.end.5

while.body.4:
  %t9 = load i32, ptr %v_jama
  %t10 = load i32, ptr %v_i
  %t11 = add i32 %t9, %t10
  store i32 %t11, ptr %v_jama
  %t12 = load i32, ptr %v_i
  %t13 = add i32 %t12, 1
  store i32 %t13, ptr %v_i
  br label %while.cond.3

while.end.5:
  call i32 (ptr, ...) @printf(ptr @.fmt.str, ptr @.str.2)
  %t14 = load i32, ptr %v_jama
  call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %t14)
  ret i32 0
}
```
Things to point at: all 4 allocas in `entry` even though `jama`/`i` are declared later (pass 1);
string ids 0,1,2 in source order; labels 0–2 for the `agar`, 3–5 for the `jabtak`; no extra
`ret i32 0` because `wapis` already terminated the function; the back edge `br label %while.cond.3`.

The redundant `zext` then `icmp ne` (i1 → i32 → i1) is the price of every expression returning `i32`;
`clang -O2` removes it. To show this: `clang -O2 -S -emit-llvm -x ir build/demo.ll -o -`.

### C2. Short-circuit: `adad a = 1 kardo  adad b = 0 kardo  dikhao(a && b) kardo`
```llvm
entry:
  %v_a = alloca i32
  %v_b = alloca i32
  store i32 1, ptr %v_a
  store i32 0, ptr %v_b
  %t0 = load i32, ptr %v_a
  %t1 = icmp ne i32 %t0, 0
  br i1 %t1, label %bool.rhs.0, label %bool.short.1

bool.rhs.0:
  %t2 = load i32, ptr %v_b
  %t3 = icmp ne i32 %t2, 0
  br label %bool.end.2

bool.short.1:
  br label %bool.end.2

bool.end.2:
  %t4 = phi i1 [ %t3, %bool.rhs.0 ], [ false, %bool.short.1 ]
  %t5 = zext i1 %t4 to i32
  call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %t5)
  ret i32 0
}
```
CFG:
```
entry ──true──► bool.rhs.0 ──► bool.end.2
  └───false───► bool.short.1 ──┘
```
For `||` the `br` targets are swapped and the phi constant is `true`.

### C3. Division: `adad zero = 0 kardo  dikhao(10 / zero) kardo`
```llvm
  store i32 0, ptr %v_zero
  %t0 = load i32, ptr %v_zero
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
Note `10` stays an immediate — `AST_INT` never emits an instruction.

### C4. `factorial.ru` (practise writing this one from scratch on paper)
```llvm
entry:
  %v_n = alloca i32
  %v_factorial = alloca i32
  store i32 5, ptr %v_n
  store i32 1, ptr %v_factorial
  br label %while.cond.0

while.cond.0:
  %t0 = load i32, ptr %v_n
  %t1 = icmp sgt i32 %t0, 1
  %t2 = zext i1 %t1 to i32
  %t3 = icmp ne i32 %t2, 0
  br i1 %t3, label %while.body.1, label %while.end.2

while.body.1:
  %t4 = load i32, ptr %v_factorial
  %t5 = load i32, ptr %v_n
  %t6 = mul i32 %t4, %t5
  store i32 %t6, ptr %v_factorial
  %t7 = load i32, ptr %v_n
  %t8 = sub i32 %t7, 1
  store i32 %t8, ptr %v_n
  br label %while.cond.0

while.end.2:
  %t9 = load i32, ptr %v_factorial
  call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %t9)
  ret i32 0
}
```

---

## D. "Write the missing line" drills

1. The four header `fputs` lines (`declare printf`, `declare exit`, `@.fmt.int`, `@.fmt.str`) — with correct escaping in C.
   <details><summary>answer</summary>

   ```c
   fputs("declare i32 @printf(ptr, ...)\n", output);
   fputs("declare void @exit(i32)\n\n", output);
   fputs("@.fmt.int = private unnamed_addr constant [4 x i8] c\"%d\\0A\\00\"\n", output);
   fputs("@.fmt.str = private unnamed_addr constant [4 x i8] c\"%s\\0A\\00\"\n", output);
   ```
   </details>

2. The `@.err.division` line (watch the size). → `[33 x i8] c\"runtime error: division by zero\\0A\\00\"`

3. The alloca loop in `emit_llvm_ir`.
   <details><summary>answer</summary>

   ```c
   for (variable = generator.variables; variable; variable = variable->next) {
       fprintf(output, "  %%v_%s = alloca i32\n", variable->name);
   }
   ```
   </details>

4. The implicit return line. → `if (!terminated && !generator.failed) fputs("  ret i32 0\n", output);`

5. `AST_VAR` load line. → `fprintf(generator->output, "  %%t%d = load i32, ptr %%v_%s\n", first, expression->as.name);`

6. Unary minus line. → `fprintf(generator->output, "  %%t%d = sub i32 0, %s\n", first, left.text);`

7. Logical-not: the 2 instructions. → `"  %%t%d = icmp eq i32 %s, 0\n"` then `"  %%t%d = zext i1 %%t%d to i32\n"`

8. **The AND branch line and the OR branch line.**
   <details><summary>answer</summary>

   ```c
   // AND
   "  br i1 %%t%d, label %%bool.rhs.%d, label %%bool.short.%d\n", first, rhs_label, short_label
   // OR
   "  br i1 %%t%d, label %%bool.short.%d, label %%bool.rhs.%d\n", first, short_label, rhs_label
   ```
   </details>

9. **The line that captures the rhs predecessor.** → `snprintf(rhs_block, sizeof(rhs_block), "%s", generator->current_block);`

10. **The phi line.**
    <details><summary>answer</summary>

    ```c
    fprintf(generator->output,
            "  %%t%d = phi i1 [ %%t%d, %%%s ], [ %s, %%bool.short.%d ]\n",
            combined, second, rhs_block,
            operation == OP_AND ? "false" : "true", short_label);
    ```
    (`%%%s` = a literal `%` followed by the block name.)
    </details>

11. The zero-check compare and branch.
    <details><summary>answer</summary>

    ```c
    fprintf(generator->output, "  %%t%d = icmp eq i32 %s, 0\n", zero_test, right.text);
    fprintf(generator->output, "  br i1 %%t%d, label %%arith.zero.%d, label %%arith.ok.%d\n",
            zero_test, zero_label, ok_label);
    ```
    </details>

12. The two lines after the error `printf` in `arith.zero`. → `fputs("  call void @exit(i32 1)\n  unreachable\n", generator->output);`

13. The `sdiv`/`srem` line. → `fprintf(generator->output, "  %%t%d = %s i32 %s, %s\n", first, operation == OP_DIV ? "sdiv" : "srem", left.text, right.text);`

14. The comparison-instruction switch (6 cases). → `OP_LT:"slt" OP_LE:"sle" OP_GT:"sgt" OP_GE:"sge" OP_EQ:"eq" OP_NE:"ne"`

15. The `store` line for declarations/assignments. → `fprintf(generator->output, "  store i32 %s, ptr %%v_%s\n", value.text, statement->as.binding.name);`

16. The print-int call. → `"  call i32 (ptr, ...) @printf(ptr @.fmt.int, i32 %s)\n", value.text`

17. **In `AST_IF`: the two lines after `emit_statements(... then_branch)` / the "both terminated" line.**
    <details><summary>answer</summary>

    ```c
    if (!then_terminated) fprintf(generator->output, "  br label %%if.end.%d\n", end_label);
    ...
    if (then_terminated && else_terminated && statement->as.conditional.else_branch) return 1;
    begin_block(generator, "if.end", end_label);
    ```
    </details>

18. **The full `AST_WHILE` case** (write it on paper).

19. `AST_RETURN` case. → `value = emit_expression(...); fprintf(generator->output, "  ret i32 %s\n", value.text); return 1;`

20. `begin_block` body. → `snprintf(generator->current_block, sizeof(generator->current_block), "%s.%d", prefix, number); fprintf(generator->output, "\n%s:\n", generator->current_block);`

21. `emit_escaped_string` condition + hex line. → `if (*character >= 32 && *character <= 126 && *character != '"' && *character != '\\') fputc(...); else fprintf(output, "\\%02X", *character);`

22. `add_string` length line. → `string->length = strlen(node->as.string) + 1;`

23. `collect_program` — `AST_DECL` and `AST_PRINT_STRING` cases.

24. The tail-append in `add_variable`. → `tail = &generator->variables; while (*tail) tail = &(*tail)->next; *tail = variable;`

### "What breaks if this line is removed?"

| Line removed | Effect |
| --- | --- |
| `snprintf(rhs_block, ..., current_block)` (using `bool.rhs.N` instead) | `a && (b / c)` produces invalid IR: phi predecessor mismatch → clang error |
| `if (!then_terminated)` guard | `agar (...) { wapis 1 kardo }` → `ret` followed by `br` in one block → "instruction after terminator" error |
| `return 1;` after both-terminated `if` | Still valid IR (LLVM allows a block with no predecessors), but `if.end` becomes unreachable and dead code after the `agar` gets emitted. The line exists to skip dead code and to tell the caller "this list already ended in `ret`". Honest answer beats a made-up crash. |
| `fprintf(... "br label %%while.cond.%d" ...)` before the `while.cond` label | previous block has no terminator → invalid IR |
| back edge `br label %while.cond` | body falls into `while.end` label with no terminator → invalid IR |
| `unreachable` | `arith.zero` block lacks a terminator → invalid IR |
| the `ret i32 0` fallback | program without `wapis` → `main` ends without terminator → invalid IR |
| `collect_program(...)` call | the variable list is empty → `code generation error: undefined variable: x` (and no `@.str.N` / allocas) |
| `snprintf(current_block, ..., "entry")` | No visible effect today: `rhs_block` is always captured after `begin_block("bool.rhs", ...)`, so it is never `entry`. It keeps `current_block` truthful for any future code that needs the entry block's name. |
| `+ 1` in `add_string` length | array size one less than the bytes → clang: "constant expression type mismatch" |

---

## E. Viva questions with answers (rapid fire)

1. *What is LLVM IR?* — Typed, SSA, target-independent intermediate language; see A1.
2. *Is your IR in SSA form?* — Yes: every `%tN` is assigned once. Variables are memory (`alloca`), which is allowed in SSA; `mem2reg` would convert them into SSA registers + phis.
3. *Why `alloca`/`load`/`store` instead of registers?* — Variables are reassigned; SSA registers can't be.
4. *Why are all allocas in `entry`?* — Allocate once per call (not per loop iteration) and allow `mem2reg`.
5. *Why two passes?* — Globals (strings) must be printed before `main`; allocas must be known before body code. See B3.
6. *What is a basic block? A terminator?* — See A2.
7. *What is a phi node? Where do you use it?* — See A4 / short-circuit.
8. *Why track `current_block`?* — Nested blocks created inside the right operand change the real predecessor.
9. *Why `zext`?* — `icmp` returns `i1`; our values are `i32`.
10. *Why `icmp ne x, 0` before every `br`?* — `br` needs an `i1`; our conditions are `i32` (C truthiness: non-zero = true).
11. *Signed or unsigned?* — Signed: `slt/sle/sgt/sge`, `sdiv`, `srem`.
12. *How is `-x` generated?* — `sub i32 0, x`.
13. *How do you print?* — Call libc `printf` with constant format strings `@.fmt.int` / `@.fmt.str`.
14. *Why `call i32 (ptr, ...) @printf`?* — Calls to variadic functions must spell out the function type.
15. *What do `private unnamed_addr constant` mean?* — See B7.
16. *How are labels kept unique?* — A global `next_label` counter; each construct takes 3 numbers.
17. *How are temporaries numbered?* — `next_temporary` counter → `%t0, %t1, ...`, never reused.
18. *What if a variable is named `t1`?* — It becomes `%v_t1`; no clash with `%t1`.
19. *How is division by zero handled natively?* — Compare with 0, branch to a block that prints and calls `exit(1)`.
20. *Why not just let it crash?* — `sdiv` by 0 is UB in LLVM (the optimiser may assume it never happens), and we want the same message and exit code as the interpreter.
21. *Where does the native error message go?* — stdout (via `printf`); the interpreter uses stderr. Known difference; tests merge both streams (`2>&1`).
22. *What about `INT_MIN / -1`?* — Also UB / SIGFPE; not checked (known limitation; would need a second check).
23. *Overflow?* — `add`/`mul` without `nsw` wrap around (two's complement). Detecting it: `@llvm.sadd.with.overflow.i32`.
24. *What happens after `wapis` inside the then-branch?* — `ret` emitted, `then_terminated = 1`, no `br`; remaining statements in that list aren't emitted.
25. *Why is an `if.else` block emitted even without `warna`?* — Uniformity; it just contains `br label %if.end.N`.
26. *What exit code does the native program return?* — `main`'s `ret` value → process exit status (mod 256).
27. *What does clang do with the `.ll` file?* — Parse/verify IR → optimisation passes (level by `-O`) → instruction selection → register allocation → object code → link with libc (`printf`, `exit`) → executable.
28. *Why `-x ir` and `-Wno-override-module`?* — Temp file has no `.ll` extension; our module has no target triple so clang sets the host's and would warn.
29. *How would you verify the IR is valid without building?* — `llvm-as file.ll -o /dev/null` or `opt -passes=verify`.
30. *How would you run IR with a JIT?* — `lli file.ll`.
31. *How do you see the optimised IR?* — `clang -O2 -S -emit-llvm -x ir build/demo.ll -o -`.
32. *Could you use the LLVM API instead of `fprintf`?* — Yes (`LLVMModuleCreateWithName`, `LLVMBuildAdd`, `LLVMVerifyModule`); safer, but needs linking libLLVM.
33. *Why does `emit_llvm_ir` check `find_variable` if semantic analysis already did?* — Defence in depth; also codegen can be called on any AST.
34. *Why is the string looked up by AST node pointer?* — Each `dikhao("...")` statement owns exactly one constant; no need to compare text.
35. *How long is `@.str.N` for `dikhao("a\nb")`?* — bytes `a`,`\n`,`b`,`\0` = `[4 x i8] c"a\0Ab\00"`.

**Testing**
36. *How many tests and what kinds?* — 19 checks: 4 interpreter outputs, 3 compile+clang outputs, 1 `build` command, 11 expected failures (semantic ×5, syntax, overflow, division/modulo by zero in both modes).
37. *What does `set -eu` do?* — `-e`: exit on any failing command; `-u`: error on unset variables.
38. *Why `set +e` inside `expect_output`/`expect_failure`?* — To capture the exit status of a command that may fail without aborting the script.
39. *How is "error message contains X" checked?* — `case "$actual" in *"$expected"*) ;;` — glob substring match.
40. *What is `"$@"`?* — All remaining arguments, each quoted — the command to run after `shift 2`.
41. *Why test both `compile`+`clang` and `build`?* — They are different code paths in `main.c` (stdout/file IR vs temp file + fork/exec).
42. *How do you prove interpreter and compiler agree?* — Same expected strings are used for both modes (`$expected_demo` etc.).
43. *How to run tests with sanitizers?* — `make clean && make test CFLAGS="-std=c11 -g -fsanitize=address,undefined"`.

**Docker / repo hygiene**
44. *What does the Dockerfile do?* — Arch Linux base → `pacman` installs `base-devel flex bison clang` → copies the project → `make clean && make test` during build (image fails to build if tests fail) → default command `make demo`.
45. *Why `pacman -Scc`?* — Clear package cache → smaller image.
46. *Why `.dockerignore`?* — Don't copy `.git`, `bin`, `build` into the image (smaller, reproducible).
47. *Why `.gitattributes` `eol=lf`?* — If cloned on Windows with CRLF, `run_tests.sh` would break (`set: -e\r` invalid) and the lexer would still work because `\r` is skipped.

---

## F. Live-coding tasks to rehearse

1. **Send runtime errors to stderr in native code.** Declare `@stderr = external global ptr` and
   `declare i32 @fprintf(ptr, ptr, ...)`; in `arith.zero`: `%e = load ptr, ptr @stderr` then
   `call i32 (ptr, ptr, ...) @fprintf(ptr %e, ptr @.err.division)`.
2. **Detect `INT_MIN / -1`.** Before `sdiv`: `icmp eq right, -1`, `icmp eq left, -2147483648`, `and i1`,
   branch to an error block.
3. **Add `OP_POW` (if Part 1/2 add it).** Emit a small loop: blocks `pow.cond / pow.body / pow.end`
   with allocas for the counter and result (or phis).
4. **Print without newline (`dikhao_` variant).** New format constant `@.fmt.int.nonl = [3 x i8] c"%d\00"`.
5. **Emit a target triple** to remove the need for `-Wno-override-module`:
   `target triple = "x86_64-pc-linux-gnu"` at the top.
6. **Change `%` to use `urem`** and explain why that's wrong for negative numbers (`-7 % 3` must be `-1`).

Practise 1 and 4 by really editing and running `make test` (then `git checkout -- src` to undo).
