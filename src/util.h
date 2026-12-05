/* util.h - tiny dynamic string / string-list helpers shared by all modules. */
#ifndef UTIL_H
#define UTIL_H
#include <stddef.h>

typedef struct { char *s; size_t len, cap; } SB;      /* growable string */
void sb_init(SB *b);
void sb_free(SB *b);
void sb_add(SB *b, const char *s);
void sb_addn(SB *b, const char *s, size_t n);
void sb_addc(SB *b, char c);
void sb_addf(SB *b, const char *fmt, ...);
char *sb_take(SB *b);                                  /* detach the buffer */

typedef struct { char **v; int n, cap; } SL;          /* list of owned strings */
void sl_init(SL *l);
void sl_free(SL *l);
void sl_add(SL *l, const char *s);
void sl_addf(SL *l, const char *fmt, ...);
char *sl_join(const SL *l, const char *sep);           /* malloc'd */

char *xstrdup(const char *s);
char *trim(char *s);                                   /* trims in place, returns s+skip */
int   ci_eq(const char *a, const char *b);             /* case-insensitive equal */
#endif
