# PART 2 — AST, Semantic Analysis and the Interpreter (Phase 1)

**Owner:** Member 2
**Files you must know line by line:**

| File | Lines | What it is |
| --- | --- | --- |
| `include/ast.h` | 68 | AST node kinds, operators, `struct Ast`, constructor prototypes |
| `src/ast.c` | 259 | AST constructors, `ast_append`, `ast_free`, **interpreter** (`evaluate`, `execute_list`, `interpret`) |
| `include/semantic.h` | 9 | `semantic_check()` prototype |
| `src/semantic.c` | 126 | Static semantic checker (symbol table of declared names) |

**You must also be able to explain (one level deep):** that the Bison parser (Part 1) calls your
constructors in its actions, e.g. `{ $$ = ast_binary(OP_ADD, $1, $3); }`, and that the LLVM
generator (Part 3) walks the same tree. Read `00-project-overview.md` first.

How to use this document: theory (A) → line-by-line with the source open (B) → drills with the
answers covered (C) → rapid-fire Q&A (D) → live-coding rehearsals (E).

---

## A. Theory you must be able to explain

### A1. Parse tree vs Abstract Syntax Tree
- A **parse tree** (concrete syntax tree) has a node for every grammar symbol, including
  `(`, `)`, `kardo`, `{`, `}` and chain non-terminals.
- An **AST** keeps only what matters for meaning: operator + operands, condition + branches.
  Parentheses disappear (`'(' expression ')' { $$ = $2; }`) because the tree *shape* already
  encodes grouping. `kardo` disappears. Both `bara hay` and `>` become the same `OP_GT` node.
- Our AST is built **bottom-up** during parsing (synthesized attributes).

### A2. How our AST is represented — a *tagged union*
```c
struct Ast {
    AstKind kind;   // the TAG: says which union member is valid
    Ast *next;      // next statement in the same list (NULL for expressions / last statement)
    union { ... } as;   // the PAYLOAD: different shape per kind
};
```
- One struct type for every node → simple `malloc`/`free`, one `switch (node->kind)` per pass.
- A **union** stores its members in the same memory, so a node is only as big as its largest
  variant. Reading a member that doesn't match `kind` is a bug.
- **Statement sequences are linked lists via `next`** (not a separate "block" node). A block
  `{ ... }` is simply a pointer to its first statement; an empty block is `NULL`.

### A3. Semantic analysis
- Checks that are **not context-free** — a CFG can't express "x must be declared before use".
- **Static** semantics (compile time, `semantic.c`): declared before use, no redeclaration,
  declarations only at top level.
- **Dynamic** semantics (run time): division/modulo by zero — depends on values, so checked by
  the interpreter (and by the generated LLVM code in Part 3).
- **Symbol table**: maps names → information. Ours are singly linked lists with linear search
  (`O(n)` lookup) — fine for small programs; a hash table would be `O(1)` average.
- **Scope**: the language has **one global scope** (flat namespace). Because declarations are only
  allowed at top level, a single list is enough — no scope stack is needed.

### A4. Tree-walking interpretation
- **Interpreter** = executes the AST directly; **no** intermediate code is generated
  (this is exactly the Phase 1 requirement).
- `evaluate()` = recursive post-order evaluation of an expression tree (children first, then
  apply operator).
- `execute_list()` = walks a statement list, dispatching on `kind`; recursion handles nested
  blocks.
- **Short-circuit evaluation**: `a && b` doesn't evaluate `b` if `a` is 0; `a || b` doesn't
  evaluate `b` if `a` is non-zero. Observable when `b` would fail (see
  `tests/programs/short_circuit.ru`).
- **Control-flow signalling with flags**: `failed` (runtime error) and `returned` (`wapis`
  executed) are checked by every loop so execution unwinds cleanly without `longjmp`.

### A5. Memory ownership (examiners love this)
```
lexer: malloc("x") ──► parser $2 ──► AST node owns it ──► ast_free() frees it
                                         ▲
semantic Name.text / interpreter Symbol.name / codegen Variable.name  only BORROW the pointer
```
So `semantic_check` and `interpret` free only their list *nodes*, never the name strings.

---

## B. Line-by-line walkthrough

### B1. `include/ast.h`

