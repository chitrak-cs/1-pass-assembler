/*
 * assembler.c - A ONE-PASS assembler for a subset of the Intel 8086.
 *
 * The source is read exactly once, top to bottom.  For every line:
 *   1. strip comment, split off an optional label, find mnemonic + operands;
 *   2. if a label/variable is defined, record it in the SYMBOL TABLE and
 *      immediately BACKPATCH every earlier instruction that referred to it;
 *   3. encode the instruction to real 8086 machine code and append it.
 * A FORWARD REFERENCE (symbol defined later) is emitted as a placeholder of
 * the correct FIXED size (direct address = disp16, jump = rel8, call = rel16,
 * OFFSET = imm16) plus a fix-up record in the pending list (the classic
 * "Table of Incomplete Instructions").  Whatever is still pending at the end
 * of the source is an "undefined symbol" error.
 */
#define _POSIX_C_SOURCE 200809L
#include "assembler.h"
#include <ctype.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ------------------------------------------------------------------ tables */
static const char *REG16[8] = {"AX", "CX", "DX", "BX", "SP", "BP", "SI", "DI"};
static const char *REG8[8]  = {"AL", "CL", "DL", "BL", "AH", "CH", "DH", "BH"};

typedef struct { const char *name; int a, b; } Entry;
static const Entry ALU[] = {{"ADD", 0x00, 0}, {"OR", 0x08, 1}, {"AND", 0x20, 4},
                            {"SUB", 0x28, 5}, {"XOR", 0x30, 6}, {"CMP", 0x38, 7}, {0, 0, 0}};
static const Entry GRP3[] = {{"NOT", 2, 0}, {"NEG", 3, 0}, {"MUL", 4, 0},
                             {"IMUL", 5, 0}, {"DIV", 6, 0}, {"IDIV", 7, 0}, {0, 0, 0}};
static const Entry JCC[] = {
    {"JO", 0x70, 0}, {"JNO", 0x71, 0}, {"JB", 0x72, 0}, {"JC", 0x72, 0}, {"JNAE", 0x72, 0},
    {"JAE", 0x73, 0}, {"JNB", 0x73, 0}, {"JNC", 0x73, 0}, {"JE", 0x74, 0}, {"JZ", 0x74, 0},
    {"JNE", 0x75, 0}, {"JNZ", 0x75, 0}, {"JBE", 0x76, 0}, {"JNA", 0x76, 0}, {"JA", 0x77, 0},
    {"JNBE", 0x77, 0}, {"JS", 0x78, 0}, {"JNS", 0x79, 0}, {"JP", 0x7A, 0}, {"JPE", 0x7A, 0},
    {"JNP", 0x7B, 0}, {"JPO", 0x7B, 0}, {"JL", 0x7C, 0}, {"JNGE", 0x7C, 0}, {"JGE", 0x7D, 0},
    {"JNL", 0x7D, 0}, {"JLE", 0x7E, 0}, {"JNG", 0x7E, 0}, {"JG", 0x7F, 0}, {"JNLE", 0x7F, 0},
    {"JMP", 0xEB, 0}, {"LOOP", 0xE2, 0}, {0, 0, 0}};
static const Entry NOOP[] = {{"HLT", 0xF4, 0}, {"NOP", 0x90, 0}, {"RET", 0xC3, 0},
                             {"CBW", 0x98, 0}, {"CWD", 0x99, 0}, {0, 0, 0}};
static const Entry INDIRECT[] = {{"BX", 7, 0}, {"SI", 4, 0}, {"DI", 5, 0}, {"BX+SI", 0, 0},
                                 {"SI+BX", 0, 0}, {"BX+DI", 1, 0}, {"DI+BX", 1, 0}, {0, 0, 0}};

static const Entry *lookup(const Entry *t, const char *name) {
    for (; t->name; t++) if (strcmp(t->name, name) == 0) return t;
    return NULL;
}
static int reg_index(const char **tab, const char *u) {
    for (int i = 0; i < 8; i++) if (strcmp(tab[i], u) == 0) return i;
    return -1;
}

/* ------------------------------------------------------------------ types */
typedef enum { F_ABS16, F_ABS8, F_REL8, F_REL16 } FixKind;
static const char *FIXNAME[] = {"abs16", "abs8", "rel8", "rel16"};

typedef struct { int addr; FixKind kind; char sym[64]; int addend, line; } Fixup;
typedef struct { int kind; /* 0 reg 1 mem 2 imm */ int size, reg, rm, value;
                 char sym[64]; int addend; } Operand;
