# Roman Urdu Compiler — Shared Project Overview (EVERY member reads this)

> Read this first. Then read only your own part doc in full.
> The examiner can ask anyone about the overall pipeline, so all three of you must be able to
> say everything on this page from memory.

---

## 1. One-paragraph pitch (memorise this)

"Roman Urdu Compiler is an educational language whose keywords are Roman Urdu words
(`adad`, `agar`, `warna`, `jabtak`, `dikhao`, `wapis`, `kardo`). Source code is scanned by a
**Flex** lexer into tokens, parsed by a **Bison** LALR(1) parser that builds an **Abstract Syntax
Tree (AST)**, and the AST is checked by a **semantic checker**. After that the *same* AST goes to
one of two back ends: an **interpreter** that walks the tree and executes it directly (Phase 1),
or an **LLVM IR code generator** whose output is compiled ahead-of-time by **Clang** into a
native executable (Phase 2). Both modes live in one binary, `bin/roman-urdu`."

---

## 2. The pipeline (draw this on the board if asked)

```
  program.ru
      │  characters
      ▼
┌──────────────┐   src/lexer.l   (Flex)        ── PART 1
│ Lexical      │   regex → tokens: ADAD, IDENTIFIER, NUMBER, '>', KARDO ...
│ analysis     │
└──────┬───────┘
       │ tokens (+ yylval: int / char*)
       ▼
┌──────────────┐   src/parser.y  (Bison, LALR(1))  ── PART 1
│ Syntax       │   grammar + precedence → builds AST with ast_* constructors
│ analysis     │
└──────┬───────┘
       │ Ast *program  (linked list of statements)
       ▼
┌──────────────┐   src/semantic.c                 ── PART 2
│ Semantic     │   declared-before-use, no duplicates, declarations top-level only
│ analysis     │
└──────┬───────┘
       │ validated AST
       ├───────────────────────────────┐
       ▼                               ▼
┌──────────────┐  src/ast.c     ┌──────────────┐  src/codegen.c         ── PART 3
│ Interpreter  │  interpret()   │ LLVM IR      │  emit_llvm_ir()
│ (Phase 1)    │  ── PART 2     │ generator    │
└──────┬───────┘                └──────┬───────┘
       ▼                               ▼  .ll text file
   output + exit code            clang -x ir  → native executable (AOT)

  src/main.c decides which path runs (interpret / compile / build)   ── PART 1
```

---

## 3. Who owns what

| Part | Owner | Files | Compiler phase |
| --- | --- | --- | --- |
| 1 | Maahi Ibn Ahmar | `src/lexer.l`, `src/parser.y`, `include/frontend.h`, `src/main.c`, `Makefile` | Lexical + syntax analysis, driver, build |
| 2 | Member 2 | `include/ast.h`, `src/ast.c`, `include/semantic.h`, `src/semantic.c` | AST, semantic analysis, interpreter (Phase 1) |
| 3 | Member 3 | `include/codegen.h`, `src/codegen.c`, `tests/run_tests.sh`, `tests/programs/*`, `Dockerfile` | LLVM IR generation, AOT (Phase 2), testing |

**Hand-off points (the "seams" — examiners love these):**

- Part 1 → Part 2: the parser calls `ast_integer`, `ast_binary`, `ast_binding`, ... (defined in
  `ast.c`) and hands `Ast *program` to `semantic_check()` via `main.c: load_program()`.
- Part 2 → Part 3: the code generator reads the *same* `Ast` structs (`node->kind`,
  `node->as.operation.op`, ...). It never re-parses.
- Part 1 → Part 3: `main.c: build_executable()` writes IR to a temp file and runs `clang`.

---

## 4. The language in one screen

```text
# comment            // also a comment
adad x = 10 kardo                    # declare int (must have initialiser)
x = x + 1 kardo                      # assign
agar (x bara hay 5) { ... } warna { ... }   # if / else (braces REQUIRED)
jabtak (x chota hay 100) { ... }     # while
dikhao(x) kardo                      # print integer + newline
dikhao("salam") kardo                # print string + newline
wapis 0 kardo                        # return (program exit code)
```

| Roman Urdu | Token | Meaning |
| --- | --- | --- |
| `adad` | `ADAD` | declare integer |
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
| `&&` `||` `!` | `AND` `OR` `'!'` | logical, short-circuit |
| `+ - * / %` | char tokens | arithmetic on signed 32-bit ints |

Rules the semantic checker enforces:
1. A variable must be declared (`adad`) before it is read or assigned.
2. A variable may be declared only once.
3. Declarations are allowed only at top level (not inside `agar`/`warna`/`jabtak` blocks).

Only **one type** exists: 32-bit signed integer. Strings exist **only** as the direct argument
of `dikhao("...")`; they are not values and cannot be stored.

---

## 5. Command line (all three must be able to demo this)

```bash
make clean && make                          # builds bin/roman-urdu
./bin/roman-urdu interpret examples/demo.ru # Phase 1: tree-walking interpreter
./bin/roman-urdu compile examples/demo.ru build/demo.ll   # Phase 2: emit LLVM IR
clang build/demo.ll -o build/demo && ./build/demo         # compile IR to native
./bin/roman-urdu build examples/demo.ru build/demo        # Phase 2 in one step
make test                                   # end-to-end tests of both modes
make demo                                   # interpret + build + run demo
echo $?                                     # shows the program's wapis value
```

