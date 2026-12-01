# PART 1 — Front End (Lexer + Parser) and the Driver

**Owner:** Maahi Ibn Ahmar
**Files you must know line by line:**

| File | Lines | What it is |
| --- | --- | --- |
| `src/lexer.l` | 85 | Flex specification → tokens |
| `src/parser.y` | 122 | Bison grammar → AST |
| `include/frontend.h` | 10 | `parse_program()` interface |
| `src/main.c` | 142 | Command-line driver: interpret / compile / build |
| `Makefile` | 31 | How flex, bison and cc are run |

**You must also be able to explain (one level deep):** what `ast_binary()` etc. return (Part 2)
and that `emit_llvm_ir()` writes text LLVM IR (Part 3). Read `00-project-overview.md` first.

How to use this document:
1. Read section A (theory) until you can say it without looking.
2. Read section B (line-by-line) **with the source file open beside it**.
3. Do section C (drills) — cover the answer, write the line on paper, then open the answer.
4. Rapid-fire section D the night before.

---

## A. Theory you must be able to explain

### A1. Lexical analysis
- **Lexeme** = actual characters (`jabtak`). **Token** = category the parser sees (`JABTAK`).
  **Pattern** = the regex that describes the lexemes of a token (`"jabtak"`, `[0-9]+`).
- Flex takes regex rules → builds an **NFA** (Thompson construction) → converts to a **DFA**
  (subset construction) → minimises it → emits a table-driven C function `yylex()` in
  `build/lexer.yy.c`.
- Every call to `yylex()` returns **one token**. The matched text is in `yytext`, its length in
  `yyleng`. A value for the parser is put in the global `yylval`.
- **Conflict resolution rules of Flex (very likely question):**
  1. **Longest match wins.** `nahibarabar` vs keyword `barabar` → longest is taken.
     `bara hay` (8 chars) beats identifier `bara` (4 chars) → so `bara hay` becomes `'>'`.
  2. **If two rules match the same length, the rule written first wins.** `adad` matches both
     `"adad"` and `[A-Za-z_][A-Za-z0-9_]*` (both 4 chars) → `"adad"` is above → `ADAD`.
     That is why **all keyword rules are above the identifier rule**.
  - Consequence: `adadx` is an IDENTIFIER (longer match than the 4-char keyword).
  - Consequence: `bara` on its own (no `hay`/`barabar` after it) is a normal identifier, so it can
    even be a variable name.

### A2. Syntax analysis
- A **context-free grammar** (CFG) = terminals (tokens), non-terminals (`statement`,
  `expression`...), productions (rules), start symbol (`program`, the first rule).
- Bison generates an **LALR(1)** parser: **bottom-up**, **shift-reduce**, 1 token of lookahead.
  - **Shift** = push the lookahead token onto the stack.
  - **Reduce** = the top of the stack matches a rule's right-hand side → pop it, run the action
    `{ ... }`, push the left-hand side non-terminal.
  - **Accept** = reduced to start symbol at end of input.
  - Tables: ACTION (state × terminal → shift/reduce/accept/error) and GOTO (state × non-terminal).
- **LALR(1) vs LR(1) vs SLR**: LALR merges LR(1) states with the same core → far fewer states
  than canonical LR(1), more powerful than SLR. Bison's default is LALR(1).
- **Top-down (LL / recursive descent) cannot handle left recursion**; bottom-up LR *prefers* left
  recursion (`statement_list: statement_list statement`) because the stack stays shallow
  (reduce after each statement) — right recursion would push all statements before reducing.
- **Ambiguity**: `expression: expression '+' expression | expression '*' expression` is ambiguous
  (`2+3*4` has two parse trees). Bison sees this as **shift/reduce conflicts** and we resolve
  them with **precedence and associativity** declarations instead of rewriting the grammar into
  `expr/term/factor` levels.
- **How Bison resolves a shift/reduce conflict with precedence:** compare the precedence of the
  **rule** (= precedence of its last terminal, or `%prec`) with the precedence of the
  **lookahead token**:
  - token higher → **shift**; rule higher → **reduce**;
  - equal → associativity: `%left` → reduce, `%right` → shift, `%nonassoc` → syntax error.
- **Dangling else does not exist here** because `agar` / `warna` require `{ }` blocks.

### A3. Syntax-directed translation
- Each rule has a **semantic action** in `{ }`. `$1, $2, ...` are the semantic values of the
  right-hand-side symbols, `$$` is the value of the left-hand side.
  `expression '+' expression { $$ = ast_binary(OP_ADD, $1, $3); }` — `$2` is the `'+'` token (no value).
- Values are typed through `%union` + `%token <field>` + `%type <field>`.
- These are **synthesized attributes** (computed from children, flow upward) — the AST is built
  bottom-up as reductions happen.

### A4. Driver (main.c) — systems concepts
- `fopen/perror/fclose`, exit codes, `stdout` as default output.
- `mkstemp` (safe, unique temp file — no race like `tmpnam`), `fdopen` (fd → `FILE*`),
  `fork` (clone process), `execlp` (replace child with `clang`, searching `PATH`),
  `waitpid` (parent waits; retried on `EINTR`), `WIFEXITED`/`WEXITSTATUS` (decode status),
  `_exit` in child (don't flush the parent's copied stdio buffers or run `atexit` handlers),
  `unlink` (delete temp file).

---

## B. Line-by-line walkthrough

### B1. `src/lexer.l`

A Flex file has 3 sections separated by `%%`:
**definitions/options + C prologue** | **rules (regex → action)** | **user code** (empty here).