enum { O_REG, O_MEM, O_IMM };

#define INST_MAX 4096
typedef struct {
    unsigned char b[INST_MAX]; int n;
    struct { int off; FixKind kind; char sym[64]; int addend; } fix[4]; int nfix;
} Inst;

typedef struct { int start, n, fwd, line; char *src; } ListRec;

typedef struct {
    Assembly *A;
    int lineno, fwd;
    Fixup *pend; int npend, cappend;
    ListRec *lst; int nlst, caplst;
} State;

static jmp_buf err_jb;
static char err_msg[512];
static void fail(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(err_msg, sizeof err_msg, fmt, ap);
    va_end(ap);
    longjmp(err_jb, 1);
}

static int lc(State *S) { return S->A->origin + S->A->len; }

/* ------------------------------------------------------------ lexical helpers */
static int is_sym0(int c) { return isalpha(c) || c == '_' || c == '.' || c == '$' || c == '?' || c == '@'; }
static int is_symc(int c) { return isalnum(c) || c == '_' || c == '.' || c == '$' || c == '?' || c == '@'; }
static int sym_len(const char *s) {
    if (!is_sym0((unsigned char)*s)) return 0;
    int n = 1;
    while (is_symc((unsigned char)s[n])) n++;
    return n;
}
static void upcase(char *s) { for (; *s; s++) *s = (char)toupper((unsigned char)*s); }

/* case-insensitive keyword followed by whitespace; returns pointer past the blanks, else NULL */
static const char *kw_ws(const char *t, const char *kw) {
    size_t n = strlen(kw);
    for (size_t i = 0; i < n; i++)
        if (toupper((unsigned char)t[i]) != toupper((unsigned char)kw[i])) return NULL;
    if (!isspace((unsigned char)t[n])) return NULL;
    t += n;
    while (isspace((unsigned char)*t)) t++;
    return t;
}

/* ------------------------------------------------------------------ numbers */
static int all_of(const char *s, size_t n, int (*f)(int)) {
    if (!n) return 0;
    for (size_t i = 0; i < n; i++) if (!f((unsigned char)s[i])) return 0;
    return 1;
}
static int isbin(int c) { return c == '0' || c == '1'; }

/* 'A', 12, -12, 0x1F, 1Fh, 101b */
static int parse_number(const char *t, int *out) {
    size_t n = strlen(t);
    if (n == 3 && t[0] == '\'' && t[2] == '\'') { *out = (unsigned char)t[1]; return 1; }
    const char *p = t; int neg = 0;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    size_t m = strlen(p);
    if (all_of(p, m, isdigit)) { *out = (int)strtol(p, NULL, 10) * (neg ? -1 : 1); return 1; }
    if (m > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && all_of(p + 2, m - 2, isxdigit)) {
        *out = (int)strtol(p + 2, NULL, 16) * (neg ? -1 : 1); return 1; }
    if (m > 1 && isdigit((unsigned char)p[0]) && (p[m - 1] == 'h' || p[m - 1] == 'H') &&
        (m == 2 || all_of(p + 1, m - 2, isxdigit))) {
        char buf[64]; if (m - 1 >= sizeof buf) return 0;
        memcpy(buf, p, m - 1); buf[m - 1] = 0;
        *out = (int)strtol(buf, NULL, 16) * (neg ? -1 : 1); return 1; }
    if (t == p && m > 1 && (p[m - 1] == 'b' || p[m - 1] == 'B') && all_of(p, m - 1, isbin)) {
        char buf[64]; if (m - 1 >= sizeof buf) return 0;
        memcpy(buf, p, m - 1); buf[m - 1] = 0;
        *out = (int)strtol(buf, NULL, 2); return 1; }
    return 0;
}

/* ------------------------------------------------------------------ symbols */
static Symbol *find_sym(State *S, const char *upper) {
    Assembly *A = S->A;
    for (int i = 0; i < A->nsyms; i++) if (strcmp(A->syms[i].name, upper) == 0) return &A->syms[i];
    return NULL;
}

