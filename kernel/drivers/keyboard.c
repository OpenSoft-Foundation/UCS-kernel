#include <ucs/keyboard.h>
#include <ucs/io.h>
#include <ucs/types.h>

#define KBD_DATA_PORT 0x60
#define KBD_STAT_PORT 0x64
#define KBD_BUF_SIZE  256

static char kbd_buf[KBD_BUF_SIZE];
static volatile uint32_t kbd_head;
static volatile uint32_t kbd_tail;

static bool kbd_lshift;
static bool kbd_rshift;
static bool kbd_caps;
static bool kbd_ctrl;
static bool kbd_extended;

/* Scancode set 1, US layout. Index is the make code (0x00..0x7F). */
static const char keymap_normal[128] = {
    [0x01] = 27,   [0x02] = '1',  [0x03] = '2',  [0x04] = '3',
    [0x05] = '4',  [0x06] = '5',  [0x07] = '6',  [0x08] = '7',
    [0x09] = '8',  [0x0A] = '9',  [0x0B] = '0',  [0x0C] = '-',
    [0x0D] = '=',  [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'q',  [0x11] = 'w',  [0x12] = 'e',  [0x13] = 'r',
    [0x14] = 't',  [0x15] = 'y',  [0x16] = 'u',  [0x17] = 'i',
    [0x18] = 'o',  [0x19] = 'p',  [0x1A] = '[',  [0x1B] = ']',
    [0x1C] = '\n',
    [0x1E] = 'a',  [0x1F] = 's',  [0x20] = 'd',  [0x21] = 'f',
    [0x22] = 'g',  [0x23] = 'h',  [0x24] = 'j',  [0x25] = 'k',
    [0x26] = 'l',  [0x27] = ';',  [0x28] = '\'', [0x29] = '`',
    [0x2B] = '\\',
    [0x2C] = 'z',  [0x2D] = 'x',  [0x2E] = 'c',  [0x2F] = 'v',
    [0x30] = 'b',  [0x31] = 'n',  [0x32] = 'm',  [0x33] = ',',
    [0x34] = '.',  [0x35] = '/',
    [0x39] = ' ',
};

static const char keymap_shift[128] = {
    [0x01] = 27,   [0x02] = '!',  [0x03] = '@',  [0x04] = '#',
    [0x05] = '$',  [0x06] = '%',  [0x07] = '^',  [0x08] = '&',
    [0x09] = '*',  [0x0A] = '(',  [0x0B] = ')',  [0x0C] = '_',
    [0x0D] = '+',  [0x0E] = '\b', [0x0F] = '\t',
    [0x1A] = '{',  [0x1B] = '}',  [0x1C] = '\n',
    [0x27] = ':',  [0x28] = '"',  [0x29] = '~',
    [0x2B] = '|',
    [0x33] = '<',  [0x34] = '>',  [0x35] = '?',
    [0x39] = ' ',
};

static void kbd_push(char c)
{
    uint32_t next = (kbd_head + 1) % KBD_BUF_SIZE;
    if (next != kbd_tail) {
        kbd_buf[kbd_head] = c;
        kbd_head = next;
    }
}

static void kbd_push_str(const char *s)
{
    while (*s)
        kbd_push(*s++);
}

void keyboard_init(void)
{
    /* Drain any stale controller output. */
    for (int i = 0; i < 16 && (inb(KBD_STAT_PORT) & 1); i++)
        (void)inb(KBD_DATA_PORT);

    kbd_head = kbd_tail = 0;
    kbd_lshift = kbd_rshift = kbd_caps = kbd_ctrl = kbd_extended = false;
}

void keyboard_on_irq(void)
{
    uint8_t sc = inb(KBD_DATA_PORT);

    if (sc == 0xE0) {
        kbd_extended = true;
        return;
    }
    if (kbd_extended) {
        kbd_extended = false;
        if (sc & 0x80) {
            /* Extended release: right Ctrl is E0 9D. */
            if (sc == 0x9D)
                kbd_ctrl = false;
            return;
        }
        /* Extended make codes: emit ANSI sequences for the line editor so
         * the PS/2 keyboard behaves like a serial terminal. */
        switch (sc) {
        case 0x1C: kbd_push('\n'); break;          /* keypad Enter */
        case 0x1D: kbd_ctrl = true; break;         /* right Ctrl */
        case 0x48: kbd_push_str("\x1b[A"); break;  /* Up */
        case 0x50: kbd_push_str("\x1b[B"); break;  /* Down */
        case 0x4D: kbd_push_str("\x1b[C"); break;  /* Right */
        case 0x4B: kbd_push_str("\x1b[D"); break;  /* Left */
        case 0x47: kbd_push_str("\x1b[H"); break;  /* Home */
        case 0x4F: kbd_push_str("\x1b[F"); break;  /* End */
        case 0x53: kbd_push_str("\x1b[3~"); break; /* Delete */
        default: break;
        }
        return;
    }

    if (sc == 0x1D) {
        kbd_ctrl = true;
        return;
    }
    if (sc == 0x9D) {
        kbd_ctrl = false;
        return;
    }
    if (sc == 0x2A) {
        kbd_lshift = true;
        return;
    }
    if (sc == 0x36) {
        kbd_rshift = true;
        return;
    }
    if (sc == 0x3A) {
        kbd_caps = !kbd_caps;
        return;
    }

    if (sc & 0x80) {
        uint8_t code = (uint8_t)(sc & 0x7F);
        if (code == 0x2A)
            kbd_lshift = false;
        else if (code == 0x36)
            kbd_rshift = false;
        return;
    }

    bool shift = kbd_lshift || kbd_rshift;
    char base = keymap_normal[sc];
    char out = 0;

    if (base >= 'a' && base <= 'z') {
        if (kbd_ctrl)
            out = (char)(base - 'a' + 1);   /* Ctrl+A..Ctrl+Z -> 0x01..0x1A */
        else {
            bool upper = shift ^ kbd_caps;
            out = upper ? (char)(base - 'a' + 'A') : base;
        }
    } else if (shift) {
        out = keymap_shift[sc];
    } else {
        out = base;
    }

    if (out)
        kbd_push(out);
}

int keyboard_getc(void)
{
    uint64_t flags = irq_save();
    int c = -1;
    if (kbd_tail != kbd_head) {
        c = (unsigned char)kbd_buf[kbd_tail];
        kbd_tail = (kbd_tail + 1) % KBD_BUF_SIZE;
    }
    irq_restore(flags);
    return c;
}
