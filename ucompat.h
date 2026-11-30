#ifndef UCOMPAT_H
#define UCOMPAT_H

/*
 * ucompat.h -- user-space stand-ins for the services a driver needs.
 *
 * This is plain user-space C (malloc, memcpy, pthreads, stderr). It
 * lets udriver.c be written in the same shape as the eventual driver,
 * with each service behind a neutral u_* name. When the driver is
 * written, each u_* call maps to one kernel service:
 *
 *   u_alloc / u_free            memory allocation / freeing
 *   u_copy_from_caller          copy bytes in from the calling process
 *   u_copy_to_caller            copy bytes out to the calling process
 *   u_log                       error / debug messages
 *   ULock, u_lock_*             a sleeping lock (one per instance)
 *
 * Two test hooks exist only here, so tests can reach error paths that
 * are hard to trigger for real:
 *   - fault injection: make the Nth next allocation or copy fail
 *   - accounting: count allocations not yet freed (leak detection)
 */

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

/* Memory. u_free(NULL) is allowed and does nothing. */
void *u_alloc(size_t size);
void u_free(void *p);

/*
 * Copy n bytes between the caller's buffer and ours. Like the real
 * thing, these return the number of bytes NOT copied (0 = success).
 * A NULL caller buffer with n > 0 fails, imitating a bad address.
 */
size_t u_copy_from_caller(void *to, const void *from_caller, size_t n);
size_t u_copy_to_caller(void *to_caller, const void *from, size_t n);

/* Messages go to stderr, prefixed with the device name. */
void u_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* One lock per scanner instance. */
typedef pthread_mutex_t ULock;
void u_lock_init(ULock *l);
void u_lock_destroy(ULock *l);
void u_lock(ULock *l);
void u_unlock(ULock *l);

/* ---- test hooks (user space only) ---- */

/* Make the nth next u_alloc (1 = the very next one) fail; 0 = never. */
void u_fail_alloc_after(int n);

/* Make the nth next copy, in either direction, fail; 0 = never. */
void u_fail_copy_after(int n);

/* Allocations made by u_alloc and not yet given to u_free. */
long u_outstanding(void);

/* Silence u_log (for noisy tests); returns the previous setting. */
bool u_log_quiet(bool quiet);

/* Text of the most recent u_log message (even when quiet). */
const char *u_last_log(void);

#endif
