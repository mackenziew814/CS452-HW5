/*
 * UTestDriver.c -- user-space (U) tests for the driver model.
 *
 * Exercises udriver.c (u_open, u_ioctl, u_write, u_read, u_release)
 * exactly as a process would exercise the real driver through
 * open/ioctl/write/read/close. Nothing here touches the kernel.
 *
 *   ./UTestDriver       run every test; exit status 0 iff all pass
 *   ./UTestDriver -v    also print the driver's log messages
 *
 * Transcripts use the notation in scancases.h:
 *   [xyz] chunk   | end of token   $ end of data   <E..> an error
 *
 * Every test group is followed by a leak check: the number of
 * outstanding allocations must return to what it was before.
 */

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scancases.h"
#include "ucompat.h"
#include "udriver.h"

static int tests = 0;
static int failures = 0;

/* ---------- reporting ---------- */

static void result(bool ok, const char *name, const char *detail) {
  tests++;
  if (ok) {
    printf("ok   %s\n", name);
    return;
  }
  failures++;
  printf("FAIL %s\n%s", name, detail ? detail : "");
}

static void expect_str(const char *name, const char *got, const char *want) {
  char detail[1024];
  snprintf(detail, sizeof(detail),
           "     want: %s\n     got:  %s\n", want, got);
  result(strcmp(got, want) == 0, name, detail);
}

static void expect_long(const char *name, long got, long want) {
  char detail[128];
  snprintf(detail, sizeof(detail),
           "     want: %ld\n     got:  %ld\n", want, got);
  result(got == want, name, detail);
}

/* Expect an error code, and that the driver logged a message about it. */
static void expect_err(const char *name, long got, long want,
                       const char *logged) {
  char detail[512];
  bool ok = got == want && strstr(u_last_log(), logged);
  snprintf(detail, sizeof(detail),
           "     want: %ld, log mentioning \"%s\"\n"
           "     got:  %ld, log \"%s\"\n",
           want, logged, got, u_last_log());
  result(ok, name, detail);
  if (ok)
    printf("       (logged: \"%s\")\n", u_last_log());
}

/* ---------- a growable string, for transcripts ---------- */

typedef struct {
  char *s;
  size_t len, cap;
} Str;

static void str_add(Str *b, const char *p, size_t n) {
  if (b->len + n + 1 > b->cap) {
    b->cap = 2 * (b->len + n + 1);
    b->s = realloc(b->s, b->cap);
    if (!b->s) {
      perror("realloc");
      exit(2);
    }
  }
  memcpy(b->s + b->len, p, n);
  b->len += n;
  b->s[b->len] = 0;
}

static void str_printf(Str *b, const char *fmt, ...) {
  char tmp[64];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
  va_end(ap);
  str_add(b, tmp, (size_t)n);
}

/* Append the transcript form of one u_read result. */
static void render(Str *b, const char *buf, ssize_t n) {
  if (n > 0) {
    str_add(b, "[", 1);
    for (ssize_t i = 0; i < n; i++) {
      unsigned char c = buf[i];
      if (isprint(c) && c != '[' && c != ']' && c != '\\')
        str_add(b, (char *)&c, 1);
      else
        str_printf(b, "\\x%02X", c);
    }
    str_add(b, "]", 1);
  } else if (n == 0)
    str_add(b, "|", 1);
  else if (n == -1)
    str_add(b, "$", 1);
  else
    str_printf(b, "<E%zd>", n);
}

/*
 * The transcript buffers scan_all and scan_n reuse between calls.
 * Their results stay valid until the next call; main frees them at
 * the end, so valgrind sees nothing left behind.
 */
static Str scan_all_out, scan_n_out;

static void free_transcripts(void) {
  free(scan_all_out.s);
  free(scan_n_out.s);
  scan_all_out = scan_n_out = (Str){0};
}

/* Read until end of data (or an error, or a safety limit). */
static char *scan_all(UFile *f, size_t count) {
  Str *out = &scan_all_out;
  char *buf = malloc(count ? count : 1);
  if (!buf) {
    perror("malloc");
    exit(2);
  }
  out->len = 0;
  str_add(out, "", 0);
  for (int i = 0; i < 10000; i++) {
    ssize_t n = u_read(f, buf, count);
    render(out, buf, n);
    if (n < 0) {
      free(buf);
      return out->s;
    }
  }
  free(buf);
  str_add(out, "...(no end of data)", 19);
  return out->s;
}

