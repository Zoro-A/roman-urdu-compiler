# PART 1 — Front End (Lexer + Parser) and the Driver

**Owner:** Maahi Ibn Ahmar
**Files you must know line by line:**

| File | Lines | What it is |
| --- | --- | --- |
| `src/lexer.l` | 109 | Flex specification → tokens |
| `src/parser.y` | 170 | Bison grammar → AST |
| `include/frontend.h` | 10 | `parse_program()` interface |
| `src/main.c` | 144 | Command-line driver: interpret / compile / build |
| `Makefile` | 31 | How flex, bison and cc are run |

**You must also be able to explain (one level deep):** what `ast_binary()`, `ast_typed_binding()`,
`ast_function()` etc. return (Part 2), that the semantic checker fills in `node->type` (Part 2), and
that `emit_llvm_ir()` writes text LLVM IR (Part 3). Read `00-project-overview.md` first.

> Updated for the current code (types, arrays, functions). Every message and output quoted here
> was checked against the real binary.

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
  `yyleng`. A value for the parser is put in the global `yylval` (an int, a double, or a `char *`).
- **Conflict resolution rules of Flex (very likely question):**
  1. **Longest match wins.**
     - `nahibarabar` (11 chars) beats keyword `barabar`.
     - `bara hay` (8 chars) beats identifier `bara` (4 chars) → `bara hay` becomes `'>'`.
     - `3.75` matches the float rule (4 chars) and the integer rule (only `3`, 1 char) → float wins.
       That is why the order of the float and integer rules does not matter.
  2. **If two rules match the same length, the rule written first wins.** `adad` matches both
     `"adad"` and `[A-Za-z_][A-Za-z0-9_]*` (both 4 chars) → `"adad"` is above → `ADAD`.
     That is why **all keyword rules are above the identifier rule**.
  - Consequence: `adadx`, `sachai`, `khaliq` are IDENTIFIERs (longer than the keyword).
  - Consequence: `bara` on its own is a normal identifier, so it can even be a variable name.

### A2. Syntax analysis
- A **context-free grammar** (CFG) = terminals (tokens), non-terminals (`statement`,
  `expression`, `scalar_type` …), productions (rules), start symbol (`program`, the first rule).
- Bison generates an **LALR(1)** parser: **bottom-up**, **shift-reduce**, 1 token of lookahead.
  - **Shift** = push the lookahead token onto the stack.
  - **Reduce** = the top of the stack matches a rule's right-hand side → pop it, run the action
    `{ ... }`, push the left-hand side non-terminal.
  - **Accept** = reduced to start symbol at end of input.
  - Tables: ACTION (state × terminal → shift/reduce/accept/error) and GOTO (state × non-terminal).
  - Our grammar: **125 states, 0 conflicts** (`bison -Wall` prints nothing).
- **LALR(1) vs LR(1) vs SLR**: LALR merges LR(1) states with the same core → far fewer states
  than canonical LR(1), more powerful than SLR. Bison's default is LALR(1).
- **Top-down (LL / recursive descent) cannot handle left recursion**; bottom-up LR *prefers* left
  recursion (`statement_list: statement_list statement`) because the stack stays shallow.
- **Why one lookahead is enough here.** Many statements start with the same tokens, but the
  *next* token always decides:
  - `adad x` then `=` → variable declaration; `adad x` then `(` → function definition.
  - `x` then `=` → assignment; `x` then `[` → array element assignment; `x` then `(` → call statement.
  - inside an expression: `x` then `[` → array read, `(` → call, anything else → variable.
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
  bottom-up as reductions happen. `scalar_type` synthesizes an `AstType` (e.g. `TYPE_FLOAT`)
  that the statement rule above it uses.
- The parser does **not** check types. `khali x = 0 kardo` and `jumla s = 42 kardo` parse fine;
  the semantic checker (Part 2) rejects them. Keeping the grammar simple and doing type rules
  later is the classic split between syntax and static semantics.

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
#include <errno.h> <limits.h> <math.h> <stdio.h> <stdlib.h> <string.h>
#include "parser.tab.h"   // token numbers (ADAD=258...) and YYSTYPE yylval — generated by bison -d
```
- `<math.h>` is new: it provides `isfinite()` for the float rule (a macro — no `-lm` needed).
- **Why include `parser.tab.h`?** The lexer must return the same token numbers the parser expects,
  and it writes into `yylval`, whose type (`%union`) is defined in that header.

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
    if (!result) { fputs("fatal: out of memory\n", stderr); exit(2); }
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
So `"tab\there \"q\""` in source becomes `tab`, TAB, `here "q"` (verified: prints `tab	here "q"`).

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
"adad"                   return ADAD;       // ---- type keywords ----
"harf"                   return HARF;
"jumla"                  return JUMLA;
"ishariya"               return ISHARIYA;
"muntaqi"                return MUNTAQI;
"fehrist"                return FEHRIST;
"khali"                  return KHALI;
"sach"                   return SACH;       // boolean literals are keywords
"jhoot"                  return JHOOT;
"agar"                   return AGAR;       // ---- statement keywords ----
"warna"                  return WARNA;
"jabtak"                 return JABTAK;
"dikhao"                 return DIKHAO;
"wapis"                  return WAPIS;
"kardo"                  return KARDO;
"barabar"                return EQ;         // ---- word operators ----
"nahibarabar"            return NE;
"bara"[ \t]+"barabar"   return GE;   // two words, one token; only spaces/tabs between (not newline)
"chota"[ \t]+"barabar"  return LE;
"bara"[ \t]+"hay"       return '>';  // returns the CHARACTER token '>' – same as typing >
"chota"[ \t]+"hay"      return '<';
"<="                     return LE;         // ---- symbol operators ----
">="                     return GE;
"=="                     return EQ;
"!="                     return NE;
"&&"                     return AND;
"||"                     return OR;
[0-9]+\.[0-9]+           {                                        // ---- FLOAT literal ----
                             errno = 0;
                             yylval.floating = strtod(yytext, NULL);
                             if (errno == ERANGE || !isfinite(yylval.floating)) {
                                 fprintf(stderr, "line %d: floating literal is out of range: %s\n", yylineno, yytext);
                                 return INVALID;
                             }
                             return FLOAT_NUMBER;
                         }
[0-9]+                   {                                        // ---- INT literal ----
                             if (!parse_integer(yytext, &yylval.integer)) {
                                 fprintf(stderr, "line %d: integer literal is out of range: %s\n", yylineno, yytext);
                                 return INVALID;
                             }
                             return NUMBER;
                         }
\"([^\"\\]|\\.)*\"       { yylval.text = decode_string(yytext, (size_t)yyleng); return STRING; }
\'([^\'\\]|\\[nt\'\\])\' {                                        // ---- CHAR literal ----
                             yylval.integer = yytext[1] == '\\'
                                 ? (yytext[2] == 'n' ? '\n' : yytext[2] == 't' ? '\t' : yytext[2])
                                 : (unsigned char)yytext[1];
                             return CHARACTER;
                         }
[A-Za-z_][A-Za-z0-9_]*  { yylval.text = copy_text(yytext, (size_t)yyleng); return IDENTIFIER; }
[(){}\[\],=+*/%<>!-]    return yytext[0];   // single-char tokens: token number = ASCII code
.                        { fprintf(stderr, "line %d: unexpected character '%s'\n", yylineno, yytext); return yytext[0]; }
```

