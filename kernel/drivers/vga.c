#include <ucs/vga.h>
#include <ucs/io.h>
#include <ucs/string.h>

#define VGA_WIDTH  80
#define VGA_HEIGHT 25
#define VGA_TEXT_BUFFER ((volatile uint16_t *)0xB8000)

static int vga_row;
static int vga_col;
static uint8_t vga_attr = 0x07;   /* light grey on black */

static uint16_t vga_cell(char c)
{
    return (uint16_t)((uint8_t)c | ((uint16_t)vga_attr << 8));
}

static void vga_update_cursor(void)
{
    uint16_t pos = (uint16_t)(vga_row * VGA_WIDTH + vga_col);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

static void vga_scroll(void)
{
    for (int i = 0; i < (VGA_HEIGHT - 1) * VGA_WIDTH; i++)
        VGA_TEXT_BUFFER[i] = VGA_TEXT_BUFFER[i + VGA_WIDTH];
    for (int i = (VGA_HEIGHT - 1) * VGA_WIDTH; i < VGA_HEIGHT * VGA_WIDTH; i++)
        VGA_TEXT_BUFFER[i] = vga_cell(' ');
    vga_row = VGA_HEIGHT - 1;
}

void vga_clear(void)
{
    for (int i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++)
        VGA_TEXT_BUFFER[i] = vga_cell(' ');
    vga_row = 0;
    vga_col = 0;
    vga_update_cursor();
}

void vga_init(void)
{
    vga_attr = 0x07;
    vga_clear();

    /* Enable a visible text-mode cursor. */
    outb(0x3D4, 0x0A);
    outb(0x3D5, (uint8_t)((inb(0x3D5) & 0xC0) | 14));
    outb(0x3D4, 0x0B);
    outb(0x3D5, (uint8_t)((inb(0x3D5) & 0xE0) | 15));
}

void vga_set_attr(uint8_t attr)
{
    vga_attr = attr;
}

uint8_t vga_get_attr(void)
{
    return vga_attr;
}

int vga_columns(void)
{
    return VGA_WIDTH;
}

int vga_rows(void)
{
    return VGA_HEIGHT;
}

void vga_putc(char c)
{
    switch (c) {
    case '\n':
        vga_col = 0;
        vga_row++;
        if (vga_row >= VGA_HEIGHT)
            vga_scroll();
        break;

    case '\r':
        vga_col = 0;
        break;

    case '\b':
        if (vga_col > 0) {
            vga_col--;
            VGA_TEXT_BUFFER[vga_row * VGA_WIDTH + vga_col] = vga_cell(' ');
        }
        break;

    case '\t':
        do {
            vga_putc(' ');
        } while (vga_col % 8 != 0);
        return;

    default:
        if ((unsigned char)c < 0x20 || (unsigned char)c == 0x7F)
            break;
        VGA_TEXT_BUFFER[vga_row * VGA_WIDTH + vga_col] = vga_cell(c);
        vga_col++;
        if (vga_col >= VGA_WIDTH) {
            vga_col = 0;
            vga_row++;
            if (vga_row >= VGA_HEIGHT)
                vga_scroll();
        }
        break;
    }
    vga_update_cursor();
}

void vga_write(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++)
        vga_putc(s[i]);
}
