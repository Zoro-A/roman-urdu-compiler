%option noyywrap yylineno nodefault nounput noinput never-interactive

%{
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "parser.tab.h"

static char *copy_text(const char *text, size_t length) {
    char *copy = malloc(length + 1);
    if (!copy) { fputs("fatal: out of memory\n", stderr); exit(2); }
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

static char *decode_string(const char *text, size_t length) {
    char *result = malloc(length);
    size_t source;
    size_t target = 0;
    if (!result) { fputs("fatal: out of memory\n", stderr); exit(2); }
    for (source = 1; source + 1 < length; ++source) {
        if (text[source] == '\\' && source + 1 < length - 1) {
            ++source;
            if (text[source] == 'n') result[target++] = '\n';
            else if (text[source] == 't') result[target++] = '\t';
            else result[target++] = text[source];
        } else result[target++] = text[source];
    }
    result[target] = '\0';
    return result;
}

static int parse_integer(const char *text, int *value) {
    char *end;
    long parsed;
    errno = 0;
    parsed = strtol(text, &end, 10);
    if (errno == ERANGE || parsed > INT_MAX || end == text || *end != '\0') return 0;
    *value = (int)parsed;
    return 1;
}
%}

%%

[ \t\r]+                 ;
\n                       ;
"//"[^\n]*               ;
"#"[^\n]*                ;
"adad"                   return ADAD;
"harf"                   return HARF;
"jumla"                  return JUMLA;
"ishariya"               return ISHARIYA;
"muntaqi"                return MUNTAQI;
"fehrist"                return FEHRIST;
"khali"                  return KHALI;
"sach"                   return SACH;
"jhoot"                  return JHOOT;
"agar"                   return AGAR;
"warna"                  return WARNA;
"jabtak"                 return JABTAK;
"dikhao"                 return DIKHAO;
"wapis"                  return WAPIS;
"kardo"                  return KARDO;
"barabar"                return EQ;
"nahibarabar"            return NE;
"bara"[ \t]+"barabar"   return GE;
"chota"[ \t]+"barabar"  return LE;
"bara"[ \t]+"hay"       return '>';
"chota"[ \t]+"hay"      return '<';
"<="                     return LE;
">="                     return GE;
"=="                     return EQ;
"!="                     return NE;
"&&"                     return AND;
"||"                     return OR;
[0-9]+\.[0-9]+           {
                             errno = 0;
                             yylval.floating = strtod(yytext, NULL);
                             if (errno == ERANGE || !isfinite(yylval.floating)) {
                                 fprintf(stderr, "line %d: floating literal is out of range: %s\n", yylineno, yytext);
                                 return INVALID;
                             }
                             return FLOAT_NUMBER;
                         }
[0-9]+                   {
                             if (!parse_integer(yytext, &yylval.integer)) {
                                 fprintf(stderr, "line %d: integer literal is out of range: %s\n", yylineno, yytext);
                                 return INVALID;
                             }
                             return NUMBER;
                         }
\"([^\"\\]|\\.)*\"       { yylval.text = decode_string(yytext, (size_t)yyleng); return STRING; }
\'([^\'\\]|\\[nt\'\\])\' {
                             yylval.integer = yytext[1] == '\\'
                                 ? (yytext[2] == 'n' ? '\n' : yytext[2] == 't' ? '\t' : yytext[2])
                                 : (unsigned char)yytext[1];
                             return CHARACTER;
                         }
[A-Za-z_][A-Za-z0-9_]*  { yylval.text = copy_text(yytext, (size_t)yyleng); return IDENTIFIER; }
[(){}\[\],=+*/%<>!-]    return yytext[0];
.                        { fprintf(stderr, "line %d: unexpected character '%s'\n", yylineno, yytext); return yytext[0]; }

%%

