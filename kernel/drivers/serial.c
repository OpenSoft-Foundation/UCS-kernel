#include <ucs/serial.h>
#include <ucs/driver.h>
#include <ucs/io.h>
#include <ucs/cpu.h>

#define COM1 0x3F8

void serial_init(void)
{
    outb(COM1 + 1, 0x00);   /* disable interrupts */
    outb(COM1 + 3, 0x80);   /* enable DLAB */
    outb(COM1 + 0, 0x01);   /* divisor low: 115200 baud */
    outb(COM1 + 1, 0x00);   /* divisor high */
    outb(COM1 + 3, 0x03);   /* 8 bits, no parity, 1 stop bit */
    outb(COM1 + 2, 0xC7);   /* enable FIFO, clear, 14-byte threshold */
    outb(COM1 + 4, 0x0B);   /* IRQs enabled (unused), RTS/DSR set */
}

void serial_putc(char c)
{
    while ((inb(COM1 + 5) & 0x20) == 0)
        ;
    outb(COM1, (uint8_t)c);
}

void serial_write(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++)
        serial_putc(s[i]);
}

int serial_getc_nonblock(void)
{
    if ((inb(COM1 + 5) & 0x01) == 0)
        return -1;
    return (int)inb(COM1);
}

/* -----------------------------------------------------------------------
 * Generic driver wrapper for COM1 serial ("com1").
 * ----------------------------------------------------------------------- */

static int serial_drv_init(struct driver *drv)
{
    (void)drv;
    serial_init();
    return 0;
}

/* Blocking read: poll the UART until `count` bytes have been received,
 * halting the CPU between polls. */
static int serial_drv_read(struct driver *drv, void *buf, size_t count)
{
    (void)drv;
    uint8_t *p = (uint8_t *)buf;
    int total = 0;
    while (total < (int)count) {
        int c = serial_getc_nonblock();
        if (c < 0) {
            cpu_idle();
            continue;
        }
        p[total++] = (uint8_t)c;
    }
    return total;
}

static int serial_drv_write(struct driver *drv, const void *buf, size_t count)
{
    (void)drv;
    serial_write((const char *)buf, count);
    return (int)count;
}

static int serial_drv_ioctl(struct driver *drv, unsigned long request,
                            void *arg)
{
    (void)drv;
    (void)request;
    (void)arg;
    return -1;   /* ENOSYS */
}

static void serial_drv_cleanup(struct driver *drv)
{
    (void)drv;
}

static const struct driver_ops serial_drv_ops = {
    .init    = serial_drv_init,
    .read    = serial_drv_read,
    .write   = serial_drv_write,
    .ioctl   = serial_drv_ioctl,
    .cleanup = serial_drv_cleanup,
};

struct driver serial_driver = {
    .name = "com1",
    .priv = NULL,
    .ops  = &serial_drv_ops,
};
