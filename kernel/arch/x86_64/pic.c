#include <ucs/pic.h>
#include <ucs/io.h>

#define PIC1_CMD   0x20
#define PIC1_DATA  0x21
#define PIC2_CMD   0xA0
#define PIC2_DATA  0xA1

#define ICW1_INIT  0x10
#define ICW1_ICW4  0x01
#define ICW4_8086  0x01

void pic_init(void)
{
    outb(PIC1_CMD, ICW1_INIT | ICW1_ICW4);
    io_wait();
    outb(PIC2_CMD, ICW1_INIT | ICW1_ICW4);
    io_wait();

    outb(PIC1_DATA, 0x20);   /* master -> vectors 32..39 */
    io_wait();
    outb(PIC2_DATA, 0x28);   /* slave  -> vectors 40..47 */
    io_wait();

    outb(PIC1_DATA, 0x04);   /* slave on IRQ2 */
    io_wait();
    outb(PIC2_DATA, 0x02);   /* cascade identity */
    io_wait();

    outb(PIC1_DATA, ICW4_8086);
    io_wait();
    outb(PIC2_DATA, ICW4_8086);
    io_wait();

    /* Mask everything; drivers unmask what they need. */
    outb(PIC1_DATA, 0xFF);
    outb(PIC2_DATA, 0xFF);
}

void pic_unmask(uint8_t irq)
{
    if (irq < 8) {
        outb(PIC1_DATA, (uint8_t)(inb(PIC1_DATA) & ~(1u << irq)));
    } else if (irq < 16) {
        uint8_t bit = (uint8_t)(irq - 8);
        outb(PIC2_DATA, (uint8_t)(inb(PIC2_DATA) & ~(1u << bit)));
        outb(PIC1_DATA, (uint8_t)(inb(PIC1_DATA) & ~(1u << 2)));
    }
}

void pic_mask(uint8_t irq)
{
    if (irq < 8) {
        outb(PIC1_DATA, (uint8_t)(inb(PIC1_DATA) | (1u << irq)));
    } else if (irq < 16) {
        uint8_t bit = (uint8_t)(irq - 8);
        outb(PIC2_DATA, (uint8_t)(inb(PIC2_DATA) | (1u << bit)));
    }
}

void pic_send_eoi(uint8_t irq)
{
    if (irq >= 8)
        outb(PIC2_CMD, 0x20);
    outb(PIC1_CMD, 0x20);
}
