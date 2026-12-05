/*
 * main.c - command line interface for the 8086 one-pass assembler / simulator / calculator.
 *   onepass asm  prog.asm [-o prog.com] [--lst prog.lst] [--origin N]
 *   onepass run  prog.asm [--trace] [--origin N]
 *   onepass calc "(7+3)*4 % 6" [--show-asm] [--trace]
 *   onepass calc                       (interactive)
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "assembler.h"
#include "calculator.h"
#include "simulator.h"

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return NULL; }
    SB b; sb_init(&b);
    char buf[4096]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) sb_addn(&b, buf, n);
    fclose(f);
    return sb_take(&b);
}

static void report(const Assembly *a, int show_log) {
    char *l = asm_listing_text(a), *s = asm_symbol_table_text(a);
    printf("%s\n\n%s\n", l, s);
    free(l); free(s);
    if (show_log && a->fixup_log.n) {
        char *j = sl_join(&a->fixup_log, "\n");
        printf("\nFORWARD-REFERENCE / BACKPATCH LOG\n%s\n", j);
        free(j);
    }
}

static void print_errors(const Assembly *a, const char *prefix) {
    char *j = sl_join(&a->errors, "\n");
    fprintf(stderr, "%s%s\n", prefix, j);
    free(j);
}

static int cmd_asm(const char *file, const char *output, const char *lst, int origin) {
    char *src = read_file(file);
    if (!src) return 1;
    Assembly *a = asm_assemble(src, origin);
    free(src);
    report(a, 1);
    if (a->errors.n) { print_errors(a, "\nERRORS:\n"); asm_free(a); return 1; }
    if (output) {
        FILE *f = fopen(output, "wb");
        if (!f) { fprintf(stderr, "cannot write %s\n", output); asm_free(a); return 1; }
        fwrite(a->image, 1, (size_t)a->len, f); fclose(f);
        printf("\nwrote %d bytes to %s\n", a->len, output);
    }
    if (lst) {
        FILE *f = fopen(lst, "w");
        if (f) {
            char *l = asm_listing_text(a), *s = asm_symbol_table_text(a);
            fprintf(f, "%s\n\n%s\n", l, s);
            free(l); free(s); fclose(f);
        }
    }
    asm_free(a);
    return 0;
}

static int cmd_run(const char *file, int trace, int origin) {
    char *src = read_file(file);
    if (!src) return 1;
    Assembly *a = asm_assemble(src, origin);
    free(src);
    if (a->errors.n) { print_errors(a, "ERRORS:\n"); asm_free(a); return 1; }
    CPU *cpu = malloc(sizeof *cpu);
    cpu_init(cpu, a->image, a->len, a->origin, 1000000);
    int rc = cpu_run(cpu, trace);
    if (rc != 0) fprintf(stderr, "runtime error: %s\n", cpu->err);
    if (trace) for (int i = 0; i < cpu->trace.n; i++) puts(cpu->trace.v[i]);
    int code = 1;
    if (rc == 0) {
        size_t n = cpu->out.len;
        printf("%s%s", cpu->out.s, (n && cpu->out.s[n - 1] == '\n') ? "" : "\n");
        char *st = cpu_state(cpu);
        printf("[halted after %ld instructions]  %s\n", cpu->steps, st);
        free(st);
        code = cpu->exit_code;
    }
    cpu_free(cpu); free(cpu); asm_free(a);
    return code;
}

static int run_expr(const char *expr, int show_asm, int trace) {
    CalcResult r;
    int st = calc_evaluate(expr, trace, &r);
    if (st != CALC_OK) { printf("error: %s\n", r.error); calc_result_free(&r); return 0; }
    if (show_asm) {
        printf("%s\n", r.asm_source);
        report(r.assembly, 0);
        if (r.assembly->fixup_log.n) {
            char *j = sl_join(&r.assembly->fixup_log, "\n");
            printf("\n%s\n", j);
            free(j);
        }
    }
    if (trace) for (int i = 0; i < r.cpu->trace.n; i++) puts(r.cpu->trace.v[i]);
    printf("%s = %d\n", expr, r.value);
    calc_result_free(&r);
    return 1;
}

static void usage(void) {
    fputs("usage: onepass asm FILE [-o OUT.com] [--lst OUT.lst] [--origin N]\n"
          "       onepass run FILE [--trace] [--origin N]\n"
          "       onepass calc [EXPRESSION...] [--show-asm] [--trace]\n", stderr);
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(); return 2; }
    const char *cmd = argv[1];
    if (strcmp(cmd, "calc") == 0) {
        int show_asm = 0, trace = 0, after_dd = 0;
        SB e; sb_init(&e);
        for (int i = 2; i < argc; i++) {
            if (!after_dd && strcmp(argv[i], "--") == 0) after_dd = 1;
            else if (!after_dd && strcmp(argv[i], "--show-asm") == 0) show_asm = 1;
            else if (!after_dd && strcmp(argv[i], "--trace") == 0) trace = 1;
            else { if (e.len) sb_addc(&e, ' '); sb_add(&e, argv[i]); }
        }
        if (e.len) { int ok = run_expr(e.s, show_asm, trace); sb_free(&e); return ok ? 0 : 1; }
        sb_free(&e);
        puts("8086 one-pass calculator. Operators: + - * / % ( ).  Empty line or 'q' quits.");
        char line[1024];
        for (;;) {
            fputs("calc> ", stdout); fflush(stdout);
            if (!fgets(line, sizeof line, stdin)) break;
            char *t = trim(line);
            if (!*t || ci_eq(t, "q") || ci_eq(t, "quit") || ci_eq(t, "exit")) break;
            run_expr(t, show_asm, trace);
        }
        return 0;
    }
    if (strcmp(cmd, "asm") == 0 || strcmp(cmd, "run") == 0) {
        const char *file = NULL, *out = NULL, *lst = NULL; int trace = 0, origin = 0x100;
        for (int i = 2; i < argc; i++) {
            if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) && i + 1 < argc) out = argv[++i];
            else if (strcmp(argv[i], "--lst") == 0 && i + 1 < argc) lst = argv[++i];
            else if (strcmp(argv[i], "--origin") == 0 && i + 1 < argc) origin = (int)strtol(argv[++i], NULL, 0);
            else if (strcmp(argv[i], "--trace") == 0) trace = 1;
            else if (!file) file = argv[i];
            else { usage(); return 2; }
        }
        if (!file) { usage(); return 2; }
        return strcmp(cmd, "asm") == 0 ? cmd_asm(file, out, lst, origin) : cmd_run(file, trace, origin);
    }
    usage();
    return 2;
}