```c
%option noyywrap yylineno nodefault nounput noinput never-interactive
```
| Option | Meaning | If removed |
| --- | --- | --- |
| `noyywrap` | at EOF don't call `yywrap()` (single input file) | link error: undefined `yywrap` (unless `-lfl`) |
| `yylineno` | Flex keeps the current line number in `yylineno` | `yylineno` stays 1 → every error says "line 1" |
| `nodefault` | remove Flex's default "echo unmatched char" rule; Flex reports if some input could be unmatched | unmatched text would silently be printed to stdout |
| `nounput` / `noinput` | don't generate unused `yyunput()` / `input()` | `-Wall` "defined but not used" warnings |
| `never-interactive` | never call `isatty()`, read input in big blocks | slightly slower, behaviour same |

```c
%{  ... %}     // copied verbatim to the top of build/lexer.yy.c
#include "parser.tab.h"   // token numbers (ADAD=258...) and YYSTYPE yylval — generated by bison -d
```
**Why include `parser.tab.h`?** The lexer must return the same token numbers the parser expects, and
it writes into `yylval`, whose type (`%union`) is defined in that header.

```c
static char *copy_text(const char *text, size_t length) {
    char *copy = malloc(length + 1);                    // +1 for '\0'
    if (!copy) { fputs("fatal: out of memory\n", stderr); exit(2); }
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}
```
**Why copy?** `yytext` points into Flex's internal buffer and is overwritten when the next token is
scanned. The identifier name must outlive that, because the AST keeps it.

```c
static char *decode_string(const char *text, size_t length) {
    char *result = malloc(length);           // enough: output ≤ length-2 chars + '\0'
    size_t source;
    size_t target = 0;
    if (!result) { ... exit(2); }
    for (source = 1; source + 1 < length; ++source) {   // skip opening quote (index 0) and closing quote (index length-1)
        if (text[source] == '\\' && source + 1 < length - 1) {   // backslash that isn't the last char before the closing quote
            ++source;                                   // look at the char after '\'
            if (text[source] == 'n') result[target++] = '\n';
            else if (text[source] == 't') result[target++] = '\t';
            else result[target++] = text[source];       // \" -> "   \\ -> \   \x -> x
        } else result[target++] = text[source];
    }
    result[target] = '\0';
    return result;
}
```
So `"a\tb\n"` in source becomes the 4 bytes `a`, TAB, `b`, NEWLINE.

