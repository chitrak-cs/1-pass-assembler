#define _POSIX_C_SOURCE 200809L
/*
 * calculator.c - Calculator front-end built on the one-pass assembler.
 *   expression --(parser)--> 8086 assembly --(one-pass assembler)--> machine code
 *              --(simulator)--> result in AX (+ printed through INT 21h)
 * 16-bit SIGNED arithmetic; '/' truncates toward zero, '%' takes the sign of
 * the left operand (IDIV).  Supported: + - * / % unary - and ( ).
 */
#include "calculator.h"
#include <ctype.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Printing routine (signed AX -> decimal text) appended to every program. */
static const char PRINT_NUM[] =
"\n"
"print_num:                  ; prints AX as a signed decimal number (AX preserved)\n"
"        PUSH AX\n"
"        CMP  AX, 0\n"
"        JGE  pn_pos\n"
"        PUSH AX\n"
"        MOV  DL, '-'\n"
"        MOV  AH, 2\n"
"        INT  21h\n"
"        POP  AX\n"
"        NEG  AX\n"
"pn_pos: MOV  CX, 0          ; digit counter\n"
"        MOV  BX, 10\n"
"pn_div: MOV  DX, 0\n"
"        DIV  BX             ; AX = AX / 10, DX = AX % 10\n"
"        PUSH DX\n"
"        INC  CX\n"
"        CMP  AX, 0\n"
"        JNE  pn_div\n"
"pn_out: POP  DX\n"
"        ADD  DL, 48         ; digit -> ASCII\n"
"        MOV  AH, 2\n"
"        INT  21h\n"
"        LOOP pn_out\n"
"        POP  AX\n"
"        RET\n";

typedef struct {
    char **tok; int ntok, i;
    SB code;
    jmp_buf jb; char err[256];
} Parser;

static void perr(Parser *p, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(p->err, sizeof p->err, fmt, ap);
    va_end(ap);
    longjmp(p->jb, 1);
}
static const char *peek(Parser *p) { return p->i < p->ntok ? p->tok[p->i] : NULL; }
static const char *take(Parser *p) { const char *t = peek(p); p->i++; return t; }
static int is_op(const char *t, const char *set) { return t && t[1] == 0 && strchr(set, t[0]); }

static void expr(Parser *p);
static void unary(Parser *p);

/* left value is in AX: save it, compute right into AX, move to CX, restore left */
static void binary_rhs(Parser *p, void (*rhs)(Parser *)) {
    sb_add(&p->code, "        PUSH AX\n");
    rhs(p);
    sb_add(&p->code, "        MOV  CX, AX\n");
    sb_add(&p->code, "        POP  AX\n");
}

static void term(Parser *p) {                /* term := unary (('*'|'/'|'%') unary)* */
    unary(p);
    while (is_op(peek(p), "*/%")) {
        char op = take(p)[0];
        binary_rhs(p, unary);
        if (op == '*') sb_add(&p->code, "        IMUL CX             ; DX:AX = AX * CX\n");
        else {
            sb_add(&p->code, "        CWD                 ; sign-extend AX into DX\n");
            sb_add(&p->code, "        IDIV CX             ; AX = quotient, DX = remainder\n");
            if (op == '%') sb_add(&p->code, "        MOV  AX, DX         ; % gives the remainder\n");
        }
    }
}

static void expr(Parser *p) {                /* expr := term (('+'|'-') term)* */
    term(p);
    while (is_op(peek(p), "+-")) {
        char op = take(p)[0];
        binary_rhs(p, term);
        sb_addf(&p->code, "        %s  AX, CX\n", op == '+' ? "ADD" : "SUB");
    }
}

static void unary(Parser *p) {
    const char *t = peek(p);
    if (t && strcmp(t, "-") == 0) { take(p); unary(p); sb_add(&p->code, "        NEG  AX\n"); }
    else if (t && strcmp(t, "+") == 0) { take(p); unary(p); }
    else if (t && strcmp(t, "(") == 0) {
        take(p); expr(p);
        const char *c = take(p);
        if (!c || strcmp(c, ")") != 0) perr(p, "missing ')'");
    } else if (t && isdigit((unsigned char)t[0])) {
        take(p);
        if (strlen(t) > 5 || atol(t) > 65535) perr(p, "number %s does not fit in 16 bits", t);
        sb_addf(&p->code, "        MOV  AX, %s\n", t);
    } else if (t) perr(p, "unexpected '%s'", t);
    else perr(p, "unexpected end of expression");
}

char *calc_to_assembly(const char *expression, char *err, size_t errlen) {
    Parser p; memset(&p, 0, sizeof p);
    sb_init(&p.code);
    size_t L = strlen(expression);
    p.tok = malloc((L + 1) * sizeof *p.tok);
    char *text = xstrdup(expression);
    char *s = trim(text);
    /* tokens: digit runs, or any single non-blank character */
    for (char *c = s; *c;) {
        while (isspace((unsigned char)*c)) c++;
        if (!*c) break;
        size_t n = 1;
        if (isdigit((unsigned char)*c)) while (isdigit((unsigned char)c[n])) n++;
        p.tok[p.ntok++] = strndup(c, n);
        c += n;
    }
    char *result = NULL;
    if (setjmp(p.jb) == 0) {
        if (!p.ntok) perr(&p, "empty expression");
        expr(&p);
        if (peek(&p)) perr(&p, "unexpected '%s'", peek(&p));
        SB out; sb_init(&out);
        sb_addf(&out, "; expression: %s\n        ORG  100h\nstart:\n", expression);
        sb_add(&out, p.code.s);
        /* print_num is defined AFTER its use -> a forward reference (CALL rel16) */
        sb_add(&out, "        CALL print_num\n        HLT\n");
        sb_add(&out, PRINT_NUM);
        result = sb_take(&out);
    } else snprintf(err, errlen, "%s", p.err);
    for (int i = 0; i < p.ntok; i++) free(p.tok[i]);
    free(p.tok); free(text); sb_free(&p.code);
    return result;
}

int calc_evaluate(const char *expression, int trace, CalcResult *out) {
    memset(out, 0, sizeof *out);
    out->asm_source = calc_to_assembly(expression, out->error, sizeof out->error);
    if (!out->asm_source) return CALC_ERROR;
    out->assembly = asm_assemble(out->asm_source, 0x100);
    if (out->assembly->errors.n) {
        char *j = sl_join(&out->assembly->errors, "; ");
        snprintf(out->error, sizeof out->error, "assembly failed: %s", j);
        free(j);
        return CALC_ERROR;
    }
    out->cpu = malloc(sizeof *out->cpu);
    cpu_init(out->cpu, out->assembly->image, out->assembly->len, out->assembly->origin, 1000000);
    if (cpu_run(out->cpu, trace) != 0) {
        snprintf(out->error, sizeof out->error, "%s", out->cpu->err);
        return CALC_CPU_ERROR;
    }
    out->value = signed_of(out->cpu->r[R_AX], 16);
    out->printed = xstrdup(out->cpu->out.s);
    return CALC_OK;
}

void calc_result_free(CalcResult *r) {
    free(r->printed); free(r->asm_source);
    asm_free(r->assembly);
    if (r->cpu) { cpu_free(r->cpu); free(r->cpu); }
    memset(r, 0, sizeof *r);
}
