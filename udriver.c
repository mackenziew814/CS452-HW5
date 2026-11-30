/*
 * udriver.c -- a user-space model of the Scanner driver.
 * See udriver.h. Built only for user space; nothing here touches the
 * kernel. Services come from ucompat.h, the scanning from scanner.c.
 */

#include <errno.h>

#include "ucompat.h"
#include "udriver.h"

typedef struct {
  SepSet seps;                  /* default separators for new opens */
} Device;                       /* per-init() data */

struct UFile {
  ULock lock;                   /* serializes use of one instance */
  Scanner scanner;
};                              /* per-open() data */

static Device device;

int u_init(void) {
  static const char defaults[] = U_DEFAULT_SEPS;
  sepset_set(&device.seps, defaults, sizeof(defaults) - 1);
  return 0;
}

void u_exit(void) {
  /* Nothing allocated at init, so nothing to free. */
}

int u_open(UFile **private_data) {
  UFile *file = u_alloc(sizeof(*file));
  if (!file) {
    u_log("open: out of memory for a scanner instance");
    return -ENOMEM;
  }
  u_lock_init(&file->lock);
  scanner_init(&file->scanner, &device.seps);
  *private_data = file;
  return 0;
}

int u_release(UFile *file) {
  scanner_destroy(&file->scanner);
  u_lock_destroy(&file->lock);
  u_free(file);
  return 0;
}

long u_ioctl(UFile *file, unsigned int cmd, unsigned long arg) {
  (void)arg;                    /* unused, by design */
  if (cmd != U_IOCTL_SEPS) {
    u_log("ioctl: unknown request %u (only %d is supported)",
          cmd, U_IOCTL_SEPS);
    return -ENOTTY;
  }
  u_lock(&file->lock);
  scanner_expect_seps(&file->scanner);
  u_unlock(&file->lock);
  return 0;
}

ssize_t u_write(UFile *file, const char *buf, size_t count) {
  char *copy = NULL;            /* stays NULL for a zero-length write */
  if (count > U_MAX_WRITE) {
    u_log("write: %zu bytes is too large (limit is %zu)",
          count, U_MAX_WRITE);
    return -EFBIG;
  }
  if (count > 0) {
    copy = u_alloc(count);
    if (!copy) {
      u_log("write: out of memory for %zu bytes", count);
      return -ENOMEM;
    }
    if (u_copy_from_caller(copy, buf, count)) {
      u_log("write: bad buffer address");
      u_free(copy);
      return -EFAULT;           /* instance is unchanged */
    }
  }
  u_lock(&file->lock);
  scanner_write(&file->scanner, copy, count);  /* takes ownership */
  u_unlock(&file->lock);
  return (ssize_t)count;
}

ssize_t u_read(UFile *file, char *buf, size_t count) {
  const char *chunk;
  ScanPos at;
  ssize_t n;
  u_lock(&file->lock);
  at = scanner_tell(&file->scanner);
  n = scanner_read(&file->scanner, count, &chunk);
  if (n > 0 && u_copy_to_caller(buf, chunk, (size_t)n)) {
    scanner_seek(&file->scanner, at);  /* undo, so nothing is lost */
    u_unlock(&file->lock);
    u_log("read: bad buffer address");
    return -EFAULT;
  }
  u_unlock(&file->lock);
  return n;
}