```c
static int parse_integer(const char *text, int *value) {
    char *end;
    long parsed;
    errno = 0;                                   // strtol only SETS errno on error, so clear it first
    parsed = strtol(text, &end, 10);             // base 10
    if (errno == ERANGE || parsed > INT_MAX || end == text || *end != '\0') return 0;
    *value = (int)parsed;
    return 1;
}
```
- `ERANGE` → didn't even fit in `long`. `parsed > INT_MAX` → fits `long` (64-bit on Linux) but not `int`.
- `end == text` → no digits; `*end != '\0'` → junk after digits (can't happen with `[0-9]+` but defensive).
- Literals are never negative here: `-5` is the unary minus operator applied to `5`.

**Rules section** (order matters!):

```lex
[ \t\r]+                 ;          // skip spaces, tabs, and \r (Windows CRLF files work)
\n                       ;          // skip newline (yylineno is incremented automatically)
"//"[^\n]*               ;          // C++-style comment to end of line
"#"[^\n]*                ;          // shell-style comment
"adad"                   return ADAD;
"agar"                   return AGAR;
"warna"                  return WARNA;
"jabtak"                 return JABTAK;
"dikhao"                 return DIKHAO;
"wapis"                  return WAPIS;
"kardo"                  return KARDO;
"barabar"                return EQ;
"nahibarabar"            return NE;
"bara"[ \t]+"barabar"   return GE;   // two words, one token; only spaces/tabs between (not newline)
"chota"[ \t]+"barabar"  return LE;
"bara"[ \t]+"hay"       return '>';  // returns the CHARACTER token '>' – same as typing >
"chota"[ \t]+"hay"      return '<';
"<="                     return LE;
">="                     return GE;
"=="                     return EQ;
"!="                     return NE;
"&&"                     return AND;
"||"                     return OR;
[0-9]+                   { if (!parse_integer(yytext, &yylval.integer)) { fprintf(...out of range...); return INVALID; }
                           return NUMBER; }
\"([^\"\\]|\\.)*\"       { yylval.text = decode_string(yytext, (size_t)yyleng); return STRING; }
[A-Za-z_][A-Za-z0-9_]*  { yylval.text = copy_text(yytext, (size_t)yyleng); return IDENTIFIER; }
[(){}=+*/%<>!-]          return yytext[0];   // single-char tokens: token number = ASCII code
.                        { fprintf(stderr, "line %d: unexpected character '%s'\n", yylineno, yytext); return yytext[0]; }
```

Key points:
- **Why `'>'` for `bara hay` but `GE` for `bara barabar`?** Single characters can be used directly as
  token codes in Bison (their ASCII value, < 256). Two-character operators like `>=` can't be one
  `char`, so they get named tokens (`LE GE EQ NE AND OR`, numbered from 258 upward).
  Both spellings (`>` and `bara hay`) return the **same token**, so the grammar needs only one rule.
- **String regex** `\"([^\"\\]|\\.)*\"` = quote, then zero or more of (a char that is not quote or
  backslash **or** a backslash followed by any char), then quote. This lets `\"` appear inside.
  An unterminated string `"abc` doesn't match this rule → the `.` rule matches the lone `"` →
  "unexpected character" → syntax error.
- **In the char class `[(){}=+*/%<>!-]` the `-` is last** so it means a literal minus, not a range.
- **`INVALID` token**: declared in the parser but used in **no** grammar rule, so returning it
  guarantees a syntax error *after* our clearer "out of range" message is printed.
- **`.` rule** must be **last** (it matches any single char except newline). It returns the char
  anyway so Bison reports a syntax error with a line number.
- `&` or `|` alone → `.` rule → "unexpected character '&'".
- `=` vs `==`: longest match picks `==` when two equals signs are adjacent.

### B2. `include/frontend.h`
```c
int parse_program(FILE *input, Ast **program);   // 0 = success and *program set; 1 = failure
```
Hides Bison globals (`yyin`, `yyparse`) from `main.c`. "Frontend" = lexer + parser.

### B3. `src/parser.y`

A Bison file: **declarations** `%%` **grammar rules** `%%` **C epilogue**.

```c
%code requires {
#include "ast.h"
}
```
`%code requires` is copied into **both** `parser.tab.c` **and** `parser.tab.h`, *before* the
`YYSTYPE` union. Needed because the `%union` contains `Ast *`, and `lexer.yy.c` includes
`parser.tab.h` — without it the lexer would fail to compile ("unknown type name Ast").
(A `%{ ... %}` block goes only into `parser.tab.c`.)

```c
%{
#include <stdio.h> <stdlib.h> "ast.h" "frontend.h"
extern FILE *yyin;          // defined in lexer.yy.c: the file flex reads
extern int yylineno;        // defined in lexer.yy.c because of %option yylineno
int yylex(void);            // provided by flex
int yyparse(void);          // generated by bison below
void yyrestart(FILE *input);// flex: reset scanner buffer to a new file
void yyerror(const char *message);  // bison calls this on syntax error — WE must define it
static Ast *program_root;   // yyparse() only returns an int, so the finished tree is passed out via this
%}
```

```c
%define parse.error detailed
```
Messages like `syntax error, unexpected IDENTIFIER, expecting KARDO` instead of just
`syntax error`. (Bison lists at most 4 expected tokens; if more are possible it only says
"unexpected X".) Requires Bison ≥ 3.6.

```c
%union {
    int integer;     // NUMBER
    char *text;      // IDENTIFIER, STRING
    Ast *node;       // statements, expressions
    Ast *root;       // only for `program`
}
```
`%union` becomes the C type `YYSTYPE`; `yylval` and every stack slot are of this type.

```c
%token <integer> NUMBER
%token <text> IDENTIFIER STRING
%token ADAD AGAR WARNA JABTAK DIKHAO WAPIS KARDO     // keywords: no value
%token LE GE EQ NE AND OR INVALID                   // multi-char operators + error token
%type <root> program
%type <node> statement_list statement block optional_else expression
```

```c
%destructor { free($$); } <text>
%destructor { ast_free($$); } <node>
```
When Bison **discards** symbols (it aborts on a syntax error and pops the stack, or throws away
the lookahead), it calls these so we **don't leak** the identifier strings and half-built AST
subtrees. Values used by a successful reduction are *not* destroyed — ownership moved into the AST.

**Why is there a separate `<root>` type with the same C type as `<node>`?** Bison also calls the
destructor on the **start symbol when the parse succeeds**. If `program` were `<node>`, Bison
would `ast_free()` the finished tree right before `yyparse()` returns → `main` would use freed
memory. Giving `program` its own tag `<root>` with **no** destructor prevents that.

```c
%left OR                    // lowest precedence
%left AND
%left EQ NE
%left '<' '>' LE GE
%left '+' '-'
%left '*' '/' '%'
%precedence '!' UMINUS      // highest; no associativity needed
```
- Each line is **one precedence level**; **later lines bind tighter** (same order as C).
- `%left` → `a - b - c` = `(a - b) - c`; `a < b < c` = `(a < b) < c` (as in C).
- `UMINUS` is a **fake token** — never returned by the lexer — used only with `%prec` to give
  unary minus a higher precedence than binary minus.
- `%precedence` (not `%right`) because prefix operators never need associativity; if one were ever
  needed Bison would report it instead of silently guessing.

**Rules:**
```yacc
program:
    statement_list { program_root = $1; $$ = $1; }
;
statement_list:
    %empty { $$ = NULL; }                              // empty program is valid
  | statement_list statement { $$ = ast_append($1, $2); }   // LEFT recursion
;
statement:
    ADAD IDENTIFIER '=' expression KARDO { $$ = ast_binding(AST_DECL, $2, $4); }
  | IDENTIFIER '=' expression KARDO      { $$ = ast_binding(AST_ASSIGN, $1, $3); }
  | DIKHAO '(' expression ')' KARDO      { $$ = ast_expression_statement(AST_PRINT_EXPR, $3); }
  | DIKHAO '(' STRING ')' KARDO          { $$ = ast_print_string($3); }
  | AGAR '(' expression ')' block optional_else { $$ = ast_if($3, $5, $6); }
  | JABTAK '(' expression ')' block      { $$ = ast_while($3, $5); }
  | WAPIS expression KARDO               { $$ = ast_expression_statement(AST_RETURN, $2); }
;
block:
    '{' statement_list '}' { $$ = $2; }               // block = just its statement list
;
optional_else:
    %empty { $$ = NULL; }
  | WARNA block { $$ = $2; }
;
expression:
    NUMBER                     { $$ = ast_integer($1); }
  | IDENTIFIER                 { $$ = ast_variable($1); }
  | '(' expression ')'         { $$ = $2; }           // parentheses vanish in the AST
  | expression '+' expression  { $$ = ast_binary(OP_ADD, $1, $3); }
  | expression '-' expression  { $$ = ast_binary(OP_SUB, $1, $3); }
  | expression '*' expression  { $$ = ast_binary(OP_MUL, $1, $3); }
  | expression '/' expression  { $$ = ast_binary(OP_DIV, $1, $3); }
  | expression '%' expression  { $$ = ast_binary(OP_MOD, $1, $3); }
  | expression '<' expression  { $$ = ast_binary(OP_LT, $1, $3); }
  | expression LE expression   { $$ = ast_binary(OP_LE, $1, $3); }
  | expression '>' expression  { $$ = ast_binary(OP_GT, $1, $3); }
  | expression GE expression   { $$ = ast_binary(OP_GE, $1, $3); }
  | expression EQ expression   { $$ = ast_binary(OP_EQ, $1, $3); }
  | expression NE expression   { $$ = ast_binary(OP_NE, $1, $3); }
  | expression AND expression  { $$ = ast_binary(OP_AND, $1, $3); }
  | expression OR expression   { $$ = ast_binary(OP_OR, $1, $3); }
  | '-' expression %prec UMINUS { $$ = ast_unary(OP_NEG, $2); }
  | '!' expression             { $$ = ast_unary(OP_NOT, $2); }
;
```
Index counting trick for the exam: **count every symbol on the right-hand side, tokens included.**
`ADAD(1) IDENTIFIER(2) '='(3) expression(4) KARDO(5)` → name is `$2`, value is `$4`.
`AGAR(1) '('(2) expression(3) ')'(4) block(5) optional_else(6)` → `ast_if($3, $5, $6)`.

Why no conflict between the two `dikhao` rules? After `DIKHAO '('` the lookahead is either
`STRING` (only the 2nd rule) or something that starts an expression — one token decides.

Why no conflict on `optional_else: %empty`? After a `block` the parser looks at the next token:
`WARNA` → shift; anything else → reduce `optional_else` to empty.

**Epilogue:**
```c
void yyerror(const char *message) {
    fprintf(stderr, "line %d: %s\n", yylineno, message);
}

int parse_program(FILE *input, Ast **program) {
    int result;
    if (!input || !program) return 1;   // defensive
    program_root = NULL;
    *program = NULL;
    yylineno = 1;                       // restart line counting
    yyin = input;                       // tell flex which file to read
    yyrestart(input);                   // discard any old buffer, start scanning this file
    result = yyparse();                 // 0 = accepted, 1 = syntax error, 2 = out of memory
    if (result != 0) {
        ast_free(program_root);         // normally NULL here; safe either way
        program_root = NULL;
        return 1;
    }
    *program = program_root;            // hand ownership to the caller
    program_root = NULL;                // global no longer owns it
    return 0;
}
```
There is **no `error` token** in the grammar → **no error recovery**: parsing stops at the first
syntax error.

### B4. Worked example — tokens and parse

Source: `adad x = 2 + 3 * 4 kardo`

Tokens: `ADAD  IDENTIFIER("x")  '='  NUMBER(2)  '+'  NUMBER(3)  '*'  NUMBER(4)  KARDO`

Parse (stack ← lookahead → action):
```
[]                                ADAD      shift
[ADAD]                            IDENT     shift
[ADAD ID]                         '='       shift
[ADAD ID =]                       NUMBER 2  shift, then reduce expression→NUMBER   ($$ = ast_integer(2))
[ADAD ID = E]                     '+'       shift
[ADAD ID = E +]                   NUMBER 3  shift, reduce → E
[ADAD ID = E + E]                 '*'       CONFLICT: reduce E+E or shift '*'?
                                            rule prec '+'  <  token prec '*'  → SHIFT
[ADAD ID = E + E *]               NUMBER 4  shift, reduce → E
[ADAD ID = E + E * E]             KARDO     KARDO has no precedence → default reduce: E*E → E (ast_binary(OP_MUL))
[ADAD ID = E + E]                 KARDO     reduce E+E → E (ast_binary(OP_ADD))
[ADAD ID = E]                     KARDO     shift
[ADAD ID = E KARDO]               ...       reduce statement → ast_binding(AST_DECL,"x",tree)
```
Resulting AST:
```
AST_DECL "x"
   └── AST_BINARY OP_ADD
          ├── AST_INT 2
          └── AST_BINARY OP_MUL
                 ├── AST_INT 3
                 └── AST_INT 4
```
`10 - 4 - 3`: at `E - E` with lookahead `-`: same precedence, `%left` → **reduce** → `(10-4)-3 = 3`.
`-2 * 3`: rule `'-' E %prec UMINUS` has higher precedence than `*` → reduce first → `(-2)*3`.
`!a == b` → `(!a) == b`. `a || b && c` → `a || (b && c)`.

### B5. `src/main.c`

```c
#define _POSIX_C_SOURCE 200809L
```
We compile with `-std=c11` (strict ISO C). POSIX functions (`mkstemp`, `fdopen`, `fork`,
`waitpid`...) are hidden by the headers unless we request POSIX.1-2008. **Must be before any
`#include`.** Remove it → implicit-declaration warnings/errors for `fdopen`, `mkstemp`.

`print_usage` — prints the 3 accepted command forms to stderr.

```c
static int load_program(const char *path, Ast **program) {
    FILE *input = fopen(path, "r");
    int result;
    if (!input) { perror(path); return 2; }          // e.g. "x.ru: No such file or directory"
    result = parse_program(input, program);          // lexer + parser (Part 1)
    fclose(input);                                   // AST no longer needs the file
    if (result == 0 && semantic_check(*program) != 0) {   // Part 2's checker
        ast_free(*program);
        *program = NULL;
        return 1;
    }
    return result;
}
```
**Shared by all three modes** — that's why semantic rules are identical in interpreter and compiler.
On parse failure we don't free: `parse_program` already cleaned up and set `*program = NULL`.

```c
static int run_interpreter(const char *path) {
    Ast *program = NULL;
    int result = load_program(path, &program);
    if (result != 0) return result;
    result = interpret(program);       // returns wapis value, or 1 on runtime error
    ast_free(program);
    return result;                     // becomes the process exit code
}
```

```c
static int run_compiler(const char *input_path, const char *output_path) {
    Ast *program = NULL;
    FILE *output = stdout;                           // default: print IR to the terminal
    int result = load_program(input_path, &program);
    if (result != 0) return result;
    if (output_path) {
        output = fopen(output_path, "w");
        if (!output) { perror(output_path); ast_free(program); return 2; }
    }
    result = emit_llvm_ir(output, program);          // Part 3
    if (output != stdout && fclose(output) != 0) result = 1;   // fclose flushes: a write error shows here
    ast_free(program);
    return result;
}
```

```c
static int build_executable(const char *input_path, const char *output_path) {
    char temporary_path[] = "/tmp/roman-urdu-XXXXXX";   // array, NOT pointer: mkstemp overwrites the XXXXXX
    ...
    int result = load_program(input_path, &program);
    if (result != 0) return result;

    descriptor = mkstemp(temporary_path);   // creates+opens a unique file atomically, returns fd
    if (descriptor < 0) { perror(...); ast_free(program); return 2; }
    temporary = fdopen(descriptor, "w");    // wrap fd in FILE* so fprintf works
    if (!temporary) { perror(...); close(descriptor); unlink(temporary_path); ast_free(program); return 2; }
    result = emit_llvm_ir(temporary, program);
    if (fclose(temporary) != 0) result = 1;
    ast_free(program);
    if (result != 0) { unlink(temporary_path); return result; }

    child = fork();                         // <0 error, 0 in child, >0 (child pid) in parent
    if (child < 0) { perror("could not start clang"); unlink(temporary_path); return 2; }
    if (child == 0) {
        execlp("clang", "clang", "-Wno-override-module", "-x", "ir", temporary_path,
               "-o", output_path, (char *)NULL);
        perror("could not run clang");      // only reached if exec FAILED
        _exit(127);                         // 127 = "command not found" convention
    }
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR); // retry if a signal interrupted the wait
    unlink(temporary_path);                 // delete temp IR file
    if (result < 0) { perror("could not wait for clang"); return 2; }
    if (!WIFEXITED(status)) { fputs("clang terminated unexpectedly\n", stderr); return 1; }
    return WEXITSTATUS(status);             // clang's own exit code (0 = success)
}
```
- `execlp`: **l** = arguments as a **l**ist, **p** = search **P**ATH. First `"clang"` = program to
  find; second `"clang"` = `argv[0]`. The list **must end with `(char *)NULL`** (cast needed for variadics).
- `-x ir` — the temp file has no `.ll` extension, so tell clang the input language is LLVM IR.
- `-Wno-override-module` — our IR has no `target triple`; clang inserts the host's and would warn.
- **Why `_exit` and not `exit` in the child?** `exit` flushes stdio buffers copied from the parent
  (output printed twice) and runs `atexit` handlers. `_exit` terminates immediately.
- **Why fork+exec instead of `system()`?** No shell → no quoting/injection problems with file
  names containing spaces or `;`, and we get clang's real exit status.

```c
int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "interpret") == 0) return run_interpreter(argv[2]);
    if ((argc == 3 || argc == 4) && strcmp(argv[1], "compile") == 0)
        return run_compiler(argv[2], argc == 4 ? argv[3] : NULL);   // output file optional
    if (argc == 4 && strcmp(argv[1], "build") == 0) return build_executable(argv[2], argv[3]);
    print_usage(argv[0]);
    return 2;
}
```
`argv[0]` = program name, `argv[1]` = mode, `argv[2]` = source, `argv[3]` = output.

### B6. `Makefile`

```make
CC ?= cc                                         # ?= : only if not already set (env / command line)
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2  # overridable: make CFLAGS="-g -fsanitize=address,undefined"
CPPFLAGS := -Iinclude                            # preprocessor: find our headers

.PHONY: all test demo clean                      # targets that are not files

all: bin/roman-urdu

build bin:
	mkdir -p $@                                  # $@ = the target name being built

build/parser.tab.c build/parser.tab.h: src/parser.y include/ast.h include/frontend.h | build
	bison -Wall -d -o build/parser.tab.c src/parser.y   # -d also writes parser.tab.h

build/lexer.yy.c: src/lexer.l build/parser.tab.h | build
	flex -o $@ src/lexer.l

bin/roman-urdu: build/parser.tab.c build/lexer.yy.c src/main.c src/ast.c src/semantic.c src/codegen.c include/*.h | bin
	$(CC) $(CFLAGS) $(CPPFLAGS) -Ibuild -o $@ build/parser.tab.c build/lexer.yy.c src/main.c src/ast.c src/semantic.c src/codegen.c
```
- **Build order:** `parser.y` → bison → `parser.tab.c/.h`; `lexer.l` (+ `parser.tab.h`) → flex →
  `lexer.yy.c`; then one `cc` command compiles and links all six C files.
- **Bison must run before Flex** because the lexer includes `parser.tab.h` (token numbers).
- `| build` = **order-only prerequisite**: the directory must exist, but its timestamp changing
  doesn't force a rebuild.
- `-Ibuild` lets the compiler find the generated `parser.tab.h`.
- Tab characters (not spaces) must start recipe lines.

---

## C. "Write the missing line" drills

Cover the answer, write the line, then open it. The examiner will most likely delete one of these.

**Lexer**

1. `%option ________________________________________` (first line)
   <details><summary>answer</summary>

   `%option noyywrap yylineno nodefault nounput noinput never-interactive`
   </details>

2. In `copy_text`, the line after `malloc`... and the line that ends the string:
   ```c
   char *copy = malloc(length + 1);
   if (!copy) { fputs("fatal: out of memory\n", stderr); exit(2); }
   ____________________________
   ____________________________
   return copy;
   ```
   <details><summary>answer</summary>

   `memcpy(copy, text, length);` and `copy[length] = '\0';`
   </details>

3. The `for` header in `decode_string`:
   <details><summary>answer</summary>

   `for (source = 1; source + 1 < length; ++source) {` — starts at 1 to skip the opening quote,
   stops before the last char (closing quote).
   </details>

4. The escape branch inside the loop (3 lines after `++source;`):
   <details><summary>answer</summary>

   ```c
   if (text[source] == 'n') result[target++] = '\n';
   else if (text[source] == 't') result[target++] = '\t';
   else result[target++] = text[source];
   ```
   </details>

5. `decode_string` last two lines before `return result;`? → `result[target] = '\0';`

6. In `parse_integer`, the `strtol` line and the validity check:
   <details><summary>answer</summary>

   ```c
   errno = 0;
   parsed = strtol(text, &end, 10);
   if (errno == ERANGE || parsed > INT_MAX || end == text || *end != '\0') return 0;
   *value = (int)parsed;
   return 1;
   ```
   </details>

7. Rule for whitespace / newline / both comments:
   <details><summary>answer</summary>

   ```lex
   [ \t\r]+                 ;
   \n                       ;
   "//"[^\n]*               ;
   "#"[^\n]*                ;
   ```
   </details>

8. Rule for `bara barabar` and for `chota hay`:
   <details><summary>answer</summary>

   `"bara"[ \t]+"barabar"   return GE;` and `"chota"[ \t]+"hay"      return '<';`
   </details>

9. The NUMBER rule (whole action):
   <details><summary>answer</summary>

   ```lex
   [0-9]+  {
               if (!parse_integer(yytext, &yylval.integer)) {
                   fprintf(stderr, "line %d: integer literal is out of range: %s\n", yylineno, yytext);
                   return INVALID;
               }
               return NUMBER;
           }
   ```
   </details>

10. STRING rule and IDENTIFIER rule:
    <details><summary>answer</summary>

    ```lex
    \"([^\"\\]|\\.)*\"       { yylval.text = decode_string(yytext, (size_t)yyleng); return STRING; }
    [A-Za-z_][A-Za-z0-9_]*  { yylval.text = copy_text(yytext, (size_t)yyleng); return IDENTIFIER; }
    ```
    </details>

11. Single-char operator rule and the catch-all rule:
    <details><summary>answer</summary>

    ```lex
    [(){}=+*/%<>!-]          return yytext[0];
    .                        { fprintf(stderr, "line %d: unexpected character '%s'\n", yylineno, yytext); return yytext[0]; }
    ```
    </details>

**Parser**

12. `%union` body. <details><summary>answer</summary>

    `int integer; char *text; Ast *node; Ast *root;`
    </details>

13. Token and type declarations (5 lines).
    <details><summary>answer</summary>

    ```yacc
    %token <integer> NUMBER
    %token <text> IDENTIFIER STRING
    %token ADAD AGAR WARNA JABTAK DIKHAO WAPIS KARDO
    %token LE GE EQ NE AND OR INVALID
    %type <root> program
    %type <node> statement_list statement block optional_else expression
    ```
    </details>

14. Both `%destructor` lines. <details><summary>answer</summary>

    `%destructor { free($$); } <text>` and `%destructor { ast_free($$); } <node>`
    </details>

15. The whole precedence block, in order. <details><summary>answer</summary>

    ```yacc
    %left OR
    %left AND
    %left EQ NE
    %left '<' '>' LE GE
    %left '+' '-'
    %left '*' '/' '%'
    %precedence '!' UMINUS
    ```
    </details>

16. The `program` rule action. → `{ program_root = $1; $$ = $1; }`

17. The recursive `statement_list` alternative. → `| statement_list statement { $$ = ast_append($1, $2); }`

18. Declaration statement. → `ADAD IDENTIFIER '=' expression KARDO { $$ = ast_binding(AST_DECL, $2, $4); }`

19. Assignment statement. → `IDENTIFIER '=' expression KARDO { $$ = ast_binding(AST_ASSIGN, $1, $3); }`

20. Both `dikhao` statements.
    <details><summary>answer</summary>

    ```yacc
    | DIKHAO '(' expression ')' KARDO { $$ = ast_expression_statement(AST_PRINT_EXPR, $3); }
    | DIKHAO '(' STRING ')' KARDO { $$ = ast_print_string($3); }
    ```
    </details>

21. `agar` and `jabtak` statements.
    <details><summary>answer</summary>

    ```yacc
    | AGAR '(' expression ')' block optional_else { $$ = ast_if($3, $5, $6); }
    | JABTAK '(' expression ')' block { $$ = ast_while($3, $5); }
    ```
    </details>

22. `wapis` statement. → `| WAPIS expression KARDO { $$ = ast_expression_statement(AST_RETURN, $2); }`

23. `block` and `optional_else` rules (full).
    <details><summary>answer</summary>

    ```yacc
    block:
        '{' statement_list '}' { $$ = $2; }
    ;
    optional_else:
        %empty { $$ = NULL; }
      | WARNA block { $$ = $2; }
    ;
    ```
    </details>

24. Unary minus rule. → `| '-' expression %prec UMINUS { $$ = ast_unary(OP_NEG, $2); }`

25. Any binary rule, e.g. `>=`: → `| expression GE expression { $$ = ast_binary(OP_GE, $1, $3); }`

26. `yyerror` body. → `fprintf(stderr, "line %d: %s\n", yylineno, message);`

27. `parse_program` body (whole function — practise writing it from memory; it's short).

**main.c**

28. `load_program`'s semantic-check `if`.
    <details><summary>answer</summary>

    ```c
    if (result == 0 && semantic_check(*program) != 0) {
        ast_free(*program);
        *program = NULL;
        return 1;
    }
    ```
    </details>

29. The `execlp` call. → `execlp("clang", "clang", "-Wno-override-module", "-x", "ir", temporary_path, "-o", output_path, (char *)NULL);`

30. The `waitpid` retry loop.
    <details><summary>answer</summary>

    ```c
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR);
    ```
    </details>

31. Temp path + creation. → `char temporary_path[] = "/tmp/roman-urdu-XXXXXX";` … `descriptor = mkstemp(temporary_path);` … `temporary = fdopen(descriptor, "w");`

32. The `compile` branch in `main`. → `if ((argc == 3 || argc == 4) && strcmp(argv[1], "compile") == 0) return run_compiler(argv[2], argc == 4 ? argv[3] : NULL);`

**Makefile**

33. Bison and flex recipes. → `bison -Wall -d -o build/parser.tab.c src/parser.y` / `flex -o $@ src/lexer.l`

---

## D. Viva questions with answers (rapid fire)

**Lexer**
1. *What is the difference between a token and a lexeme?* — Lexeme is the matched text (`jabtak`), token is its category (`JABTAK`).
2. *How does Flex decide between keyword and identifier for `agar`?* — Same length match → rule listed first wins; keywords are above the identifier rule.
3. *What would happen if you moved the identifier rule above the keywords?* — Every keyword would be returned as `IDENTIFIER`; the grammar would give syntax errors on every program. Flex would also warn "rule cannot be matched".
4. *Why does `bara hay` become `>` but `bara` alone an identifier?* — Longest match: `bara hay` is 8 chars vs 4.
5. *Can I write `bara` and `hay` on two different lines?* — No. Only `[ \t]+` is allowed between them; across a newline, `bara` and `hay` become two IDENTIFIERs → syntax error.
6. *Can a variable be called `hay` or `chota`?* — Yes, they are not reserved on their own. (`chota hay` with a space is the operator.)
7. *What does `yylval` do?* — Global through which the lexer passes the token's value (int or string) to the parser.
8. *What is `yytext` / `yyleng`?* — Pointer to the matched text in Flex's buffer / its length.
9. *Why copy `yytext`?* — The buffer is reused for the next token.
10. *Where is the line number from?* — `%option yylineno`; Flex increments it on every newline it consumes.
11. *Why handle `\r`?* — Files saved on Windows have CRLF line endings.
12. *How are negative numbers lexed?* — They aren't; `-` is a token, `-5` is unary minus applied to 5 in the parser.
13. *Why can't I write -2147483648?* — `2147483648 > INT_MAX`, rejected before the minus is applied. Workaround: `-2147483647 - 1`.
14. *What is `INVALID`?* — A token used in no rule, returned for out-of-range literals so a syntax error follows the explanatory message.
15. *What happens with `x = 5 @ 3 kardo`?* — `.` rule prints "unexpected character '@'", returns `'@'`, the parser reports a syntax error.
16. *What does Flex generate internally?* — A DFA (from regex → NFA → DFA, minimised) as transition tables + `yylex()`.
17. *Explain the string regex.* — See B1.
18. *Are multi-line strings allowed?* — `[^"\\]` also matches a newline, so yes, a string literal can contain a raw newline; `yylineno` still counts it.
19. *Why `nodefault`?* — Without it, unmatched input is echoed to stdout silently. With it, Flex verifies our rules cover all input (our `.` and `\n` rules do).

**Parser**
20. *What kind of parser does Bison generate?* — LALR(1), bottom-up, table-driven shift-reduce.
21. *Show shift/reduce for `2+3*4`.* — See B4.
22. *How many conflicts does your grammar have?* — Zero after precedence declarations (`bison -Wall` would print warnings otherwise).
23. *What if the precedence block is deleted?* — First, `%prec UMINUS` would refer to an undeclared token, which Bison rejects. Keeping only `%precedence UMINUS`: Bison reports many shift/reduce conflicts and resolves each by **shifting** by default → binary operators become right-associative with equal precedence: `2*3+4` would compute `2*(3+4)=14`, `10-4-3` would be `9`.
24. *What if `%left '+' '-'` and `%left '*' '/' '%'` are swapped?* — `+` binds tighter than `*`: `2+3*4 = 20`.
25. *What if `%left` becomes `%right` for `-`?* — `10-4-3 = 10-(4-3) = 9` (wrong).
26. *What if `%nonassoc` for comparisons?* — `a < b < c` becomes a syntax error.
27. *What is `UMINUS`/`%prec`?* — Fake token giving the unary-minus rule a precedence higher than `*`.
28. *Why left recursion in `statement_list`?* — LR parsers handle it in constant stack space; right recursion would stack all statements.
29. *What does `$3` mean in `ast_if($3, $5, $6)`?* — The value of the 3rd RHS symbol, `expression`.
30. *What is `%union` turned into?* — `typedef union YYSTYPE {...} YYSTYPE;` in `parser.tab.h`.
31. *Why `%code requires`?* — So `parser.tab.h` itself includes `ast.h` before `YYSTYPE`, because the lexer includes that header.
32. *What do `%destructor`s do? Give a case.* — Free discarded values. E.g. `adad x = 5` (missing `kardo`) followed by `dikhao`: the stack holds `IDENTIFIER "x"` and an `expression` node; Bison aborts, calling `free` and `ast_free` on them.
33. *Why is `program` typed `<root>`?* — Bison destroys the start symbol after a successful parse; a type without a destructor keeps our tree alive.
34. *Why `static Ast *program_root`?* — `yyparse()` only returns an int status.
35. *Is there error recovery?* — No `error` token → stop at the first syntax error.
36. *Why does a missing `kardo` on line 1 report line 2?* — The parser only detects the error when it reads the *next* token (`dikhao`), which is on line 2, and `yylineno` has already advanced.
37. *Is there a dangling-else problem?* — No, braces are mandatory.
38. *How would you add `else if`?* — Add `| WARNA statement` where the statement is an `agar`, or simply `optional_else: ... | WARNA AGAR '(' expression ')' block optional_else { $$ = ast_if($4, $6, $7); }` (the inner if becomes the else-branch list).
39. *How would you add a `for` loop?* — Add a keyword token in the lexer (e.g. `"barai"`), and a rule `FOR '(' IDENTIFIER '=' expression KARDO expression KARDO IDENTIFIER '=' expression ')' block` that desugars into `assign; while(cond){ body; step }` using existing AST nodes — no back-end changes needed.
40. *How would you add a new operator `**`?* — Lexer `"**" return POW;`, `%token POW`, `%right POW` above `'*'` line… then `OP_POW` in Part 2/3.
41. *Is `dikhao("a" + 1)` valid?* — No: `STRING` is not an `expression`, so it's a syntax error.
42. *What does `%define parse.error detailed` change?* — Error messages include the unexpected token and up to 4 expected tokens.
43. *Empty file?* — Valid: `statement_list → %empty`, program is NULL, interpreter returns 0, IR is `ret i32 0`.

**Driver / build**
44. *Walk me through what happens on `./bin/roman-urdu build demo.ru demo`.* — `main` → `build_executable` → `load_program` (fopen → `parse_program` → `semantic_check`) → `mkstemp` temp file → `emit_llvm_ir` into it → `fork` → child `execlp clang -x ir tmp -o demo` → parent `waitpid` → `unlink` tmp → return clang's status.
45. *Why fork/exec and not system()?* — no shell, no quoting/injection issues, proper status.
46. *Why `_exit(127)`?* — Avoid flushing duplicated stdio buffers; 127 = command not found convention.
47. *What if clang is not installed?* — `execlp` fails → child prints `could not run clang: No such file or directory`, exits 127 → `build` returns 127.
48. *Why `char temporary_path[]` and not `char *`?* — `mkstemp` modifies the string; a string literal is read-only.
49. *Where does the exit code of the Roman Urdu program come from in interpret mode?* — `interpret()` return → `run_interpreter` → `main`'s return value.
50. *Why does the `compile` command accept 3 or 4 args?* — Output file is optional; default stdout.
51. *Why does `fclose` failure set result = 1?* — Buffered data is flushed on close; a full disk shows up as an `fclose` error.
52. *Why does the lexer depend on `parser.tab.h` in the Makefile?* — It includes it; a grammar token change must rebuild the lexer.
53. *What does `?=` mean?* — Assign only if not already defined (lets you override `CC`/`CFLAGS`).
54. *What is an order-only prerequisite?* — After `|`: must exist before building, but its timestamp doesn't trigger rebuilds (a directory's mtime changes whenever files are added).
55. *Why `_POSIX_C_SOURCE`?* — `-std=c11` hides POSIX declarations like `mkstemp`, `fdopen`, `fork`.

---

## E. Live-coding tasks to rehearse (the examiner may ask you to change the language)

1. **Add keyword `chapo` as a synonym for `dikhao`.** Lexer only: `"chapo" return DIKHAO;` (above the identifier rule).
2. **Make `;` an alternative to `kardo`.** Lexer: `";" return KARDO;` (before the `.` rule).
3. **Add `ya` / `aur` as synonyms for `||` / `&&`.** `"ya" return OR;` `"aur" return AND;` — note: then `ya` can no longer be a variable name.
4. **Allow `adad x kardo` (declaration without value).** Parser: `| ADAD IDENTIFIER KARDO { $$ = ast_binding(AST_DECL, $2, ast_integer(0)); }`.
5. **Add `+=`.** Lexer `"+=" return PLUS_ASSIGN;`, `%token PLUS_ASSIGN`, rule
   `| IDENTIFIER PLUS_ASSIGN expression KARDO { $$ = ast_binding(AST_ASSIGN, $1, ast_binary(OP_ADD, ast_variable(copy_name($1)), $3)); }`
   where `copy_name` is a small `malloc(strlen+1)` + `strcpy` helper you add in the parser prologue.
   A second copy of the name is needed because the `AST_ASSIGN` node and the `AST_VAR` node each
   `free()` their own string in `ast_free` — sharing one pointer would be a double free.
   (Don't use `strdup`: under `-std=c11` it isn't declared unless `_POSIX_C_SOURCE` is defined.)
6. **Report the column number too.** Keep a `column` variable updated in a `YY_USER_ACTION` macro.

Practise 1–4 by actually editing and running `make test` (then `git checkout -- src` to undo).