/* returns 0 ok, -1 error (message left in err_msg) */
static int patch(State *S, const Fixup *fx, int target) {
    Assembly *A = S->A;
    int i = fx->addr - A->origin;
    switch (fx->kind) {
    case F_ABS16: { int v = (target + fx->addend) & 0xFFFF; A->image[i] = v & 0xFF; A->image[i + 1] = v >> 8; break; }
    case F_ABS8: {
        int v = target + fx->addend;
        if (v < -128 || v > 255) { snprintf(err_msg, sizeof err_msg, "symbol value %d does not fit in a byte (line %d)", v, fx->line); return -1; }
        A->image[i] = v & 0xFF; break; }
    case F_REL8: {
        int d = target - (fx->addr + 1);
        if (d < -128 || d > 127) { snprintf(err_msg, sizeof err_msg, "jump to '%s' out of range (%d bytes, line %d)", fx->sym, d, fx->line); return -1; }
        A->image[i] = d & 0xFF; break; }
    case F_REL16: { int d = (target - (fx->addr + 2)) & 0xFFFF; A->image[i] = d & 0xFF; A->image[i + 1] = d >> 8; break; }
    }
    return 0;
}

static void define(State *S, const char *name, int value, int kind, int size) {
    char key[64];
    snprintf(key, sizeof key, "%s", name); upcase(key);
    Symbol *old = find_sym(S, key);
    if (old) fail("symbol '%s' already defined (line %d)", name, old->line);
    if (reg_index(REG16, key) >= 0 || reg_index(REG8, key) >= 0) fail("'%s' is a register name", name);
    Assembly *A = S->A;
    if (A->nsyms >= MAX_SYMS) fail("too many symbols");
    Symbol *s = &A->syms[A->nsyms++];
    snprintf(s->name, sizeof s->name, "%s", key);
    s->value = value; s->kind = kind; s->size = size; s->line = S->lineno;
    /* Backpatch every earlier instruction waiting for this symbol */
    int w = 0, deferred_err = 0; char emsg[512] = "";
    for (int r = 0; r < S->npend; r++) {
        Fixup fx = S->pend[r];
        if (strcmp(fx.sym, key) != 0) { S->pend[w++] = fx; continue; }
        if (patch(S, &fx, value) == 0) {
            sl_addf(&A->fixup_log, "line %d: '%s' defined = %04Xh -> backpatched %s at %04Xh (used on line %d)",
                    S->lineno, key, value & 0xFFFF, FIXNAME[fx.kind], fx.addr, fx.line);
        } else if (!deferred_err) { deferred_err = 1; snprintf(emsg, sizeof emsg, "%s", err_msg); }
    }
    S->npend = w;
    if (deferred_err) fail("%s", emsg);
}

/* ------------------------------------------------------ expression / operands */
/* value, optional forward symbol (sym[0]!=0 only if not yet defined), addend */
static int parse_expr(State *S, const char *text, char *sym, int *addend) {
    char t[512]; snprintf(t, sizeof t, "%s", text);
    char *p = trim(t);
    int v; sym[0] = 0; *addend = 0;
    if (parse_number(p, &v)) return v;
    int n = sym_len(p);
    if (!n) fail("cannot understand expression '%s'", text);
    char name[64]; snprintf(name, sizeof name, "%.*s", n, p);
    const char *q = p + n; while (isspace((unsigned char)*q)) q++;
    int add = 0;
    if (*q) {
        if (*q != '+' && *q != '-') fail("cannot understand expression '%s'", text);
        char sign = *q++; while (isspace((unsigned char)*q)) q++;
        int o, has_space = 0;
        for (const char *c = q; *c; c++) if (isspace((unsigned char)*c)) has_space = 1;
        if (!*q || has_space) fail("cannot understand expression '%s'", text);
        if (!parse_number(q, &o)) fail("bad offset '%s'", q);
        add = sign == '+' ? o : -o;
    }
    char up[64]; snprintf(up, sizeof up, "%s", name); upcase(up);
    Symbol *s = find_sym(S, up);
    if (s) return s->value + add;
    if (reg_index(REG16, up) >= 0 || reg_index(REG8, up) >= 0) fail("unexpected register '%s'", name);
    snprintf(sym, 64, "%s", name);
    *addend = add;
    return 0;
}

static void known_var_size(State *S, Operand *op, const char *text) {
    if (op->size) return;
    char t[512]; snprintf(t, sizeof t, "%s", text);
    char *p = trim(t); int n = sym_len(p);
    if (!n) return;
    char name[64]; snprintf(name, sizeof name, "%.*s", n, p); upcase(name);
    Symbol *s = find_sym(S, name);
    if (s && s->kind == K_VAR) op->size = s->size;
}

