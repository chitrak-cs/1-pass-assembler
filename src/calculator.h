/* calculator.h - expression -> 8086 assembly -> one-pass assembler -> simulator. */
#ifndef CALCULATOR_H
#define CALCULATOR_H
#include "assembler.h"
#include "simulator.h"

enum { CALC_OK = 0, CALC_ERROR = 1 /* bad expression / assembly */, CALC_CPU_ERROR = 2 /* runtime */ };

typedef struct {
    int value;            /* signed 16-bit result (AX)            */
    char *printed;        /* text the program printed via INT 21h */
    char *asm_source;     /* generated assembly                   */
    Assembly *assembly;
    CPU *cpu;
    char error[256];      /* message when status != CALC_OK       */
} CalcResult;

int  calc_evaluate(const char *expression, int trace, CalcResult *out);
char *calc_to_assembly(const char *expression, char *err, size_t errlen); /* NULL on error */
void calc_result_free(CalcResult *r);
#endif
