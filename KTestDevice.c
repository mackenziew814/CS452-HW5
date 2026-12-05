/*
 * KTestDevice.c -- kernel-side (K) tests for the Scanner driver.
 *
 * A user program that exercises the installed driver through
 * /dev/Scanner with open/ioctl/write/read/close. It mirrors
 * UTestDriver.c (which tests the user-space model) and runs the same
 * table of cases from scancases.h. Run it on the VM after
 * "make install":
 *
 *   ./KTestDevice
 *
 * In the kernel, read() returns -1 both at end of data and on errors;
 * errno tells them apart: EPERM means end of data, anything else is an
 * error. Transcripts use the notation in scancases.h:
 *   [xyz] chunk   | end of token   $ end of data   <ENAME> an error
 *
 * Forced allocation failures are not possible here (UTestDriver covers
 * them); bad addresses are made with an inaccessible (PROT_NONE) page.
 */

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "scancases.h"

#define DEVICE "/dev/Scanner"
#define MAX_WRITE ((size_t)1 << 20)   /* SCANNER_MAX_WRITE in the driver */

static int tests = 0;
static int failures = 0;
static char *bad;                     /* an address the driver can't use */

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

/* Expect a call to have returned -1 with the given errno. */
static void expect_errno(const char *name, long got, int got_errno,
                         int want_errno) {
  char detail[256];
  snprintf(detail, sizeof(detail),
           "     want: -1, errno %s\n     got:  %ld, errno %s\n",
           strerror(want_errno), got, strerror(got_errno));
  result(got == -1 && got_errno == want_errno, name, detail);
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

static const char *errname(int e) {
  switch (e) {
  case EPERM:  return "EPERM";
  case EFAULT: return "EFAULT";
  case ENOMEM: return "ENOMEM";
  case ENOTTY: return "ENOTTY";
  case EFBIG:  return "EFBIG";
  case EINVAL: return "EINVAL";
  default:     return "E?";
  }
}

/* Append the transcript form of one read() result. */
static void render(Str *b, const char *buf, ssize_t n, int err) {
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
  else if (err == EPERM)
    str_add(b, "$", 1);
  else
    str_printf(b, "<%s>", errname(err));
}

/* read(), returning the result and saving errno. */
static ssize_t xread(int fd, char *buf, size_t count, int *err) {
  errno = 0;
  ssize_t n = read(fd, buf, count);
  *err = errno;
  return n;
}

/* Read until end of data (or an error, or a safety limit). */
static char *scan_all(int fd, size_t count) {
  static Str out;
  char *buf = malloc(count ? count : 1);
  if (!buf) {
    perror("malloc");
    exit(2);
  }
  out.len = 0;
  str_add(&out, "", 0);
  for (int i = 0; i < 10000; i++) {
    int err;
    ssize_t n = xread(fd, buf, count, &err);
    render(&out, buf, n, err);
    if (n < 0) {
      free(buf);
      return out.s;
    }
  }
  free(buf);
  str_add(&out, "...(no end of data)", 19);
  return out.s;
}

/* Read just n results (not necessarily to end of data). */
static char *scan_n(int fd, size_t count, int n) {
  static Str out;
  char buf[256];
  out.len = 0;
  str_add(&out, "", 0);
  for (int i = 0; i < n; i++) {
    int err;
    ssize_t m = xread(fd, buf, count, &err);
    render(&out, buf, m, err);
  }
  return out.s;
}

/* ---------- helpers that act like a client process ---------- */

static int xopen(void) {
  int fd = open(DEVICE, O_RDWR);
  if (fd < 0) {
    perror("FATAL: open(" DEVICE ")");
    fprintf(stderr, "Is the driver installed? Try \"make install\".\n");
    exit(2);
  }
  return fd;
}

/* ioctl(fd, 0, 0) then write(fd, seps, n), checking both. */
static bool set_seps(int fd, const char *seps, size_t n) {
  return ioctl(fd, 0, 0) == 0 && write(fd, seps, n) == (ssize_t)n;
}

static bool put(int fd, const char *data, size_t n) {
  return write(fd, data, n) == (ssize_t)n;
}

/* ---------- test groups ---------- */

static void test_cases(void) {
  for (int i = 0; i < N_SCAN_CASES; i++) {
    const ScanCase *c = &scan_cases[i];
    int fd = xopen();
    if (!set_seps(fd, c->seps, c->nseps) || !put(fd, c->data, c->ndata))
      result(false, c->name, "     setup write failed\n");
    else
      expect_str(c->name, scan_all(fd, c->count), c->want);
    close(fd);
  }
}

static void test_defaults(void) {
  int fd = xopen();
  expect_str("read before any write is end of data", scan_all(fd, 100), "$");
  put(fd, SC("a b\tc\nd:e"));
  expect_str("defaults: space, tab, newline, colon",
             scan_all(fd, 100), "[a]|[b]|[c]|[d]|[e]|$");
  put(fd, SC("a\rb,c"));
  expect_str("defaults: other bytes are not separators",
             scan_all(fd, 100), "[a\\x0Db,c]|$");
  close(fd);
}

static void test_ioctl(void) {
  int fd = xopen();

  set_seps(fd, SC(","));
  put(fd, SC("a,b c"));
  expect_str("ioctl 0: next write sets separators",
             scan_all(fd, 100), "[a]|[b c]|$");
  put(fd, SC("x,y"));
  expect_str("ioctl 0: separators persist for later data",
             scan_all(fd, 100), "[x]|[y]|$");

  set_seps(fd, SC(";"));
  put(fd, SC("a,b;c"));
  expect_str("ioctl 0: new separators replace old ones",
             scan_all(fd, 100), "[a,b]|[c]|$");

  expect_long("ioctl 0: arg is ignored", ioctl(fd, 0, 12345), 0);
  put(fd, SC("-"));
  put(fd, SC("a-b"));
  expect_str("ioctl 0: with any arg, then seps, then data",
             scan_all(fd, 100), "[a]|[b]|$");

  ioctl(fd, 0, 0);
  ioctl(fd, 0, 0);
  put(fd, SC(":"));
  put(fd, SC("a:b"));
  expect_str("ioctl 0 twice: only one write is separators",
             scan_all(fd, 100), "[a]|[b]|$");

  set_seps(fd, SC(":"));
  put(fd, SC("ab:cd ef"));
  scan_n(fd, 100, 2);               /* "ab", end of token */
  set_seps(fd, SC(" "));
  /* "ab" and its ":" are consumed; the rest, "cd ef", is scanned
     with the new separator set. */
  expect_str("ioctl 0 mid-scan: data and position are kept",
             scan_all(fd, 100), "[cd]|[ef]|$");

  errno = 0;
  long r = ioctl(fd, 1, 0);
  expect_errno("unknown ioctl request is rejected (ENOTTY)", r, errno,
               ENOTTY);
  put(fd, SC("p q"));
  expect_str("unknown ioctl request changes nothing",
             scan_all(fd, 100), "[p]|[q]|$");

  set_seps(fd, SC(""));
  put(fd, SC("a b:c"));
  expect_str("ioctl 0 then empty write: no separators",
             scan_all(fd, 100), "[a b:c]|$");

  close(fd);
}

static void test_write(void) {
  int fd = xopen();
  long r;

  expect_long("write returns count", write(fd, SC("abc")), 3);
  expect_long("zero-length write returns 0", write(fd, "", 0), 0);
  expect_str("zero-length write: no tokens", scan_all(fd, 100), "$");

  put(fd, SC("one two"));
  scan_n(fd, 2, 1);                 /* "on" */
  put(fd, SC("x y"));
  expect_str("write restarts the scan, even mid-token",
             scan_all(fd, 100), "[x]|[y]|$");

  put(fd, SC("keep me"));
  char *huge = calloc(1, MAX_WRITE + 1);
  errno = 0;
  r = write(fd, huge, MAX_WRITE + 1);
  expect_errno("write too large is rejected (EFBIG)", r, errno, EFBIG);
  free(huge);
  errno = 0;
  r = write(fd, bad, 5);
  expect_errno("write with a bad buffer is rejected (EFAULT)", r, errno,
               EFAULT);
  expect_str("failed writes leave the old data",
             scan_all(fd, 100), "[keep]|[me]|$");

  ioctl(fd, 0, 0);
  r = write(fd, bad, 1);            /* fails: EFAULT */
  (void)r;
  put(fd, SC(","));                 /* still the separator write */
  put(fd, SC("a,b"));
  expect_str("failed write keeps a pending ioctl 0",
             scan_all(fd, 100), "[a]|[b]|$");

  /* The largest allowed write, read back as one chunk. */
  char *big = malloc(MAX_WRITE);
  char *back = malloc(MAX_WRITE);
  memset(big, 'x', MAX_WRITE);
  expect_long("largest allowed write succeeds",
              write(fd, big, MAX_WRITE), (long)MAX_WRITE);
  ssize_t n1 = read(fd, back, MAX_WRITE);
  ssize_t n2 = read(fd, back, MAX_WRITE);
  errno = 0;
  ssize_t n3 = read(fd, back, MAX_WRITE);
  int e3 = errno;
  expect_long("largest write: whole token in one read", n1,
              (long)MAX_WRITE);
  expect_long("largest write: bytes intact",
              memcmp(big, back, MAX_WRITE), 0);
  expect_long("largest write: then end of token", n2, 0);
  expect_errno("largest write: then end of data (EPERM)", n3, e3, EPERM);
  free(big);
  free(back);

  close(fd);
}

static void test_read(void) {
  int fd = xopen();
  char buf[16];
  int err;
  ssize_t n;

  put(fd, SC("ab"));
  expect_long("read with count 0 returns 0", read(fd, buf, 0), 0);
  expect_str("read with count 0 changes nothing",
             scan_all(fd, 100), "[ab]|$");

  expect_str("end of data repeats", scan_n(fd, 100, 3), "$$$");

  put(fd, SC("abcde"));
  n = xread(fd, bad, 3, &err);
  expect_errno("read into a bad buffer is rejected (EFAULT)", n, err,
               EFAULT);
  expect_str("failed read loses nothing", scan_all(fd, 3), "[abc][de]|$");

  put(fd, SC("abcde fg"));
  scan_n(fd, 2, 1);                 /* "ab" */
  n = xread(fd, bad, 2, &err);
  expect_errno("read into a bad buffer mid-token (EFAULT)", n, err,
               EFAULT);
  expect_str("failed read mid-token resumes correctly",
             scan_all(fd, 2), "[cd][e]|[fg]|$");

  put(fd, SC("a"));
  scan_n(fd, 100, 1);
  expect_long("bad buffer is fine when nothing is copied (end of token)",
              xread(fd, bad, 100, &err), 0);
  n = xread(fd, bad, 100, &err);
  expect_errno("bad buffer is fine when nothing is copied (end of data)",
               n, err, EPERM);

  close(fd);
}

static void test_instances(void) {
  int a = xopen(), b = xopen();

  set_seps(a, SC(","));
  put(a, SC("a1,a2,a3"));
  put(b, SC("b1 b2:b3"));           /* b keeps the defaults */
  Str got = {0};
  for (int i = 0; i < 4; i++) {
    char buf[8];
    int err;
    ssize_t n = xread(a, buf, 100, &err);
    render(&got, buf, n, err);
    str_add(&got, " ", 1);
    n = xread(b, buf, 100, &err);
    render(&got, buf, n, err);
    str_add(&got, " ", 1);
  }
  expect_str("two instances interleaved, different separators", got.s,
             "[a1] [b1] | | [a2] [b2] | | ");
  free(got.s);

  ioctl(a, 0, 0);
  put(b, SC("x y"));                /* a's ioctl must not affect b */
  expect_str("ioctl on one instance does not affect another",
             scan_all(b, 100), "[x]|[y]|$");
  put(a, SC(";"));                  /* a's separator write */

  int c = xopen();
  put(c, SC("p q,r"));
  expect_str("new instance gets the defaults, not changed seps",
             scan_all(c, 100), "[p]|[q,r]|$");

  close(a);
  put(b, SC("still here"));
  expect_str("closing one instance leaves the others working",
             scan_all(b, 100), "[still]|[here]|$");
  close(b);
  close(c);

  enum { many = 200 };
  int fds[many];
  for (int i = 0; i < many; i++) {
    fds[i] = xopen();
    char data[16];
    int n = snprintf(data, sizeof(data), "t%d", i);
    put(fds[i], data, (size_t)n);
  }
  bool ok = true;
  for (int i = 0; i < many; i++) {
    char want[24], buf[16];
    snprintf(want, sizeof(want), "t%d", i);
    ssize_t n = read(fds[i], buf, sizeof(buf));
    ok = ok && n == (ssize_t)strlen(want) && memcmp(buf, want, n) == 0;
  }
  result(ok, "200 instances open at once keep their own data",
         "     an instance returned another's data\n");
  for (int i = 0; i < many; i++)
    close(fds[i]);
}

/* A child process shares its parent's open instance (and position). */
static void test_fork(void) {
  int fd = xopen();
  put(fd, SC("parent:child:rest"));
  char buf[16];
  int err;
  xread(fd, buf, sizeof(buf), &err);   /* "parent" */
  xread(fd, buf, sizeof(buf), &err);   /* end of token */
  fflush(stdout);
  pid_t pid = fork();
  if (pid == 0) {
    ssize_t n = read(fd, buf, sizeof(buf));
    _exit(n == 5 && memcmp(buf, "child", 5) == 0 ? 0 : 1);
  }
  int status;
  waitpid(pid, &status, 0);
  result(WIFEXITED(status) && WEXITSTATUS(status) == 0,
         "fork: child continues the parent's scan",
         "     the child did not read \"child\"\n");
  expect_str("fork: parent continues after the child",
             scan_all(fd, 100), "|[rest]|$");
  close(fd);
}

/* ---------- threads ---------- */

enum { NTHREADS = 8, NTOKENS = 2000, TOKLEN = 7 };

typedef struct {
  int fd;
  size_t count;
  long bytes, ends;
  bool bad;
} Reader;

static void *reader(void *arg) {
  Reader *r = arg;
  char buf[TOKLEN];
  for (;;) {
    int err;
    ssize_t n = xread(r->fd, buf, r->count, &err);
    if (n == -1 && err == EPERM)
      break;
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

  int fd = xopen();
  put(fd, data, len);
  pthread_t t[NTHREADS];
  Reader r[NTHREADS];
  for (int i = 0; i < NTHREADS; i++) {
    r[i] = (Reader){ .fd = fd, .count = 1 + i % 3 };
    pthread_create(&t[i], NULL, reader, &r[i]);
  }
  long bytes = 0, ends = 0;
  bool anybad = false;
  for (int i = 0; i < NTHREADS; i++) {
    pthread_join(t[i], NULL);
    bytes += r[i].bytes;
    ends += r[i].ends;
    anybad = anybad || r[i].bad;
  }
  expect_long("8 threads sharing one instance: every byte read once",
              bytes, (long)NTOKENS * TOKLEN);
  expect_long("8 threads sharing one instance: every token ended once",
              ends, NTOKENS);
  result(!anybad, "8 threads sharing one instance: no separators or errors",
         "     a reader saw a separator byte or an error\n");
  close(fd);
  free(data);
}

static void *own_instance(void *arg) {
  bool *ok = arg;
  for (int round = 0; round < 300; round++) {
    int fd = open(DEVICE, O_RDWR);
    if (fd < 0) {
      *ok = false;
      return NULL;
    }
    char sep = "-+=/"[round % 4];
    char data[32];
    int n = snprintf(data, sizeof(data), "r%d%cs%c", round, sep, sep);
    set_seps(fd, &sep, 1);
    put(fd, data, (size_t)n);
    char want[32];
    snprintf(want, sizeof(want), "[r%d]|[s]||$", round);
    Str got = {0};
    char buf[8];
    for (;;) {
      int err;
      ssize_t m = xread(fd, buf, sizeof(buf), &err);
      render(&got, buf, m, err);
      if (m < 0)
        break;
    }
    if (strcmp(got.s, want) != 0)
      *ok = false;
    free(got.s);
    close(fd);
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

/* ---------- kernel memory ---------- */

/* The "Slab:" line of /proc/meminfo, in kB (-1 if unavailable). */
static long slab_kb(void) {
  FILE *f = fopen("/proc/meminfo", "r");
  char line[128];
  long kb = -1;
  if (!f)
    return -1;
  while (fgets(line, sizeof(line), f))
    if (sscanf(line, "Slab: %ld kB", &kb) == 1)
      break;
  fclose(f);
  return kb;
}

static void ignore(ssize_t r) {
  (void)r;
}

/* A full client session, including some failed calls. */
static void session(void) {
  char buf[4];
  int fd = xopen();
  ioctl(fd, 0, 0);
  put(fd, SC(":"));
  put(fd, SC("alpha:beta::gamma"));
  while (read(fd, buf, sizeof(buf)) != -1)
    ;
  put(fd, SC("again:and again"));
  ignore(read(fd, bad, 3));         /* EFAULT */
  ignore(write(fd, bad, 3));        /* EFAULT */
  while (read(fd, buf, sizeof(buf)) != -1)
    ;
  ignore(ioctl(fd, 7, 0));          /* ENOTTY */
  close(fd);
}

/*
 * Each session allocates (and should free) a few hundred bytes of
 * kernel memory. Leaking that over 20000 sessions would grow the slab
 * by several MB, so growth well under that means nothing leaked.
 * (The slab total moves a little on its own, hence the tolerance.)
 */
static void test_kernel_memory(void) {
  enum { sessions = 20000 };
  long before = slab_kb();
  for (int i = 0; i < sessions; i++)
    session();
  long after = slab_kb();
  printf("       (Slab: %ld kB before, %ld kB after, %+ld kB)\n",
         before, after, after - before);
  char detail[128];
  snprintf(detail, sizeof(detail),
           "     slab grew by %ld kB over %d sessions\n",
           after - before, sessions);
  result(before >= 0 && after - before < 1024,
         "20000 sessions: kernel slab memory does not grow", detail);
}

/* ---------- main ---------- */

static void group(const char *title, void (*fn)(void)) {
  printf("\n== %s\n", title);
  fn();
}

int main(void) {
  bad = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (bad == MAP_FAILED) {
    perror("mmap");
    return 2;
  }
  close(xopen());                   /* fail early if not installed */

  group("table of scanning cases (scancases.h)", test_cases);
  group("default separators", test_defaults);
  group("ioctl", test_ioctl);
  group("write", test_write);
  group("read", test_read);
  group("multiple instances", test_instances);
  group("fork", test_fork);
  group("threads sharing one instance", test_threads_shared);
  group("threads with their own instances", test_threads_separate);
  group("kernel memory", test_kernel_memory);

  munmap(bad, 4096);
  printf("\n%d/%d tests passed\n", tests - failures, tests);
  return failures ? 1 : 0;
}