static Operand parse_operand(State *S, const char *text) {
    char buf[512]; snprintf(buf, sizeof buf, "%s", text);
    char *t = trim(buf);
    Operand op; memset(&op, 0, sizeof op); op.rm = -1;
    int size = 0;
    const char *r;
    if ((r = kw_ws(t, "byte")) || (r = kw_ws(t, "word"))) {
        const char *r2 = kw_ws(r, "ptr");
        if (r2) { size = toupper((unsigned char)t[0]) == 'B' ? 8 : 16; t += r2 - t; t = trim(t); }
    }
    if ((r = kw_ws(t, "short"))) t = (char *)r;
    char u[512]; snprintf(u, sizeof u, "%s", t); upcase(u);
    int ri;
    if ((ri = reg_index(REG16, u)) >= 0) { op.kind = O_REG; op.size = 16; op.reg = ri; return op; }
    if ((ri = reg_index(REG8, u)) >= 0)  { op.kind = O_REG; op.size = 8;  op.reg = ri; return op; }
    size_t tl = strlen(t);
    if (tl >= 2 && t[0] == '[' && t[tl - 1] == ']') {
        char inner_raw[512]; snprintf(inner_raw, sizeof inner_raw, "%.*s", (int)tl - 2, t + 1);
        char inner[512]; int k = 0;
        for (char *c = inner_raw; *c; c++) if (*c != ' ') inner[k++] = (char)toupper((unsigned char)*c);
        inner[k] = 0;
        const Entry *e = lookup(INDIRECT, inner);
        op.kind = O_MEM; op.size = size;
        if (e) { op.rm = e->a; return op; }
        if (strstr(inner, "BP")) fail("[BP] addressing is not supported in this subset");
        op.value = parse_expr(S, inner_raw, op.sym, &op.addend);
        known_var_size(S, &op, inner_raw);
        return op;
    }
    if ((r = kw_ws(t, "offset"))) {
        op.kind = O_IMM; op.size = 16;
        op.value = parse_expr(S, r, op.sym, &op.addend);
        return op;
    }
    int n;
    if (parse_number(t, &n)) { op.kind = O_IMM; op.value = n; return op; }
    /* bare symbol: constant -> immediate, otherwise a variable (memory) */
    int v = parse_expr(S, t, op.sym, &op.addend);
    char base[64]; snprintf(base, sizeof base, "%.*s", sym_len(t), t); upcase(base);
    Symbol *s = find_sym(S, base);
    if (s && s->kind == K_CONST) { op.kind = O_IMM; op.value = v; op.sym[0] = 0; op.addend = 0; return op; }
    op.kind = O_MEM; op.size = size; op.value = v;
    known_var_size(S, &op, t);
    return op;
}

/* ----------------------------------------------------------------- emission */
static void ib(Inst *in, int v) {
    if (in->n >= INST_MAX) fail("instruction/data item too long");
    in->b[in->n++] = (unsigned char)(v & 0xFF);
}
static void iw(Inst *in, int v) { ib(in, v); ib(in, v >> 8); }

/* immediate / address field of `bits` size */
static void imm_field(Inst *in, const Operand *op, int bits) {
    if (op->sym[0]) {
        in->fix[in->nfix].off = in->n;
        in->fix[in->nfix].kind = bits == 16 ? F_ABS16 : F_ABS8;
        snprintf(in->fix[in->nfix].sym, 64, "%s", op->sym);
        in->fix[in->nfix].addend = op->addend;
        in->nfix++;
        for (int i = 0; i < bits / 8; i++) ib(in, 0);
        return;
    }
    int lo = bits == 8 ? -128 : -32768, hi = bits == 8 ? 255 : 65535;
    if (op->value < lo || op->value > hi) fail("value %d does not fit in %d bits", op->value, bits);
    if (bits == 8) ib(in, op->value); else iw(in, op->value);
}

static void emit(State *S, Inst *in) {
    Assembly *A = S->A;
    int base = lc(S);
    if (A->len + in->n > IMAGE_MAX) fail("program too large");
    memcpy(A->image + A->len, in->b, (size_t)in->n);
    A->len += in->n;
    for (int k = 0; k < in->nfix; k++) {
        Fixup fx; memset(&fx, 0, sizeof fx);
        fx.addr = base + in->fix[k].off; fx.kind = in->fix[k].kind;
        snprintf(fx.sym, sizeof fx.sym, "%s", in->fix[k].sym); upcase(fx.sym);
        fx.addend = in->fix[k].addend; fx.line = S->lineno;
        Symbol *known = find_sym(S, fx.sym);
        if (known) { if (patch(S, &fx, known->value)) longjmp(err_jb, 1); }
        else {
            if (S->npend == S->cappend) { S->cappend = S->cappend ? S->cappend * 2 : 64; S->pend = realloc(S->pend, (size_t)S->cappend * sizeof *S->pend); }
            S->pend[S->npend++] = fx;
            S->fwd = 1;
            sl_addf(&A->fixup_log, "line %d: forward reference to '%s' (%s hole at %04Xh) -> added to pending list",
                    S->lineno, fx.sym, FIXNAME[fx.kind], fx.addr);
        }
    }
}

