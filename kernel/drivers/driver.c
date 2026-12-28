#include <ucs/driver.h>
#include <ucs/string.h>

/* Head of the singly-linked list of registered drivers. */
static struct driver *driver_list;
static int driver_nr;

/* Register a driver. Drivers are prepended to the list; lookup order is
 * therefore reverse-registration order, but names are unique so order only
 * matters for iteration. */
int driver_register(struct driver *drv)
{
    if (!drv || !drv->name || drv->name[0] == '\0')
        return -1;
    if (driver_lookup(drv->name))
        return -1;
    drv->next = driver_list;
    driver_list = drv;
    driver_nr++;
    return 0;
}

struct driver *driver_lookup(const char *name)
{
    struct driver *d;
    if (!name)
        return NULL;
    for (d = driver_list; d; d = d->next)
        if (strcmp(d->name, name) == 0)
            return d;
    return NULL;
}

/* Initialize every registered driver. Continues on error so all drivers get
 * a chance; returns the first non-zero error (or 0). */
int driver_init_all(void)
{
    struct driver *d;
    int rc = 0;
    for (d = driver_list; d; d = d->next) {
        if (d->ops && d->ops->init) {
            int err = d->ops->init(d);
            if (err != 0 && rc == 0)
                rc = err;
        }
    }
    return rc;
}

int driver_read(const char *name, void *buf, size_t count)
{
    struct driver *d = driver_lookup(name);
    if (!d || !d->ops || !d->ops->read)
        return -1;   /* ENODEV / unsupported */
    return d->ops->read(d, buf, count);
}

int driver_write(const char *name, const void *buf, size_t count)
{
    struct driver *d = driver_lookup(name);
    if (!d || !d->ops || !d->ops->write)
        return -1;
    return d->ops->write(d, buf, count);
}

void driver_foreach(driver_foreach_fn fn, void *arg)
{
    struct driver *d;
    for (d = driver_list; d; d = d->next)
        fn(d, arg);
}

int driver_count(void)
{
    return driver_nr;
}
