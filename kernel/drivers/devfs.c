#include <ucs/devfs.h>
#include <ucs/driver.h>
#include <ucs/kprintf.h>
#include <ucs/string.h>

#define DEVFS_MAX_DEVICES 32

static struct {
    const char *name;
    struct driver *drv;
} devfs_devs[DEVFS_MAX_DEVICES];
static int devfs_count;

/* Add a driver to /dev. Returns 0 on success, -1 if /dev is full or the
 * driver is already present. */
int devfs_add_driver(struct driver *drv)
{
    int i;
    if (!drv || !drv->name)
        return -1;
    for (i = 0; i < devfs_count; i++) {
        if (devfs_devs[i].drv == drv)
            return -1;
    }
    if (devfs_count >= DEVFS_MAX_DEVICES)
        return -1;
    devfs_devs[devfs_count].name = drv->name;
    devfs_devs[devfs_count].drv = drv;
    devfs_count++;
    return 0;
}

/* Callback: add each registered driver to /dev. */
static void devfs_add_registered(struct driver *drv, void *arg)
{
    (void)arg;
    devfs_add_driver(drv);
}

void devfs_init(void)
{
    devfs_count = 0;
    /* Populate /dev from currently registered drivers. */
    driver_foreach(devfs_add_registered, NULL);
}

void devfs_list(void)
{
    int i;
    if (devfs_count == 0) {
        kprintf("/dev:\n  (empty)\n");
        return;
    }
    kprintf("/dev:\n");
    for (i = 0; i < devfs_count; i++)
        kprintf("  %s\n", devfs_devs[i].name);
}

struct driver *devfs_lookup(const char *name)
{
    int i;
    if (!name)
        return NULL;
    for (i = 0; i < devfs_count; i++) {
        if (strcmp(devfs_devs[i].name, name) == 0)
            return devfs_devs[i].drv;
    }
    return NULL;
}

int devfs_read(const char *name, void *buf, size_t count)
{
    struct driver *drv = devfs_lookup(name);
    if (!drv || !drv->ops || !drv->ops->read)
        return -1;
    return drv->ops->read(drv, buf, count);
}

int devfs_write(const char *name, const void *buf, size_t count)
{
    struct driver *drv = devfs_lookup(name);
    if (!drv || !drv->ops || !drv->ops->write)
        return -1;
    return drv->ops->write(drv, buf, count);
}

int devfs_is_dev_path(const char *path)
{
    if (!path)
        return 0;
    if (strcmp(path, "/dev") == 0)
        return 1;
    if (strncmp(path, "/dev/", 5) == 0)
        return 1;
    return 0;
}

const char *devfs_device_name(const char *path)
{
    if (!path)
        return NULL;
    if (strcmp(path, "/dev") == 0)
        return NULL;   /* /dev itself is the directory, not a device */
    if (strncmp(path, "/dev/", 5) == 0)
        return path + 5;
    return NULL;
}