Key points:
- **Why `'>'` for `bara hay` but `GE` for `bara barabar`?** Single characters can be used directly as
  token codes in Bison (their ASCII value, < 256). Two-character operators like `>=` can't be one
  `char`, so they get named tokens (`LE GE EQ NE AND OR`, numbered from 258 upward).
  Both spellings (`>` and `bara hay`) return the **same token**, so the grammar needs only one rule.
- **Float rule** `[0-9]+\.[0-9]+`: digits, a literal dot (`\.` — an unescaped `.` would mean "any
  char"), digits. Both sides need at least one digit: `5.` → `NUMBER 5` then `.` → `unexpected
  character '.'`; `.5` → same problem. No exponent: `1.5e3` → `FLOAT 1.5` then `IDENTIFIER e3`
  → `syntax error, unexpected IDENTIFIER`.
  - `errno = 0` before `strtod` because `strtod` only *sets* errno on error.
  - `strtod(yytext, NULL)` — the end pointer is not needed because the regex already guarantees the
    whole lexeme is a valid number.
  - `ERANGE` / `!isfinite` → a literal like `1` followed by 400 zeros `.0` overflows to infinity →
    `floating literal is out of range` → `INVALID` → syntax error.
- **Char rule** `\'([^\'\\]|\\[nt\'\\])\'`: a quote, then **exactly one** of (a char that is not a
  quote or backslash) **or** (a backslash followed by `n`, `t`, `'` or `\`), then a quote.
  - Value: if `yytext[1]` is a backslash, look at `yytext[2]`: `n` → newline, `t` → tab, otherwise
    the char itself (`\'` → `'`, `\\` → `\`). Else the value is `yytext[1]`.
  - `(unsigned char)` cast: a byte ≥ 128 would otherwise become a negative int on platforms where
    `char` is signed.
  - The value goes into `yylval.integer` (a char is stored as its code, e.g. `'A'` = 65), but the
    token is `CHARACTER`, so the parser builds an `AST_CHAR` node with type `TYPE_CHAR`.
  - `'ab'` does not match (two chars) → the `.` rule matches the lone `'` →
    `unexpected character '''` → `syntax error, unexpected invalid token` (verified).
- **String regex** `\"([^\"\\]|\\.)*\"` = quote, then zero or more of (a char that is not quote or
  backslash **or** a backslash followed by any char), then quote. This lets `\"` appear inside.
  An unterminated string `"abc` doesn't match this rule → the `.` rule matches the lone `"`.
- **Char class `[(){}\[\],=+*/%<>!-]`** now also has `[`, `]` (arrays, escaped with `\` inside a
  class) and `,` (argument lists, array initialisers). The `-` is last so it means a literal minus,
  not a range.
- **`INVALID` token**: declared in the parser but used in **no** grammar rule, so returning it
  guarantees a syntax error *after* our clearer "out of range" message is printed
  (`line 1: syntax error, unexpected INVALID`).
- **`.` rule** must be **last** (it matches any single char except newline). It returns the char
  anyway; since `'$'`, `'.'`, `'@'`, `'&'` are not tokens of the grammar, Bison says
  `syntax error, unexpected invalid token`.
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
`YYSTYPE` union. Needed because the `%union` contains `Ast *` and `AstType`, and `lexer.yy.c`
includes `parser.tab.h` — without it the lexer would fail to compile ("unknown type name Ast").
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
Messages like `syntax error, unexpected IDENTIFIER, expecting NUMBER` (real output for
`fehrist v[n] kardo`) instead of just `syntax error`. Bison lists expected tokens only when there
are at most 4; otherwise it only says "unexpected X". Real output for
`tests/programs/syntax_error.ru` (`adad x = 1` without `kardo`, then `dikhao`):
`line 2: syntax error, unexpected DIKHAO` — no list, because after `adad x = 1` many tokens are
valid. Requires Bison ≥ 3.6.

```c
%union {
    int integer;     // NUMBER, CHARACTER (char code)
    double floating; // FLOAT_NUMBER
    char *text;      // IDENTIFIER, STRING
    AstType type;    // scalar_type  (TYPE_INT, TYPE_FLOAT, ...)
    Ast *node;       // statements, expressions, lists
    Ast *root;       // only for `program`
}
```
`%union` becomes the C type `YYSTYPE`; `yylval` and every stack slot are of this type.

```c
%token <integer> NUMBER
%token <integer> CHARACTER
%token <floating> FLOAT_NUMBER
%token <text> IDENTIFIER STRING
%token ADAD HARF JUMLA ISHARIYA MUNTAQI FEHRIST KHALI SACH JHOOT   // type keywords + bool literals
%token AGAR WARNA JABTAK DIKHAO WAPIS KARDO                       // statement keywords
%token LE GE EQ NE AND OR INVALID                                 // multi-char operators + error token
%type <root> program
%type <node> statement_list statement block optional_else expression
%type <node> expression_list argument_list parameter_list parameter
%type <type> scalar_type
```

```c
%destructor { free($$); } <text>
%destructor { ast_free($$); } <node>
```
When Bison **discards** symbols (it aborts on a syntax error and pops the stack, or throws away
the lookahead), it calls these so we **don't leak** identifier/string text and half-built AST
subtrees. Values used by a successful reduction are *not* destroyed — ownership moved into the AST.
`<integer>`, `<floating>`, `<type>` need no destructor: they are plain values, not heap memory.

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
- `%precedence` (not `%right`) because prefix operators never need associativity.

**Rules — program and statements:**
```yacc
program:
    statement_list { program_root = $1; $$ = $1; }
;
statement_list:
    %empty { $$ = NULL; }                              // empty program is valid
  | statement_list statement { $$ = ast_append($1, $2); }   // LEFT recursion
;
statement:
    scalar_type IDENTIFIER '=' expression KARDO           { $$ = ast_typed_binding($1, $2, $4); }
  | scalar_type IDENTIFIER '(' parameter_list ')' block   { $$ = ast_function($1, $2, $4, $6); }
  | IDENTIFIER '=' expression KARDO                       { $$ = ast_binding(AST_ASSIGN, $1, $3); }
  | FEHRIST IDENTIFIER '[' NUMBER ']' KARDO               { $$ = ast_array_decl($2, $4, NULL); }
  | FEHRIST IDENTIFIER '[' NUMBER ']' '=' '{' expression_list '}' KARDO { $$ = ast_array_decl($2, $4, $8); }
  | IDENTIFIER '[' expression ']' '=' expression KARDO    { $$ = ast_array_assign($1, $3, $6); }
  | IDENTIFIER '(' argument_list ')' KARDO                { $$ = ast_call($1, $3); }
  | DIKHAO '(' expression_list ')' KARDO                  { $$ = ast_expression_statement(AST_PRINT_EXPR, $3); }
  | AGAR '(' expression ')' block optional_else           { $$ = ast_if($3, $5, $6); }
  | JABTAK '(' expression ')' block                       { $$ = ast_while($3, $5); }
  | WAPIS expression KARDO                                { $$ = ast_expression_statement(AST_RETURN, $2); }
  | WAPIS KARDO                                           { $$ = ast_expression_statement(AST_RETURN, NULL); }
;
```
What each line means:
- **Typed declaration**: `scalar_type` is any of the six type keywords; the action passes its
  `AstType` (`$1`) to `ast_typed_binding`, which makes an `AST_DECL` node.
- **Function definition**: same start as a declaration; `(` instead of `=` decides. The body is a
  `block` (so **no `kardo`** after the closing `}`). Nothing in the grammar stops a function from
  appearing inside an `agar` block — the semantic checker rejects that
  (`functions are only allowed at top level f`).
- **Array declaration**: the size must be a **`NUMBER` literal** (`fehrist v[n]` → `syntax error,
  unexpected IDENTIFIER, expecting NUMBER`). Two forms: without initialiser (`values` = NULL → all
  zeros) or with `= { list }`. An empty `{}` is a syntax error (`expression_list` is non-empty).
- **Array element assignment** and **call statement** both start with `IDENTIFIER`; the next token
  (`[` or `(`) decides.
- **`dikhao`**: takes an `expression_list`, so it prints one or more values:
  `dikhao("Factorial ye ha", factorial) kardo` prints `Factorial ye ha 120` (values separated by
  a space, one newline at the end, like Python's `print`). The values stay chained through `->next`
  in the one `AST_PRINT_EXPR` node. There used to be a separate `DIKHAO '(' STRING ')'` rule; now
  `STRING` is an ordinary expression, so one rule prints every type. (`ast_print_string` /
  `AST_PRINT_STRING` still exist in `ast.c` but the parser never creates them any more — dead code.)
- **`wapis`** has two forms; `WAPIS KARDO` passes `NULL` as the expression (used by `khali`
  functions; at top level the semantic checker rejects it: `wapis needs a return value`).

**Rules — types, lists, blocks:**
```yacc
scalar_type:
    ADAD { $$ = TYPE_INT; }
  | HARF { $$ = TYPE_CHAR; }
  | JUMLA { $$ = TYPE_STRING; }
  | ISHARIYA { $$ = TYPE_FLOAT; }
  | MUNTAQI { $$ = TYPE_BOOL; }
  | KHALI { $$ = TYPE_VOID; }
;
expression_list:
    expression { $$ = $1; }                                 // one or more, comma-separated
  | expression_list ',' expression { $$ = ast_append($1, $3); }
;
argument_list:
    %empty { $$ = NULL; }                                   // f()
  | expression_list { $$ = $1; }                            // f(a, b)
;
parameter_list:
    %empty { $$ = NULL; }
  | parameter { $$ = $1; }
  | parameter_list ',' parameter { $$ = ast_append($1, $3); }
;
parameter:
    scalar_type IDENTIFIER { $$ = ast_param($1, $2); }
;
block:
    '{' statement_list '}' { $$ = $2; }               // block = just its statement list
;
optional_else:
    %empty { $$ = NULL; }
  | WARNA block { $$ = $2; }
;
```
- **Lists reuse `next`**: arguments, parameters and array initialisers are linked with
  `ast_append`, exactly like statements. No special list type is needed.
- **Grammar quirk (examiner trap):** `parameter_list` can be `%empty` *and* can be followed by
  `',' parameter`, so `adad f(, adad x) { … }` is **accepted** (verified — it runs and prints `4` for
  `f(4)`). The clean version is `parameter_list: %empty | parameters ;  parameters: parameter |
  parameters ',' parameter ;` — exactly how `argument_list`/`expression_list` are written.
- `KHALI` is a `scalar_type` so that `khali f() {…}` parses with the same rule as other functions.
  The price: `khali x = 0 kardo` and `adad f(khali x)` also parse; the semantic checker rejects them.

**Rules — expressions:**
```yacc
expression:
    NUMBER                          { $$ = ast_integer($1); }
  | FLOAT_NUMBER                    { $$ = ast_float($1); }
  | CHARACTER                       { $$ = ast_char($1); }
  | STRING                          { $$ = ast_string($1); }
  | SACH                            { $$ = ast_bool(1); }
  | JHOOT                           { $$ = ast_bool(0); }
  | IDENTIFIER                      { $$ = ast_variable($1); }
  | IDENTIFIER '[' expression ']'   { $$ = ast_index($1, $3); }
  | IDENTIFIER '(' argument_list ')' { $$ = ast_call($1, $3); }
  | '(' expression ')'              { $$ = $2; }           // parentheses vanish in the AST
  | expression '+' expression       { $$ = ast_binary(OP_ADD, $1, $3); }
  | expression '-' expression       { $$ = ast_binary(OP_SUB, $1, $3); }
  | expression '*' expression       { $$ = ast_binary(OP_MUL, $1, $3); }
  | expression '/' expression       { $$ = ast_binary(OP_DIV, $1, $3); }
  | expression '%' expression       { $$ = ast_binary(OP_MOD, $1, $3); }
  | expression '<' expression       { $$ = ast_binary(OP_LT, $1, $3); }
  | expression LE expression        { $$ = ast_binary(OP_LE, $1, $3); }
  | expression '>' expression       { $$ = ast_binary(OP_GT, $1, $3); }
  | expression GE expression        { $$ = ast_binary(OP_GE, $1, $3); }
  | expression EQ expression        { $$ = ast_binary(OP_EQ, $1, $3); }
  | expression NE expression        { $$ = ast_binary(OP_NE, $1, $3); }
  | expression AND expression       { $$ = ast_binary(OP_AND, $1, $3); }
  | expression OR expression        { $$ = ast_binary(OP_OR, $1, $3); }
  | '-' expression %prec UMINUS     { $$ = ast_unary(OP_NEG, $2); }
  | '!' expression                  { $$ = ast_unary(OP_NOT, $2); }
;
```
- The same call constructor `ast_call` is used for a call **expression** and a call **statement**.
- **Index counting trick for the exam: count every symbol on the right-hand side, tokens included.**

| Rule | Counting | Action |
| --- | --- | --- |
| declaration | `scalar_type(1) IDENTIFIER(2) '='(3) expression(4) KARDO(5)` | `ast_typed_binding($1, $2, $4)` |
| function | `scalar_type(1) IDENTIFIER(2) '('(3) parameter_list(4) ')'(5) block(6)` | `ast_function($1, $2, $4, $6)` |
| array decl + init | `FEHRIST(1) IDENTIFIER(2) '['(3) NUMBER(4) ']'(5) '='(6) '{'(7) expression_list(8) '}'(9) KARDO(10)` | `ast_array_decl($2, $4, $8)` |
| array assign | `IDENTIFIER(1) '['(2) expression(3) ']'(4) '='(5) expression(6) KARDO(7)` | `ast_array_assign($1, $3, $6)` |
| if | `AGAR(1) '('(2) expression(3) ')'(4) block(5) optional_else(6)` | `ast_if($3, $5, $6)` |
| index | `IDENTIFIER(1) '['(2) expression(3) ']'(4)` | `ast_index($1, $3)` |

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

### B4. Worked example 1 — tokens and parse of a declaration

Source: `adad x = 2 + 3 * 4 kardo`

Tokens: `ADAD  IDENTIFIER("x")  '='  NUMBER(2)  '+'  NUMBER(3)  '*'  NUMBER(4)  KARDO`

Parse (stack ← lookahead → action):
```
[]                       ADAD      reduce statement_list → %empty        ($$ = NULL)
[SL]                     ADAD      shift
[SL ADAD]                IDENT     reduce scalar_type → ADAD              ($$ = TYPE_INT)
[SL T]                   IDENT     shift
[SL T ID]                '='       shift            (a '(' here would mean "function definition")
[SL T ID =]              NUMBER 2  shift, reduce expression → NUMBER     ($$ = ast_integer(2))
[SL T ID = E]            '+'       shift
[SL T ID = E +]          NUMBER 3  shift, reduce → E
[SL T ID = E + E]        '*'       CONFLICT: reduce E+E or shift '*'?
                                   rule prec '+'  <  token prec '*'  → SHIFT
[SL T ID = E + E *]      NUMBER 4  shift, reduce → E
[SL T ID = E + E * E]    KARDO     KARDO has no precedence → reduce E*E → E (ast_binary(OP_MUL))
[SL T ID = E + E]        KARDO     reduce E+E → E (ast_binary(OP_ADD))
[SL T ID = E]            KARDO     shift
[SL T ID = E KARDO]      $end      reduce statement → ast_typed_binding(TYPE_INT, "x", tree)
[SL S]                   $end      reduce statement_list → statement_list statement (ast_append)
[SL]                     $end      reduce program → statement_list; accept
```
Resulting AST:
```
AST_DECL "x"  (binding.type = TYPE_INT)
   └── AST_BINARY OP_ADD
          ├── AST_INT 2
          └── AST_BINARY OP_MUL
                 ├── AST_INT 3
                 └── AST_INT 4
```
`10 - 4 - 3`: at `E - E` with lookahead `-`: same precedence, `%left` → **reduce** → `(10-4)-3 = 3`.
`-2 * 3`: rule `'-' E %prec UMINUS` has higher precedence than `*` → reduce first → `(-2)*3`.
`!a == b` → `(!a) == b`. `a || b && c` → `a || (b && c)`.

### B5. Worked example 2 — a function definition and a call

Source:
```text
adad jama(adad a, adad b) {
    wapis a + b kardo
}
dikhao(jama(2, 3)) kardo
```
- `ADAD` → `scalar_type`; `IDENTIFIER jama`; lookahead `(` → shift (function rule, not declaration).
- After `(`: lookahead `ADAD` → shift into `parameter` (`scalar_type IDENTIFIER` → `ast_param(TYPE_INT,"a")`),
  reduce `parameter_list → parameter`; `,` → shift; second parameter; `parameter_list → parameter_list ',' parameter`
  (`ast_append` links `a → b`).
- `)` then `{`: inside the block a fresh `statement_list` (empty, then the `wapis` statement).
- `}` → reduce `block`; reduce `statement` → `ast_function(TYPE_INT, "jama", params a→b, body)`.
- `dikhao ( jama (`: inside an expression `IDENTIFIER` followed by `(` → call; `2` `,` `3` →
  `expression_list` → `argument_list`; `)` → reduce `ast_call("jama", 2→3)`.

AST:
```
AST_FUNCTION "jama" return_type=TYPE_INT
   ├── params: AST_PARAM "a" (TYPE_INT) → AST_PARAM "b" (TYPE_INT)
   └── body:   AST_RETURN → AST_BINARY OP_ADD (AST_VAR a, AST_VAR b)
   next ↓
AST_PRINT_EXPR → AST_CALL "jama" args: AST_INT 2 → AST_INT 3
```

### B6. `src/main.c`

The file now starts with a one-line comment; then:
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
    if (result == 0 && semantic_check(*program) != 0) {   // Part 2's checker (+ fills node->type)
        ast_free(*program);
        *program = NULL;
        return 1;
    }
    return result;
}
```
**Shared by all three modes** — that's why the semantic and type rules are identical in interpreter
and compiler. It also matters more now: both back ends *depend on* the `node->type` values that
`semantic_check` writes, so neither back end may ever run on an unchecked tree.
On parse failure we don't free: `parse_program` already cleaned up and set `*program = NULL`.

```c
static int run_interpreter(const char *path) {
    Ast *program = NULL;
    int result = load_program(path, &program);
    if (result != 0) return result;
    result = interpret(program);       // returns top-level wapis value, or 1 on runtime error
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
    Ast *program = NULL;
    FILE *temporary;
    pid_t child;
    int descriptor;
    int status;
    int result = load_program(input_path, &program);
    if (result != 0) return result;

    descriptor = mkstemp(temporary_path);   // creates+opens a unique file atomically, returns fd
    if (descriptor < 0) { perror("could not create temporary LLVM IR file"); ast_free(program); return 2; }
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
(Verified: running `./bin/roman-urdu` with no arguments prints the usage and exits 2.)

### B7. `Makefile`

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

bin/roman-urdu: build/parser.tab.c build/lexer.yy.c src/main.c src/ast.c src/semantic.c src/codegen.c include/ast.h include/codegen.h include/frontend.h include/semantic.h | bin
	$(CC) $(CFLAGS) $(CPPFLAGS) -Ibuild -o $@ build/parser.tab.c build/lexer.yy.c src/main.c src/ast.c src/semantic.c src/codegen.c

test: all
	sh tests/run_tests.sh

demo: all
	bin/roman-urdu interpret examples/demo.ru
	bin/roman-urdu build examples/demo.ru build/demo
	build/demo

clean:
	rm -rf bin build
```
- **Build order:** `parser.y` → bison → `parser.tab.c/.h`; `lexer.l` (+ `parser.tab.h`) → flex →
  `lexer.yy.c`; then one `cc` command compiles and links all six C files.
- **Bison must run before Flex** because the lexer includes `parser.tab.h` (token numbers and the
  `%union`, which now includes `double floating` and `AstType type`).
- `parser.tab.c` depends on `include/ast.h` because of `%code requires { #include "ast.h" }`.
- `| build` = **order-only prerequisite**: the directory must exist, but its timestamp changing
  doesn't force a rebuild.
- `-Ibuild` lets the compiler find the generated `parser.tab.h`.
- Tab characters (not spaces) must start recipe lines.
- The Makefile did **not** change for the new features — no new source files were added.

---

## C. "Write the missing line" drills

Cover the answer, write the line, then open it. The examiner will most likely delete one of these.

**Lexer**

1. `%option ________________________________________` (first line)
   <details><summary>answer</summary>

   `%option noyywrap yylineno nodefault nounput noinput never-interactive`
   </details>

2. In `copy_text`, the line after `malloc`'s check and the line that ends the string:
   <details><summary>answer</summary>

   `memcpy(copy, text, length);` and `copy[length] = '\0';`
   </details>

3. The `for` header in `decode_string`:
   <details><summary>answer</summary>

   `for (source = 1; source + 1 < length; ++source) {` — starts at 1 to skip the opening quote,
   stops before the last char (closing quote).
   </details>

4. The escape branch inside the loop (the `if` header and 3 lines after `++source;`):
   <details><summary>answer</summary>

   ```c
   if (text[source] == '\\' && source + 1 < length - 1) {
       ++source;
       if (text[source] == 'n') result[target++] = '\n';
       else if (text[source] == 't') result[target++] = '\t';
       else result[target++] = text[source];
   } else result[target++] = text[source];
   ```
   </details>

5. In `parse_integer`, the `strtol` line and the validity check:
   <details><summary>answer</summary>

   ```c
   errno = 0;
   parsed = strtol(text, &end, 10);
   if (errno == ERANGE || parsed > INT_MAX || end == text || *end != '\0') return 0;
   *value = (int)parsed;
   return 1;
   ```
   </details>

6. Rules for whitespace / newline / both comments:
   <details><summary>answer</summary>

   ```lex
   [ \t\r]+                 ;
   \n                       ;
   "//"[^\n]*               ;
   "#"[^\n]*                ;
   ```
   </details>

7. The 9 type/literal keyword rules, in order:
   <details><summary>answer</summary>

   ```lex
   "adad"                   return ADAD;
   "harf"                   return HARF;
   "jumla"                  return JUMLA;
   "ishariya"               return ISHARIYA;
   "muntaqi"                return MUNTAQI;
   "fehrist"                return FEHRIST;
   "khali"                  return KHALI;
   "sach"                   return SACH;
   "jhoot"                  return JHOOT;
   ```
   </details>

8. Rule for `bara barabar` and for `chota hay`:
   <details><summary>answer</summary>

   `"bara"[ \t]+"barabar"   return GE;` and `"chota"[ \t]+"hay"      return '<';`
   </details>

9. The FLOAT_NUMBER rule (pattern + whole action):
   <details><summary>answer</summary>

   ```lex
   [0-9]+\.[0-9]+           {
                                errno = 0;
                                yylval.floating = strtod(yytext, NULL);
                                if (errno == ERANGE || !isfinite(yylval.floating)) {
                                    fprintf(stderr, "line %d: floating literal is out of range: %s\n", yylineno, yytext);
                                    return INVALID;
                                }
                                return FLOAT_NUMBER;
                            }
   ```
   </details>

10. The NUMBER rule (whole action):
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

11. The CHARACTER rule (pattern + action):
    <details><summary>answer</summary>

    ```lex
    \'([^\'\\]|\\[nt\'\\])\' {
                                 yylval.integer = yytext[1] == '\\'
                                     ? (yytext[2] == 'n' ? '\n' : yytext[2] == 't' ? '\t' : yytext[2])
                                     : (unsigned char)yytext[1];
                                 return CHARACTER;
                             }
    ```
    </details>

12. STRING rule and IDENTIFIER rule:
    <details><summary>answer</summary>

    ```lex
    \"([^\"\\]|\\.)*\"       { yylval.text = decode_string(yytext, (size_t)yyleng); return STRING; }
    [A-Za-z_][A-Za-z0-9_]*  { yylval.text = copy_text(yytext, (size_t)yyleng); return IDENTIFIER; }
    ```
    </details>

13. Single-char operator rule and the catch-all rule:
    <details><summary>answer</summary>

    ```lex
    [(){}\[\],=+*/%<>!-]    return yytext[0];
    .                        { fprintf(stderr, "line %d: unexpected character '%s'\n", yylineno, yytext); return yytext[0]; }
    ```
    </details>

**Parser**

14. `%union` body. <details><summary>answer</summary>

    `int integer; double floating; char *text; AstType type; Ast *node; Ast *root;`
    </details>

15. Token and type declarations (10 lines).
    <details><summary>answer</summary>

    ```yacc
    %token <integer> NUMBER
    %token <integer> CHARACTER
    %token <floating> FLOAT_NUMBER
    %token <text> IDENTIFIER STRING
    %token ADAD HARF JUMLA ISHARIYA MUNTAQI FEHRIST KHALI SACH JHOOT
    %token AGAR WARNA JABTAK DIKHAO WAPIS KARDO
    %token LE GE EQ NE AND OR INVALID
    %type <root> program
    %type <node> statement_list statement block optional_else expression
    %type <node> expression_list argument_list parameter_list parameter
    %type <type> scalar_type
    ```
    </details>

16. Both `%destructor` lines. <details><summary>answer</summary>

    `%destructor { free($$); } <text>` and `%destructor { ast_free($$); } <node>`
    </details>

17. The whole precedence block, in order. <details><summary>answer</summary>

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

18. The `program` rule action. → `{ program_root = $1; $$ = $1; }`

19. The recursive `statement_list` alternative. → `| statement_list statement { $$ = ast_append($1, $2); }`

20. Typed declaration statement. → `scalar_type IDENTIFIER '=' expression KARDO { $$ = ast_typed_binding($1, $2, $4); }`

21. Function definition statement. → `| scalar_type IDENTIFIER '(' parameter_list ')' block { $$ = ast_function($1, $2, $4, $6); }`

22. Assignment statement. → `| IDENTIFIER '=' expression KARDO { $$ = ast_binding(AST_ASSIGN, $1, $3); }`

23. Both array declaration statements.
    <details><summary>answer</summary>

    ```yacc
    | FEHRIST IDENTIFIER '[' NUMBER ']' KARDO { $$ = ast_array_decl($2, $4, NULL); }
    | FEHRIST IDENTIFIER '[' NUMBER ']' '=' '{' expression_list '}' KARDO { $$ = ast_array_decl($2, $4, $8); }
    ```
    </details>

24. Array element assignment and call statement.
    <details><summary>answer</summary>

    ```yacc
    | IDENTIFIER '[' expression ']' '=' expression KARDO { $$ = ast_array_assign($1, $3, $6); }
    | IDENTIFIER '(' argument_list ')' KARDO { $$ = ast_call($1, $3); }
    ```
    </details>

25. `dikhao`, `agar` and `jabtak` statements.
    <details><summary>answer</summary>

    ```yacc
    | DIKHAO '(' expression_list ')' KARDO { $$ = ast_expression_statement(AST_PRINT_EXPR, $3); }
    | AGAR '(' expression ')' block optional_else { $$ = ast_if($3, $5, $6); }
    | JABTAK '(' expression ')' block { $$ = ast_while($3, $5); }
    ```
    </details>

26. Both `wapis` statements.
    <details><summary>answer</summary>

    ```yacc
    | WAPIS expression KARDO { $$ = ast_expression_statement(AST_RETURN, $2); }
    | WAPIS KARDO { $$ = ast_expression_statement(AST_RETURN, NULL); }
    ```
    </details>

27. The whole `scalar_type` rule.
    <details><summary>answer</summary>

    ```yacc
    scalar_type:
        ADAD { $$ = TYPE_INT; }
      | HARF { $$ = TYPE_CHAR; }
      | JUMLA { $$ = TYPE_STRING; }
      | ISHARIYA { $$ = TYPE_FLOAT; }
      | MUNTAQI { $$ = TYPE_BOOL; }
      | KHALI { $$ = TYPE_VOID; }
    ;
    ```
    </details>

28. `expression_list`, `argument_list`, `parameter_list`, `parameter` (all four).
    <details><summary>answer</summary>

    ```yacc
    expression_list:
        expression { $$ = $1; }
      | expression_list ',' expression { $$ = ast_append($1, $3); }
    ;
    argument_list:
        %empty { $$ = NULL; }
      | expression_list { $$ = $1; }
    ;
    parameter_list:
        %empty { $$ = NULL; }
      | parameter { $$ = $1; }
      | parameter_list ',' parameter { $$ = ast_append($1, $3); }
    ;
    parameter:
        scalar_type IDENTIFIER { $$ = ast_param($1, $2); }
    ;
    ```
    </details>

29. `block` and `optional_else` rules (full).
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

30. The six literal/leaf expression alternatives.
    <details><summary>answer</summary>

    ```yacc
        NUMBER { $$ = ast_integer($1); }
      | FLOAT_NUMBER { $$ = ast_float($1); }
      | CHARACTER { $$ = ast_char($1); }
      | STRING { $$ = ast_string($1); }
      | SACH { $$ = ast_bool(1); }
      | JHOOT { $$ = ast_bool(0); }
    ```
    </details>

31. Variable, array-index and call expressions.
    <details><summary>answer</summary>

    ```yacc
      | IDENTIFIER { $$ = ast_variable($1); }
      | IDENTIFIER '[' expression ']' { $$ = ast_index($1, $3); }
      | IDENTIFIER '(' argument_list ')' { $$ = ast_call($1, $3); }
    ```
    </details>

32. Unary minus rule. → `| '-' expression %prec UMINUS { $$ = ast_unary(OP_NEG, $2); }`

33. Any binary rule, e.g. `>=`: → `| expression GE expression { $$ = ast_binary(OP_GE, $1, $3); }`

34. `yyerror` body. → `fprintf(stderr, "line %d: %s\n", yylineno, message);`

35. `parse_program` body (whole function — practise writing it from memory; it's short).

**main.c**

36. `load_program`'s semantic-check `if`.
    <details><summary>answer</summary>

    ```c
    if (result == 0 && semantic_check(*program) != 0) {
        ast_free(*program);
        *program = NULL;
        return 1;
    }
    ```
    </details>

37. The `execlp` call. → `execlp("clang", "clang", "-Wno-override-module", "-x", "ir", temporary_path, "-o", output_path, (char *)NULL);`

38. The `waitpid` retry loop.
    <details><summary>answer</summary>

    ```c
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR);
    ```
    </details>

39. Temp path + creation. → `char temporary_path[] = "/tmp/roman-urdu-XXXXXX";` … `descriptor = mkstemp(temporary_path);` … `temporary = fdopen(descriptor, "w");`

40. The `compile` branch in `main`. → `if ((argc == 3 || argc == 4) && strcmp(argv[1], "compile") == 0) return run_compiler(argv[2], argc == 4 ? argv[3] : NULL);`

**Makefile**

41. Bison and flex recipes. → `bison -Wall -d -o build/parser.tab.c src/parser.y` / `flex -o $@ src/lexer.l`

### "What breaks if this line is removed?"

| Removed / changed | Effect |
| --- | --- |
| `"sach" return SACH;` | `sach` becomes an IDENTIFIER → `semantic error: variable used before declaration sach` |
| Move the identifier rule above the keywords | every keyword becomes IDENTIFIER → syntax errors everywhere; Flex warns "rule cannot be matched" |
| `[0-9]+\.[0-9]+` rule | `3.75` → `NUMBER 3` then `.` → `unexpected character '.'` |
| `errno = 0;` in the float rule | a stale `ERANGE` from an earlier call could wrongly reject a valid float |
| `(unsigned char)` cast in char rule | bytes ≥ 128 become negative codes (harmless for ASCII programs) |
| `\[\],` from the char class | `[`, `]`, `,` hit the `.` rule → arrays, multi-argument calls and initialisers stop working |
| `%token <floating> FLOAT_NUMBER` type tag | Bison error: `$1` of `ast_float($1)` has no declared type |
| `%type <type> scalar_type` | Bison error: `$$` of `scalar_type` has no declared type |
| `%code requires { #include "ast.h" }` | `lexer.yy.c` fails: unknown type `Ast`/`AstType` in `YYSTYPE` |
| `<root>` → `<node>` for `program` | finished tree freed by Bison's destructor → use-after-free in `main` |
| `WAPIS KARDO` rule | `wapis kardo` in a `khali` function → syntax error |
| `| parameter { $$ = $1; }` | single-parameter functions only parse as `f(, adad x)`; `f(adad x)` → syntax error |
| `program_root = $1;` | `parse_program` returns an empty (NULL) program → nothing runs |

---

## D. Viva questions with answers (rapid fire)

**Lexer**
1. *Token vs lexeme?* — Lexeme is the matched text (`jabtak`), token is its category (`JABTAK`).
2. *How does Flex decide between keyword and identifier for `agar`?* — Same length match → rule listed first wins; keywords are above the identifier rule.
3. *What if you moved the identifier rule above the keywords?* — Every keyword would be returned as `IDENTIFIER`; syntax errors on every program. Flex would warn "rule cannot be matched".
4. *Why does `bara hay` become `>` but `bara` alone an identifier?* — Longest match: 8 chars vs 4.
5. *Can I write `bara` and `hay` on two lines?* — No, only `[ \t]+` is allowed between them.
6. *Can a variable be called `hay` or `chota`?* — Yes. But not `sach`, `jhoot`, `khali`, `harf` … — those are now reserved.
7. *What does `yylval` do?* — Global through which the lexer passes the token's value (int, double or string) to the parser.
8. *Why copy `yytext`?* — Flex reuses the buffer for the next token.
9. *Where is the line number from?* — `%option yylineno`.
10. *Why handle `\r`?* — Windows CRLF line endings.
11. *How are negative numbers lexed?* — They aren't; `-5` is unary minus applied to 5. Same for `-2.5`.
12. *Why can't I write -2147483648?* — `2147483648 > INT_MAX`, rejected before the minus is applied. Workaround: `0 - 2147483647 - 1`.
13. *How does the lexer tell `3` from `3.75`?* — Longest match: the float rule matches 4 chars, the int rule only 1.
14. *Is `5.` a float?* — No. The float rule needs digits after the dot: `5.` → `NUMBER 5` + `unexpected character '.'`.
15. *Is `1.5e3` supported?* — No exponent: it becomes `FLOAT 1.5` + `IDENTIFIER e3` → syntax error.
16. *Why `errno = 0` before `strtod`/`strtol`?* — They only set `errno` on error; without clearing it an old value could be misread.
17. *Why `isfinite`?* — `strtod` returns `HUGE_VAL` (infinity) for huge literals; we reject non-finite values.
18. *How is a `harf` literal stored?* — As its character code in `yylval.integer` (e.g. `'A'` = 65), returned as token `CHARACTER`.
19. *Which escapes does a char literal accept?* — `\n`, `\t`, `\'`, `\\`. A string literal accepts any backslash escape (`\n`, `\t`, anything else → the char itself).
20. *What happens with `'ab'`?* — No match for the char rule; the lone `'` hits the `.` rule → `unexpected character '''` → `syntax error, unexpected invalid token`.
21. *What is `INVALID`?* — A token used in no rule, returned for out-of-range literals so a syntax error follows the explanatory message.
22. *What does Flex generate internally?* — A DFA (regex → NFA → DFA, minimised) as transition tables + `yylex()`.
23. *Why `nodefault`?* — Without it, unmatched input is echoed silently. With it Flex verifies the rules cover all input.
24. *Why are `sach`/`jhoot` tokens and not identifiers?* — So they are literals with a fixed value; the parser turns them into `ast_bool(1)` / `ast_bool(0)` directly.

**Parser**
25. *What kind of parser does Bison generate?* — LALR(1), bottom-up, table-driven shift-reduce. 125 states, 0 conflicts.
26. *Show shift/reduce for `2+3*4`.* — See B4.
27. *How does the parser know `adad x` is a variable and not a function?* — One token of lookahead: `=` vs `(` after the identifier.
28. *How does it know `x[0] = 5` from `x = 5` from `x(5)`?* — The token after `x`: `[`, `=` or `(`.
29. *Does the parser check types?* — No. `jumla s = 42 kardo` parses; the semantic checker rejects it. The grammar only knows the *shape*.
30. *Why is `khali` a `scalar_type` if it is not a variable type?* — So function definitions use one rule for all return types. Side effect: `khali x = 0` parses and must be rejected by the semantic checker (`khali cannot be a variable type`).
31. *Why must the array size be a `NUMBER` and not an expression?* — Arrays are fixed-size: codegen needs the size at compile time (`[N x i32]`), and an expression could be negative or not known statically.
32. *Is `fehrist v[2] = {} kardo` valid?* — No: `expression_list` needs at least one expression → `syntax error, unexpected '}'`.
33. *Is there any grammar bug?* — `parameter_list` can be empty and then followed by `, parameter`, so `adad f(, adad x)` is accepted. Fix: split into `parameter_list: %empty | parameters` and `parameters: parameter | parameters ',' parameter`.
34. *How are argument and parameter lists stored?* — As linked lists through the same `next` pointer used for statements (`ast_append`).
35. *What if the precedence block is deleted?* — `%prec UMINUS` refers to an undeclared token (Bison error). Keeping only `%precedence UMINUS`: many shift/reduce conflicts, resolved by shifting → equal precedence, right-associative: `2*3+4 = 14`, `10-4-3 = 9`.
36. *What if `%left '+' '-'` and `%left '*' '/' '%'` are swapped?* — `2+3*4 = 20`.
37. *What if `%left` becomes `%right` for `-`?* — `10-4-3 = 9`.
38. *What if `%nonassoc` for comparisons?* — `a < b < c` becomes a syntax error.
39. *Why left recursion in `statement_list`?* — Constant stack space in an LR parser.
40. *What does `$4` mean in `ast_function($1, $2, $4, $6)`?* — The 4th RHS symbol, `parameter_list` (count tokens too: `(` is `$3`).
41. *What is `%union` turned into?* — `typedef union YYSTYPE {...} YYSTYPE;` in `parser.tab.h`.
42. *Why `%code requires`?* — `parser.tab.h` itself must include `ast.h` before `YYSTYPE` (which uses `Ast *` and `AstType`), because the lexer includes that header.
43. *What do `%destructor`s do?* — Free discarded values on a syntax error. Why none for `<type>`/`<floating>`? Plain values, no heap memory.
44. *Why is `program` typed `<root>`?* — Bison destroys the start symbol after a successful parse; a type without a destructor keeps our tree alive.
45. *Is there error recovery?* — No `error` token → stop at the first syntax error.
46. *Why does a missing `kardo` on line 1 report line 2?* — The error is detected only when the next token (`dikhao`, on line 2) is read.
47. *Can a function be defined inside an `agar`?* — It parses (a function is a `statement`), but the semantic checker rejects it: `functions are only allowed at top level f`.
48. *Why is `dikhao(STRING)` no longer a separate rule?* — Strings became normal expressions (`jumla` values), so `dikhao(expression)` covers them.
49. *How would you add `else if`?* — `optional_else: ... | WARNA AGAR '(' expression ')' block optional_else { $$ = ast_if($4, $6, $7); }`.
50. *How would you add a `for` loop?* — New keyword token, rule desugared into `assign; while(cond){ body; step }` with existing AST nodes.
51. *Empty file?* — Valid: `statement_list → %empty`, program is NULL, interpreter returns 0, IR main is `ret i32 0`.

**Driver / build**
52. *Walk me through `./bin/roman-urdu build demo.ru demo`.* — `main` → `build_executable` → `load_program` (fopen → `parse_program` → `semantic_check`) → `mkstemp` → `emit_llvm_ir` → `fork` → child `execlp clang -x ir tmp -o demo` → parent `waitpid` → `unlink` → return clang's status.
53. *Why must `semantic_check` run before both back ends now?* — It fills `node->type`; the interpreter and codegen use it to choose int vs float operations and print formats.
54. *Why fork/exec and not `system()`?* — No shell, no quoting/injection issues, proper status.
55. *Why `_exit(127)`?* — Don't flush duplicated stdio buffers; 127 = command not found.
56. *Why `char temporary_path[]` and not `char *`?* — `mkstemp` modifies the string; a literal is read-only.
57. *Where does the exit code come from in interpret mode?* — `interpret()` → `run_interpreter` → `main`'s return.
58. *Why does `compile` accept 3 or 4 args?* — Output file optional; default stdout.
59. *Why does `fclose` failure set result = 1?* — Buffered data is flushed on close; a full disk shows up there.
60. *Why does the lexer depend on `parser.tab.h` in the Makefile?* — It includes it; a token change must rebuild the lexer.
61. *What does `?=` mean? What is an order-only prerequisite?* — Assign only if unset. After `|`: must exist, but its timestamp doesn't trigger rebuilds.
62. *Why `_POSIX_C_SOURCE`?* — `-std=c11` hides POSIX declarations like `mkstemp`, `fdopen`, `fork`.

---

## E. Live-coding tasks to rehearse (the examiner may ask you to change the language)

1. **Add keyword `chapo` as a synonym for `dikhao`.** Lexer only: `"chapo" return DIKHAO;` (above the identifier rule).
2. **Make `;` an alternative to `kardo`.** Lexer: `";" return KARDO;` (before the `.` rule).
3. **Add `ya` / `aur` as synonyms for `||` / `&&`.** `"ya" return OR;` `"aur" return AND;`.
4. **Allow `adad x kardo` (declaration without value).** Parser:
   `| scalar_type IDENTIFIER KARDO { $$ = ast_typed_binding($1, $2, ast_integer(0)); }` — but a
   `jumla`/`ishariya` default of integer 0 fails type checking; the clean version builds a default
   literal per type (`$1 == TYPE_FLOAT ? ast_float(0.0) : …`).
5. **Fix the leading-comma bug in `parameter_list`.** Add `%type <node> parameters` and
   ```yacc
   parameter_list: %empty { $$ = NULL; } | parameters { $$ = $1; } ;
   parameters: parameter { $$ = $1; } | parameters ',' parameter { $$ = ast_append($1, $3); } ;
   ```
   Verified on a copy: `adad f(, adad x)` then gives `syntax error, unexpected ',', expecting ')'`
   and all tests still pass.
6. **Allow floats like `5.` or `.5`.** Change the pattern to `[0-9]+\.[0-9]*|\.[0-9]+` (keep the action).
   Verified on a copy: `5. + .5` prints `5.5`, all tests pass.
7. **Add exponent floats `1.5e3`.** Pattern `[0-9]+\.[0-9]+([eE][+-]?[0-9]+)?` — `strtod` already understands exponents.
8. **Add `+=`.** Lexer `"+=" return PLUS_ASSIGN;`, `%token PLUS_ASSIGN`, rule
   `| IDENTIFIER PLUS_ASSIGN expression KARDO { $$ = ast_binding(AST_ASSIGN, $1, ast_binary(OP_ADD, ast_variable(copy_name($1)), $3)); }`
   where `copy_name` is a small `malloc(strlen+1)` + `strcpy` helper in the parser prologue (two
   nodes each `free()` their own name — sharing one pointer would be a double free; don't use
   `strdup`, it isn't declared under `-std=c11` without `_POSIX_C_SOURCE`).
9. **Report the column number too.** Keep a `column` variable updated in a `YY_USER_ACTION` macro.

Practise by actually editing and running `make test` in WSL (`wsl -d pdc`), then
`git checkout -- src` to undo.
