# Roman Urdu Compiler — Shared Project Overview (EVERY member reads this)

> Read this first. Then read only your own part doc in full.
> The examiner can ask anyone about the overall pipeline, so all three of you must be able to
> say everything on this page from memory.
>
> **Updated for the current code** (after the merge of "typed values and integer arrays" and
> "typed functions and calls"). Every output and error message quoted here was produced by the
> real binary (`bin/roman-urdu`, Ubuntu 24.04, flex 2.6.4, bison 3.8.2, clang 18).

---

## 1. One-paragraph pitch (memorise this)

"Roman Urdu Compiler is an educational language whose keywords are Roman Urdu words
(`adad`, `ishariya`, `agar`, `jabtak`, `dikhao`, `wapis`, `kardo` …). Source code is scanned by a
**Flex** lexer into tokens, parsed by a **Bison** LALR(1) parser that builds an **Abstract Syntax
Tree (AST)**, and the AST is checked by a **semantic checker** that also does **type checking**
and **function checking**. After that the *same* AST goes to one of two back ends: an
**interpreter** that walks the tree and executes it directly (Phase 1), or an **LLVM IR code
generator** whose output is compiled ahead-of-time by **Clang** into a native executable
(Phase 2). Both modes live in one binary, `bin/roman-urdu`. The language has five scalar types,
fixed-size integer arrays, and typed functions with recursion."

---

## 2. The pipeline (draw this on the board if asked)

```
  program.ru
      │  characters
      ▼
┌──────────────┐   src/lexer.l   (Flex)        ── PART 1
│ Lexical      │   regex → tokens: ADAD, ISHARIYA, IDENTIFIER, NUMBER, FLOAT_NUMBER,
│ analysis     │   CHARACTER, STRING, '>', KARDO ...
└──────┬───────┘
       │ tokens (+ yylval: int / double / char*)
       ▼
┌──────────────┐   src/parser.y  (Bison, LALR(1))  ── PART 1
│ Syntax       │   grammar + precedence → builds AST with ast_* constructors
│ analysis     │
└──────┬───────┘
       │ Ast *program  (linked list of top-level statements and function definitions)
       ▼
┌──────────────┐   src/semantic.c                 ── PART 2
│ Semantic     │   declare-before-use, no duplicates, TYPE CHECKING (fills node->type),
│ analysis     │   function calls (count + types), every path returns, khali rules
└──────┬───────┘
       │ validated + TYPE-ANNOTATED AST
       ├───────────────────────────────┐
       ▼                               ▼
┌──────────────┐  src/ast.c     ┌──────────────┐  src/codegen.c         ── PART 3
│ Interpreter  │  interpret()   │ LLVM IR      │  emit_llvm_ir()
│ (Phase 1)    │  ── PART 2     │ generator    │  @main + one @f_name per function
└──────┬───────┘                └──────┬───────┘
       ▼                               ▼  .ll text file
   output + exit code            clang -x ir  → native executable (AOT)

  src/main.c decides which path runs (interpret / compile / build)   ── PART 1
```

**Key new idea:** the semantic checker now *writes* into the tree — it stores the type of every
expression in `node->type`. Both back ends read that field to pick integer vs floating-point
operations (`add` vs `fadd`, `%d` vs `%g`, …). So semantic analysis must run before either back end.

---

## 3. Who owns what

| Part | Owner | Files | Lines | Compiler phase |
| --- | --- | --- | --- | --- |
| 1 | Maahi Ibn Ahmar | `src/lexer.l`, `src/parser.y`, `include/frontend.h`, `src/main.c`, `Makefile` | 109 + 170 + 10 + 144 + 31 | Lexical + syntax analysis, driver, build |
| 2 | Member 2 | `include/ast.h`, `src/ast.c`, `include/semantic.h`, `src/semantic.c` | 100 + 553 + 9 + 339 | AST, semantic analysis + type checking, interpreter (Phase 1) |
| 3 | Member 3 | `include/codegen.h`, `src/codegen.c`, `tests/run_tests.sh`, `tests/programs/*`, `Dockerfile` | 10 + 759 + 164 | LLVM IR generation, AOT (Phase 2), testing |

**Hand-off points (the "seams" — examiners love these):**

- Part 1 → Part 2: the parser calls `ast_integer`, `ast_float`, `ast_typed_binding`, `ast_function`,
  `ast_call`, … (defined in `ast.c`) and hands `Ast *program` to `semantic_check()` via
  `main.c: load_program()`.