/* ---------------------------------------------------------------- arg split */
/* split on commas outside quotes/brackets; items point into `buf` (modified) */
static int split_args(const char *text, char *buf, char **items, int max) {
    int n = 0, depth = 0; char q = 0;
    size_t L = strlen(text);
    memcpy(buf, text, L + 1);
    char *start = buf;
    for (size_t i = 0; i <= L; i++) {
        char ch = buf[i];
        int at_end = (i == L);
        if (!at_end) {
            if (q) { if (ch == q) q = 0; continue; }
            if (ch == '\'' || ch == '"') { q = ch; continue; }
            if (ch == '[' || ch == '(') { depth++; continue; }
            if (ch == ']' || ch == ')') { depth--; continue; }
        }
        if (at_end || (ch == ',' && depth == 0)) {
            buf[i] = 0;
            char *it = trim(start);
            if (!at_end || *it) { if (n < max) items[n++] = it; }
            start = buf + i + 1;
        }
    }
    return n;
}

/* ------------------------------------------------------------ data directives */
static void data_item(State *S, const char *item_in, int bits) {
    Inst in; memset(&in, 0, sizeof in);
    char item[1024]; snprintf(item, sizeof item, "%s", item_in);
    /* n DUP(v) */
    {
        const char *p = item; int n = 0;
        while (isalnum((unsigned char)p[n]) || p[n] == '_') n++;
        const char *q = p + n;
        if (n) {
            while (isspace((unsigned char)*q)) q++;
            if (strncasecmp(q, "dup", 3) == 0 && !isalnum((unsigned char)q[3]) && q[3] != '_') {
                q += 3; while (isspace((unsigned char)*q)) q++;
                size_t ql = strlen(q);
                if (*q == '(' && q[ql - 1] == ')') {
                    char cnt[64]; snprintf(cnt, sizeof cnt, "%.*s", n, p);
                    int c;
                    if (!parse_number(cnt, &c) || c < 0) fail("bad DUP count");
                    char inner[1024]; snprintf(inner, sizeof inner, "%.*s", (int)ql - 2, q + 1);
                    for (int i = 0; i < c; i++) data_item(S, trim(inner), bits);
                    return;
                }
            }
        }
    }
    size_t L = strlen(item);
    Operand op; memset(&op, 0, sizeof op); op.kind = O_IMM;
    if (strcmp(item, "?") == 0) {
        imm_field(&in, &op, bits);
    } else if (L >= 2 && (item[0] == '\'' || item[0] == '"') && item[L - 1] == item[0]) {
        size_t sl = L - 2;
        if (bits == 8) for (size_t i = 0; i < sl; i++) ib(&in, (unsigned char)item[1 + i]);
        else if (sl == 1) iw(&in, (unsigned char)item[1]);
        else fail("DW string must be one character");
    } else {
        op.value = parse_expr(S, item, op.sym, &op.addend);
        imm_field(&in, &op, bits);
    }
    emit(S, &in);
}

static void data(State *S, const char *directive, const char *rest) {
    int bits = strcmp(directive, "DB") == 0 ? 8 : 16;
    char buf[2048]; char *items[512];
    int n = split_args(rest, buf, items, 512);
    if (!n) fail("%s needs a value", directive);
    for (int i = 0; i < n; i++) data_item(S, items[i], bits);
}

/* ------------------------------------------------------------- instructions */
static void modrm(Inst *in, int regfield, const Operand *op) {
    if (op->kind == O_REG) ib(in, 0xC0 | (regfield << 3) | op->reg);
    else if (op->rm >= 0) ib(in, (regfield << 3) | op->rm);
    else { ib(in, (regfield << 3) | 6); imm_field(in, op, 16); }   /* direct: mod=00 rm=110 disp16 */
}

static int opsize2(const Operand *a, const Operand *b) {
    int s = 0;
    const Operand *ops[2] = {a, b};
    for (int i = 0; i < 2; i++) {
        if (!ops[i] || ops[i]->kind == O_IMM || !ops[i]->size) continue;
        if (s && s != ops[i]->size) fail("operand size mismatch");
        s = ops[i]->size;
    }
    if (!s) fail("operand size unknown - use BYTE PTR or WORD PTR");
    return s;
}