/* Read just n results (not necessarily to end of data). */
static char *scan_n(UFile *f, size_t count, int n) {
  Str *out = &scan_n_out;
  char buf[256];
  out->len = 0;
  str_add(out, "", 0);
  for (int i = 0; i < n; i++)
    render(out, buf, u_read(f, buf, count));
  return out->s;
}

/* ---------- helpers that act like a client process ---------- */

static UFile *xopen(void) {
  UFile *f;
  int err = u_open(&f);
  if (err) {
    printf("FATAL: u_open failed (%d)\n", err);
    exit(2);
  }
  return f;
}

/* ioctl(fd, 0, 0) then write(fd, seps, n), checking both. */
static bool set_seps(UFile *f, const char *seps, size_t n) {
  return u_ioctl(f, U_IOCTL_SEPS, 0) == 0 &&
         u_write(f, seps, n) == (ssize_t)n;
}

static bool put(UFile *f, const char *data, size_t n) {
  return u_write(f, data, n) == (ssize_t)n;
}

/* ---------- test groups ---------- */

static void test_cases(void) {
  for (int i = 0; i < N_SCAN_CASES; i++) {
    const ScanCase *c = &scan_cases[i];
    UFile *f = xopen();
    if (!set_seps(f, c->seps, c->nseps) || !put(f, c->data, c->ndata))
      result(false, c->name, "     setup write failed\n");
    else
      expect_str(c->name, scan_all(f, c->count), c->want);
    u_release(f);
  }
}

static void test_defaults(void) {
  UFile *f = xopen();
  expect_str("read before any write is end of data", scan_all(f, 100), "$");
  put(f, SC("a b\tc\nd:e"));
  expect_str("defaults: space, tab, newline, colon",
             scan_all(f, 100), "[a]|[b]|[c]|[d]|[e]|$");
  put(f, SC("a\rb,c"));
  expect_str("defaults: other bytes are not separators",
             scan_all(f, 100), "[a\\x0Db,c]|$");
  u_release(f);
}

static void test_ioctl(void) {
  UFile *f = xopen();

  set_seps(f, SC(","));
  put(f, SC("a,b c"));
  expect_str("ioctl 0: next write sets separators",
             scan_all(f, 100), "[a]|[b c]|$");
  put(f, SC("x,y"));
  expect_str("ioctl 0: separators persist for later data",
             scan_all(f, 100), "[x]|[y]|$");

  set_seps(f, SC(";"));
  put(f, SC("a,b;c"));
  expect_str("ioctl 0: new separators replace old ones",
             scan_all(f, 100), "[a,b]|[c]|$");

  expect_long("ioctl 0: arg is ignored", u_ioctl(f, 0, 12345), 0);
  put(f, SC("-"));
  put(f, SC("a-b"));
  expect_str("ioctl 0: with any arg, then seps, then data",
             scan_all(f, 100), "[a]|[b]|$");

  u_ioctl(f, 0, 0);
  u_ioctl(f, 0, 0);
  put(f, SC(":"));
  put(f, SC("a:b"));
  expect_str("ioctl 0 twice: only one write is separators",
             scan_all(f, 100), "[a]|[b]|$");

  set_seps(f, SC(":"));
  put(f, SC("ab:cd ef"));
  scan_n(f, 100, 2);                /* "ab", end of token */
  set_seps(f, SC(" "));
  /* "ab" and its ":" are consumed; the rest, "cd ef", is scanned
     with the new separator set. */
  expect_str("ioctl 0 mid-scan: data and position are kept",
             scan_all(f, 100), "[cd]|[ef]|$");

  expect_err("unknown ioctl request is rejected",
             u_ioctl(f, 1, 0), -ENOTTY, "unknown request 1");
  put(f, SC("p q"));
  expect_str("unknown ioctl request changes nothing",
             scan_all(f, 100), "[p]|[q]|$");

  set_seps(f, SC(""));
  put(f, SC("a b:c"));
  expect_str("ioctl 0 then empty write: no separators",
             scan_all(f, 100), "[a b:c]|$");

  u_release(f);
}