- Part 2 → Part 3: the code generator reads the *same* `Ast` structs **including `node->type`
  written by the semantic checker**. It never re-parses or re-checks types.
- Part 1 → Part 3: `main.c: build_executable()` writes IR to a temp file and runs `clang`.

---

## 4. The language in one screen

```text
# comment            // also a comment
adad x = 10 kardo                    # int (signed 32-bit). Every declaration needs an initialiser
ishariya r = 7.5 / 2 kardo           # float (C double) → 3.75
harf c = 'A' kardo                   # character ('\n' '\t' '\'' '\\' escapes)
jumla s = "Salam" kardo              # string ("\n" "\t" "\"" escapes)
muntaqi ok = sach kardo              # boolean: sach = true (1), jhoot = false (0)
fehrist v[3] = {10, 20, 30} kardo    # int array, fixed size (a literal), zero-based
fehrist w[5] kardo                   # array without initialiser → all zeros
x = x + 1 kardo                      # assign
v[1] = v[0] + 5 kardo                # array element assign (bounds-checked at run time)
agar (x bara hay 5) { ... } warna { ... }   # if / else (braces REQUIRED)
jabtak (x chota hay 100) { ... }     # while
dikhao(x) kardo                      # print any scalar + newline
dikhao("x ye ha", x) kardo           # several values: separated by a space, one newline
wapis 0 kardo                        # return (top level: program exit code)

adad jama(adad a, adad b) {          # function: return type, name, typed params, block
    adad result = a + b kardo        # local variable (top level of the body only)
    wapis result kardo
}
khali show(jumla text) {             # khali = void function
    dikhao(text) kardo
    wapis kardo                      # optional in a khali function
}
dikhao(jama(2, 3)) kardo             # call inside an expression
show("done") kardo                   # call as a statement
```

| Roman Urdu | Token | Meaning |
| --- | --- | --- |
| `adad` | `ADAD` | int type (32-bit signed) |
| `ishariya` | `ISHARIYA` | float type (`double`) |
| `harf` | `HARF` | char type |
| `jumla` | `JUMLA` | string type |
| `muntaqi` | `MUNTAQI` | boolean type |
| `sach` / `jhoot` | `SACH` / `JHOOT` | true / false |
| `fehrist` | `FEHRIST` | integer array |
| `khali` | `KHALI` | void (function return type only) |
| `agar` / `warna` | `AGAR` / `WARNA` | if / else |
| `jabtak` | `JABTAK` | while |
| `dikhao` | `DIKHAO` | print |
| `wapis` | `WAPIS` | return |
| `kardo` | `KARDO` | statement terminator (like `;`) |
| `barabar` / `==` | `EQ` | equal |
| `nahibarabar` / `!=` | `NE` | not equal |
| `bara hay` / `>` | `'>'` | greater than |
| `chota hay` / `<` | `'<'` | less than |
| `bara barabar` / `>=` | `GE` | greater or equal |
| `chota barabar` / `<=` | `LE` | less or equal |
| `&&` `\|\|` `!` | `AND` `OR` `'!'` | logical, short-circuit |
| `+ - * / %` | char tokens | arithmetic |
| `[ ] , { }` | char tokens | arrays, argument lists, blocks |

### Type rules (enforced by `semantic.c`)

| Rule | Example that is rejected | Message |
| --- | --- | --- |
| Declared value must match the type; only `adad`/`harf` → `ishariya` is widened automatically | `jumla name = 42 kardo` | `incompatible declaration type name` |
| `muntaqi` and `adad` do not mix in declarations | `muntaqi b = 1 kardo` | `incompatible declaration type b` |
| `khali` is not a variable or parameter type | `khali nothing = 0 kardo` | `khali cannot be a variable type nothing` |
| Arithmetic needs numbers (`adad`, `harf`, `ishariya`) | `"a" + 1` | `arithmetic needs numbers` |
| `%` needs two `adad` | `5.0 % 2` | `modulo needs adad operands` |
| `< <= > >=` need numbers | `"a" chota hay "b"` | `ordered comparison needs numbers` |
| `== !=` need two numbers, or two of the same type | `sach barabar 1` | `comparison has incompatible types` |
| `&& \|\| !` and `agar`/`jabtak` conditions need `muntaqi` or `adad` | `agar (2.5) {…}` | `condition needs adad or muntaqi` |
| Array index must be `adad`; elements are `adad` | `v[1.5]` | `array index must be adad` |
| Top-level `wapis` needs an `adad` | `wapis sach kardo` | `wapis needs adad` |
| Call: function must exist, right number and types of arguments | `add(1)` | `wrong number of function arguments add` |
| A `khali` call cannot be a value | `adad r = show() kardo` | `khali function cannot be used as a value show` |
| A non-`khali` function must return on every path | body without `wapis` | `function needs a return value missing` |
| Functions only at top level; declarations only at top level of the program or of a function body | `adad` inside `jabtak` | `variable declarations are only allowed at top level x` |
| No shadowing: a parameter/local cannot reuse a global or function name | `adad x` global + param `x` | `variable already declared x` |

