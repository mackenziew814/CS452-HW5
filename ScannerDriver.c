/*
 * ScannerDriver.c -- a Linux character driver for the Scanner device.
 *
 * A scanner splits a sequence of bytes into tokens, at separator bytes.
 * The scanning itself is done by scanner.c (shared, unchanged, with the
 * user-space build); this file adapts it to the driver interface.
 * Each function here is the kernel version of the matching function
 * in udriver.c, which was developed and tested in user space first.
 *
 * Interface (per open() instance):
 *   ioctl(fd, 0, 0)       the next write() sets the separators
 *   write(fd, buf, n)     set the data to scan (or the separators, after
 *                         ioctl 0); returns n. Writes are not cumulative.
 *   read(fd, buf, n)      n' > 0  the next n' (<= n) bytes of the token
 *                         0       end of token
 *                         -1      end of data (errno is EPERM)
 *
 * Errors (returned as -1 with errno set):
 *   ENOMEM  out of memory        EFAULT  bad buffer address
 *   ENOTTY  unknown ioctl        EFBIG   write larger than 1 MiB
 *
 * NUL (0x00) is an ordinary byte in both separators and data.
 *
 * Error messages caused by a process's calls use printk_ratelimited,
 * so a misbehaving process cannot flood the kernel log.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/cdev.h>
#include <linux/mutex.h>

#include "scanner.h"

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("BSU CS 452 HW5: Scanner character driver");
MODULE_AUTHOR("Mackenzie Wright");

/* The largest write accepted, in bytes (data or separators). */
#define SCANNER_MAX_WRITE ((size_t)1 << 20)

/* The ioctl request that makes the next write set the separators. */
#define SCANNER_IOCTL_SEPS 0

/* The default separators, installed at module init. */
#define SCANNER_DEFAULT_SEPS " \t\n:"

typedef struct {
  dev_t devno;
  struct cdev cdev;
  SepSet seps;                  /* default separators for new opens */
} Device;                       /* per-init() data */

typedef struct {
  struct mutex lock;            /* serializes use of one instance */
  Scanner scanner;
} File;                         /* per-open() data */

static Device device;

static int drv_open(struct inode *inode, struct file *filp) {
  File *file = kmalloc(sizeof(*file), GFP_KERNEL);
  if (!file) {
    printk_ratelimited(KERN_ERR "%s: open: out of memory for a scanner "
                       "instance\n", DEVNAME);
    return -ENOMEM;
  }
  mutex_init(&file->lock);
  scanner_init(&file->scanner, &device.seps);
  filp->private_data = file;
  return 0;
}

static int drv_release(struct inode *inode, struct file *filp) {
  File *file = filp->private_data;
  scanner_destroy(&file->scanner);
  mutex_destroy(&file->lock);
  kfree(file);
  return 0;
}

static long drv_ioctl(struct file *filp,
                      unsigned int cmd,
                      unsigned long arg) {
  File *file = filp->private_data;
  if (cmd != SCANNER_IOCTL_SEPS) {
    printk_ratelimited(KERN_ERR "%s: ioctl: unknown request %u "
                       "(only %d is supported)\n",
                       DEVNAME, cmd, SCANNER_IOCTL_SEPS);
    return -ENOTTY;
  }
  mutex_lock(&file->lock);
  scanner_expect_seps(&file->scanner);
  mutex_unlock(&file->lock);
  return 0;
}

static ssize_t drv_write(struct file *filp,
                         const char __user *buf,
                         size_t count,
                         loff_t *f_pos) {
  File *file = filp->private_data;
  char *copy = NULL;            /* stays NULL for a zero-length write */
  if (count > SCANNER_MAX_WRITE) {
    printk_ratelimited(KERN_ERR "%s: write: %zu bytes is too large "
                       "(limit is %zu)\n",
                       DEVNAME, count, SCANNER_MAX_WRITE);
    return -EFBIG;
  }
  if (count > 0) {
    copy = kmalloc(count, GFP_KERNEL);
    if (!copy) {
      printk_ratelimited(KERN_ERR "%s: write: out of memory for %zu bytes\n",
                         DEVNAME, count);
      return -ENOMEM;
    }
    if (copy_from_user(copy, buf, count)) {
      printk_ratelimited(KERN_ERR "%s: write: bad buffer address\n",
                         DEVNAME);
      kfree(copy);
      return -EFAULT;           /* instance is unchanged */
    }
  }
  mutex_lock(&file->lock);
  scanner_write(&file->scanner, copy, count);  /* takes ownership */
  mutex_unlock(&file->lock);
  return (ssize_t)count;
}

static ssize_t drv_read(struct file *filp,
                        char __user *buf,
                        size_t count,
                        loff_t *f_pos) {
  File *file = filp->private_data;
  const char *chunk;
  ScanPos at;
  ssize_t n;
  mutex_lock(&file->lock);
  at = scanner_tell(&file->scanner);
  n = scanner_read(&file->scanner, count, &chunk);
  if (n > 0 && copy_to_user(buf, chunk, (size_t)n)) {
    scanner_seek(&file->scanner, at);  /* undo, so nothing is lost */
    mutex_unlock(&file->lock);
    printk_ratelimited(KERN_ERR "%s: read: bad buffer address\n", DEVNAME);
    return -EFAULT;
  }
  mutex_unlock(&file->lock);
  return n;                     /* bytes, 0 (end of token), -1 (end of data) */
}

static struct file_operations ops = {
  .open = drv_open,
  .release = drv_release,
  .read = drv_read,
  .write = drv_write,
  .unlocked_ioctl = drv_ioctl,
  .owner = THIS_MODULE
};

static int __init my_init(void) {
  static const char defaults[] = SCANNER_DEFAULT_SEPS;
  int err;
  sepset_set(&device.seps, defaults, sizeof(defaults) - 1);
  err = alloc_chrdev_region(&device.devno, 0, 1, DEVNAME);
  if (err < 0) {
    printk(KERN_ERR "%s: alloc_chrdev_region() failed (%d)\n", DEVNAME, err);
    return err;
  }
  cdev_init(&device.cdev, &ops);
  device.cdev.owner = THIS_MODULE;
  err = cdev_add(&device.cdev, device.devno, 1);
  if (err) {
    printk(KERN_ERR "%s: cdev_add() failed (%d)\n", DEVNAME, err);
    unregister_chrdev_region(device.devno, 1);
    return err;
  }
  printk(KERN_INFO "%s: init (major %d)\n", DEVNAME, MAJOR(device.devno));
  return 0;
}

static void __exit my_exit(void) {
  cdev_del(&device.cdev);
  unregister_chrdev_region(device.devno, 1);
  printk(KERN_INFO "%s: exit\n", DEVNAME);
}

module_init(my_init);
module_exit(my_exit);