static void test_write(void) {
  UFile *f = xopen();

  expect_long("write returns count", u_write(f, SC("abc")), 3);
  expect_long("zero-length write returns 0", u_write(f, "", 0), 0);
  expect_str("zero-length write: no tokens", scan_all(f, 100), "$");

  put(f, SC("one two"));
  scan_n(f, 2, 1);                  /* "on" */
  put(f, SC("x y"));
  expect_str("write restarts the scan, even mid-token",
             scan_all(f, 100), "[x]|[y]|$");

  put(f, SC("keep me"));
  char *huge = calloc(1, U_MAX_WRITE + 1);
  expect_err("write too large is rejected",
             u_write(f, huge, U_MAX_WRITE + 1), -EFBIG, "too large");
  free(huge);
  expect_err("write with a bad buffer is rejected",
             u_write(f, NULL, 5), -EFAULT, "bad buffer");
  u_fail_alloc_after(1);
  expect_err("write when out of memory is rejected",
             u_write(f, SC("lost")), -ENOMEM, "out of memory");
  u_fail_copy_after(1);
  expect_err("write whose copy fails is rejected",
             u_write(f, SC("lost")), -EFAULT, "bad buffer");
  expect_str("failed writes leave the old data",
             scan_all(f, 100), "[keep]|[me]|$");

  u_ioctl(f, 0, 0);
  u_write(f, NULL, 1);              /* fails: -EFAULT */
  put(f, SC(","));                  /* still the separator write */
  put(f, SC("a,b"));
  expect_str("failed write keeps a pending ioctl 0",
             scan_all(f, 100), "[a]|[b]|$");

  /* The largest allowed write, read back as one chunk. */
  char *big = malloc(U_MAX_WRITE);
  char *back = malloc(U_MAX_WRITE);
  memset(big, 'x', U_MAX_WRITE);
  expect_long("largest allowed write succeeds",
              u_write(f, big, U_MAX_WRITE), (long)U_MAX_WRITE);
  ssize_t n1 = u_read(f, back, U_MAX_WRITE);
  ssize_t n2 = u_read(f, back, U_MAX_WRITE);
  ssize_t n3 = u_read(f, back, U_MAX_WRITE);
  expect_long("largest write: whole token in one read", n1,
              (long)U_MAX_WRITE);
  expect_long("largest write: bytes intact",
              memcmp(big, back, U_MAX_WRITE), 0);
  expect_long("largest write: then end of token", n2, 0);
  expect_long("largest write: then end of data", n3, -1);
  free(big);
  free(back);

  u_release(f);
}

static void test_read(void) {
  UFile *f = xopen();
  char buf[16];

  put(f, SC("ab"));
  expect_long("read with count 0 returns 0", u_read(f, buf, 0), 0);
  expect_str("read with count 0 changes nothing",
             scan_all(f, 100), "[ab]|$");

  expect_str("end of data repeats", scan_n(f, 100, 3), "$$$");

  put(f, SC("abcde"));
  expect_err("read into a bad buffer is rejected",
             u_read(f, NULL, 3), -EFAULT, "bad buffer");
  expect_str("failed read loses nothing", scan_all(f, 3), "[abc][de]|$");

  put(f, SC("abcde fg"));
  scan_n(f, 2, 1);                  /* "ab" */
  u_fail_copy_after(1);
  expect_err("read whose copy fails is rejected",
             u_read(f, buf, 2), -EFAULT, "bad buffer");
  expect_str("failed read mid-token resumes correctly",
             scan_all(f, 2), "[cd][e]|[fg]|$");

  put(f, SC("a"));
  expect_long("bad buffer is fine when nothing is copied (end of token)",
              (scan_n(f, 100, 1), u_read(f, NULL, 100)), 0);
  expect_long("bad buffer is fine when nothing is copied (end of data)",
              u_read(f, NULL, 100), -1);

  u_release(f);
}