Result types: `int op int → int`; anything with a `float` → `float`; `harf + adad → adad`
(`'A' + 1` prints `66`); comparisons and logical ops → `muntaqi`, printed as `1`/`0`.
Gotcha: `ishariya q = 7 / 2 kardo` stores **3** (integer division happens first, then widening).

---

## 5. Command line (all three must be able to demo this)

```bash
make clean && make                          # builds bin/roman-urdu
./bin/roman-urdu interpret examples/demo.ru # Phase 1: tree-walking interpreter
./bin/roman-urdu compile examples/demo.ru build/demo.ll   # Phase 2: emit LLVM IR
clang build/demo.ll -o build/demo && ./build/demo         # compile IR to native
./bin/roman-urdu build examples/demo.ru build/demo        # Phase 2 in one step
make test                                   # 37 end-to-end checks of both modes
make demo                                   # interpret + build + run demo
echo $?                                     # shows the program's wapis value
```

Running it on this PC: WSL distro `pdc` (Ubuntu 24.04) already has flex, bison and clang.
`wsl -d pdc`, then `cd "/mnt/d/Compiler Construction Project/roman-urdu-compiler"`.

Examples to demo: `examples/getting_started.ru` (2 + 3), `demo.ru`, `factorial.ru`,
`comparisons.ru`, `datatypes.ru` (prints `A`, `Salam`, `3.75`, `1`, `15`, `ready`),
`functions.ru` (prints `5`, `120`, `3.5`, `Salam`).

Exit codes of `bin/roman-urdu`:
- `0..255` — the program's top-level `wapis` value (interpret mode), truncated to 8 bits by the OS.
- `1` — syntax error, semantic error, runtime error (interpreter), or codegen failure.
- `2` — usage error or file cannot be opened / temp file / fork failure.
- `127` — `build` could not find `clang`.

---

## 6. Error categories and WHERE each is detected

| Error | Example | Detected in | Message (real output) |
| --- | --- | --- | --- |
| Bad character | `x = 5 $ kardo` | lexer `.` rule | `line N: unexpected character '$'` then `syntax error, unexpected invalid token` |
| Int literal too big | `999999999999999999999999` | lexer `parse_integer` | `line 1: integer literal is out of range: …` then `syntax error, unexpected INVALID` |
| Float literal too big | `1` followed by 400 digits `.0` | lexer float rule | `line N: floating literal is out of range: …` |
| Syntax | missing `kardo` | Bison → `yyerror` | `line 2: syntax error, unexpected DIKHAO` |
| Non-literal array size | `fehrist v[n] kardo` | Bison | `syntax error, unexpected IDENTIFIER, expecting NUMBER` |
| Use / assign before declare | `dikhao(x)` before `adad x` | `semantic.c` | `semantic error: variable used before declaration x` |
| Duplicate | `adad x` twice | `semantic.c` | `semantic error: variable already declared x` |
| Nested declare | `adad` inside `jabtak` | `semantic.c` | `... only allowed at top level x` |
| Type errors | see table in §4 | `semantic.c` | `incompatible declaration type`, `arithmetic needs numbers`, … |
| Function errors | wrong arg count, missing return | `semantic.c` | `wrong number of function arguments add`, `function needs a return value missing` |
| Divide/mod by 0 | `10 / zero` | interpreter **or** generated IR at run time | `runtime error: division by zero` |
| Array bounds | `values[2]` on a size-2 array | interpreter **or** generated IR at run time | `runtime error: array index out of bounds values` (native: without the name) |
| Recursion too deep | > 128 nested calls | interpreter only | `runtime error: function call depth exceeded down` |

---

## 7. Mapping to course theory (any member can be asked)

