# Viva Preparation Pack

| Doc | Who reads it |
| --- | --- |
| [`00-project-overview.md`](00-project-overview.md) | **Everyone** — pipeline, language, error table, theory map, proposal vs delivered, known limitations |
| [`part1-frontend-and-driver.md`](part1-frontend-and-driver.md) | Part 1 — Maahi Ibn Ahmar: `lexer.l`, `parser.y`, `frontend.h`, `main.c`, `Makefile` |
| [`part2-ast-semantic-interpreter.md`](part2-ast-semantic-interpreter.md) | Part 2: `ast.h`, `ast.c` (AST + interpreter), `semantic.h`, `semantic.c` |
| [`part3-llvm-codegen-and-testing.md`](part3-llvm-codegen-and-testing.md) | Part 3: `codegen.h`, `codegen.c`, `tests/`, `Dockerfile` |
| [`prompts/member2-agent-prompt.md`](prompts/member2-agent-prompt.md) | Part 2 owner pastes this into their AI agent |
| [`prompts/member3-agent-prompt.md`](prompts/member3-agent-prompt.md) | Part 3 owner pastes this into their AI agent |

Each part doc has the same layout:
**A** theory → **B** line-by-line code walkthrough → worked traces → **C/D** "write the missing
line" drills (answers hidden in collapsible blocks) + "what breaks if this line is removed"
table → rapid-fire viva Q&A → live-coding tasks to rehearse.

Suggested schedule:
1. Day 1: everyone reads the overview; each reads their own part with the source open.
2. Day 2: drills on paper, then the agent prompt in "missing line" mode.
3. Day 3: swap — quiz each other on the *seams* (Part 1 ↔ 2: parser actions call `ast_*`;
   Part 2 ↔ 3: codegen reads `Ast`; Part 1 ↔ 3: `build_executable` runs clang).
4. Before the viva: on a Linux machine run `make clean && make test && make demo`
   (37 checks, ends with `all tests passed`) so you can demo live.
   On Maahi's Windows laptop this works in WSL: `wsl -d pdc`, then
   `cd "/mnt/d/Compiler Construction Project/roman-urdu-compiler"`.

Updated for the current code (typed values `ishariya`/`harf`/`jumla`/`muntaqi`, `fehrist`
arrays, and functions). Every error message, IR listing and "what breaks" row in these docs was
checked by actually running the compiler (Ubuntu 24.04, flex 2.6.4, bison 3.8.2, clang 18).
