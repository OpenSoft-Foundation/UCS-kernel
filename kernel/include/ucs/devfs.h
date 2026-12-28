#pragma once

#include <stddef.h>

struct driver;   /* forward declared in <ucs/driver.h> */

/* Virtual /dev filesystem backed by registered device drivers.
 *
 * Each registered driver appears as a device node /dev/<name>. Reading from
 * or writing to a device node dispatches to the driver's read/write ops,
 * giving user programs and shell commands access to devices through
 * familiar /dev paths.
 */

/* Initialize devfs: create /dev entries for all currently registered
 * drivers. Call after driver_register() + driver_init_all(). */
void devfs_init(void);

/* Add a driver to /dev (call after driver_register() for drivers registered
 * after devfs_init()). Returns 0 on success, -1 if /dev is full. */
int devfs_add_driver(struct driver *drv);

/* List /dev entries. */
void devfs_list(void);

/* Look up a /dev device by name (without the /dev/ prefix).
 * Returns the matching driver, or NULL if not found. */
struct driver *devfs_lookup(const char *name);

/* Read `count` bytes from /dev/<name> into `buf`.
 * Returns bytes transferred, or a negative errno. */
int devfs_read(const char *name, void *buf, size_t count);

/* Write `count` bytes from `buf` to /dev/<name>.
 * Returns bytes transferred, or a negative errno. */
int devfs_write(const char *name, const void *buf, size_t count);

/* Return 1 if `path` is under /dev (e.g. "/dev", "/dev/com1"), 0 otherwise. */
int devfs_is_dev_path(const char *path);

/* If `path` is /dev/<name>, return a pointer to <name> within `path`;
 * otherwise return NULL. The returned pointer is not NUL-terminated by
 * this function; callers must bound it by the next '/' or end of string. */
const char *devfs_device_name(const char *path);