static Operand target(State *S, const char *text) {
    char buf[512]; snprintf(buf, sizeof buf, "%s", text);
    char *t = trim(buf); const char *r;
    if ((r = kw_ws(t, "short"))) t = (char *)r;
    Operand op; memset(&op, 0, sizeof op); op.kind = O_IMM; op.size = 16;
    op.value = parse_expr(S, t, op.sym, &op.addend);
    return op;
}

static void rel(State *S, Inst *in, const Operand *tgt, FixKind kind) {
    int size = kind == F_REL8 ? 1 : 2;
    if (tgt->sym[0]) {
        in->fix[in->nfix].off = in->n; in->fix[in->nfix].kind = kind;
        snprintf(in->fix[in->nfix].sym, 64, "%s", tgt->sym);
        in->fix[in->nfix].addend = tgt->addend; in->nfix++;
        for (int i = 0; i < size; i++) ib(in, 0);
        return;
    }
    int d = tgt->value - (lc(S) + in->n + size);
    if (kind == F_REL8) {
        if (d < -128 || d > 127) fail("jump out of range (%d bytes)", d);
        ib(in, d);
    } else iw(in, d);
}

static void two_operand(Inst *in, const char *mn, const Operand *dst, const Operand *src) {
    if (dst->kind == O_IMM) fail("destination cannot be an immediate");
    if (dst->kind == O_MEM && src->kind == O_MEM) fail("memory-to-memory operation is not allowed on the 8086");
    int is_mov = strcmp(mn, "MOV") == 0;
    const Entry *al = is_mov ? NULL : lookup(ALU, mn);
    if (src->kind == O_IMM) {
        int size = opsize2(dst, NULL);
        if (is_mov && dst->kind == O_REG) ib(in, (size == 8 ? 0xB0 : 0xB8) + dst->reg);
        else if (is_mov) { ib(in, size == 8 ? 0xC6 : 0xC7); modrm(in, 0, dst); }
        else { ib(in, size == 8 ? 0x80 : 0x81); modrm(in, al->b, dst); }
        imm_field(in, src, size);
    } else if (src->kind == O_REG) {                       /* r/m, reg */
        int size = opsize2(dst, src);
        ib(in, (is_mov ? 0x88 : al->a) + (size == 8 ? 0 : 1));
        modrm(in, src->reg, dst);
    } else {                                               /* reg, mem */
        int size = opsize2(dst, src);
        ib(in, (is_mov ? 0x8A : al->a + 2) + (size == 8 ? 0 : 1));
        modrm(in, dst->reg, src);
    }
}

static void encode(State *S, const char *mn, char **args, int n) {
    Inst in; memset(&in, 0, sizeof in);
#define NEED(k) do { if (n != (k)) fail("%s takes %d operand(s), got %d", mn, (k), n); } while (0)
    const Entry *e;
    if ((e = lookup(NOOP, mn))) { NEED(0); ib(&in, e->a); }
    else if ((e = lookup(JCC, mn))) { NEED(1); ib(&in, e->a); Operand t = target(S, args[0]); rel(S, &in, &t, F_REL8); }
    else if (strcmp(mn, "CALL") == 0) { NEED(1); ib(&in, 0xE8); Operand t = target(S, args[0]); rel(S, &in, &t, F_REL16); }
    else if (strcmp(mn, "INT") == 0) {
        NEED(1);
        Operand op = parse_operand(S, args[0]);
        if (op.kind != O_IMM || op.sym[0]) fail("INT needs a constant");
        ib(&in, 0xCD); imm_field(&in, &op, 8);
    } else if (strcmp(mn, "PUSH") == 0 || strcmp(mn, "POP") == 0) {
        NEED(1);
        Operand op = parse_operand(S, args[0]);
        if (op.kind != O_REG || op.size != 16) fail("%s needs a 16-bit register in this subset", mn);
        ib(&in, (mn[1] == 'U' ? 0x50 : 0x58) + op.reg);
    } else if (strcmp(mn, "INC") == 0 || strcmp(mn, "DEC") == 0) {
        NEED(1);
        int inc = mn[0] == 'I';
        Operand op = parse_operand(S, args[0]);
        if (op.kind == O_IMM) fail("%s cannot take an immediate", mn);
        if (op.kind == O_REG && op.size == 16) ib(&in, (inc ? 0x40 : 0x48) + op.reg);
        else { int size = opsize2(&op, NULL); ib(&in, size == 8 ? 0xFE : 0xFF); modrm(&in, inc ? 0 : 1, &op); }
    } else if ((e = lookup(GRP3, mn))) {
        NEED(1);
        Operand op = parse_operand(S, args[0]);
        if (op.kind == O_IMM) fail("%s cannot take an immediate", mn);
        int size = opsize2(&op, NULL);
        ib(&in, size == 8 ? 0xF6 : 0xF7); modrm(&in, e->a, &op);
    } else if (strcmp(mn, "MOV") == 0 || lookup(ALU, mn)) {
        NEED(2);
        Operand d = parse_operand(S, args[0]);
        Operand s = parse_operand(S, args[1]);
        two_operand(&in, mn, &d, &s);
    } else fail("unknown instruction '%s'", mn);
#undef NEED
    emit(S, &in);
}

