/*
 * ucompat.c -- user-space stand-ins for driver services.
 * See ucompat.h. Nothing here touches the kernel.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ucompat.h"

#ifndef DEVNAME
#define DEVNAME "Scanner"
#endif

/* Test-hook state. Guarded by hook_lock so threaded tests are safe. */
static pthread_mutex_t hook_lock = PTHREAD_MUTEX_INITIALIZER;
static int alloc_countdown = 0;   /* 0 = no injected failure pending */
static int copy_countdown = 0;
static long outstanding = 0;
static bool quiet = false;
static char last_log[256];

/* Count down an injection counter; true if this call should fail. */
static bool inject(int *countdown) {
  bool fail = false;
  pthread_mutex_lock(&hook_lock);
  if (*countdown > 0 && --*countdown == 0)
    fail = true;
  pthread_mutex_unlock(&hook_lock);
  return fail;
}

void *u_alloc(size_t size) {
  void *p;
  if (inject(&alloc_countdown))
    return NULL;
  p = malloc(size ? size : 1);  /* never ask malloc for 0 bytes */
  if (p) {
    pthread_mutex_lock(&hook_lock);
    outstanding++;
    pthread_mutex_unlock(&hook_lock);
  }
  return p;
}

void u_free(void *p) {
  if (!p)
    return;
  pthread_mutex_lock(&hook_lock);
  outstanding--;
  pthread_mutex_unlock(&hook_lock);
  free(p);
}

static size_t copy(void *to, const void *from, size_t n) {
  if (n == 0)
    return 0;
  if (!to || !from || inject(&copy_countdown))
    return n;                   /* nothing copied */
  memcpy(to, from, n);
  return 0;
}

size_t u_copy_from_caller(void *to, const void *from_caller, size_t n) {
  return copy(to, from_caller, n);
}

size_t u_copy_to_caller(void *to_caller, const void *from, size_t n) {
  return copy(to_caller, from, n);
}

void u_log(const char *fmt, ...) {
  char msg[sizeof(last_log)];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);
  pthread_mutex_lock(&hook_lock);
  strcpy(last_log, msg);
  if (!quiet)
    fprintf(stderr, "%s: %s\n", DEVNAME, msg);
  pthread_mutex_unlock(&hook_lock);
}

void u_lock_init(ULock *l) { pthread_mutex_init(l, NULL); }
void u_lock_destroy(ULock *l) { pthread_mutex_destroy(l); }
void u_lock(ULock *l) { pthread_mutex_lock(l); }
void u_unlock(ULock *l) { pthread_mutex_unlock(l); }

void u_fail_alloc_after(int n) {
  pthread_mutex_lock(&hook_lock);
  alloc_countdown = n;
  pthread_mutex_unlock(&hook_lock);
}

void u_fail_copy_after(int n) {
  pthread_mutex_lock(&hook_lock);
  copy_countdown = n;
  pthread_mutex_unlock(&hook_lock);
}

long u_outstanding(void) {
  long n;
  pthread_mutex_lock(&hook_lock);
  n = outstanding;
  pthread_mutex_unlock(&hook_lock);
  return n;
}

bool u_log_quiet(bool q) {
  bool was;
  pthread_mutex_lock(&hook_lock);
  was = quiet;
  quiet = q;
  pthread_mutex_unlock(&hook_lock);
  return was;
}

const char *u_last_log(void) {
  return last_log;
}
