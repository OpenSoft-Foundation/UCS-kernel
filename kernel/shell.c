#include <ucs/shell.h>
#include <ucs/console.h>
#include <ucs/kprintf.h>
#include <ucs/string.h>
#include <ucs/timer.h>
#include <ucs/cpu.h>
#include <ucs/pmm.h>
#include <ucs/vmm.h>
#include <ucs/heap.h>
#include <ucs/kernel.h>
#include <ucs/fs.h>
#include <moonshine/bootinfo.h>
#include <ucs/vga.h>
#include <ucs/user.h>

#define HAVE_ATA 1

#ifdef HAVE_ATA
#include <ucs/ata.h>
#endif

#include <stdlib.h>
#include <ctype.h>
#include <string.h>

#define SHELL_LINE_MAX 128
#define SHELL_ARG_MAX  16
#define SHELL_HISTORY_MAX 16

static const char shell_prompt[] = "ucs> ";

static char shell_history[SHELL_HISTORY_MAX][SHELL_LINE_MAX];
static int shell_history_count;

static const char *e820_type_name(uint32_t type)
{
    switch (type) {
    case 1: return "usable";
    case 2: return "reserved";
    case 3: return "ACPI reclaim";
    case 4: return "ACPI NVS";
    case 5: return "bad RAM";
    default: return "unknown";
    }
}

static void shell_history_add(const char *line)
{
    if (!line[0])
        return;
    if (shell_history_count > 0 &&
        strcmp(shell_history[shell_history_count - 1], line) == 0)
        return;
    if (shell_history_count == SHELL_HISTORY_MAX) {
        memmove(shell_history[0], shell_history[1],
                (SHELL_HISTORY_MAX - 1) * SHELL_LINE_MAX);
        shell_history_count--;
    }
    strncpy(shell_history[shell_history_count], line, SHELL_LINE_MAX - 1);
    shell_history[shell_history_count][SHELL_LINE_MAX - 1] = '\0';
    shell_history_count++;
}

