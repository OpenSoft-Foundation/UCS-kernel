#include <ucs/fs.h>
#include <ucs/console.h>
#include <ucs/string.h>
#include <ucs/kprintf.h>
#include <stdbool.h>

#define FS_PATH_MAX 256

/* On-disk style entry: path, type, and (for files) content text. */
typedef struct {
    char path[FS_PATH_MAX];
    bool is_dir;
    const char *content;
} fs_entry;

/* The UCS disk layout (hardcoded for now, backed by the boot image). */
static const fs_entry fs_entries[] = {
    { "/kernel",          true,  NULL },
    { "/kernel/hello.c",  false, "/* UCS user mode demo */\n.global _start\n_start:\n  /* entry point */\n" },
    { "/kernel/kernel.c", false, "#include <ucs/kernel.h>\n\nvoid kernel_main(...) {\n  /* kernel entry */\n}\n" },
    { "/kernel/shell.c",  false, "#include <ucs/shell.h>\n\nvoid shell_run(void) {\n  /* shell main loop */\n}\n" },
    { "/kernel/console.c",false, "#include <ucs/console.h>\n\nvoid console_init(void) {\n  /* init VGA + serial */\n}\n" },
    { "/kernel/fs.c",     false, "#include <ucs/fs.h>\n\n/* filesystem implementation */\n" },
    { "/kernel/drivers",  true,  NULL },
    { "/kernel/drivers/vga.c", false, "#include <ucs/vga.h>\n\nvoid vga_init(void) {\n  /* VGA text mode */\n}\n" },
    { "/kernel/drivers/serial.c", false, "#include <ucs/serial.h>\n\nvoid serial_init(void) {\n  /* COM1 serial */\n}\n" },
    { "/kernel/drivers/keyboard.c", false, "#include <ucs/keyboard.h>\n\nvoid keyboard_init(void) {\n  /* PS/2 keyboard */\n}\n" },
    { "/kernel/drivers/ata.c", false, "#include <ucs/io.h>\n\n/* ATA PIO disk reader */\n" },
    { "/kernel/mm",       true,  NULL },
    { "/kernel/mm/pmm.c", false, "#include <ucs/pmm.h>\n\n/* physical frame allocator */\n" },
    { "/kernel/mm/heap.c",false, "#include <ucs/heap.h>\n\n/* kernel heap */\n" },
    { "/kernel/lib",      true,  NULL },
    { "/kernel/lib/string.c", false, "#include <ucs/string.h>\n\n/* string functions */\n" },
    { "/kernel/lib/kprintf.c", false, "#include <ucs/kprintf.h>\n\n/* formatted output */\n" },
    { "/kernel/include",  true,  NULL },
    { "/kernel/include/ucs", true, NULL },
    { "/kernel/include/ucs/fs.h", false, "#pragma once\n\n/* filesystem header */\n" },
    { "/kernel/include/ucs/shell.h", false, "#pragma once\n\nvoid shell_run(void);\n" },
    { "/kernel/include/ucs/console.h", false, "#pragma once\n\nvoid console_init(void);\n" },
    { "/build",           true,  NULL },
    { "/build/kernel.bin",false, "[binary kernel image]\n" },
    { "/build/kernel.elf",false, "[binary kernel ELF]\n" },
    { "/build/ucs.img",   false, "[bootable disk image]\n" },
    { "/user",            true,  NULL },
    { "/user/hello.S",    false, "# UCS user-mode demo\n.section .text\n.global _start\n_start:\n  ret\n" },
    { "/user/linker.ld",  false, "ENTRY(_start)\nSECTIONS {\n  . = 0x400000;\n}\n" },
    { "/tools",           true,  NULL },
    { "/tools/mkimage.py",false, "#!/usr/bin/env python3\n\"\"\"Build UCS boot image.\"\"\"\n" },
    { "/tools/test_boot.py", false, "#!/usr/bin/env python3\n\"\"\"UCS boot tests.\"\"\"\n" },
    { "/docs",            true,  NULL },
    { "/docs/ARCHITECTURE.md", false, "# UCS Architecture\n\nUCS is a freestanding x86_64 kernel.\n" },
    { "/README.md",       false, "# UCS (User Centered System)\n\nUCS is a small, from-scratch operating system kernel for x86_64.\n" },
    { "/Makefile",        false, "# UCS build system\n\nCC := gcc\nARCH := x86_64\n" },
    { "/ucs.img",         false, "[UCS disk image, 32 MiB]\n" },
{ "/bin/bash", false, "#!/usr/bin/env bash\n# bash-ucs port" },
{ "/bin/bash/func", false, "" },
};

#define FS_ENTRY_COUNT ((int)(sizeof(fs_entries) / sizeof(fs_entries[0])))

static char current_dir[FS_PATH_MAX] = "/";

void fs_init(void)
{
}

const char *fs_cwd(void)
{
    return current_dir;
}

/* Resolve `path` against `base` into `out` (size out_size).
 * Handles absolute paths, relative paths, "." and "..", and
 * duplicate/trailing slashes. Returns 0 on success. */