Exit codes of `bin/roman-urdu`:
- `0..255` — the program's `wapis` value (interpret mode), truncated to 8 bits by the OS.
- `1` — syntax error, semantic error, runtime error (interpreter), or codegen failure.
- `2` — usage error or file cannot be opened / temp file / fork failure.

---

## 6. Error categories and WHERE each is detected

| Error | Example | Detected in | Message |
| --- | --- | --- | --- |
| Bad character | `x = 5 $ kardo` | lexer `.` rule | `line N: unexpected character '$'` then syntax error |
| Literal too big | `999999999999` | lexer `parse_integer` | `line N: integer literal is out of range` |
| Syntax | missing `kardo` | Bison → `yyerror` | `line N: syntax error, unexpected ...` |
| Use before declare | `dikhao(x)` before `adad x` | `semantic.c` | `semantic error: variable used before declaration x` |
| Assign before declare | `x = 5 kardo` first | `semantic.c` | `semantic error: variable assigned before declaration x` |
| Duplicate | `adad x` twice | `semantic.c` | `semantic error: variable already declared x` |
| Nested declare | `adad` inside `jabtak` | `semantic.c` | `... only allowed at top level x` |
| Divide/mod by 0 | `10 / zero` | interpreter (`ast.c`) **or** generated IR at run time | `runtime error: division by zero` |

---

## 7. Mapping to course theory (any member can be asked)

| Theory concept | Where it lives in this project |
| --- | --- |
| Lexemes, tokens, patterns, regular expressions, DFA | `src/lexer.l` (Flex converts regexes → DFA) |
| Longest match + rule priority | keywords listed before identifier rule; `bara hay` beats `bara` |
| Context-free grammar, productions, terminals/non-terminals | `src/parser.y` rules section |
| LALR(1) bottom-up parsing, shift/reduce | Bison-generated `yyparse()` |
| Ambiguity, precedence, associativity | `%left`, `%precedence`, `%prec UMINUS` |
| Syntax-directed translation, semantic actions, `$$ $1` | `{ $$ = ast_binary(OP_ADD, $1, $3); }` |
| Abstract syntax tree | `include/ast.h` — tagged union `struct Ast` |
| Symbol table | linked lists: `Name` (semantic), `Symbol` (interpreter), `Variable` (codegen) |
| Static semantic checks / scope | `src/semantic.c` |
| Interpretation (tree walking) | `evaluate()` / `execute_list()` in `src/ast.c` |
| Intermediate representation, three-address code, SSA | LLVM IR from `src/codegen.c` |
| Basic blocks, control-flow graph, phi nodes | labels `if.then.N`, `while.cond.N`, `bool.end.N`, `phi` |
| Back patching / label generation | `label()` counter, labels allocated before emitting jumps |
| Runtime checks | zero-divisor checks in both back ends |
| AOT vs JIT | we do AOT via Clang; interpreter covers "execute directly" |

---

## 8. Proposal vs. what was delivered (examiner WILL ask — answer honestly)

The original idea PDF (`Roman_Urdu_Compiler.pdf`) proposed some things that are **not** implemented:

| Proposed | Status | Prepared answer |
| --- | --- | --- |
| `ashariya` floating-point type | Not implemented | "We kept a single `i32` type so the semantic checker, interpreter and IR generator stay in exact agreement. Adding it needs a type field in the AST, type checking in `semantic.c`, and `fadd`/`double` in codegen." |
| Functions | Not implemented | "The whole program is one `main` function. Functions would need a call/param grammar, scoped symbol tables and `define`/`call` in IR." |
| JIT via LLVM | Replaced | "The final requirement split into Phase 1 = execute without generating code (our interpreter) and Phase 2 = generate LLVM IR and compile AOT with Clang. AOT needs no LLVM C++ library, only the `clang` command." |
| `agar (x < y)` | Works | Both `<` and `chota hay` are supported. |

---

## 9. Known limitations (say these BEFORE the examiner finds them — it earns marks)

1. Integer overflow: in the interpreter `INT_MAX + 1` is C signed overflow (undefined behaviour);
   in LLVM `add` (no `nsw` flag) it wraps to `-2147483648`. Not checked.
2. `INT_MIN / -1` is not checked in either mode (crashes with SIGFPE on x86).
3. You cannot write the literal `-2147483648`: the lexer reads `2147483648` (> `INT_MAX`) first, and `-` is a separate unary operator.
4. In native mode, the division-by-zero message is printed with `printf` (stdout); in the interpreter it goes to stderr. Exit code is 1 in both.
5. The semantic checker stops at the **first** error.
6. Exit code is the `wapis` value modulo 256 (OS limit).
7. `ast_append` walks to the tail on every statement → O(n²) for n statements (fine for small programs).
8. No functions, no floats, no input (`read`), no arrays, no `for` loop, no `else if` keyword (but `warna { agar ... }` works).