/* -------------------------------------------------------------- line handling */
static void strip_comment(char *line) {
    char q = 0;
    for (char *c = line; *c; c++) {
        if (q) { if (*c == q) q = 0; }
        else if (*c == '\'' || *c == '"') q = *c;
        else if (*c == ';') { *c = 0; return; }
    }
}

static int word_end(const char *p) { return !(isalnum((unsigned char)*p) || *p == '_'); }

/* returns 1 when END was seen */
static int do_line(State *S, const char *raw) {
    char buf[4096]; snprintf(buf, sizeof buf, "%s", raw);
    strip_comment(buf);
    char *text = trim(buf);
    int start = lc(S);
    S->fwd = 0;
    int end_seen = 0;
    if (*text) {
        /* 1) "label:" prefix */
        int n = sym_len(text);
        if (n) {
            const char *q = text + n; while (isspace((unsigned char)*q)) q++;
            if (*q == ':') {
                char name[64]; snprintf(name, sizeof name, "%.*s", n, text);
                define(S, name, lc(S), K_LABEL, 0);
                text = trim((char *)q + 1);
            }
        }
        /* 2) "name DB/DW/EQU ..." (no colon) */
        n = sym_len(text);
        if (n && isspace((unsigned char)text[n])) {
            char name[64]; snprintf(name, sizeof name, "%.*s", n, text);
            char up[64]; snprintf(up, sizeof up, "%s", name); upcase(up);
            const char *q = text + n; while (isspace((unsigned char)*q)) q++;
            const char *dir = NULL;
            if (strncasecmp(q, "DB", 2) == 0 && word_end(q + 2)) dir = "DB";
            else if (strncasecmp(q, "DW", 2) == 0 && word_end(q + 2)) dir = "DW";
            else if (strncasecmp(q, "EQU", 3) == 0 && word_end(q + 3)) dir = "EQU";
            if (dir && !lookup(NOOP, up) && strcmp(up, "ORG") != 0) {
                const char *rest = q + strlen(dir);
                while (isspace((unsigned char)*rest)) rest++;
                if (strcmp(dir, "EQU") == 0) {
                    char sym[64]; int add;
                    int v = parse_expr(S, rest, sym, &add);
                    if (sym[0]) fail("EQU value must be defined before use");
                    define(S, name, v, K_CONST, 0);
                } else {
                    define(S, name, lc(S), K_VAR, dir[1] == 'B' ? 8 : 16);
                    data(S, dir, rest);
                }
                text = (char *)"";
            }
        }
        if (*text) {
            char *sp = text; while (*sp && !isspace((unsigned char)*sp)) sp++;
            char mn[64]; snprintf(mn, sizeof mn, "%.*s", (int)(sp - text) > 63 ? 63 : (int)(sp - text), text);
            upcase(mn);
            while (isspace((unsigned char)*sp)) sp++;
            char abuf[4096]; char *args[512];
            int na = *sp ? split_args(sp, abuf, args, 512) : 0;
            if (strcmp(mn, "END") == 0) end_seen = 1;
            else if (strcmp(mn, "ORG") == 0) {
                if (S->A->len) fail("ORG must come before any code or data");
                if (na < 1) fail("ORG needs a constant");
                char sym[64]; int add;
                int v = parse_expr(S, args[0], sym, &add);
                if (sym[0]) fail("ORG needs a constant");
                S->A->origin = v;
            } else if (strcmp(mn, "DB") == 0 || strcmp(mn, "DW") == 0) {
                data(S, mn, sp);
            } else encode(S, mn, args, na);
        }
    }
    if (S->nlst == S->caplst) { S->caplst = S->caplst ? S->caplst * 2 : 64; S->lst = realloc(S->lst, (size_t)S->caplst * sizeof *S->lst); }
    char *src = xstrdup(raw);
    size_t L = strlen(src); while (L && isspace((unsigned char)src[L - 1])) src[--L] = 0;
    S->lst[S->nlst++] = (ListRec){start, lc(S) - start, S->fwd, S->lineno, src};
    return end_seen;
}

