#ifndef UDRIVER_H
#define UDRIVER_H

/*
 * udriver.h -- a user-space model of the Scanner driver.
 *
 * Each u_* function corresponds to one driver entry point, takes the
 * same kind of arguments, and returns what the driver will return, so
 * the driver can later be written by transplanting these bodies.
 *
 *   u_init()      module load: set up the default separators
 *   u_exit()      module unload
 *   u_open()      create a scanner instance (one per open)
 *   u_release()   destroy an instance
 *   u_ioctl()     request 0: the next write sets the separators
 *   u_write()     set the data to scan (or the separators, after
 *                 ioctl 0); returns count on success
 *   u_read()      scan: n > 0 bytes of the current token, 0 at end of
 *                 token, -1 at end of data (see scanner.h)
 *
 * Errors are negative errno values, as in the driver:
 *   -ENOMEM  out of memory            -EFAULT  bad caller buffer
 *   -ENOTTY  unknown ioctl request    -EFBIG   write too large
 * Note that -1 from u_read means end of data, not -EPERM.
 */

#include <sys/types.h>

#include "scanner.h"

/* The largest write accepted, in bytes (data or separators). */
#define U_MAX_WRITE ((size_t)1 << 20)

/* The ioctl request that makes the next write set the separators. */
#define U_IOCTL_SEPS 0

/* The default separators, installed by u_init(). */
#define U_DEFAULT_SEPS " \t\n:"

/* One open instance (the driver keeps it in filp->private_data). */
typedef struct UFile UFile;

int u_init(void);
void u_exit(void);

int u_open(UFile **private_data);
int u_release(UFile *file);

long u_ioctl(UFile *file, unsigned int cmd, unsigned long arg);
ssize_t u_write(UFile *file, const char *buf, size_t count);
ssize_t u_read(UFile *file, char *buf, size_t count);

#endif
