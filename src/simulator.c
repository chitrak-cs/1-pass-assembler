/*
 * simulator.c - 8086 CPU simulator.  It decodes the MACHINE CODE produced by
 * the assembler (never the source text), so it also validates the encodings.
 * Flat 64 KB memory, program loaded at its origin, SP starts at 0xFFFE.
 */
#include "simulator.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int is_reg; int v; } Loc;

int signed_of(int v, int bits) { return (v & (1 << (bits - 1))) ? v - (1 << bits) : v; }

static void cpu_fail(CPU *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void cpu_fail(CPU *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(c->err, sizeof c->err, fmt, ap);
    va_end(ap);
    longjmp(c->jb, 1);
}

void cpu_init(CPU *c, const unsigned char *image, int len, int origin, long max_steps) {
    memset(c, 0, sizeof *c);
    memcpy(c->mem + origin, image, (size_t)len);
    c->r[R_SP] = 0xFFFE;
    c->ip = (uint16_t)origin;
    c->max_steps = max_steps;
    sb_init(&c->out); sl_init(&c->trace);
}
void cpu_free(CPU *c) { sb_free(&c->out); sl_free(&c->trace); }

static int rd8(CPU *c, int a) { return c->mem[a & 0xFFFF]; }
static int rd16(CPU *c, int a) { return rd8(c, a) | (rd8(c, a + 1) << 8); }
static void wr8(CPU *c, int a, int v) { c->mem[a & 0xFFFF] = (uint8_t)v; }
static void wr16(CPU *c, int a, int v) { wr8(c, a, v); wr8(c, a + 1, v >> 8); }
static int fetch8(CPU *c) { int v = rd8(c, c->ip); c->ip++; c->fetched++; return v; }
static int fetch16(CPU *c) { int lo = fetch8(c); return lo | (fetch8(c) << 8); }

int cpu_get_reg(const CPU *c, int i, int bits) {
    if (bits == 16) return c->r[i];
    return i < 4 ? (c->r[i] & 0xFF) : (c->r[i - 4] >> 8) & 0xFF;
}
static void set_reg(CPU *c, int i, int bits, int v) {
    if (bits == 16) c->r[i] = (uint16_t)v;
    else if (i < 4) c->r[i] = (uint16_t)((c->r[i] & 0xFF00) | (v & 0xFF));
    else c->r[i - 4] = (uint16_t)((c->r[i - 4] & 0x00FF) | ((v & 0xFF) << 8));
}
static void push(CPU *c, int v) { c->r[R_SP] -= 2; wr16(c, c->r[R_SP], v); }
static int pop(CPU *c) { int v = rd16(c, c->r[R_SP]); c->r[R_SP] += 2; return v; }

static int modrm(CPU *c, Loc *loc) {
    int b = fetch8(c), mod = b >> 6, reg = (b >> 3) & 7, rm = b & 7;
    if (mod == 3) { loc->is_reg = 1; loc->v = rm; return reg; }
    loc->is_reg = 0;
    if (mod == 0 && rm == 6) { loc->v = fetch16(c); return reg; }
    int base;
    switch (rm) {
    case 0: base = c->r[R_BX] + c->r[R_SI]; break;
    case 1: base = c->r[R_BX] + c->r[R_DI]; break;
    case 2: base = c->r[R_BP] + c->r[R_SI]; break;
    case 3: base = c->r[R_BP] + c->r[R_DI]; break;
    case 4: base = c->r[R_SI]; break;
    case 5: base = c->r[R_DI]; break;
    case 6: base = c->r[R_BP]; break;
    default: base = c->r[R_BX]; break;
    }
    if (mod == 1) base += signed_of(fetch8(c), 8);
    else if (mod == 2) base += fetch16(c);
    loc->v = base & 0xFFFF;
    return reg;
}
static int read_rm(CPU *c, Loc l, int bits) {
    if (l.is_reg) return cpu_get_reg(c, l.v, bits);
    return bits == 8 ? rd8(c, l.v) : rd16(c, l.v);
}
static void write_rm(CPU *c, Loc l, int bits, int val) {
    if (l.is_reg) set_reg(c, l.v, bits, val);
    else if (bits == 8) wr8(c, l.v, val);
    else wr16(c, l.v, val);
}

static int parity(int v) { v &= 0xFF; int n = 0; while (v) { n += v & 1; v >>= 1; } return n % 2 == 0; }
static void set_zsp(CPU *c, uint32_t r, int bits) {
    r &= (bits == 16) ? 0xFFFFu : 0xFFu;
    c->ZF = r == 0; c->SF = (r >> (bits - 1)) & 1; c->PF = parity((int)r);
}

/* op: 0 ADD 1 OR 4 AND 5 SUB 6 XOR 7 CMP (the /digit numbering) */
static int alu(CPU *c, int op, uint32_t a, uint32_t b, int bits) {
    uint32_t mask = bits == 16 ? 0xFFFFu : 0xFFu, sign = 1u << (bits - 1), r;
    if (op == 0) { r = a + b; c->CF = r > mask; c->OF = ((a ^ r) & (b ^ r) & sign) != 0; }
    else if (op == 5 || op == 7) { r = a - b; c->CF = a < b; c->OF = ((a ^ b) & (a ^ r) & sign) != 0; }
    else if (op == 1 || op == 4 || op == 6) { r = op == 1 ? (a | b) : op == 4 ? (a & b) : (a ^ b); c->CF = c->OF = 0; }
    else cpu_fail(c, "unsupported ALU operation /%d", op);
    r &= mask;
    set_zsp(c, r, bits);
    return (int)r;
}

static int cond(const CPU *c, int cc) {
    int base;
    switch (cc >> 1) {
    case 0: base = c->OF; break;
    case 1: base = c->CF; break;
    case 2: base = c->ZF; break;
    case 3: base = c->CF || c->ZF; break;
    case 4: base = c->SF; break;
    case 5: base = c->PF; break;
    case 6: base = c->SF != c->OF; break;
    default: base = c->ZF || (c->SF != c->OF); break;
    }
    return (base != 0) != ((cc & 1) != 0);
}

static void interrupt(CPU *c, int n) {
    int ah = cpu_get_reg(c, 4, 8);
    if (n == 0x21 && ah == 0x02) sb_addc(&c->out, (char)cpu_get_reg(c, 2, 8));
    else if (n == 0x21 && ah == 0x09) {
        int a = c->r[R_DX], cnt = 0;
        while (rd8(c, a) != '$' && cnt < 65536) { sb_addc(&c->out, (char)rd8(c, a)); a++; cnt++; }
    } else if ((n == 0x21 && ah == 0x4C) || n == 0x20) {
        c->exit_code = n == 0x21 ? cpu_get_reg(c, 0, 8) : 0;
        c->halted = 1;
    } else cpu_fail(c, "unsupported interrupt INT %02Xh AH=%02Xh", n, ah);
}

static void group3(CPU *c, int op) {
    int bits = op == 0xF6 ? 8 : 16;
    Loc loc; int sub = modrm(c, &loc);
    int64_t mask = (1LL << bits) - 1;
    int64_t v = read_rm(c, loc, bits);
    if (sub == 2) write_rm(c, loc, bits, (int)~v);
    else if (sub == 3) {
        int64_t r = (-v) & mask;
        write_rm(c, loc, bits, (int)r); set_zsp(c, (uint32_t)r, bits);
        c->CF = v != 0; c->OF = v == (1LL << (bits - 1));
    } else if (sub == 4 || sub == 5) {
        int64_t acc = cpu_get_reg(c, 0, bits), res; int over;
        if (sub == 4) { res = acc * v; over = (res >> bits) != 0; }
        else {
            res = (int64_t)signed_of((int)acc, bits) * signed_of((int)v, bits);
            over = res != signed_of((int)(res & mask), bits);
        }
        res &= (1LL << (2 * bits)) - 1;
        if (bits == 8) c->r[R_AX] = (uint16_t)res;
        else { c->r[R_AX] = (uint16_t)(res & 0xFFFF); c->r[R_DX] = (uint16_t)(res >> 16); }
        c->CF = c->OF = over;
    } else if (sub == 6 || sub == 7) {
        if (v == 0) cpu_fail(c, "divide error: division by zero");
        int64_t num = bits == 8 ? c->r[R_AX] : (((int64_t)c->r[R_DX] << 16) | c->r[R_AX]);
        int64_t q, rem, lim;
        if (sub == 6) { q = num / v; rem = num % v; lim = mask; }
        else {
            int64_t n = bits == 8 ? signed_of((int)num, 16) : (int64_t)(int32_t)(uint32_t)num;
            int64_t d = signed_of((int)v, bits);
            q = n / d; rem = n - q * d;                      /* C division truncates toward zero */
            lim = (1LL << (bits - 1)) - 1;
        }
        if (q > lim || (sub == 7 && q < -lim - 1)) cpu_fail(c, "divide error: quotient overflow");
        if (bits == 8) { set_reg(c, 0, 8, (int)q); set_reg(c, 4, 8, (int)rem); }
        else { c->r[R_AX] = (uint16_t)(q & 0xFFFF); c->r[R_DX] = (uint16_t)(rem & 0xFFFF); }
    } else cpu_fail(c, "unsupported opcode %02X /%d", op, sub);
}

static void step(CPU *c) {
    int start = c->ip;
    c->fetched = 0;
    int op = fetch8(c);
    Loc loc;
    if (op < 0x40 && (op & 7) < 4 && (((op >> 3) & 7) != 2 && ((op >> 3) & 7) != 3)) {
        int aop = (op >> 3) & 7, bits = (op & 1) == 0 ? 8 : 16;
        int reg = modrm(c, &loc);
        if (op & 2) {
            int res = alu(c, aop, (uint32_t)cpu_get_reg(c, reg, bits), (uint32_t)read_rm(c, loc, bits), bits);
            if (aop != 7) set_reg(c, reg, bits, res);
        } else {
            int res = alu(c, aop, (uint32_t)read_rm(c, loc, bits), (uint32_t)cpu_get_reg(c, reg, bits), bits);
            if (aop != 7) write_rm(c, loc, bits, res);
        }
    } else if (op >= 0x40 && op <= 0x4F) {                  /* INC/DEC r16 (CF unchanged) */
        int i = op & 7, cf = c->CF;
        c->r[i] = (uint16_t)alu(c, op < 0x48 ? 0 : 5, c->r[i], 1, 16);
        c->CF = cf;
    } else if (op >= 0x50 && op <= 0x57) push(c, c->r[op & 7]);
    else if (op >= 0x58 && op <= 0x5F) c->r[op & 7] = (uint16_t)pop(c);
    else if (op >= 0x70 && op <= 0x7F) {                    /* Jcc rel8 */
        int d = signed_of(fetch8(c), 8);
        if (cond(c, op & 0xF)) c->ip = (uint16_t)(c->ip + d);
    } else if (op == 0x80 || op == 0x81 || op == 0x83) {    /* ALU r/m, imm */
        int bits = op == 0x80 ? 8 : 16;
        int sub = modrm(c, &loc);
        int imm = op == 0x81 ? fetch16(c) : fetch8(c);
        if (op == 0x83) imm = signed_of(imm, 8) & 0xFFFF;
        int res = alu(c, sub, (uint32_t)read_rm(c, loc, bits), (uint32_t)imm, bits);
        if (sub != 7) write_rm(c, loc, bits, res);
    } else if (op >= 0x88 && op <= 0x8B) {                  /* MOV */
        int bits = (op & 1) == 0 ? 8 : 16;
        int reg = modrm(c, &loc);
        if (op & 2) set_reg(c, reg, bits, read_rm(c, loc, bits));
        else write_rm(c, loc, bits, cpu_get_reg(c, reg, bits));
    } else if (op == 0x90) { /* NOP */ }
    else if (op == 0x98) c->r[R_AX] = (uint16_t)signed_of(c->r[R_AX] & 0xFF, 8);
    else if (op == 0x99) c->r[R_DX] = (c->r[R_AX] & 0x8000) ? 0xFFFF : 0;
    else if (op >= 0xB0 && op <= 0xB7) set_reg(c, op & 7, 8, fetch8(c));
    else if (op >= 0xB8 && op <= 0xBF) c->r[op & 7] = (uint16_t)fetch16(c);
    else if (op == 0xC3) c->ip = (uint16_t)pop(c);
    else if (op == 0xC6 || op == 0xC7) {                    /* MOV r/m, imm */
        int bits = op == 0xC6 ? 8 : 16;
        modrm(c, &loc);
        write_rm(c, loc, bits, bits == 8 ? fetch8(c) : fetch16(c));
    } else if (op == 0xCD) interrupt(c, fetch8(c));
    else if (op == 0xE2) {                                  /* LOOP */
        int d = signed_of(fetch8(c), 8);
        c->r[R_CX]--;
        if (c->r[R_CX]) c->ip = (uint16_t)(c->ip + d);
    } else if (op == 0xE8) {                                /* CALL rel16 */
        int d = signed_of(fetch16(c), 16);
        push(c, c->ip); c->ip = (uint16_t)(c->ip + d);
    } else if (op == 0xEB) { int d = signed_of(fetch8(c), 8); c->ip = (uint16_t)(c->ip + d); }
    else if (op == 0xF4) c->halted = 1;
    else if (op == 0xF6 || op == 0xF7) group3(c, op);
    else if (op == 0xFE || op == 0xFF) {
        int bits = op == 0xFE ? 8 : 16;
        int sub = modrm(c, &loc);
        if (sub != 0 && sub != 1) cpu_fail(c, "unsupported opcode %02X /%d at %04Xh", op, sub, start);
        int cf = c->CF;
        write_rm(c, loc, bits, alu(c, sub == 0 ? 0 : 5, (uint32_t)read_rm(c, loc, bits), 1, bits));
        c->CF = cf;
    } else cpu_fail(c, "unsupported opcode %02Xh at %04Xh", op, start);
}

char *cpu_state(const CPU *c) {
    static const char *N[8] = {"AX", "CX", "DX", "BX", "SP", "BP", "SI", "DI"};
    SB b; sb_init(&b);
    for (int i = 0; i < 8; i++) sb_addf(&b, "%s%s=%04X", i ? " " : "", N[i], c->r[i]);
    sb_add(&b, "  flags:");
    int any = 0;
    const struct { const char *n; int v; } F[] = {{"CF", c->CF}, {"PF", c->PF}, {"ZF", c->ZF}, {"SF", c->SF}, {"OF", c->OF}};
    for (int i = 0; i < 5; i++) if (F[i].v) { sb_addf(&b, "%s%s", any ? " " : "", F[i].n); any = 1; }
    if (!any) sb_add(&b, "-");
    return sb_take(&b);
}

int cpu_run(CPU *c, int trace) {
    if (setjmp(c->jb)) return -1;
    while (!c->halted) {
        if (c->steps >= c->max_steps) cpu_fail(c, "step limit reached (infinite loop?)");
        c->steps++;
        int ip0 = c->ip;
        step(c);
        if (trace) {
            char raw[64] = "";
            for (int k = 0; k < c->fetched && k < 10; k++) { char h[8]; snprintf(h, sizeof h, k ? " %02X" : "%02X", c->mem[(ip0 + k) & 0xFFFF]); strcat(raw, h); }
            char *st = cpu_state(c);
            sl_addf(&c->trace, "%04X  %-12s %s", ip0, raw, st);
            free(st);
        }
    }
    return 0;
}
