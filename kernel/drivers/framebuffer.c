#include <ucs/framebuffer.h>
#include <ucs/string.h>
#include <stdint.h>

extern const uint8_t ucs_font8x16[256][16];

#define FB_FONT_WIDTH  8
#define FB_FONT_HEIGHT 16

static struct {
    volatile uint8_t *base;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t red_pos;
    uint32_t red_size;
    uint32_t green_pos;
    uint32_t green_size;
    uint32_t blue_pos;
    uint32_t blue_size;
    int cols;
    int rows;
    int col;
    int row;
    uint32_t fg;
    uint32_t bg;
    int active;
} fb;

static uint32_t fb_make_color(uint8_t r, uint8_t g, uint8_t b)
{
    uint32_t color = 0;

    if (fb.red_size)
        color |= (uint32_t)(r >> (8 - fb.red_size)) << fb.red_pos;
    if (fb.green_size)
        color |= (uint32_t)(g >> (8 - fb.green_size)) << fb.green_pos;
    if (fb.blue_size)
        color |= (uint32_t)(b >> (8 - fb.blue_size)) << fb.blue_pos;
    return color;
}

static inline void fb_putpixel(int x, int y, uint32_t color)
{
    if ((unsigned)x >= fb.width || (unsigned)y >= fb.height)
        return;

    volatile uint8_t *p = fb.base + (size_t)y * fb.pitch +
                          (size_t)x * (fb.bpp >> 3);
    if (fb.bpp == 32) {
        *(volatile uint32_t *)p = color;
    } else if (fb.bpp == 24) {
        p[0] = (uint8_t)color;
        p[1] = (uint8_t)(color >> 8);
        p[2] = (uint8_t)(color >> 16);
    }
}

static void fb_draw_glyph(int x, int y, unsigned char ch)
{
    const uint8_t *glyph = ucs_font8x16[ch];

    for (int gy = 0; gy < FB_FONT_HEIGHT; gy++) {
        uint8_t bits = glyph[gy];
        for (int gx = 0; gx < FB_FONT_WIDTH; gx++) {
            uint32_t color = (bits & (0x80u >> gx)) ? fb.fg : fb.bg;
            fb_putpixel(x + gx, y + gy, color);
        }
    }
}

static void fb_scroll(void)
{
    size_t line_bytes = (size_t)fb.pitch * FB_FONT_HEIGHT;

    if (fb.rows > 1) {
        memmove((void *)fb.base,
                (const void *)(fb.base + line_bytes),
                (size_t)(fb.rows - 1) * line_bytes);
    }
    memset((void *)(fb.base + (size_t)(fb.rows - 1) * line_bytes), 0,
           line_bytes);
    fb.row = fb.rows - 1;
}

void fb_init(const struct moonshine_framebuffer *info)
{
    fb.active = 0;
    if (!info || info->type != MOONSHINE_FB_TYPE_LINEAR_RGB)
        return;
    if (info->address == 0 ||
        info->width < FB_FONT_WIDTH || info->height < FB_FONT_HEIGHT)
        return;
    if (info->bpp != 32 && info->bpp != 24)
        return;

    uint32_t bytes_per_pixel = info->bpp >> 3;
    if (info->width > 0xFFFFFFFFu / bytes_per_pixel)
        return;
    if (info->pitch < info->width * bytes_per_pixel)
        return;

    if (info->red_mask_size == 0 || info->red_mask_size > 8 ||
        info->green_mask_size == 0 || info->green_mask_size > 8 ||
        info->blue_mask_size == 0 || info->blue_mask_size > 8)
        return;
    if (info->red_pos > info->bpp ||
        info->red_mask_size > info->bpp - info->red_pos ||
        info->green_pos > info->bpp ||
        info->green_mask_size > info->bpp - info->green_pos ||
        info->blue_pos > info->bpp ||
        info->blue_mask_size > info->bpp - info->blue_pos)
        return;

    uint64_t size = (uint64_t)info->pitch * info->height;
    if (info->address + size > 0x100000000ULL)
        return;

    fb.base = (volatile uint8_t *)(uintptr_t)info->address;
    fb.pitch = info->pitch;
    fb.width = info->width;
    fb.height = info->height;
    fb.bpp = info->bpp;
    fb.red_pos = info->red_pos;
    fb.red_size = info->red_mask_size;
    fb.green_pos = info->green_pos;
    fb.green_size = info->green_mask_size;
    fb.blue_pos = info->blue_pos;
    fb.blue_size = info->blue_mask_size;
    fb.cols = (int)(info->width / FB_FONT_WIDTH);
    fb.rows = (int)(info->height / FB_FONT_HEIGHT);
    fb.col = 0;
    fb.row = 0;
    fb.fg = fb_make_color(0xAA, 0xAA, 0xAA);
    fb.bg = fb_make_color(0x00, 0x00, 0x00);
    fb.active = 1;
    fb_clear();
}

int fb_available(void)
{
    return fb.active;
}

int fb_columns(void)
{
    return fb.active ? fb.cols : 0;
}

int fb_rows(void)
{
    return fb.active ? fb.rows : 0;
}

void fb_clear(void)
{
    if (!fb.active)
        return;
    memset((void *)fb.base, 0, (size_t)fb.pitch * fb.height);
    fb.col = 0;
    fb.row = 0;
}

void fb_putc(char c)
{
    unsigned char uc = (unsigned char)c;

    if (!fb.active)
        return;

    switch (uc) {
    case '\n':
        fb.col = 0;
        fb.row++;
        if (fb.row >= fb.rows)
            fb_scroll();
        break;

    case '\r':
        fb.col = 0;
        break;

    case '\b':
        if (fb.col > 0) {
            fb.col--;
            fb_draw_glyph(fb.col * FB_FONT_WIDTH, fb.row * FB_FONT_HEIGHT, ' ');
        }
        break;

    case '\t':
        do {
            fb_putc(' ');
        } while (fb.col % 8 != 0);
        return;

    default:
        if (uc < 0x20 || uc == 0x7F)
            break;
        fb_draw_glyph(fb.col * FB_FONT_WIDTH, fb.row * FB_FONT_HEIGHT, uc);
        fb.col++;
        if (fb.col >= fb.cols) {
            fb.col = 0;
            fb.row++;
            if (fb.row >= fb.rows)
                fb_scroll();
        }
        break;
    }
}

void fb_write(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++)
        fb_putc(s[i]);
}