static void test_instances(void) {
  UFile *a = xopen(), *b = xopen();

  set_seps(a, SC(","));
  put(a, SC("a1,a2,a3"));
  put(b, SC("b1 b2:b3"));           /* b keeps the defaults */
  Str got = {0};
  for (int i = 0; i < 4; i++) {
    char buf[8];
    render(&got, buf, u_read(a, buf, 100));
    str_add(&got, " ", 1);
    render(&got, buf, u_read(b, buf, 100));
    str_add(&got, " ", 1);
  }
  expect_str("two instances interleaved, different separators", got.s,
             "[a1] [b1] | | [a2] [b2] | | ");
  free(got.s);

  u_ioctl(a, 0, 0);
  put(b, SC("x y"));                /* a's ioctl must not affect b */
  expect_str("ioctl on one instance does not affect another",
             scan_all(b, 100), "[x]|[y]|$");
  put(a, SC(";"));                  /* a's separator write */

  UFile *c = xopen();
  put(c, SC("p q,r"));
  expect_str("new instance gets the defaults, not changed seps",
             scan_all(c, 100), "[p]|[q,r]|$");

  u_release(a);
  put(b, SC("still here"));
  expect_str("releasing one instance leaves the others working",
             scan_all(b, 100), "[still]|[here]|$");
  u_release(b);
  u_release(c);

  enum { many = 200 };
  UFile *fs[many];
  long before = u_outstanding();
  for (int i = 0; i < many; i++) {
    fs[i] = xopen();
    char data[16];
    int n = snprintf(data, sizeof(data), "t%d", i);
    put(fs[i], data, (size_t)n);
  }
  bool ok = true;
  for (int i = 0; i < many; i++) {
    char want[24], buf[16];
    snprintf(want, sizeof(want), "t%d", i);
    ssize_t n = u_read(fs[i], buf, sizeof(buf));
    ok = ok && n == (ssize_t)strlen(want) && memcmp(buf, want, n) == 0;
  }
  result(ok, "200 instances open at once keep their own data",
         "     an instance returned another's data\n");
  expect_long("200 instances: two allocations each while open",
              u_outstanding() - before, 2 * many);
  for (int i = 0; i < many; i++)
    u_release(fs[i]);
}

static void test_open_failure(void) {
  UFile *f = NULL;
  u_fail_alloc_after(1);
  expect_err("open when out of memory is rejected",
             u_open(&f), -ENOMEM, "out of memory");
  expect_long("failed open allocates nothing", u_outstanding(), 0);
}

/* ---------- threads ---------- */

enum { NTHREADS = 8, NTOKENS = 2000, TOKLEN = 7 };

typedef struct {
  UFile *f;
  size_t count;
  long bytes, ends;
  bool bad;
} Reader;

static void *reader(void *arg) {
  Reader *r = arg;
  char buf[TOKLEN];
  for (ssize_t n; (n = u_read(r->f, buf, r->count)) != -1;) {
    if (n < 0) {
      r->bad = true;
      break;
    }
    if (n == 0)
      r->ends++;
    for (ssize_t i = 0; i < n; i++)
      if (buf[i] < 'a' || buf[i] > 'g')
        r->bad = true;
    r->bytes += n;
  }
  return NULL;
}

static void test_threads_shared(void) {
  /* "abcdefg:abcdefg:...": NTOKENS tokens of TOKLEN bytes. */
  size_t len = NTOKENS * (TOKLEN + 1) - 1;
  char *data = malloc(len);
  for (size_t i = 0; i < len; i++)
    data[i] = (i % (TOKLEN + 1) == TOKLEN) ? ':' : 'a' + i % (TOKLEN + 1);

  UFile *f = xopen();
  put(f, data, len);
  pthread_t t[NTHREADS];
  Reader r[NTHREADS];
  for (int i = 0; i < NTHREADS; i++) {
    r[i] = (Reader){ .f = f, .count = 1 + i % 3 };
    pthread_create(&t[i], NULL, reader, &r[i]);
  }
  long bytes = 0, ends = 0;
  bool bad = false;
  for (int i = 0; i < NTHREADS; i++) {
    pthread_join(t[i], NULL);
    bytes += r[i].bytes;
    ends += r[i].ends;
    bad = bad || r[i].bad;
  }
  expect_long("8 threads sharing one instance: every byte read once",
              bytes, (long)NTOKENS * TOKLEN);
  expect_long("8 threads sharing one instance: every token ended once",
              ends, NTOKENS);
  result(!bad, "8 threads sharing one instance: no separators or errors",
         "     a reader saw a separator byte or an error\n");
  u_release(f);
  free(data);
}