/* assemble one line; errors are caught here (longjmp target) and recorded */
static int run_line(State *S, const char *line) {
    if (setjmp(err_jb) == 0) return do_line(S, line);
    sl_addf(&S->A->errors, "line %d: %s", S->lineno, err_msg);
    return 0;
}

Assembly *asm_assemble(const char *source, int origin) {
    Assembly *A = calloc(1, sizeof *A);
    A->origin = origin;
    sl_init(&A->listing); sl_init(&A->fixup_log); sl_init(&A->errors);
    State S; memset(&S, 0, sizeof S); S.A = A;
    const char *p = source;
    while (*p) {                                            /* <-- THE one pass */
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char line[4096]; if (n >= sizeof line) n = sizeof line - 1;
        memcpy(line, p, n); line[n] = 0;
        if (n && line[n - 1] == '\r') line[n - 1] = 0;
        S.lineno++;
        if (run_line(&S, line)) break;
        p = e ? e + 1 : p + n;
    }
    for (int i = 0; i < S.npend; i++)
        sl_addf(&A->errors, "line %d: undefined symbol '%s'", S.pend[i].line, S.pend[i].sym);
    for (int i = 0; i < S.nlst; i++) {
        ListRec *r = &S.lst[i];
        char shown[64] = ""; int k = r->start - A->origin;
        int m = r->n < 6 ? r->n : 6;
        for (int j = 0; j < m; j++) { char h[8]; snprintf(h, sizeof h, j ? " %02X" : "%02X", A->image[k + j]); strcat(shown, h); }
        if (r->n > 6) strcat(shown, " ..");
        sl_addf(&A->listing, "%04X  %-18s%c%4d  %s", r->start, shown, r->fwd ? '*' : ' ', r->line, r->src);
        free(r->src);
    }
    free(S.lst); free(S.pend);
    return A;
}

void asm_free(Assembly *a) {
    if (!a) return;
    sl_free(&a->listing); sl_free(&a->fixup_log); sl_free(&a->errors);
    free(a);
}

const Symbol *asm_find(const Assembly *a, const char *name) {
    char key[64]; snprintf(key, sizeof key, "%s", name); upcase(key);
    for (int i = 0; i < a->nsyms; i++) if (strcmp(a->syms[i].name, key) == 0) return &a->syms[i];
    return NULL;
}

char *asm_listing_text(const Assembly *a) {
    SB b; sb_init(&b);
    sb_add(&b, "ADDR  MACHINE CODE        LINE  SOURCE   (* = contained a forward reference, backpatched)");
    for (int i = 0; i < a->listing.n; i++) { sb_addc(&b, '\n'); sb_add(&b, a->listing.v[i]); }
    return sb_take(&b);
}

static int sym_cmp(const void *x, const void *y) {
    const Symbol *a = x, *b = y;
    if (a->value != b->value) return a->value < b->value ? -1 : 1;
    return strcmp(a->name, b->name);
}

char *asm_symbol_table_text(const Assembly *a) {
    SB b; sb_init(&b);
    sb_add(&b, "SYMBOL TABLE");
    sb_addf(&b, "\n%-16s%-8s%-8sSIZE", "NAME", "VALUE", "KIND");
    Symbol *tmp = malloc(sizeof(Symbol) * (size_t)(a->nsyms + 1));
    memcpy(tmp, a->syms, sizeof(Symbol) * (size_t)a->nsyms);
    qsort(tmp, (size_t)a->nsyms, sizeof(Symbol), sym_cmp);
    static const char *KN[] = {"label", "var", "const"};
    for (int i = 0; i < a->nsyms; i++) {
        const char *sz = tmp[i].size == 8 ? "byte" : tmp[i].size == 16 ? "word" : "-";
        char val[16]; snprintf(val, sizeof val, "%04Xh", (unsigned)tmp[i].value & 0xFFFF);
        sb_addf(&b, "\n%-16s%s   %-8s%s", tmp[i].name, val, KN[tmp[i].kind], sz);
    }
    free(tmp);
    return sb_take(&b);
}