```c
typedef enum {
    AST_INT,          // integer literal            -> as.integer
    AST_VAR,          // variable reference         -> as.name
    AST_BINARY,       // a op b                     -> as.operation {op, left, right}
    AST_UNARY,        // -a, !a                     -> as.operation {op, left}   (right unused)
    AST_DECL,         // adad x = e kardo           -> as.binding {name, value}
    AST_ASSIGN,       // x = e kardo                -> as.binding {name, value}
    AST_PRINT_EXPR,   // dikhao(e) kardo            -> as.expression
    AST_PRINT_STRING, // dikhao("...") kardo        -> as.string
    AST_IF,           // agar/warna                 -> as.conditional {condition, then_branch, else_branch}
    AST_WHILE,        // jabtak                     -> as.loop {condition, body}
    AST_RETURN        // wapis e kardo              -> as.expression
} AstKind;
```
Memorise this **kind → union member** table; it is the key to every switch in the project.

```c
typedef enum {
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,     // arithmetic
    OP_LT, OP_LE, OP_GT, OP_GE, OP_EQ, OP_NE,   // comparison
    OP_AND, OP_OR,                              // logical (short-circuit)
    OP_NEG, OP_NOT                              // unary
} AstOp;

typedef struct Ast Ast;          // forward typedef so the struct can point to itself

struct Ast {
    AstKind kind;
    Ast *next;
    union {
        int integer;
        char *name;
        char *string;
        struct { AstOp op; Ast *left; Ast *right; } operation;
        struct { char *name; Ast *value; } binding;
        struct { Ast *condition; Ast *then_branch; Ast *else_branch; } conditional;
        struct { Ast *condition; Ast *body; } loop;
        Ast *expression;
    } as;
};
```
Prototypes: `ast_integer, ast_variable, ast_binary, ast_unary, ast_binding, ast_expression_statement,
ast_print_string, ast_if, ast_while, ast_append, ast_free, interpret`.

`#ifndef ROMAN_URDU_AST_H / #define / #endif` = **include guard** (header may be included many times:
by `parser.tab.h`, `codegen.h`, `semantic.h`...).

### B2. `src/ast.c` — constructors

```c
static Ast *new_ast(AstKind kind) {
    Ast *node = calloc(1, sizeof(*node));   // calloc: ZERO-initialised -> next = NULL, unused pointers NULL
    if (!node) { fputs("fatal: out of memory\n", stderr); exit(2); }
    node->kind = kind;
    return node;
}
```
`sizeof(*node)` instead of `sizeof(Ast)` → stays correct if the type of `node` changes.
**Why `calloc`?** `next` must start as `NULL` (lists end there), and `AST_UNARY` never sets
`operation.right`, so it must be `NULL` for safety.

```c
Ast *ast_integer(int value)          { node = new_ast(AST_INT);  node->as.integer = value; }
Ast *ast_variable(char *name)        { node = new_ast(AST_VAR);  node->as.name = name; }      // takes ownership of name
Ast *ast_binary(AstOp op, Ast *l, Ast *r) { AST_BINARY; as.operation.op = op; .left = l; .right = r; }
Ast *ast_unary(AstOp op, Ast *operand)    { AST_UNARY;  as.operation.op = op; .left = operand; }   // operand stored in LEFT
Ast *ast_binding(AstKind kind, char *name, Ast *value)  // used for BOTH AST_DECL and AST_ASSIGN
Ast *ast_expression_statement(AstKind kind, Ast *e)     // used for BOTH AST_PRINT_EXPR and AST_RETURN
Ast *ast_print_string(char *text)    { AST_PRINT_STRING; as.string = text; }
Ast *ast_if(cond, then_branch, else_branch)             // else_branch may be NULL
Ast *ast_while(cond, body)
```
Two constructors take the kind as a parameter because the node *shapes* are identical
(name+value; one expression), only the meaning differs.

```c
Ast *ast_append(Ast *list, Ast *node) {
    Ast *tail;
    if (!list) return node;                              // first statement becomes the head
    for (tail = list; tail->next; tail = tail->next) {}  // walk to the last statement
    tail->next = node;
    return list;                                         // head never changes
}
```
Called by `statement_list: statement_list statement { $$ = ast_append($1, $2); }`.
Cost: O(n) per append → O(n²) total. Improvement: keep a tail pointer.

