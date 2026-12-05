/*
 * scanner.c -- the scanning engine behind the Scanner driver.
 * See scanner.h for the interface and semantics.
 */

#ifdef __KERNEL__
#include <linux/slab.h>
#include <linux/string.h>
#define scanner_free(p) kfree(p)
#else
#include <stdlib.h>
#include <string.h>
#ifdef SCANNER_USE_UFREE
#include "ucompat.h"
#define scanner_free(p) u_free(p)   /* udriver builds: count frees */
#else
#define scanner_free(p) free(p)
#endif
#endif

#include "scanner.h"

void sepset_set(SepSet *set, const char *chars, size_t n) {
  size_t i;                     /* C89 style: kernels before 5.18 use gnu89 */
  memset(set->is, 0, sizeof(set->is));
  for (i = 0; i < n; i++)
    set->is[(unsigned char)chars[i]] = true;
}

void scanner_init(Scanner *s, const SepSet *seps) {
  s->seps = *seps;
  s->data = NULL;
  s->len = 0;
  s->at.pos = 0;
  s->at.done = true;            /* no data yet: reads return -1 */
  s->expect_seps = false;
}

void scanner_destroy(Scanner *s) {
  scanner_free(s->data);
  s->data = NULL;
  s->len = 0;
  s->at.pos = 0;
  s->at.done = true;
}

void scanner_expect_seps(Scanner *s) {
  s->expect_seps = true;
}

void scanner_write(Scanner *s, char *buf, size_t len) {
  if (s->expect_seps) {
    sepset_set(&s->seps, buf, len);
    s->expect_seps = false;
    scanner_free(buf);
    return;
  }
  scanner_free(s->data);        /* writes are not cumulative */
  s->data = buf;
  s->len = len;
  s->at.pos = 0;
  s->at.done = (len == 0);      /* empty data has no tokens */
}

static bool is_sep(const Scanner *s, char c) {
  return s->seps.is[(unsigned char)c];
}

ssize_t scanner_read(Scanner *s, size_t count, const char **chunk) {
  size_t start = s->at.pos;
  size_t n = 0;

  *chunk = NULL;
  if (s->at.done)
    return SCANNER_END_OF_DATA;
  if (count == 0)
    return SCANNER_END_OF_TOKEN; /* nothing requested; nothing changes */

  /* Take up to count bytes of the current token. */
  while (n < count && start + n < s->len && !is_sep(s, s->data[start + n]))
    n++;
  if (n > 0) {
    *chunk = s->data + start;
    s->at.pos += n;
    return (ssize_t)n;
  }

  /* We're at a separator or at the end of data: the token ends here. */
  if (s->at.pos < s->len)
    s->at.pos++;                /* consume the separator */
  else
    s->at.done = true;          /* that was the last token */
  return SCANNER_END_OF_TOKEN;
}

ScanPos scanner_tell(const Scanner *s) {
  return s->at;
}

void scanner_seek(Scanner *s, ScanPos at) {
  s->at = at;
}
