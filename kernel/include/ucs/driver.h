#pragma once

#include <stddef.h>

/* Generic device driver interface.
 *
 * Every driver exposes a name (used for lookup, e.g. "com1", "vga", "kbd"),
 * an optional private state pointer, and a set of operations. read/write
 * return the number of bytes transferred, or a negative errno on error
 * (-1 = ENODEV, -14 = EFAULT, -38 = ENOSYS, ...). init returns 0 on
 * success. ioctl handles driver-specific requests.
 *
 * This is the foundation for device nodes such as /dev/com1: a driver registered
 * under a name can be opened, read, written and ioctl'd through the
 * driver_read()/driver_write() dispatch functions.
 */

struct driver;

/* Operations exported by a device driver. */
struct driver_ops {
    int  (*init)(struct driver *drv);        /* initialize the device */
    int  (*read)(struct driver *drv, void *buf, size_t count);
    int  (*write)(struct driver *drv, const void *buf, size_t count);
    int  (*ioctl)(struct driver *drv, unsigned long request, void *arg);
    void (*cleanup)(struct driver *drv);     /* tear down the device */
};

/* A registered device driver. */
struct driver {
    const char *name;          /* device name, e.g. "com1" */
    void *priv;                /* driver-specific state */
    const struct driver_ops *ops;
    struct driver *next;       /* internal: singly-linked list */
};

/* Register a driver. Returns 0 on success, -1 if a driver with the same
 * name is already registered or the driver is invalid. */
int driver_register(struct driver *drv);

/* Look up a registered driver by name. Returns NULL if not found. */
struct driver *driver_lookup(const char *name);

/* Initialize all registered drivers (calls each driver's init op). */
int driver_init_all(void);

/* Read/write through a registered driver by name. Returns bytes transferred
 * or a negative errno. */
int driver_read(const char *name, void *buf, size_t count);
int driver_write(const char *name, const void *buf, size_t count);

/* Invoke fn on every registered driver. */
typedef void (*driver_foreach_fn)(struct driver *drv, void *arg);
void driver_foreach(driver_foreach_fn fn, void *arg);

/* Number of registered drivers. */
int driver_count(void);