static void shell_copy_line(char *dst, size_t max, const char *src)
{
    size_t i = 0;
    while (i + 1 < max && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void shell_print_prompt(void)
{
    kprintf("ucs> ");
}

/* Redraw the input line using only CR, BS and spaces, so it works the same
 * on an ANSI serial terminal and the VGA text console. */
static void shell_redraw(const char *buf, size_t len, size_t cursor,
                         size_t *rendered)
{
    console_putc('\r');
    console_puts(shell_prompt);
    console_write(buf, len);

    size_t erase = *rendered > len ? *rendered - len : 0;
    for (size_t i = 0; i < erase; i++)
        console_putc(' ');

    size_t back = len + erase - cursor;
    for (size_t i = 0; i < back; i++)
        console_putc('\b');

    *rendered = len;
}

/* Wait up to ms for one input byte (used to complete an escape sequence). */
static int shell_read_timeout(uint32_t ms)
{
    uint64_t start = timer_ticks();
    uint64_t need = ((uint64_t)ms * timer_hz() + 999ULL) / 1000ULL;
    if (need == 0)
        need = 1;
    for (;;) {
        int c = console_getchar_nonblock();
        if (c >= 0)
            return c;
        if (timer_ticks() - start >= need)
            return -1;
        cpu_idle();
    }
}

enum shell_key {
    SHELL_KEY_NONE = 0,
    SHELL_KEY_UP,
    SHELL_KEY_DOWN,
    SHELL_KEY_LEFT,
    SHELL_KEY_RIGHT,
    SHELL_KEY_HOME,
    SHELL_KEY_END,
    SHELL_KEY_DELETE,
};

/* Parse the remains of an ANSI/VT escape sequence (after ESC). Supports CSI
 * (ESC [) and SS3 (ESC O) cursor/editing keys as sent by terminal emulators
 * and by the PS/2 keyboard driver. */
static enum shell_key shell_read_escape(void)
{
    int c = shell_read_timeout(250);
    if (c != '[' && c != 'O')
        return SHELL_KEY_NONE;

    char params[8];
    size_t pi = 0;
    c = shell_read_timeout(250);
    while (c >= 0 && !(c >= 0x40 && c <= 0x7E)) {
        if (pi + 1 < sizeof(params))
            params[pi++] = (char)c;
        c = shell_read_timeout(250);
    }
    params[pi] = '\0';
    if (c < 0)
        return SHELL_KEY_NONE;

    switch (c) {
    case 'A': return SHELL_KEY_UP;
    case 'B': return SHELL_KEY_DOWN;
    case 'C': return SHELL_KEY_RIGHT;
    case 'D': return SHELL_KEY_LEFT;
    case 'H': return SHELL_KEY_HOME;
    case 'F': return SHELL_KEY_END;
    case '~': {
        int num = 0;
        for (size_t i = 0; i < pi; i++) {
            if (params[i] < '0' || params[i] > '9')
                break;
            num = num * 10 + (params[i] - '0');
        }
        switch (num) {
        case 1: case 7: return SHELL_KEY_HOME;
        case 3: return SHELL_KEY_DELETE;
        case 4: case 8: return SHELL_KEY_END;
        default: return SHELL_KEY_NONE;
        }
    }
    default:
        return SHELL_KEY_NONE;
    }
}

static int shell_readline(char *buf, size_t max)
{
    static bool last_cr;
    size_t len = 0;
    size_t cursor = 0;
    size_t rendered = 0;
    int hist_index = shell_history_count;
    char draft[SHELL_LINE_MAX];

    draft[0] = '\0';
    buf[0] = '\0';

    for (;;) {
        int c = console_getchar();

        /* Swallow the LF of a CRLF sequence (serial terminals). */
        if (c == '\n' && last_cr) {
            last_cr = false;
            continue;
        }
        last_cr = false;

        if (c == '\r') {
            c = '\n';
            last_cr = true;
        }

        if (c == '\n') {
            console_putc('\n');
            buf[len] = '\0';
            return (int)len;
        }

        if (c == 0x1B) {          /* ESC: terminal escape sequence */
            switch (shell_read_escape()) {
            case SHELL_KEY_UP:
                if (hist_index > 0) {
                    if (hist_index == shell_history_count)
                        shell_copy_line(draft, sizeof(draft), buf);
                    hist_index--;
                    shell_copy_line(buf, max, shell_history[hist_index]);
                    len = strlen(buf);
                    cursor = len;
                    shell_redraw(buf, len, cursor, &rendered);
                }
                break;
            case SHELL_KEY_DOWN:
                if (hist_index < shell_history_count) {
                    hist_index++;
                    if (hist_index == shell_history_count)
                        shell_copy_line(buf, max, draft);
                    else
                        shell_copy_line(buf, max, shell_history[hist_index]);
                    len = strlen(buf);
                    cursor = len;
                    shell_redraw(buf, len, cursor, &rendered);
                }
                break;
            case SHELL_KEY_LEFT:
                if (cursor > 0) {
                    cursor--;
                    console_putc('\b');
                }
                break;
            case SHELL_KEY_RIGHT:
                if (cursor < len) {
                    console_putc(buf[cursor]);
                    cursor++;
                }
                break;
            case SHELL_KEY_HOME:
                while (cursor > 0) {
                    cursor--;
                    console_putc('\b');
                }
                break;
            case SHELL_KEY_END:
                while (cursor < len) {
                    console_putc(buf[cursor]);
                    cursor++;
                }
                break;
            case SHELL_KEY_DELETE:
                if (cursor < len) {
                    memmove(buf + cursor, buf + cursor + 1, len - cursor - 1);
                    len--;
                    shell_redraw(buf, len, cursor, &rendered);
                }
                break;
            default:
                break;
            }
            continue;
        }

        if (c == '\b' || c == 0x7F) {   /* backspace / delete */
            if (cursor > 0) {
                memmove(buf + cursor - 1, buf + cursor, len - cursor);
                cursor--;
                len--;
                shell_redraw(buf, len, cursor, &rendered);
            }
            continue;
        }

        if (c == 0x03) {          /* Ctrl+C: cancel line */
            console_puts("^C\n");
            buf[0] = '\0';
            return -1;
        }

        if (c == 0x0C) {          /* Ctrl+L: clear screen, redraw line */
            console_clear();
            console_puts(shell_prompt);
            console_write(buf, len);
            rendered = len;
            for (size_t i = cursor; i < len; i++)
                console_putc('\b');
            continue;
        }

        if (c == 0x01) {          /* Ctrl+A: start of line */
            while (cursor > 0) {
                cursor--;
                console_putc('\b');
            }
            continue;
        }

        if (c == 0x05) {          /* Ctrl+E: end of line */
            while (cursor < len) {
                console_putc(buf[cursor]);
                cursor++;
            }
            continue;
        }

        if (c == 0x0B) {          /* Ctrl+K: kill to end of line */
            len = cursor;
            shell_redraw(buf, len, cursor, &rendered);
            continue;
        }

        if (c == 0x15) {          /* Ctrl+U: kill whole line */
            len = 0;
            cursor = 0;
            shell_redraw(buf, len, cursor, &rendered);
            continue;
        }

        if (c == 0x17) {          /* Ctrl+W: delete previous word */
            size_t start = cursor;
            while (start > 0 && buf[start - 1] == ' ')
                start--;
            while (start > 0 && buf[start - 1] != ' ')
                start--;
            if (start < cursor) {
                memmove(buf + start, buf + cursor, len - cursor);
                len -= cursor - start;
                cursor = start;
                shell_redraw(buf, len, cursor, &rendered);
            }
            continue;
        }

        if (c < 0x20 || c >= 0x7F)
            continue;

        if (len + 1 >= max) {
            console_putc('\a');
            continue;
        }

        if (cursor == len) {
            buf[len++] = (char)c;
            cursor++;
            console_putc((char)c);
            rendered = len;
        } else {
            memmove(buf + cursor + 1, buf + cursor, len - cursor);
            buf[cursor++] = (char)c;
            len++;
            shell_redraw(buf, len, cursor, &rendered);
        }
    }
}

static int shell_tokenize(char *line, char **argv, int max_args)
{
    int argc = 0;
    char *p = line;

    while (*p) {
        while (*p == ' ' || *p == '\t')
            *p++ = '\0';
        if (!*p || argc >= max_args)
            break;

        if (*p == '"') {
            p++;
            argv[argc++] = p;
            while (*p && *p != '"')
                p++;
            if (*p == '"')
                *p++ = '\0';
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t')
                p++;
            if (*p)
                *p++ = '\0';
        }
    }
    return argc;
}

static void cmd_cat(const char *path)
{
    if (!path || !path[0]) {
        kprintf("cat: missing file operand\n");
        return;
    }
    if (fs_cat(path) != 0) {
        kprintf("cat: %s: no such file\n", path);
    }
}

static void cmd_help(void)
{
    kprintf("UCShell - BusyBox-like utilities for UCS\n");
    kprintf("UCS shell commands:\n");
    kprintf("Commands:\n");
    kprintf("  help        show this help\n");
    kprintf("  info        kernel, boot, CPU and memory summary\n");
    kprintf("  mem         physical memory and heap statistics\n");
    kprintf("  map         print the E820 memory map\n");
    kprintf("  cpu         CPU vendor/brand/features\n");
    kprintf("  uptime      time since boot (ms, ticks)\n");
    kprintf("  ticks       timer tick count\n");
    kprintf("  echo ...    print arguments\n");
    kprintf("  sleep <ms>  busy-wait using the timer interrupt\n");
    kprintf("  heaptest    exercise kmalloc/kfree\n");
    kprintf("  runuser     run the embedded ring-3 user program\n");
    kprintf("  history     show command history\n");
    kprintf("  clear       clear the terminal (VGA + ANSI serial)\n");
    kprintf("  version     print kernel version\n");
    kprintf("  cat <file>  print file contents\n");
    kprintf("  pwd         print current directory\n");
    kprintf("  ls          list directory contents\n");
    kprintf("  cd <path>   change current directory\n");
    kprintf("  hostname    show or set hostname\n");
    kprintf("  ata read    read disk sectors (LBA and count)\n");
    kprintf("  cat <file>  print file contents\n");
    kprintf("  reboot      reboot the machine\n");
    kprintf("  halt        stop the CPU\n");
    kprintf("  poweroff    attempt ACPI power-off\n");
    kprintf("  quit        exit QEMU via isa-debug-exit\n");
}

static void cmd_info(void)
{
    const struct moonshine_bootinfo *bi = kernel_bootinfo();
    const struct cpu_info *cpu = cpu_get_info();
    struct pmm_stats ps;
    struct heap_stats hs;
    pmm_get_stats(&ps);
    heap_get_stats(&hs);

    kprintf("Kernel:   %s (%s, built %s %s)\n", UCS_NAME, UCS_VERSION, __DATE__, __TIME__);
    kprintf("Arch:     x86_64 (long mode, 4-level paging)\n");
    kprintf("Boot:     Moonshine, drive=0x%x, E820 entries=%u\n",
            bi->boot_drive, bi->e820_count);
    kprintf("Kernel:   phys=%p size=%lu bytes\n",
            (void *)(uintptr_t)bi->kernel_phys, bi->kernel_size);
    kprintf("CPU:      %s %s\n", cpu->vendor, cpu->brand);
    kprintf("Paging:   kernel PML4=%p\n",
            (void *)(uintptr_t)vmm_kernel_pml4());
    kprintf("Memory:   usable=%lu MiB, free=%lu MiB, heap used=%lu KiB / %lu KiB\n",
            ps.usable_bytes >> 20, ps.free_bytes >> 20,
            hs.used_bytes >> 10, hs.mapped_bytes >> 10);
    kprintf("Uptime:   %lu ms, %lu ticks @ %u Hz\n",
            timer_uptime_ms(), timer_ticks(), timer_hz());
}

static void cmd_mem(void)
{
    struct pmm_stats ps;
    struct heap_stats hs;
    pmm_get_stats(&ps);
    heap_get_stats(&hs);

    kprintf("Physical memory manager:\n");
    kprintf("  usable:      %lu bytes (%lu MiB)\n", ps.usable_bytes, ps.usable_bytes >> 20);
    kprintf("  used:        %lu bytes (%lu MiB)\n", ps.used_bytes, ps.used_bytes >> 20);
    kprintf("  free:        %lu bytes (%lu MiB)\n", ps.free_bytes, ps.free_bytes >> 20);
    kprintf("  free frames: %lu of %lu (4 KiB each)\n", ps.free_frames, ps.total_frames);
    kprintf("Kernel heap:\n");
    kprintf("  virtual:     %p .. %p\n", (void *)(uintptr_t)VMM_HEAP_BASE,
            (void *)(uintptr_t)VMM_HEAP_LIMIT);
    kprintf("  mapped:      %lu bytes (%lu KiB)\n", hs.mapped_bytes, hs.mapped_bytes >> 10);
    kprintf("  used:        %lu bytes (%lu KiB)\n", hs.used_bytes, hs.used_bytes >> 10);
    kprintf("  free:        %lu bytes (%lu KiB)\n", hs.free_bytes, hs.free_bytes >> 10);
    kprintf("  blocks:      %lu\n", hs.blocks);
}

static void cmd_map(void)
{
    const struct moonshine_bootinfo *bi = kernel_bootinfo();
    uint32_t count = bi->e820_count;
    if (count > MOONSHINE_E820_MAX)
        count = MOONSHINE_E820_MAX;

    kprintf("E820 memory map (%u entries):\n", count);
    kprintf("  base               length             type\n");
    for (uint32_t i = 0; i < count; i++) {
        const struct moonshine_e820_entry *e = &bi->e820[i];
        kprintf("  %p  %p  %u (%s)\n",
                (void *)(uintptr_t)e->base, (void *)(uintptr_t)e->length,
                e->type, e820_type_name(e->type));
    }
}

static void cmd_cpu(void)
{
    const struct cpu_info *cpu = cpu_get_info();
    kprintf("Vendor: %s\n", cpu->vendor);
    kprintf("Brand:  %s\n", cpu->brand);
    kprintf("Leaves: basic max=0x%x, extended max=0x%x\n",
            cpu->max_basic_leaf, cpu->max_ext_leaf);
    kprintf("Feat 1: ecx=0x%08x edx=0x%08x\n",
            cpu->features_ecx, cpu->features_edx);
    kprintf("  SSE3=%d PCLMUL=%d SSSE3=%d SSE4.1=%d SSE4.2=%d AVX=%d\n",
            (cpu->features_ecx >> 0) & 1, (cpu->features_ecx >> 1) & 1,
            (cpu->features_ecx >> 9) & 1, (cpu->features_ecx >> 19) & 1,
            (cpu->features_ecx >> 20) & 1, (cpu->features_ecx >> 28) & 1);
    kprintf("  FPU=%d TSC=%d APIC=%d SSE=%d SSE2=%d\n",
            (cpu->features_edx >> 0) & 1, (cpu->features_edx >> 4) & 1,
            (cpu->features_edx >> 9) & 1, (cpu->features_edx >> 25) & 1,
            (cpu->features_edx >> 26) & 1);
    kprintf("Feat ext: edx=0x%08x\n", cpu->ext_features_edx);
    kprintf("  SYSCALL=%d NX=%d LM=%d\n",
            (cpu->ext_features_edx >> 11) & 1,
            (cpu->ext_features_edx >> 20) & 1,
            (cpu->ext_features_edx >> 29) & 1);
}

static void cmd_heaptest(void)
{
    const size_t a_size = 100, b_size = 4096, c_size = 33;
    unsigned char *a = kmalloc(a_size);
    unsigned char *b = kmalloc(b_size);
    unsigned char *c = kmalloc(c_size);
    struct heap_stats hs;

    if (!a || !b || !c) {
        kprintf("heaptest: allocation failed (a=%p b=%p c=%p)\n", a, b, c);
        kfree(a);
        kfree(b);
        kfree(c);
        return;
    }

    memset(a, 0xAA, a_size);
    memset(b, 0x55, b_size);
    memset(c, 0xCC, c_size);

    bool ok = true;
    for (size_t i = 0; i < a_size; i++)
        if (a[i] != 0xAA) ok = false;
    for (size_t i = 0; i < b_size; i++)
        if (b[i] != 0x55) ok = false;
    for (size_t i = 0; i < c_size; i++)
        if (c[i] != 0xCC) ok = false;

    heap_get_stats(&hs);
    kprintf("heaptest: a=%p(%lu) b=%p(%lu) c=%p(%lu) pattern=%s\n",
            (void *)a, (unsigned long)a_size, (void *)b, (unsigned long)b_size,
            (void *)c, (unsigned long)c_size, ok ? "ok" : "FAILED");
    kprintf("heaptest: heap used=%lu bytes, free=%lu bytes, blocks=%lu\n",
            hs.used_bytes, hs.free_bytes, hs.blocks);

    kfree(b);
    kfree(a);
    kfree(c);

    heap_get_stats(&hs);
    kprintf("heaptest: after free used=%lu bytes, free=%lu bytes, blocks=%lu\n",
            hs.used_bytes, hs.free_bytes, hs.blocks);
}

static void cmd_ata_read(const char *arg)
{
    if (!arg || !arg[0]) {
        kprintf("ata read: missing arguments\n");
        kprintf("usage: ata read <lba> <sectors>\n");
        return;
    }
    
    // Parse "<lba> <sectors>" as two whitespace-separated integers.
    uint32_t lba = 0;
    uint32_t sectors = 0;
    char *p = (char *)arg;
    int digits = 0;
    while (*p && *p != ' ') {
        if (*p >= '0' && *p <= '9') {
            lba = lba * 10 + (*p - '0');
            digits++;
        }
        p++;
    }
    if (*p != ' ' || digits == 0) {
        kprintf("invalid lba: %s\n", arg);
        return;
    }
    
    char *next = p + 1;
    while (*next) {
        if (*next >= '0' && *next <= '9') {
            sectors = sectors * 10 + (*next - '0');
            digits++;
        }
        next++;
    }
    if (digits == 0) {
        kprintf("invalid sectors: %s\n", arg);
        return;
    }
    
    uint8_t buffer[512 * 16];  // 16 sectors = 8KB buffer
    
    if (ata_read(lba, sectors, buffer) != true) {
        kprintf("ata read failed\n");
        return;
    }
    
    kprintf("Read %u sectors from LBA %u: ", sectors, lba);
    for (uint32_t i = 0; i < sectors; i++) {
        kprintf("  LBA %u: ", lba + i);
        for (int j = 0; j < 16; j++) {
            kprintf("%02x ", buffer[i * 16 + j]);
        }
        kprintf("\n");
    }
    kprintf("Read complete.\n");
}

static void cmd_hostname(const char *arg)
{
    if (!arg || !arg[0]) {
        kprintf("hostname: %s\n", kernel_hostname());
        return;
    }
    if (kernel_set_hostname(arg) != 0) {
        kprintf("hostname: name too long (max 63 chars)\n");
        return;
    }
    kprintf("hostname set to %s\n", kernel_hostname());
}

static void cmd_history(void)
{
    for (int i = 0; i < shell_history_count; i++)
        kprintf("%3d  %s\n", i + 1, shell_history[i]);
}

static void cmd_pwd(void)
{
    kprintf("current directory: %s\n", fs_cwd());
}

static void cmd_ls(const char *path)
{
    fs_list_dir(path);   /* NULL path lists the current directory */
}

static void cmd_cd(const char *path)
{
    if (!path) {
        kprintf("cd: missing directory\n");
        return;
    }
    if (fs_cd(path) != 0) {
        kprintf("cd: %s: no such directory\n", path);
    }
}

static void shell_execute(char *line)
{
    char *argv[SHELL_ARG_MAX];
    int argc = shell_tokenize(line, argv, SHELL_ARG_MAX);
    if (argc == 0)
        return;

    const char *cmd = argv[0];

    if (strcmp(cmd, "help") == 0) {
        cmd_help();
    } else if (strcmp(cmd, "info") == 0) {
        cmd_info();
    } else if (strcmp(cmd, "mem") == 0) {
        cmd_mem();
    } else if (strcmp(cmd, "map") == 0) {
        cmd_map();
    } else if (strcmp(cmd, "cpu") == 0) {
        cmd_cpu();
    } else if (strcmp(cmd, "uptime") == 0) {
        kprintf("uptime: %lu ms, %lu ticks\n", timer_uptime_ms(), timer_ticks());
    } else if (strcmp(cmd, "ticks") == 0) {
        kprintf("ticks: %lu\n", timer_ticks());
    } else if (strcmp(cmd, "echo") == 0) {
        for (int i = 1; i < argc; i++) {
            if (i > 1)
                console_putc(' ');
            console_puts(argv[i]);
        }
        console_putc('\n');
    } else if (strcmp(cmd, "sleep") == 0) {
        uint64_t ms;
        if (argc < 2 || parse_u64(argv[1], &ms) != 0) {
            kprintf("usage: sleep <milliseconds>\n");
        } else {
            kprintf("sleeping %lu ms...\n", ms);
            timer_sleep_ms((uint32_t)ms);
            kprintf("awake\n");
        }
    } else if (strcmp(cmd, "heaptest") == 0) {
        cmd_heaptest();
    } else if (strcmp(cmd, "runuser") == 0) {
        int rc = user_run_embedded_hello();
        kprintf("runuser: returned %d\n", rc);
    } else if (strcmp(cmd, "history") == 0) {
        cmd_history();
    } else if (strcmp(cmd, "clear") == 0) {
        console_clear();
    } else if (strcmp(cmd, "version") == 0) {
        kprintf("%s %s (x86_64, built %s %s)\n", UCS_NAME, UCS_VERSION, __DATE__, __TIME__);
    } else if (strcmp(cmd, "reboot") == 0) {
        kprintf("rebooting...\n");
        cpu_reboot();
    } else if (strcmp(cmd, "halt") == 0) {
        kprintf("halting CPU\n");
        cpu_halt_forever();
    } else if (strcmp(cmd, "poweroff") == 0) {
        kprintf("powering off...\n");
        cpu_poweroff();
    } else if (strcmp(cmd, "quit") == 0) {
        kprintf("quit: requesting debug exit\n");
        cpu_debug_exit(0);
        cpu_poweroff();
    } else if (strcmp(cmd, "pwd") == 0) {
        cmd_pwd();
    } else if (strcmp(cmd, "ls") == 0) {
        cmd_ls(argc > 1 ? argv[1] : NULL);
    } else if (strcmp(cmd, "cat") == 0) {
        cmd_cat(argc > 1 ? argv[1] : NULL);
    } else if (strcmp(cmd, "cd") == 0) {
        cmd_cd(argc > 1 ? argv[1] : NULL);
    } else if (strcmp(cmd, "hostname") == 0) {
        cmd_hostname(argc > 1 ? argv[1] : NULL);
    } else if (strcmp(cmd, "ata") == 0) {
        if (argc > 2 && strcmp(argv[1], "read") == 0) {
            // pass "lba sectors" as a single string argument
            char argbuf[SHELL_LINE_MAX];
            argbuf[0] = '\0';
            size_t pos = 0;
            size_t len2 = strlen(argv[2]);
            for (size_t i = 0; i < len2 && pos < sizeof(argbuf) - 1; i++) argbuf[pos++] = argv[2][i];
            if (pos < sizeof(argbuf) - 1) argbuf[pos++] = ' ';
            if (argc > 3) {
                size_t len3 = strlen(argv[3]);
                for (size_t i = 0; i < len3 && pos < sizeof(argbuf) - 1; i++) argbuf[pos++] = argv[3][i];
            }
            argbuf[pos] = '\0';
            cmd_ata_read(argbuf);
        } else {
            kprintf("usage: ata read <lba> <sectors>\n");
        }
    } else {
        kprintf("unknown command: %s (type 'help')\n", cmd);
    }
}

void shell_run(void)
{
    char line[SHELL_LINE_MAX];

    kprintf("UCS shell ready. Type 'help' for commands.\n");
    for (;;) {
        shell_print_prompt();
        int len = shell_readline(line, sizeof(line));
        if (len > 0) {
            shell_history_add(line);
            shell_execute(line);
        }
    }
}