static void *own_instance(void *arg) {
  bool *ok = arg;
  for (int round = 0; round < 300; round++) {
    UFile *f;
    if (u_open(&f)) {
      *ok = false;
      return NULL;
    }
    char sep = "-+=/"[round % 4];
    char data[32];
    int n = snprintf(data, sizeof(data), "r%d%cs%c", round, sep, sep);
    set_seps(f, &sep, 1);
    put(f, data, (size_t)n);
    char want[32];
    snprintf(want, sizeof(want), "[r%d]|[s]||$", round);
    Str got = {0};
    char buf[8];
    for (ssize_t m = 0; m != -1;) {
      m = u_read(f, buf, sizeof(buf));
      render(&got, buf, m);
      if (m < -1)
        break;
    }
    if (strcmp(got.s, want) != 0)
      *ok = false;
    free(got.s);
    u_release(f);
  }
  return NULL;
}

static void test_threads_separate(void) {
  pthread_t t[NTHREADS];
  bool ok[NTHREADS];
  for (int i = 0; i < NTHREADS; i++) {
    ok[i] = true;
    pthread_create(&t[i], NULL, own_instance, &ok[i]);
  }
  bool all = true;
  for (int i = 0; i < NTHREADS; i++) {
    pthread_join(t[i], NULL);
    all = all && ok[i];
  }
  result(all, "8 threads, 300 instances each, run concurrently",
         "     a thread saw a wrong transcript or a failed open\n");
}

/* ---------- fault-injection sweeps ---------- */

/* A full client session that tolerates any one failure. */
static void session(void) {
  UFile *f;
  char buf[4];
  if (u_open(&f))
    return;
  u_ioctl(f, 0, 0);
  u_write(f, SC(":"));
  u_write(f, SC("alpha:beta::gamma"));
  for (int i = 0; i < 100 && u_read(f, buf, sizeof(buf)) != -1; i++)
    ;
  u_write(f, SC("again:and again"));
  for (int i = 0; i < 100 && u_read(f, buf, sizeof(buf)) != -1; i++)
    ;
  u_release(f);
}

static void test_fault_sweeps(void) {
  bool ok = true;
  for (int k = 1; k <= 8; k++) {
    u_fail_alloc_after(k);
    session();
    u_fail_alloc_after(0);
    ok = ok && u_outstanding() == 0;
  }
  result(ok, "allocation failure at each step: no leaks",
         "     memory was leaked after an allocation failure\n");
  ok = true;
  for (int k = 1; k <= 20; k++) {
    u_fail_copy_after(k);
    session();
    u_fail_copy_after(0);
    ok = ok && u_outstanding() == 0;
  }
  result(ok, "copy failure at each step: no leaks",
         "     memory was leaked after a copy failure\n");
}

static void test_churn(void) {
  for (int i = 0; i < 5000; i++)
    session();
  expect_long("5000 open/write/read/release cycles: no leaks",
              u_outstanding(), 0);
}

/* ---------- main ---------- */

static void group(const char *title, void (*fn)(void)) {
  printf("\n== %s\n", title);
  long before = u_outstanding();
  fn();
  u_fail_alloc_after(0);
  u_fail_copy_after(0);
  char name[128];
  snprintf(name, sizeof(name), "%s: no leaked allocations", title);
  expect_long(name, u_outstanding(), before);
}

int main(int argc, char *argv[]) {
  bool verbose = argc > 1 && strcmp(argv[1], "-v") == 0;
  u_log_quiet(!verbose);
  u_init();

  group("table of scanning cases (scancases.h)", test_cases);
  group("default separators", test_defaults);
  group("ioctl", test_ioctl);
  group("write", test_write);
  group("read", test_read);
  group("multiple instances", test_instances);
  group("open failure", test_open_failure);
  group("threads sharing one instance", test_threads_shared);
  group("threads with their own instances", test_threads_separate);
  group("fault-injection sweeps", test_fault_sweeps);
  group("open/close churn", test_churn);

  u_exit();
  expect_long("everything freed at exit", u_outstanding(), 0);
  free_transcripts();
  printf("\n%d/%d tests passed\n", tests - failures, tests);
  return failures ? 1 : 0;
}
