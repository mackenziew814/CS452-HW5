#ifndef SCANNER_H
#define SCANNER_H

/*
 * scanner.h -- the scanning engine behind the Scanner driver.
 *
 * The engine is plain C with no kernel- or user-space dependencies
 * beyond memory freeing, so the same scanner.c is compiled into the
 * kernel module and into the user-space test harness (TestScanner).
 *
 * Nothing here treats NUL (0x00) specially: separators and data are
 * byte buffers with explicit lengths, never C strings.
 *
 * Semantics ("field" semantics, like awk -F or cut -d):
 *   - Every separator ends a token, so tokens may be empty.
 *     With separators ":", data "a::b" has tokens "a", "", "b".
 *   - Leading/trailing separators produce empty first/last tokens:
 *     ":a" -> "", "a"      "a:" -> "a", ""
 *   - Zero-length data has no tokens at all.
 *
 * Reading (scanner_read) returns, on each call:
 *   n > 0  the next n bytes (n <= count) of the current token;
 *          further calls continue the same token
 *   0      end of the current token (also returned for an empty token)
 *   -1     end of data; repeated until new data is written
 * A read with count == 0 returns 0 and changes nothing.
 */

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#endif

#define SCANNER_END_OF_TOKEN 0
#define SCANNER_END_OF_DATA  (-1)

enum { SCANNER_NCHARS = 256 };

/* A set of separator bytes, indexed by (unsigned char) value. */
typedef struct {
  bool is[SCANNER_NCHARS];
} SepSet;

/* A scan position, so a caller can undo a read (see scanner_seek). */
typedef struct {
  size_t pos;       /* index of the next unscanned byte */
  bool done;        /* true once end of data has been reached */
} ScanPos;

/* One scanner instance (one per open() in the driver). */
typedef struct {
  SepSet seps;      /* current separators */
  char *data;       /* owned; NOT NUL-terminated; may be NULL */
  size_t len;       /* number of bytes in data */
  ScanPos at;       /* current position in data */
  bool expect_seps; /* set by ioctl 0: next write is separators */
} Scanner;

/* Replace a separator set with the n bytes at chars (duplicates OK). */
void sepset_set(SepSet *set, const char *chars, size_t n);

/* Initialize an instance with a copy of the given separators, no data. */
void scanner_init(Scanner *s, const SepSet *seps);

/* Free everything the instance owns. */
void scanner_destroy(Scanner *s);

/* Make the next scanner_write() replace the separators (ioctl 0). */
void scanner_expect_seps(Scanner *s);

/*
 * Handle a write of len bytes at buf. The scanner takes ownership of
 * buf, which must come from the matching allocator (kmalloc in the
 * kernel, malloc in user space, or u_alloc when scanner.c is built
 * with -DSCANNER_USE_UFREE); buf may be NULL when len is 0.
 * If scanner_expect_seps() was called, the bytes become the new
 * separator set (data and position are untouched). Otherwise they
 * replace the data and the scan restarts from the beginning.
 */
void scanner_write(Scanner *s, char *buf, size_t len);

/*
 * Scan the next piece of input, as described at the top of this file.
 * On n > 0, *chunk points at the n bytes inside the scanner's data
 * (valid until the next write); otherwise *chunk is NULL.
 */
ssize_t scanner_read(Scanner *s, size_t count, const char **chunk);

/* Save and restore the scan position (e.g., if copy_to_user fails). */
ScanPos scanner_tell(const Scanner *s);
void scanner_seek(Scanner *s, ScanPos at);

#endif
