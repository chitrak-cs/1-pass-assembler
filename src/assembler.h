/* assembler.h - ONE-PASS 8086 assembler (symbol table + backpatching). */
#ifndef ASSEMBLER_H
#define ASSEMBLER_H
#include "util.h"

enum { K_LABEL, K_VAR, K_CONST };
#define MAX_SYMS 2048
#define IMAGE_MAX 65536

typedef struct {
    char name[64];
    int value, kind, size /* 0, 8 or 16 */, line;
} Symbol;

typedef struct {
    int origin;
    unsigned char image[IMAGE_MAX];
    int len;
    Symbol syms[MAX_SYMS];
    int nsyms;
    SL listing;      /* one formatted line per source line */
    SL fixup_log;    /* forward-reference / backpatch log  */
    SL errors;       /* "line N: message"                  */
} Assembly;

/* Assemble `source` (NUL-terminated). Caller frees with asm_free(). */
Assembly *asm_assemble(const char *source, int origin);
void asm_free(Assembly *a);
const Symbol *asm_find(const Assembly *a, const char *name);
char *asm_listing_text(const Assembly *a);       /* malloc'd */
char *asm_symbol_table_text(const Assembly *a);  /* malloc'd */
#endif
