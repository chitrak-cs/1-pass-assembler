/* simulator.h - small 8086 CPU simulator executing the assembler's machine code. */
#ifndef SIMULATOR_H
#define SIMULATOR_H
#include <setjmp.h>
#include <stdint.h>
#include "util.h"

enum { R_AX, R_CX, R_DX, R_BX, R_SP, R_BP, R_SI, R_DI };

typedef struct {
    uint8_t mem[65536];
    uint16_t r[8];
    uint16_t ip;
    int CF, PF, ZF, SF, OF;
    int halted, exit_code;
    SB out;                 /* text printed through INT 21h */
    long steps, max_steps;
    SL trace;
    int fetched;
    char err[160];          /* runtime error message (when run() returns -1) */
    jmp_buf jb;
} CPU;

void cpu_init(CPU *c, const unsigned char *image, int len, int origin, long max_steps);
void cpu_free(CPU *c);
int  cpu_run(CPU *c, int trace);         /* 0 ok, -1 runtime error (c->err) */
int  cpu_get_reg(const CPU *c, int i, int bits);
char *cpu_state(const CPU *c);           /* malloc'd "AX=0000 ...  flags:CF ZF" */
int  signed_of(int v, int bits);
#endif