```c
void ast_free(Ast *node) {
    Ast *next;
    while (node) {                        // ITERATE along the next-list
        next = node->next;                // save BEFORE freeing the node
        switch (node->kind) {             // RECURSE into children
            case AST_VAR: free(node->as.name); break;
            case AST_BINARY: ast_free(left); ast_free(right); break;
            case AST_UNARY: ast_free(left); break;
            case AST_DECL: case AST_ASSIGN: free(binding.name); ast_free(binding.value); break;
            case AST_PRINT_EXPR: case AST_RETURN: ast_free(node->as.expression); break;
            case AST_PRINT_STRING: free(node->as.string); break;
            case AST_IF: ast_free(condition); ast_free(then_branch); ast_free(else_branch); break;
            case AST_WHILE: ast_free(condition); ast_free(body); break;
            case AST_INT: break;          // nothing owned
        }
        free(node);
        node = next;
    }
}
```
- **Post-order**: children are freed before the parent.
- Iteration over `next` (instead of recursion) means a 10 000-statement program doesn't need
  10 000 stack frames.
- `ast_free(NULL)` is safe (loop doesn't run) — the parser relies on this.
- There is **no `default:`**: with `-Wall` the compiler warns if a new `AstKind` is not handled.

### B3. `src/ast.c` — the interpreter

```c
typedef struct Symbol Symbol;
struct Symbol { char *name; int value; Symbol *next; };   // run-time symbol table entry

typedef struct {
    Symbol *symbols;    // head of the symbol list
    int failed;         // 1 after any runtime error
    int returned;       // 1 after wapis executed
    int return_value;   // the value given to wapis
} Runtime;
```

```c
static Symbol *find_symbol(Runtime *runtime, const char *name) {
    Symbol *symbol;
    for (symbol = runtime->symbols; symbol; symbol = symbol->next) {
        if (strcmp(symbol->name, name) == 0) return symbol;   // strcmp returns 0 when EQUAL
    }
    return NULL;
}

static int runtime_error(Runtime *runtime, const char *message, const char *name) {
    fprintf(stderr, "runtime error: %s%s%s\n", message, name ? " " : "", name ? name : "");
    runtime->failed = 1;
    return 0;            // returns int so it can be used inside `return cond ? x : runtime_error(...)`
}
```
The `%s%s%s` trick prints `"undefined variable x"` with a name or just `"division by zero"` without.

```c
static int evaluate(Runtime *runtime, Ast *expression) {
    int left;
    int right;
    Symbol *symbol;
    if (runtime->failed) return 0;                         // stop computing after an error
    switch (expression->kind) {
        case AST_INT: return expression->as.integer;
        case AST_VAR:
            symbol = find_symbol(runtime, expression->as.name);
            return symbol ? symbol->value : runtime_error(runtime, "undefined variable", expression->as.name);
        case AST_UNARY:
            left = evaluate(runtime, expression->as.operation.left);
            return expression->as.operation.op == OP_NEG ? -left : !left;   // !left gives 0 or 1
        case AST_BINARY:
            left = evaluate(runtime, expression->as.operation.left);
            if (expression->as.operation.op == OP_AND && !left) return 0;   // SHORT-CIRCUIT &&
            if (expression->as.operation.op == OP_OR && left) return 1;     // SHORT-CIRCUIT ||
            right = evaluate(runtime, expression->as.operation.right);
            switch (expression->as.operation.op) {
                case OP_ADD: return left + right;
                case OP_SUB: return left - right;
                case OP_MUL: return left * right;
                case OP_DIV: return right ? left / right : runtime_error(runtime, "division by zero", NULL);
                case OP_MOD: return right ? left % right : runtime_error(runtime, "modulo by zero", NULL);
                case OP_LT: return left < right;      // C comparisons already give 0 or 1
                case OP_LE: return left <= right;
                case OP_GT: return left > right;
                case OP_GE: return left >= right;
                case OP_EQ: return left == right;
                case OP_NE: return left != right;
                case OP_AND: return left && right;    // reached only when left was non-zero → normalise to 0/1
                case OP_OR: return left || right;     // reached only when left was zero
                default: return runtime_error(runtime, "invalid binary operator", NULL);
            }
        default: return runtime_error(runtime, "invalid expression", NULL);
    }
}
```
**Why must the short-circuit checks come *before* `right = evaluate(...)`?** That is the whole
point: the right operand must not be evaluated. If those two lines are removed, the program
`agar (zero && (10 / zero))` prints "runtime error: division by zero" and the short-circuit test fails.

```c
static void execute_list(Runtime *runtime, Ast *statement) {
    int value;
    Symbol *symbol;
    while (statement && !runtime->failed && !runtime->returned) {
        switch (statement->kind) {
            case AST_DECL:
                if (find_symbol(runtime, statement->as.binding.name)) {           // defensive (semantic check already guarantees this)
                    runtime_error(runtime, "variable already declared", statement->as.binding.name);
                    break;
                }
                value = evaluate(runtime, statement->as.binding.value);          // evaluate BEFORE the name exists
                symbol = calloc(1, sizeof(*symbol));
                if (!symbol) { runtime_error(runtime, "out of memory", NULL); break; }
                symbol->name = statement->as.binding.name;                       // BORROWED from the AST
                symbol->value = value;
                symbol->next = runtime->symbols;                                 // push at HEAD: O(1)
                runtime->symbols = symbol;
                break;
            case AST_ASSIGN:
                symbol = find_symbol(runtime, statement->as.binding.name);
                if (!symbol) { runtime_error(runtime, "undefined variable", statement->as.binding.name); break; }
                symbol->value = evaluate(runtime, statement->as.binding.value);
                break;
            case AST_PRINT_EXPR:
                value = evaluate(runtime, statement->as.expression);
                if (!runtime->failed) printf("%d\n", value);   // don't print a bogus 0 after an error
                break;
            case AST_PRINT_STRING:
                puts(statement->as.string);                     // puts adds the newline
                break;
            case AST_IF:
                value = evaluate(runtime, statement->as.conditional.condition);
                if (value) execute_list(runtime, statement->as.conditional.then_branch);
                else execute_list(runtime, statement->as.conditional.else_branch);   // NULL → nothing happens
                break;
            case AST_WHILE:
                while (!runtime->failed && !runtime->returned && evaluate(runtime, statement->as.loop.condition)) {
                    execute_list(runtime, statement->as.loop.body);
                }
                break;
            case AST_RETURN:
                runtime->return_value = evaluate(runtime, statement->as.expression);
                runtime->returned = !runtime->failed;      // a failed expression is not a successful return
                break;
            default:
                runtime_error(runtime, "invalid statement", NULL);
                break;
        }
        statement = statement->next;
    }
}
```
- The `jabtak` loop is implemented with a **C `while`** — the language's loop is executed by the host
  language's loop.
- **How does `wapis` inside a loop inside an `agar` stop the program?** It sets `returned = 1`.
  The inner `execute_list` loop condition fails → returns; the C `while` checks `!returned` → stops;
  every outer `execute_list` also checks it → the whole recursion unwinds.
- Why are the duplicate/undefined checks here if `semantic.c` already does them? **Defence in
  depth**: `interpret()` is a public function and could be handed an unchecked tree.

```c
int interpret(Ast *program) {
    Runtime runtime = {0};                    // all fields zero / NULL
    Symbol *symbol;
    execute_list(&runtime, program);
    while (runtime.symbols) {                 // free the symbol NODES (not the names — AST owns them)
        symbol = runtime.symbols->next;
        free(runtime.symbols);
        runtime.symbols = symbol;
    }
    return runtime.failed ? 1 : runtime.return_value;   // no wapis → return_value is still 0
}
```

### B4. `src/semantic.c`

```c
typedef struct Name Name;
struct Name { const char *text; Name *next; };     // compile-time symbol table: just names (no values!)

typedef struct { Name *names; int failed; } Checker;

static Name *find_name(Checker *checker, const char *text) { ... linear search with strcmp ... }

static void semantic_error(Checker *checker, const char *message, const char *name) {
    if (checker->failed) return;                   // report ONLY the first error
    fprintf(stderr, "semantic error: %s%s%s\n", message, name ? " " : "", name ? name : "");
    checker->failed = 1;
}

static void add_name(Checker *checker, const char *text) {
    Name *name;
    if (find_name(checker, text)) {                // REDECLARATION check
        semantic_error(checker, "variable already declared", text);
        return;
    }
    name = malloc(sizeof(*name));
    if (!name) { semantic_error(checker, "out of memory", NULL); return; }
    name->text = text;                             // borrowed
    name->next = checker->names;                   // push at head
    checker->names = name;
}
```

```c
static void check_expression(Checker *checker, Ast *expression) {
    if (!expression || checker->failed) return;
    switch (expression->kind) {
        case AST_INT: break;                                   // literals are always fine
        case AST_VAR:
            if (!find_name(checker, expression->as.name))
                semantic_error(checker, "variable used before declaration", expression->as.name);
            break;
        case AST_UNARY:  check_expression(checker, expression->as.operation.left); break;
        case AST_BINARY: check_expression(checker, expression->as.operation.left);
                         check_expression(checker, expression->as.operation.right); break;
        default: semantic_error(checker, "invalid expression", NULL); break;
    }
}
```

```c
static void check_statements(Checker *checker, Ast *statement, int top_level) {
    while (statement && !checker->failed) {
        switch (statement->kind) {
            case AST_DECL:
                if (!top_level) {
                    semantic_error(checker, "variable declarations are only allowed at top level",
                                   statement->as.binding.name);
                    break;
                }
                check_expression(checker, statement->as.binding.value);   // FIRST check the initialiser
                if (!checker->failed) add_name(checker, statement->as.binding.name);   // THEN declare
                break;
            case AST_ASSIGN:
                if (!find_name(checker, statement->as.binding.name)) {
                    semantic_error(checker, "variable assigned before declaration", statement->as.binding.name);
                    break;
                }
                check_expression(checker, statement->as.binding.value);
                break;
            case AST_PRINT_EXPR:
            case AST_RETURN:
                check_expression(checker, statement->as.expression);
                break;
            case AST_PRINT_STRING:
                break;                                               // nothing to check
            case AST_IF:
                check_expression(checker, statement->as.conditional.condition);
                check_statements(checker, statement->as.conditional.then_branch, 0);   // 0 = NOT top level
                check_statements(checker, statement->as.conditional.else_branch, 0);
                break;
            case AST_WHILE:
                check_expression(checker, statement->as.loop.condition);
                check_statements(checker, statement->as.loop.body, 0);
                break;
            default:
                semantic_error(checker, "invalid statement", NULL);
                break;
        }
        statement = statement->next;
    }
}

int semantic_check(Ast *program) {
    Checker checker = {0};
    Name *next;
    check_statements(&checker, program, 1);          // 1 = top level
    while (checker.names) { next = checker.names->next; free(checker.names); checker.names = next; }
    return checker.failed ? 1 : 0;
}
```
**Why "check the initialiser first, then add the name"?** So that `adad x = x + 1 kardo` is
rejected: `x` is not yet declared while its own initial value is being computed.

**Why forbid declarations inside blocks?** (Very likely question.)
1. The language has one flat namespace — no block scope to hide/destroy names.
2. A declaration inside `jabtak` would execute on every iteration → second iteration would be a
   redeclaration.
3. A declaration inside an `agar` branch that doesn't run would leave a name that the checker
   thinks exists but has no value at run time — the checker can't know which branch runs.
4. Part 3's code generator allocates all variables once in the entry block; top-level-only
   declarations make that trivially correct.

**Order matters:** the checker walks statements in **source order**, so "declared before use"
literally means "earlier in the file".

### B5. Worked traces

**`examples/factorial.ru` in the interpreter**

| step | `n` | `factorial` | condition `n > 1` |
| --- | --- | --- | --- |
| after declarations | 5 | 1 | 1 (true) |
| iteration 1 | 4 | 5 | 1 |
| iteration 2 | 3 | 20 | 1 |
| iteration 3 | 2 | 60 | 1 |
| iteration 4 | 1 | 120 | 0 → exit loop |
Then `dikhao(factorial)` prints `120`; `wapis 0` → exit code 0.

**`tests/programs/short_circuit.ru`**
```
adad zero = 0 kardo
agar (zero && (10 / zero)) { dikhao("wrong") kardo }        // left = 0 → && returns 0 without dividing
agar (1 || (10 / zero)) { dikhao("short circuit ok") kardo } // left = 1 → || returns 1 without dividing
```
Output: `short circuit ok`.

**Semantic examples**

| Program | Result |
| --- | --- |
| `dikhao(x) kardo` then `adad x = 5 kardo` | `semantic error: variable used before declaration x` |
| `x = 5 kardo` then `adad x = 0 kardo` | `semantic error: variable assigned before declaration x` |
| `adad x = 1 kardo` `adad x = 2 kardo` | `semantic error: variable already declared x` |
| `jabtak (...) { adad x = 1 kardo }` | `semantic error: variable declarations are only allowed at top level x` |
| `adad x = x kardo` | `semantic error: variable used before declaration x` |
| `adad z = 0 kardo  dikhao(5 / z) kardo` | passes semantic check; **runtime** error |

**Arithmetic results you should know** (same in interpreter and native, C99/LLVM truncate toward 0):
`7 / 2 = 3`, `-7 / 2 = -3`, `-7 % 3 = -1`, `7 % -3 = 1`, `!5 = 0`, `!0 = 1`, `5 && 7 = 1`, `0 || 9 = 1`, `3 < 5 = 1`.

---

## C. "Write the missing line" drills

Cover the answer, write the line, then open it.

1. The `struct Ast` union — write all 8 members.
   <details><summary>answer</summary>

   ```c
   int integer;
   char *name;
   char *string;
   struct { AstOp op; Ast *left; Ast *right; } operation;
   struct { char *name; Ast *value; } binding;
   struct { Ast *condition; Ast *then_branch; Ast *else_branch; } conditional;
   struct { Ast *condition; Ast *body; } loop;
   Ast *expression;
   ```
   </details>

2. `new_ast` body.
   <details><summary>answer</summary>

   ```c
   Ast *node = calloc(1, sizeof(*node));
   if (!node) { fputs("fatal: out of memory\n", stderr); exit(2); }
   node->kind = kind;
   return node;
   ```
   </details>

3. `ast_binary` body (3 assignments). → `node->as.operation.op = op; node->as.operation.left = left; node->as.operation.right = right;`

4. `ast_unary` — where is the operand stored? → `node->as.operation.left = operand;`

5. `ast_if` — 3 assignments. → `node->as.conditional.condition = condition; ...then_branch = then_branch; ...else_branch = else_branch;`

6. `ast_append` body.
   <details><summary>answer</summary>

   ```c
   Ast *tail;
   if (!list) return node;
   for (tail = list; tail->next; tail = tail->next) {}
   tail->next = node;
   return list;
   ```
   </details>

7. In `ast_free`: the first line inside `while (node)` and the last two lines. → `next = node->next;` … `free(node); node = next;`

8. `ast_free` cases for `AST_DECL/AST_ASSIGN` and `AST_IF`.
   <details><summary>answer</summary>

   ```c
   case AST_DECL:
   case AST_ASSIGN:
       free(node->as.binding.name);
       ast_free(node->as.binding.value);
       break;
   case AST_IF:
       ast_free(node->as.conditional.condition);
       ast_free(node->as.conditional.then_branch);
       ast_free(node->as.conditional.else_branch);
       break;
   ```
   </details>

9. `runtime_error` body (3 lines). → `fprintf(stderr, "runtime error: %s%s%s\n", message, name ? " " : "", name ? name : ""); runtime->failed = 1; return 0;`

10. `evaluate` — the `AST_VAR` case.
    <details><summary>answer</summary>

    ```c
    case AST_VAR:
        symbol = find_symbol(runtime, expression->as.name);
        return symbol ? symbol->value : runtime_error(runtime, "undefined variable", expression->as.name);
    ```
    </details>

11. `evaluate` — the `AST_UNARY` return. → `return expression->as.operation.op == OP_NEG ? -left : !left;`

12. **The two short-circuit lines.**
    <details><summary>answer</summary>

    ```c
    if (expression->as.operation.op == OP_AND && !left) return 0;
    if (expression->as.operation.op == OP_OR && left) return 1;
    ```
    </details>

13. The `OP_DIV` and `OP_MOD` cases.
    <details><summary>answer</summary>

    ```c
    case OP_DIV: return right ? left / right : runtime_error(runtime, "division by zero", NULL);
    case OP_MOD: return right ? left % right : runtime_error(runtime, "modulo by zero", NULL);
    ```
    </details>

14. `execute_list` loop header. → `while (statement && !runtime->failed && !runtime->returned) {`

15. The 4 lines that create and push a symbol in `AST_DECL`.
    <details><summary>answer</summary>

    ```c
    symbol->name = statement->as.binding.name;
    symbol->value = value;
    symbol->next = runtime->symbols;
    runtime->symbols = symbol;
    ```
    </details>

16. `AST_PRINT_EXPR` case. → `value = evaluate(runtime, statement->as.expression); if (!runtime->failed) printf("%d\n", value);`

17. `AST_IF` case (3 lines). → `value = evaluate(...condition); if (value) execute_list(runtime, ...then_branch); else execute_list(runtime, ...else_branch);`

18. **`AST_WHILE` case.**
    <details><summary>answer</summary>

    ```c
    while (!runtime->failed && !runtime->returned && evaluate(runtime, statement->as.loop.condition)) {
        execute_list(runtime, statement->as.loop.body);
    }
    ```
    </details>

19. `AST_RETURN` case. → `runtime->return_value = evaluate(runtime, statement->as.expression); runtime->returned = !runtime->failed;`

20. Last line of `execute_list`'s while body. → `statement = statement->next;`  (remove it → infinite loop on the first statement!)

21. `interpret` — initialisation and return. → `Runtime runtime = {0};` … `return runtime.failed ? 1 : runtime.return_value;`

22. `semantic_error` first line. → `if (checker->failed) return;`

23. `add_name` — the duplicate check.
    <details><summary>answer</summary>

    ```c
    if (find_name(checker, text)) {
        semantic_error(checker, "variable already declared", text);
        return;
    }
    ```
    </details>

24. `check_expression` — `AST_VAR` case.
    <details><summary>answer</summary>

    ```c
    case AST_VAR:
        if (!find_name(checker, expression->as.name)) {
            semantic_error(checker, "variable used before declaration", expression->as.name);
        }
        break;
    ```
    </details>

25. **`check_statements` — `AST_DECL` case.**
    <details><summary>answer</summary>

    ```c
    case AST_DECL:
        if (!top_level) {
            semantic_error(checker, "variable declarations are only allowed at top level",
                           statement->as.binding.name);
            break;
        }
        check_expression(checker, statement->as.binding.value);
        if (!checker->failed) add_name(checker, statement->as.binding.name);
        break;
    ```
    </details>

26. `check_statements` — `AST_IF` and `AST_WHILE` cases (note the `0`).
    <details><summary>answer</summary>

    ```c
    case AST_IF:
        check_expression(checker, statement->as.conditional.condition);
        check_statements(checker, statement->as.conditional.then_branch, 0);
        check_statements(checker, statement->as.conditional.else_branch, 0);
        break;
    case AST_WHILE:
        check_expression(checker, statement->as.loop.condition);
        check_statements(checker, statement->as.loop.body, 0);
        break;
    ```
    </details>

27. `semantic_check` call line. → `check_statements(&checker, program, 1);`

### "What breaks if this line is removed?" (examiner variant)

| Line removed | Effect |
| --- | --- |
| `next = node->next;` in `ast_free` | uses freed memory (`node->next` after `free(node)`) — undefined behaviour |
| `if (...OP_AND && !left) return 0;` | short-circuit test fails with division by zero |
| `runtime->returned = !runtime->failed;` | `wapis` doesn't stop execution; statements after it run |
| `!runtime->returned` in the `jabtak` condition | `wapis` inside a loop keeps looping until the condition is false |
| `if (!runtime->failed)` before `printf` | prints a bogus `0` after a division-by-zero error |
| `statement = statement->next;` | infinite loop |
| `if (!top_level) {...}` | nested declarations pass the checker, then the interpreter fails "variable already declared" on the 2nd loop iteration |
| `check_expression(...)` before `add_name` swapped | `adad x = x kardo` would be accepted |
| `if (checker->failed) return;` in `semantic_error` | multiple cascading error messages printed |
| `calloc` → `malloc` in `new_ast` | `next` and unary `right` contain garbage → crashes in `ast_free` |

---

## D. Viva questions with answers (rapid fire)

1. *What is an AST? How is it different from a parse tree?* — See A1.
2. *Why a tagged union instead of separate structs per node?* — One type, one allocator, one free function, uniform `next` list; union saves memory.
3. *What is `as` in `node->as.binding.name`?* — The name of the union member of `struct Ast`.
4. *How is a block represented?* — As a pointer to its first statement; statements are chained by `next`. Empty block = `NULL`.
5. *Why do `AST_DECL` and `AST_ASSIGN` share `ast_binding`?* — Same shape (name, value).
6. *Where is the operand of a unary node?* — `as.operation.left`.
7. *Why `calloc`?* — Zero initialisation: `next = NULL`, unused pointers `NULL`.
8. *Is `ast_free` recursive or iterative?* — Both: iterative along `next`, recursive into children (post-order).
9. *What is the time complexity of building a program of n statements?* — O(n²) due to `ast_append`; fix with a tail pointer.
10. *What is a symbol table? Show yours.* — `Name` list (checker), `Symbol` list (interpreter, stores values). Linear search.
11. *Why does the checker's table store no values but the interpreter's does?* — The checker only needs to know a name *exists*; values exist only at run time.
12. *Why doesn't `interpret` free the variable names?* — They belong to the AST; `ast_free` frees them later. Freeing twice = double free.
13. *What kinds of semantic errors do you detect? Which errors can't be detected statically?* — Use/assign before declaration, duplicate, nested declaration. Division by zero with a variable divisor is only known at run time.
14. *Why only the first semantic error?* — `semantic_error` returns early once `failed` is set, avoiding cascades. Improvement: collect all errors.
15. *What is scope in your language?* — A single global scope; names are visible from their declaration to end of program, including inside later blocks.
16. *Could you support block scope?* — Yes: a stack of scopes (push on `{`, pop on `}`), lookup from innermost outwards; in codegen, rename shadowed variables (`%v_x.1`).
17. *What is short-circuit evaluation and where is it?* — The two early returns in `evaluate`'s `AST_BINARY` case.
18. *What does `5 && 7` evaluate to and why?* — 1. `left && right` in C normalises to 0/1.
19. *How is `jabtak` executed?* — By a C `while` that re-evaluates the condition AST each iteration.
20. *How does `wapis` stop nested execution?* — The `returned` flag is checked in every loop; recursion unwinds.
21. *What does a program without `wapis` return?* — 0 (`return_value` zero-initialised).
22. *What exit code for `wapis 300`?* — `interpret` returns 300; the OS keeps the low 8 bits → 44.
23. *Why does `runtime_error` return `int`?* — To be used inside a `return ... ? ... : ...` expression.
24. *What does `dikhao(-7 / 2)` print?* — `-3` (C truncates toward zero).
25. *What is `INT_MAX + 1` in the interpreter?* — Signed overflow is **undefined behaviour** in C; in practice it usually wraps to `INT_MIN`. Not checked — known limitation. (The LLVM version wraps by definition.)
26. *Why keep the undefined-variable check in the interpreter if the semantic checker exists?* — Defence in depth; `interpret` can be called on any AST.
27. *Is the interpreter the "Phase 1" deliverable? Why?* — Yes: it executes without generating any intermediate code.
28. *What is the difference between an interpreter and a compiler?* — Interpreter executes the program representation directly each run; compiler translates to another language (LLVM IR → machine code) to execute later.
29. *Which is faster and why?* — Native code: no tree-walking overhead, no `strcmp` symbol lookups per variable access; LLVM also optimises.
30. *How would you speed up variable lookup in the interpreter?* — Resolve each variable to an index once (slot number in an array) in a pre-pass, or use a hash table.

---

## E. Live-coding tasks to rehearse

1. **Add a power operator `OP_POW`** (Part 1 adds the token/rule): in `ast.h` add `OP_POW` to `AstOp`;
   in `evaluate` add
   ```c
   case OP_POW: { int r = 1; while (right-- > 0) r *= left; return r; }
   ```
   (Part 3 would need a loop in IR or a call to a helper.)
2. **Report *all* semantic errors** instead of the first: remove the early `return` in `semantic_error`,
   count errors, and stop `while (... && !checker->failed)` from short-circuiting.
3. **Warn about unused variables**: add `int used;` to `Name`, set it in `AST_VAR`, after the walk print a
   warning for every name with `used == 0`.
4. **Constant division check at compile time**: in `check_expression`, if `op == OP_DIV` and the right
   child is `AST_INT` with value 0 → `semantic_error("division by constant zero")`.
5. **Allow declarations inside blocks with block scope**: give `Checker` a scope stack; on entering
   a block remember the current `names` head, on leaving pop back to it.
6. **Add a `print without newline`**: new `AstKind` `AST_PRINT_INLINE`; interpreter uses `printf("%d", value)`.

Practise 1, 3 and 4 by really editing and running `make test` (`git checkout -- src include` to undo).