static int fs_resolve(const char *base, const char *path,
                      char *out, size_t out_size)
{
    size_t olen = 0;
    const char *p = path;

    if (!p || !p[0])
        p = ".";

    if (p[0] == '/') {
        out[olen++] = '/';
        p++;
    } else if (base && base[0]) {
        size_t blen = strlen(base);
        if (blen >= out_size)
            return -1;
        memcpy(out, base, blen);
        olen = blen;
        if (olen == 0 || out[olen - 1] != '/')
            out[olen++] = '/';
    } else {
        out[olen++] = '/';
    }

    while (*p) {
        while (*p == '/')
            p++;
        if (!*p)
            break;

        const char *start = p;
        while (*p && *p != '/')
            p++;
        size_t len = (size_t)(p - start);

        if (len == 1 && start[0] == '.')
            continue;
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            if (olen > 1) {
                olen--;
                while (olen > 1 && out[olen - 1] != '/')
                    olen--;
            }
            if (olen == 0)
                out[olen++] = '/';
            continue;
        }

        if (olen > 1 && out[olen - 1] != '/')
            out[olen++] = '/';
        if (olen + len >= out_size)
            return -1;
        memcpy(out + olen, start, len);
        olen += len;
    }

    while (olen > 1 && out[olen - 1] == '/')
        olen--;
    if (olen == 0) {
        out[olen++] = '/';
    }
    out[olen] = '\0';
    return 0;
}

/* Resolve `path` to a canonical full path (relative to the current
 * directory if path is relative). Returns a pointer to a static
 * buffer; caller must use it before the next call. */
static const char *fs_canonical(const char *path)
{
    static char buf[FS_PATH_MAX];
    char target[FS_PATH_MAX];

    if (!path || !path[0]) {
        memcpy(buf, "/", 2);
        return buf;
    }

    if (fs_resolve(current_dir, path, target, sizeof(target)) != 0) {
        buf[0] = '/';
        buf[1] = '\0';
        return buf;
    }
    memcpy(buf, target, strlen(target) + 1);
    return buf;
}

/* Look up an entry by canonical path. Returns its index, or -1. */
int fs_lookup(const char *path)
{
    const char *canon = fs_canonical(path);
    if (strcmp(canon, "/") == 0)
        return -1;
    for (int i = 0; i < FS_ENTRY_COUNT; i++) {
        if (strcmp(fs_entries[i].path, canon) == 0)
            return i;
    }
    return -1;
}

/* Does a directory exist at `path`? */
static bool fs_is_dir(const char *path)
{
    const char *canon = fs_canonical(path);
    if (strcmp(canon, "/") == 0)
        return true;
    for (int i = 0; i < FS_ENTRY_COUNT; i++) {
        if (fs_entries[i].is_dir && strcmp(fs_entries[i].path, canon) == 0)
            return true;
    }
    return false;
}

/* Change directory, Unix-style. */
int fs_cd(const char *path)
{
    char target[FS_PATH_MAX];

    if (!path || !path[0])
        path = "/";

    if (fs_resolve(current_dir, path, target, sizeof(target)) != 0)
        return -1;

    if (!fs_is_dir(target))
        return -1;

    memcpy(current_dir, target, strlen(target) + 1);
    return 0;
}

/* List the entries directly inside the directory at `path`. */
void fs_list_dir(const char *path)
{
    char target[FS_PATH_MAX];
    size_t tlen;
    int count = 0;

    if (!path)
        path = ".";
    if (!path[0])
        path = "/";

    if (fs_resolve(current_dir, path, target, sizeof(target)) != 0) {
        kprintf("ls: %s: cannot resolve path\n", path);
        return;
    }
    if (!fs_is_dir(target)) {
        kprintf("ls: %s: no such directory\n", path);
        return;
    }

    tlen = strlen(target);
    for (int i = 0; i < FS_ENTRY_COUNT; i++) {
        const char *p = fs_entries[i].path;
        size_t plen = strlen(p);

        if (strcmp(target, "/") == 0) {
            const char *rest = p + 1;
            if (!strchr(rest, '/')) {
                kprintf("%s %s\n",
                        fs_entries[i].is_dir ? "d" : "-",
                        rest);
                count++;
            }
        } else if (plen > tlen + 1 &&
                   strncmp(p, target, tlen) == 0 &&
                   p[tlen] == '/') {
            const char *rest = p + tlen + 1;
            if (!strchr(rest, '/')) {
                kprintf("%s %s\n",
                        fs_entries[i].is_dir ? "d" : "-",
                        rest);
                count++;
            }
        }
    }
    kprintf("total %d\n", count);
}

/* Print file contents via cat. Returns 0 on success, -1 if not a file. */
int fs_cat(const char *path)
{
    int idx = fs_lookup(path);
    if (idx < 0)
        return -1;
    const fs_entry *e = &fs_entries[idx];
    if (e->is_dir || !e->content)
        return -1;
    kprintf("%s", e->content);
    if (e->content[strlen(e->content) - 1] != '\n')
        kprintf("\n");
    return 0;
}
