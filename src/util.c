#include "util.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *xrealloc(void *p, size_t n) {
    p = realloc(p, n);
    if (!p) { fputs("out of memory\n", stderr); exit(2); }
    return p;
}
char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    return memcpy(xrealloc(NULL, n), s, n);
}
void sb_init(SB *b) { b->cap = 64; b->len = 0; b->s = xrealloc(NULL, b->cap); b->s[0] = 0; }
void sb_free(SB *b) { free(b->s); b->s = NULL; b->len = b->cap = 0; }
void sb_addn(SB *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        while (b->len + n + 1 > b->cap) b->cap *= 2;
        b->s = xrealloc(b->s, b->cap);
    }
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}
void sb_add(SB *b, const char *s) { sb_addn(b, s, strlen(s)); }
void sb_addc(SB *b, char c) { sb_addn(b, &c, 1); }
void sb_addf(SB *b, const char *fmt, ...) {
    va_list ap; char tmp[1024];
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof tmp) { sb_addn(b, tmp, (size_t)n); return; }
    char *big = xrealloc(NULL, (size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    sb_addn(b, big, (size_t)n);
    free(big);
}
char *sb_take(SB *b) { char *s = b->s; b->s = NULL; b->len = b->cap = 0; return s; }

void sl_init(SL *l) { l->v = NULL; l->n = l->cap = 0; }
void sl_free(SL *l) {
    for (int i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v); l->v = NULL; l->n = l->cap = 0;
}
void sl_add(SL *l, const char *s) {
    if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 16; l->v = xrealloc(l->v, (size_t)l->cap * sizeof *l->v); }
    l->v[l->n++] = xstrdup(s);
}
void sl_addf(SL *l, const char *fmt, ...) {
    va_list ap; char tmp[1024];
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    sl_add(l, tmp);
}
char *sl_join(const SL *l, const char *sep) {
    SB b; sb_init(&b);
    for (int i = 0; i < l->n; i++) { if (i) sb_add(&b, sep); sb_add(&b, l->v[i]); }
    return sb_take(&b);
}
char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    return s;
}
int ci_eq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) return 0;
    return *a == *b;
}
