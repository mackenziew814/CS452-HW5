/*
 * UTestScanner.c -- user-space (U) harness for the scanning engine.
 *
 *   ./UTestScanner       run the engine tests
 *   ./UTestScanner -t    behave like TryScanner.c (separator ":"),
 *                        reading lines from stdin, using the engine
 *                        directly instead of /dev/Scanner
 *
 * Each test renders the sequence of read() results as a transcript:
 *   [xyz]  a chunk of a token (non-printable bytes as \xHH)
 *   |      end of token (read returned 0)
 *   $      end of data  (read returned -1)
 * so "a::b" with separator ":" scans as "[a]||[b]|$".
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "scanner.h"

/* A string literal and its length, so embedded NULs are kept. */
#define S(lit) lit, sizeof(lit) - 1

static int failures = 0;
static int tests = 0;

static char *copy(const char *p, size_t n) {
  char *q = malloc(n ? n : 1);
  if (!q) {
    perror("malloc");
    exit(2);
  }
  memcpy(q, p, n);
  return q;
}

/* Write n bytes to the scanner, as the driver's write() will. */
static void put(Scanner *s, const char *p, size_t n) {
  scanner_write(s, copy(p, n), n);
}

/* Set separators, as ioctl(fd,0,0) followed by write() will. */
static void put_seps(Scanner *s, const char *p, size_t n) {
  scanner_expect_seps(s);
  put(s, p, n);
}

/* Append a rendered chunk to out (which has room for anything). */
static void render(char *out, const char *chunk, ssize_t n) {
  char *o = out + strlen(out);
  if (n > 0) {
    *o++ = '[';
    for (ssize_t i = 0; i < n; i++) {
      unsigned char c = chunk[i];
      if (isprint(c) && c != '[' && c != ']' && c != '\\')
        *o++ = c;
      else
        o += sprintf(o, "\\x%02X", c);
    }
    *o++ = ']';
  } else
    *o++ = n == 0 ? '|' : '$';
  *o = 0;
}

/* Read until end of data (or a safety limit) and return the transcript. */
static char *scan_all(Scanner *s, size_t count) {
  enum { limit = 1000 };
  static char out[limit * 8];
  out[0] = 0;
  for (int i = 0; i < limit; i++) {
    const char *chunk;
    ssize_t n = scanner_read(s, count, &chunk);
    render(out, chunk, n);
    if (n < 0)
      return out;
  }
  strcat(out, "...(no end of data)");
  return out;
}

static void expect(const char *name, const char *got, const char *want) {
  tests++;
  if (strcmp(got, want) == 0) {
    printf("ok   %s\n", name);
    return;
  }
  failures++;
  printf("FAIL %s\n     want: %s\n     got:  %s\n", name, want, got);
}

/* One complete scan: fresh instance, given separators and data. */
static void check(const char *name,
                  const char *seps, size_t nseps,
                  const char *data, size_t ndata,
                  size_t count, const char *want) {
  SepSet none;
  Scanner s;
  sepset_set(&none, NULL, 0);
  scanner_init(&s, &none);
  put_seps(&s, seps, nseps);
  put(&s, data, ndata);
  expect(name, scan_all(&s, count), want);
  scanner_destroy(&s);
}

/* The driver's default separators: space, tab, newline, colon. */
static const char defaults[] = " \t\n:";

static void tests_basic(void) {
  check("simple tokens",      S(":"), S("a:bc"),    100, "[a]|[bc]|$");
  check("single token",       S(":"), S("abc"),     100, "[abc]|$");
  check("consecutive seps",   S(":"), S("a::b"),    100, "[a]||[b]|$");
  check("leading sep",        S(":"), S(":a"),      100, "|[a]|$");
  check("trailing sep",       S(":"), S("a:"),      100, "[a]||$");
  check("only a sep",         S(":"), S(":"),       100, "||$");
  check("empty data",         S(":"), S(""),        100, "$");
  check("several seps",       S(" ,"), S("a,b c"),  100, "[a]|[b]|[c]|$");
  check("no separators",      S(""),  S("a:b c"),   100, "[a:b c]|$");
  check("passwd-like line",   S(":"), S("u:x:1000:1000::/home/u:/bin/bash"),
        100, "[u]|[x]|[1000]|[1000]||[/home/u]|[/bin/bash]|$");
}

static void tests_partial_reads(void) {
  check("token longer than count", S(":"), S("abcde"),   2, "[ab][cd][e]|$");
  check("token equal to count",    S(":"), S("abcd:e"),  4, "[abcd]|[e]|$");
  check("count of 1",              S(":"), S("ab:c"),    1, "[a][b]|[c]|$");
}

static void tests_state(void) {
  SepSet seps;
  Scanner s;
  const char *chunk;
  char got[100];

  sepset_set(&seps, S(defaults));

  /* Reading before any write is end of data. */
  scanner_init(&s, &seps);
  expect("read before any write", scan_all(&s, 100), "$");

  /* Default separators apply when none are set. */
  put(&s, S("a b\tc\nd:e"));
  expect("default separators", scan_all(&s, 100), "[a]|[b]|[c]|[d]|[e]|$");

  /* End of data repeats. */
  snprintf(got, sizeof(got), "%zd %zd",
           scanner_read(&s, 100, &chunk), scanner_read(&s, 100, &chunk));
  expect("end of data repeats", got, "-1 -1");

  /* A new write restarts, even mid-scan. */
  put(&s, S("one two"));
  scanner_read(&s, 2, &chunk);  /* "on" */
  put(&s, S("x y"));
  expect("write restarts the scan", scan_all(&s, 100), "[x]|[y]|$");

  /* count == 0 returns 0 and changes nothing. */
  put(&s, S("ab"));
  snprintf(got, sizeof(got), "%zd", scanner_read(&s, 0, &chunk));
  expect("count 0 returns 0", got, "0");
  expect("count 0 changes nothing", scan_all(&s, 100), "[ab]|$");

  /* tell/seek undo a read (the driver uses this if copy_to_user fails). */
  put(&s, S("abc def"));
  ScanPos at = scanner_tell(&s);
  scanner_read(&s, 100, &chunk);
  scanner_seek(&s, at);
  expect("seek undoes a read", scan_all(&s, 100), "[abc]|[def]|$");

  scanner_destroy(&s);
}

/* Mimic TryScanner.c, but on the engine instead of /dev/Scanner. */
static int try_mode(void) {
  enum { max = 100 };
  char buf[max + 1];
  SepSet seps;
  Scanner s;
  sepset_set(&seps, S(defaults));
  scanner_init(&s, &seps);
  put_seps(&s, S(":"));
  for (char *line; scanf("%m[^\n]\n", &line) != EOF;) {
    size_t len = strlen(line);
    scanner_write(&s, line, len);   /* engine takes ownership of line */
    for (;;) {
      const char *chunk;
      ssize_t n = scanner_read(&s, max, &chunk);
      if (n < 0)
        break;
      memcpy(buf, chunk ? chunk : "", n);
      buf[n] = 0;
      printf("%s%s", buf, n ? "" : "\n");
    }
  }
  scanner_destroy(&s);
  return 0;
}

int main(int argc, char *argv[]) {
  if (argc > 1 && strcmp(argv[1], "-t") == 0)
    return try_mode();
  tests_basic();
  tests_partial_reads();
  tests_state();
  printf("%d/%d tests passed\n", tests - failures, tests);
  return failures ? 1 : 0;
}