| Theory concept | Where it lives in this project |
| --- | --- |
| Lexemes, tokens, patterns, regular expressions, DFA | `src/lexer.l` (Flex converts regexes → DFA) |
| Longest match + rule priority | keywords before identifier rule; `bara hay` beats `bara`; `3.75` is one FLOAT_NUMBER, not `3` `.` `75` |
| Context-free grammar, productions, terminals/non-terminals | `src/parser.y` rules section |
| LALR(1) bottom-up parsing, shift/reduce | Bison-generated `yyparse()` (125 states, 0 conflicts) |
| Ambiguity, precedence, associativity | `%left`, `%precedence`, `%prec UMINUS` |
| Syntax-directed translation, semantic actions, `$$ $1` | `{ $$ = ast_binary(OP_ADD, $1, $3); }` |
| Abstract syntax tree | `include/ast.h` — tagged union `struct Ast` |
| Symbol table | linked lists: `Name` (semantic), `Symbol` (interpreter), `Variable` (codegen) |
| Scope | globals + one flat scope per function (params + locals); no block scope, no shadowing |
| Type checking, type inference of expressions, implicit conversion (coercion) | `check_expression()` sets `node->type`; `assignable()` allows int/char → float |
| Static vs dynamic semantics | static: `semantic.c`; dynamic: division by zero, array bounds, call depth |
| Activation records / call stack | interpreter: a new `Runtime frame` per call; native: LLVM `call` + `alloca` per function |
| Interpretation (tree walking) | `evaluate()` / `execute_list()` / `call_function()` in `src/ast.c` |
| Intermediate representation, three-address code, SSA | LLVM IR from `src/codegen.c` |
| Basic blocks, control-flow graph, phi nodes | labels `if.then.N`, `while.cond.N`, `bool.end.N`, `array.ok.N`, `phi` |
| Label generation / back patching | `label()` counter, labels allocated before emitting jumps |
| Runtime checks | zero-divisor and array-bounds checks in both back ends |
| AOT vs JIT | we do AOT via Clang; interpreter covers "execute directly"; `lli file.ll` can JIT our IR |

---

## 8. Proposal vs. what was delivered (examiner WILL ask — answer honestly)

The original idea PDF (`Roman_Urdu_Compiler.pdf`) proposed:

| Proposed | Status now | Prepared answer |
| --- | --- | --- |
| Floating-point type (`ashariya` in the proposal) | **Delivered** as `ishariya` (C `double`, LLVM `double`) | "We added a type field to every AST node, type checking in `semantic.c`, and `fadd`/`fdiv`/`fcmp`/`sitofp` in codegen." Note the spelling changed to `ishariya`. |
| Functions | **Delivered**: typed params, return values, recursion, `khali` | "Each function becomes an LLVM `define` named `@f_name`; the interpreter creates a new frame per call." |
| More types | **Delivered**: `harf`, `jumla`, `muntaqi`, integer arrays `fehrist` | |
| JIT via LLVM | Replaced by AOT | "The final requirement split into Phase 1 = execute without generating code (our interpreter) and Phase 2 = generate LLVM IR and compile AOT with Clang. AOT needs no LLVM C++ library, only the `clang` command. `lli program.ll` can still JIT-run our IR." |

---

## 9. Known limitations (say these BEFORE the examiner finds them — it earns marks)

Verified by running both modes:

1. **Global declared after a call.** If a function reads a global that is declared *later* in the
   file than the call, the semantic checker accepts it (it checks function bodies after all
   globals), but the interpreter gives `runtime error: undefined variable g` while the native
   program prints `0` (the global exists but is not yet initialised). Workaround: declare globals first.
2. **Recursion depth.** The interpreter stops at 128 nested calls
   (`runtime error: function call depth exceeded down`); the native program has no such limit
   (`down(200)` prints `200`).
3. Integer overflow: `2147483647 + 1` prints `-2147483648` in both modes, but in the interpreter
   it is C signed overflow (undefined behaviour); in LLVM `add` (no `nsw`) it is defined wrap-around.
4. `INT_MIN / -1` is not checked: both modes crash with SIGFPE (exit 136).
5. You cannot write the literal `-2147483648` (the lexer reads `2147483648` > `INT_MAX` first).
6. Native runtime errors are printed with `printf` (stdout); interpreter errors go to stderr.
   Native array error omits the array name.
7. The semantic checker stops at the **first** error.
8. Exit code is the `wapis` value modulo 256 (OS limit).
9. No string concatenation, no string ordering (`<`), arrays only of `adad`, arrays cannot be
   parameters or return values, array size must be a literal, no `1.5e3` exponent floats.
10. Grammar quirk: `parameter_list` allows a leading comma — `adad f(, adad x)` is accepted.
11. `ast_append` walks to the tail on every statement → O(n²) for n statements.
12. No input (`read`), no `for` loop, no `else if` keyword (but `warna { agar ... }` works).
