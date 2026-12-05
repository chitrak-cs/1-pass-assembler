/* test_onepass.c - port of the Python unit tests (assembler, simulator, calculator). */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "assembler.h"
#include "calculator.h"
#include "simulator.h"

static int checks = 0, failures = 0;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_STR(a, b) do { checks++; const char *_a = (a), *_b = (b); if (strcmp(_a, _b)) { failures++; \
    printf("  FAIL %s:%d: got \"%s\" expected \"%s\"\n", __FILE__, __LINE__, _a, _b); } } while (0)
#define CHECK_INT(a, b) do { checks++; long _a = (long)(a), _b = (long)(b); if (_a != _b) { failures++; \
    printf("  FAIL %s:%d: %s = %ld expected %ld\n", __FILE__, __LINE__, #a, _a, _b); } } while (0)

static char hexbuf[8][1024]; static int hexi;
static const char *image_hex(const Assembly *a, int n) {
    char *h = hexbuf[hexi++ & 7]; h[0] = 0;
    for (int i = 0; i < n; i++) { char t[8]; snprintf(t, sizeof t, i ? " %02X" : "%02X", a->image[i]); strcat(h, t); }
    return h;
}
/* assemble, assert no errors, return hex of whole image */
static const char *code(const char *src) {
    Assembly *a = asm_assemble(src, 0x100);
    if (a->errors.n) { checks++; failures++; printf("  FAIL unexpected error for \"%s\": %s\n", src, a->errors.v[0]); }
    const char *h = image_hex(a, a->len);
    asm_free(a);
    return h;
}
static int has(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }
static char errbuf[512];
static const char *first_error(const char *src) {
    Assembly *a = asm_assemble(src, 0x100);
    snprintf(errbuf, sizeof errbuf, "%s", a->errors.n ? a->errors.v[0] : "");
    asm_free(a);
    return errbuf;
}

/* ---- encoding ---- */
static void test_mov(void) {
    CHECK_STR(code("MOV AX, 5"), "B8 05 00");
    CHECK_STR(code("MOV AL, 5"), "B0 05");
    CHECK_STR(code("MOV BH, 0FFh"), "B7 FF");
    CHECK_STR(code("MOV CX, DX"), "89 D1");
    CHECK_STR(code("MOV AL, BL"), "88 D8");
    CHECK_STR(code("MOV AX, [1234h]"), "8B 06 34 12");
    CHECK_STR(code("MOV [1234h], AX"), "89 06 34 12");
    CHECK_STR(code("MOV AX, [BX]"), "8B 07");
    CHECK_STR(code("MOV WORD PTR [1234h], 7"), "C7 06 34 12 07 00");
    CHECK_STR(code("MOV BYTE PTR [SI], 7"), "C6 04 07");
}
static void test_alu(void) {
    CHECK_STR(code("ADD AX, BX"), "01 D8");
    CHECK_STR(code("SUB AX, 10"), "81 E8 0A 00");
    CHECK_STR(code("SUB AL, 10"), "80 E8 0A");
    CHECK_STR(code("CMP AX, 0"), "81 F8 00 00");
    CHECK_STR(code("AND DL, 0Fh"), "80 E2 0F");
    CHECK_STR(code("XOR AX, AX"), "31 C0");
    CHECK_STR(code("OR BX, [DI]"), "0B 1D");
}
static void test_group3(void) {
    CHECK_STR(code("MUL BX"), "F7 E3");
    CHECK_STR(code("IMUL CX"), "F7 E9");
    CHECK_STR(code("DIV BX"), "F7 F3");
    CHECK_STR(code("IDIV CL"), "F6 F9");
    CHECK_STR(code("NEG AX"), "F7 D8");
    CHECK_STR(code("INC CX"), "41");
    CHECK_STR(code("DEC SI"), "4E");
    CHECK_STR(code("INC BYTE PTR [BX]"), "FE 07");
    CHECK_STR(code("CWD"), "99");
}
static void test_misc(void) {
    CHECK_STR(code("PUSH AX\nPOP BX"), "50 5B");
    CHECK_STR(code("INT 21h"), "CD 21");
    CHECK_STR(code("HLT"), "F4");
}
static void test_numbers(void) {
    CHECK_STR(code("MOV AX, 0x10"), "B8 10 00");
    CHECK_STR(code("MOV AX, 10h"), "B8 10 00");
    CHECK_STR(code("MOV AX, 101b"), "B8 05 00");
    CHECK_STR(code("MOV AL, 'A'"), "B0 41");
    CHECK_STR(code("MOV AX, -1"), "B8 FF FF");
}

/* ---- one-pass behaviour ---- */
static void test_backward_jump(void) {
    Assembly *a = asm_assemble("top: INC AX\n JMP top", 0x100);
    CHECK_STR(image_hex(a, a->len), "40 EB FD");
    CHECK_INT(a->fixup_log.n, 0);
    asm_free(a);
}
static void test_forward_jump(void) {
    Assembly *a = asm_assemble("JMP done\nNOP\nNOP\ndone: HLT", 0x100);
    CHECK_STR(image_hex(a, a->len), "EB 02 90 90 F4");
    CHECK(has(a->fixup_log.v[0], "forward reference"));
    CHECK(has(a->fixup_log.v[1], "backpatched"));
    asm_free(a);
}
static void test_forward_call(void) {
    Assembly *a = asm_assemble("CALL f\nHLT\nf: RET", 0x100);
    CHECK_STR(image_hex(a, a->len), "E8 01 00 F4 C3");
    asm_free(a);
}
static void test_forward_variable(void) {
    Assembly *a = asm_assemble("ORG 100h\nMOV AX, [v]\nHLT\nv DW 1234h", 0x100);
    CHECK_INT(asm_find(a, "V")->value, 0x105);
    CHECK_STR(image_hex(a, a->len), "8B 06 05 01 F4 34 12");
    asm_free(a);
}
static void test_offset_forward(void) {
    Assembly *a = asm_assemble("MOV DX, OFFSET msg\nmsg DB 'hi$'", 0x100);
    CHECK_STR(image_hex(a, 3), "BA 03 01");
    asm_free(a);
}
static void test_many_refs(void) {
    Assembly *a = asm_assemble("JMP e\nJZ e\nJNZ e\ne: HLT", 0x100);
    CHECK_STR(image_hex(a, a->len), "EB 04 74 02 75 00 F4");
    int n = 0; for (int i = 0; i < a->fixup_log.n; i++) n += has(a->fixup_log.v[i], "backpatched");
    CHECK_INT(n, 3);
    asm_free(a);
}
static void test_equ_data(void) {
    CHECK_STR(code("N EQU 7\nMOV AX, N\nx DB 1,2,'ab',?\ny DW 3 DUP(9)"),
              "B8 07 00 01 02 61 62 00 09 00 09 00 09 00");
}
static void test_comments_case(void) {
    CHECK_STR(code("start:   ; comment\n  mov ax, 1 ; hi\n  Hlt"), "B8 01 00 F4");
}
static void test_end(void) {
    Assembly *a = asm_assemble("HLT\nEND\nthis is junk", 0x100);
    CHECK_INT(a->errors.n, 0); CHECK_INT(a->len, 1);
    asm_free(a);
}

/* ---- errors ---- */
static void test_errors(void) {
    Assembly *a = asm_assemble("JMP nowhere\nHLT", 0x100);
    CHECK_INT(a->errors.n, 1); CHECK(has(a->errors.v[0], "undefined symbol 'NOWHERE'"));
    asm_free(a);
    CHECK(has(first_error("a: NOP\na: NOP"), "already defined"));
    CHECK(has(first_error("FOO AX"), "unknown instruction"));
    CHECK(has(first_error("MOV AX, BL"), "mismatch"));
    CHECK(has(first_error("MOV [1], [2]"), "memory-to-memory"));
    CHECK(has(first_error("MOV [1234h], 5"), "size unknown"));
    CHECK(has(first_error("MOV AL, 300"), "does not fit"));
    SB b; sb_init(&b); sb_add(&b, "JMP far\n");
    for (int i = 0; i < 200; i++) sb_add(&b, "NOP\n");
    sb_add(&b, "far: HLT");
    CHECK(has(first_error(b.s), "out of range"));
    sb_free(&b);
    CHECK(strncmp(first_error("NOP\nNOP\nBAD"), "line 3:", 7) == 0);
}

/* ---- simulator ---- */
static CPU *run(const char *src) {
    Assembly *a = asm_assemble(src, 0x100);
    if (a->errors.n) { checks++; failures++; printf("  FAIL assemble: %s\n", a->errors.v[0]); }
    CPU *c = malloc(sizeof *c);
    cpu_init(c, a->image, a->len, a->origin, 1000000);
    if (cpu_run(c, 0) != 0) { c->halted = 0; }
    asm_free(a);
    return c;
}
static int run_fails(const char *src, long max_steps) {
    Assembly *a = asm_assemble(src, 0x100);
    CPU *c = malloc(sizeof *c);
    cpu_init(c, a->image, a->len, a->origin, max_steps);
    int rc = cpu_run(c, 0);
    cpu_free(c); free(c); asm_free(a);
    return rc != 0;
}
static void done(CPU *c) { cpu_free(c); free(c); }

static void test_sim(void) {
    CPU *c;
    c = run("MOV AX, 0FFFFh\nADD AX, 1\nHLT"); CHECK_INT(c->r[0], 0); CHECK(c->CF && c->ZF); done(c);
    c = run("MOV AX, 7FFFh\nADD AX, 1\nHLT"); CHECK(c->OF && c->SF && !c->CF); done(c);
    c = run("MOV AX, 3\nCMP AX, 5\nHLT"); CHECK(c->CF && c->SF); CHECK_INT(c->r[0], 3); done(c);
    c = run("MOV AX, 300\nMOV BX, 400\nMUL BX\nHLT"); CHECK_INT(((long)c->r[2] << 16) | c->r[0], 120000); CHECK(c->CF); done(c);
    c = run("MOV AL, 10\nMOV BL, 12\nMUL BL\nHLT"); CHECK_INT(c->r[0], 120); CHECK(!c->CF); done(c);
    c = run("MOV DX, 0\nMOV AX, 47\nMOV BX, 5\nDIV BX\nHLT"); CHECK_INT(c->r[0], 9); CHECK_INT(c->r[2], 2); done(c);
    c = run("MOV AX, 47\nMOV BL, 5\nDIV BL\nHLT"); CHECK_INT(cpu_get_reg(c, 0, 8), 9); CHECK_INT(cpu_get_reg(c, 4, 8), 2); done(c);
    c = run("MOV AX, -17\nCWD\nMOV CX, 5\nIDIV CX\nHLT");
    CHECK_INT(signed_of(c->r[0], 16), -3); CHECK_INT(signed_of(c->r[2], 16), -2); done(c);
    CHECK(run_fails("MOV AX, 1\nMOV BX, 0\nMOV DX, 0\nDIV BX\nHLT", 1000));
    CHECK(run_fails("MOV DX, 1\nMOV AX, 0\nMOV BX, 1\nDIV BX\nHLT", 1000));
    c = run("MOV CX, 10\nMOV AX, 0\nl: ADD AX, CX\nLOOP l\nHLT"); CHECK_INT(c->r[0], 55); done(c);
    c = run("MOV AX, -1\nCMP AX, 1\nJL less\nMOV BX, 1\nHLT\nless: MOV BX, 2\nHLT"); CHECK_INT(c->r[3], 2); done(c);
    c = run("MOV AX, -1\nCMP AX, 1\nJB below\nMOV BX, 1\nHLT\nbelow: MOV BX, 2\nHLT"); CHECK_INT(c->r[3], 1); done(c);
    c = run("MOV AX, 4\nCALL dbl\nHLT\ndbl: ADD AX, AX\nRET"); CHECK_INT(c->r[0], 8); CHECK_INT(c->r[4], 0xFFFE); done(c);
    c = run("MOV AX, 1234h\nMOV [v], AX\nMOV BL, [v]\nMOV BH, [v+1]\nHLT\nv DW 0");
    CHECK_INT(c->r[3], 0x1234); CHECK_INT(cpu_get_reg(c, 0, 8), 0x34); CHECK_INT(cpu_get_reg(c, 4, 8), 0x12); done(c);
    c = run("MOV BX, OFFSET arr\nMOV AX, [BX]\nADD BX, 2\nADD AX, [BX]\nHLT\narr DW 10, 32"); CHECK_INT(c->r[0], 42); done(c);
    c = run("MOV DX, OFFSET m\nMOV AH, 9\nINT 21h\nMOV DL, 'Z'\nMOV AH, 2\nINT 21h\nHLT\nm DB 'ok$'");
    CHECK_STR(c->out.s, "okZ"); done(c);
    CHECK(run_fails("l: JMP l", 1000));
}

/* ---- calculator ---- */
static int val(const char *e) {
    CalcResult r;
    int st = calc_evaluate(e, 0, &r);
    if (st != CALC_OK) { checks++; failures++; printf("  FAIL calc \"%s\": %s\n", e, r.error); calc_result_free(&r); return 0; }
    char t[16]; snprintf(t, sizeof t, "%d", r.value);
    CHECK_STR(r.printed, t);                 /* printed text == value in AX */
    int v = r.value;
    calc_result_free(&r);
    return v;
}
static int status(const char *e) { CalcResult r; int st = calc_evaluate(e, 0, &r); calc_result_free(&r); return st; }
static int c_div(int a, int b) { return a / b; }
static int wrap(int v) { return ((v + 32768) % 65536 + 65536) % 65536 - 32768; }

static void test_calc(void) {
    CHECK_INT(val("1+2"), 3); CHECK_INT(val("10-25"), -15); CHECK_INT(val("6*7"), 42);
    CHECK_INT(val("100/7"), 14); CHECK_INT(val("100%7"), 2);
    CHECK_INT(val("2+3*4"), 14); CHECK_INT(val("(2+3)*4"), 20); CHECK_INT(val("(7+3)*4 % 6"), 4);
    CHECK_INT(val("100/5/2"), 10); CHECK_INT(val("10-3-2"), 5);
    CHECK_INT(val("-5+2"), -3); CHECK_INT(val("-(4+3)*2"), -14); CHECK_INT(val("--5"), 5);
    CHECK_INT(val("-17/5"), -3); CHECK_INT(val("-17%5"), -2); CHECK_INT(val("17%-5"), 2);
    CHECK_INT(val("32767+1"), -32768);
    CHECK_INT(val("  1 +   2 "), 3);
    CHECK_INT(val("0"), 0); CHECK_INT(val("30000"), 30000);
    CHECK_INT(status("5/0"), CALC_CPU_ERROR); CHECK_INT(status("5%0"), CALC_CPU_ERROR);
    const char *bad[] = {"", "1+", "(1+2", "1 2", "1+*2", "abc", "70000"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) { checks++; if (status(bad[i]) != CALC_ERROR) { failures++; printf("  FAIL bad expr \"%s\" not rejected\n", bad[i]); } }
}
static void test_calc_random(void) {
    unsigned s = 1234;
#define RND(lo, hi) (s = s * 1103515245u + 12345u, (int)(lo) + (int)((s >> 16) % (unsigned)((hi) - (lo) + 1)))
    for (int k = 0; k < 150; k++) {
        int a = RND(1, 99), b = RND(1, 99), c = RND(1, 20);
        char op1 = "+-*"[RND(0, 2)], op2 = "+-*/%"[RND(0, 4)];
        char expr[64]; snprintf(expr, sizeof expr, "(%d%c%d)%c%d", a, op1, b, op2, c);
        int x = wrap(op1 == '+' ? a + b : op1 == '-' ? a - b : a * b), y;
        switch (op2) { case '+': y = x + c; break; case '-': y = x - c; break; case '*': y = x * c; break;
                       case '/': y = c_div(x, c); break; default: y = x % c; }
        y = wrap(y);
        checks++; int got = val(expr);
        if (got != y) { failures++; printf("  FAIL %s = %d expected %d\n", expr, got, y); }
    }
}

typedef struct { const char *name; void (*fn)(void); } Test;
int main(void) {
    const Test tests[] = {
        {"encoding: mov", test_mov}, {"encoding: alu", test_alu}, {"encoding: group3/incdec", test_group3},
        {"encoding: stack/misc", test_misc}, {"encoding: numbers", test_numbers},
        {"onepass: backward jump", test_backward_jump}, {"onepass: forward jump backpatched", test_forward_jump},
        {"onepass: forward call rel16", test_forward_call}, {"onepass: forward variable", test_forward_variable},
        {"onepass: OFFSET forward", test_offset_forward}, {"onepass: many refs", test_many_refs},
        {"onepass: EQU and data", test_equ_data}, {"onepass: comments/case", test_comments_case},
        {"onepass: END", test_end}, {"errors", test_errors}, {"simulator", test_sim},
        {"calculator", test_calc}, {"calculator: 150 random expressions", test_calc_random},
    };
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        int before = failures;
        tests[i].fn();
        printf("%-40s %s\n", tests[i].name, failures == before ? "ok" : "FAILED");
    }
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
