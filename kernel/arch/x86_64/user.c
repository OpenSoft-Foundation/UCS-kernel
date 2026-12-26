#include <ucs/user.h>
#include <ucs/types.h>
#include <ucs/string.h>
#include <ucs/kprintf.h>
#include <ucs/klog.h>
#include <ucs/console.h>
#include <ucs/pmm.h>
#include <ucs/vmm.h>
#include <ucs/gdt.h>
#include <ucs/fs.h>
#include <ucs/heap.h>
#include <ucs/io.h>
#include <stdbool.h>

#define USER_PROGRAM_BASE 0x400000ULL
#define USER_STACK_TOP    0x800000ULL
#define USER_STACK_PAGES  16ULL
#define USER_STACK_BASE   (USER_STACK_TOP - USER_STACK_PAGES * UCS_PAGE_SIZE)
#define USER_MAX_MAPPINGS 4096
#define USER_MAX_ARGC     32

/* Low user mappings live between 4 MiB and the stack; high user mappings
 * (for large non-PIE images such as the planned Bash port) may live above
 * 4 GiB and below the non-canonical hole. */
#define USER_HIGH_MIN   0x0000000100000000ULL
#define USER_HIGH_LIMIT 0x0000800000000000ULL

#define SYS_WRITE 1
#define SYS_EXIT  2

/* ELF64 structures (static ET_EXEC executables only). */
#define ELF_ET_EXEC   2
#define ELF_ET_DYN    3
#define ELF_PT_LOAD   1
#define ELF_PT_INTERP 3
#define ELF_PF_X      1
#define ELF_MACHINE_X86_64 62

struct elf64_ehdr {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} PACKED;

struct elf64_phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} PACKED;

/* Linux terminal window-size ioctl. */
#define TIOCGWINSZ 0x5413u

struct winsize {
    uint16_t ws_row;    /* rows, in characters */
    uint16_t ws_col;    /* columns, in characters */
    uint16_t ws_xpixel; /* horizontal size, pixels */
    uint16_t ws_ypixel; /* vertical size, pixels */
} __attribute__((packed));

extern const uint8_t user_hello_start[];
extern const uint8_t user_hello_end[];
extern uint8_t boot_stack_top[];

extern void user_mode_enter(uint64_t entry, uint64_t user_rsp);
extern void user_mode_resume(void);

/* Dedicated kernel stack used when the CPU takes int 0x80 from ring 3. */
static uint8_t user_syscall_stack[32768] __attribute__((aligned(16)));

static uint64_t user_mapped_virt[USER_MAX_MAPPINGS];
static uint64_t user_mapped_count;
static volatile uint64_t user_exit_code;
static volatile bool user_active;

static int map_user_page(uint64_t virt)
{
    if (user_mapped_count >= USER_MAX_MAPPINGS)
        return -1;

    uint64_t frame = pmm_alloc_frame();
    if (frame == 0)
        return -1;
    if (vmm_map_page(virt, frame, VMM_PRESENT | VMM_WRITABLE | VMM_USER) != 0) {
        pmm_free_frame(frame);
        return -1;
    }
    user_mapped_virt[user_mapped_count++] = virt;
    return 0;
}

static void cleanup_user_mappings(void)
{
    for (uint64_t i = 0; i < user_mapped_count; i++) {
        uint64_t phys = 0;
        if (vmm_unmap_page(user_mapped_virt[i], &phys) == 0 && phys != 0)
            pmm_free_frame(phys);
    }
    user_mapped_count = 0;
}

/* User heap (brk/sbrk arena) for musl-based user programs such as Bash. */
#define USER_HEAP_BASE 0x5000000000ULL
static uint64_t user_brk = USER_HEAP_BASE;

/* Anonymous mmap bump allocator, above the brk arena. */
#define USER_MMAP_BASE 0x6000000000ULL
static uint64_t user_mmap_next = USER_MMAP_BASE;

/* Extend the brk arena by mapping user pages up to new_break. */
static int user_brk_extend(uint64_t new_break)
{
    uint64_t page = UCS_PAGE_SIZE;
    if (new_break < user_brk)
        return 0;
    new_break = (new_break + page - 1) & ~(page - 1);
    uint64_t start = user_brk;
    while (start < new_break) {
        if (map_user_page(start) != 0)
            return -1;
        start += page;
    }
    user_brk = new_break;
    return 0;
}

void syscall_dispatch(trap_frame_t *tf)
{
    uint64_t number = tf->rax;
    bool linux_abi = (tf->err_code == 1);

    if (!user_active) {
        klog_write("user: syscall %lu from inactive context\n", number);
        tf->rax = (uint64_t)-1;
        return;
    }

    /* Custom UCS int 0x80 ABI (err_code == 0):
     *   write(1) = (buf, len)  rdi/rsi;  exit(2) = (code) rdi.
     * Linux syscall ABI (err_code == 1, `syscall` instruction):
     *   write(1) = (fd, buf, len) rdi/rsi/rdx;
     *   exit(60)/exit_group(231) = (code) rdi;
     *   arch_prctl(158), read(0), close(3), brk(12), mmap(9), writev(20)... */
    switch (number) {
    case SYS_WRITE: { /* 1 */
        uint64_t buf;
        uint64_t len;
        if (linux_abi) { /* write(fd, buf, len) */
            buf = tf->rsi;
            len = tf->rdx;
        } else {         /* write(buf, len) */
            buf = tf->rdi;
            len = tf->rsi;
        }
        if (len > 65536 || !vmm_user_range_ok(buf, len)) {
            tf->rax = (uint64_t)-1;
            break;
        }
        console_write((const char *)(uintptr_t)buf, (size_t)len);
        tf->rax = len;
        break;
    }

    case SYS_EXIT: { /* 2: custom exit(code); Linux open(path, flags, mode) */
        if (linux_abi) {
            tf->rax = (uint64_t)-38;   /* -ENOSYS: open not supported */
            break;
        }
        uint64_t code = tf->rdi;
        user_exit_code = code;

        /* Return to CPL0 at user_mode_resume(), which restores the kernel
         * stack and returns from user_mode_enter(). IF is cleared so no
         * interrupt can arrive while SS is still transitioning. */
        tf->rax = 0;
        tf->rip = (uint64_t)(uintptr_t)user_mode_resume;
        tf->cs = GDT_KERNEL_CODE;
        tf->rflags = 0x002;
        tf->rsp = 0;
        tf->ss = GDT_KERNEL_DATA;
        break;
    }

    case 60:  /* Linux exit(code) */
    case 231: { /* Linux exit_group(code) */
        uint64_t code = tf->rdi;
        user_exit_code = code;

        tf->rax = 0;
        tf->rip = (uint64_t)(uintptr_t)user_mode_resume;
        tf->cs = GDT_KERNEL_CODE;
        tf->rflags = 0x002;
        tf->rsp = 0;
        tf->ss = GDT_KERNEL_DATA;
        break;
    }

    case 158: { /* Linux arch_prctl(code, addr) */
        uint64_t code = tf->rdi;
        uint64_t addr = tf->rsi;
        if (code == 0x1002) {          /* ARCH_SET_FS */
            if (!vmm_user_range_ok(addr, 8)) {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
                break;
            }
            write_msr(0xC0000100u, addr);   /* MSR_FS_BASE */
            tf->rax = 0;
        } else if (code == 0x1003) {   /* ARCH_GET_FS */
            uint64_t fsbase = read_msr(0xC0000100u);
            if (!vmm_user_range_ok(addr, 8)) {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
                break;
            }
            *(uint64_t *)(uintptr_t)addr = fsbase;
            tf->rax = 0;
        } else if (code == 0x1001) {   /* ARCH_SET_GS */
            if (!vmm_user_range_ok(addr, 8)) {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
                break;
            }
            write_msr(0xC0000101u, addr);   /* MSR_GS_BASE */
            tf->rax = 0;
        } else if (code == 0x1004) {   /* ARCH_GET_GS */
            uint64_t gsbase = read_msr(0xC0000101u);
            if (!vmm_user_range_ok(addr, 8)) {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
                break;
            }
            *(uint64_t *)(uintptr_t)addr = gsbase;
            tf->rax = 0;
        } else {
            tf->rax = (uint64_t)-38;   /* -ENOSYS */
        }
        break;
    }

    case 0: { /* Linux read(fd, buf, len) */
        if (linux_abi) {
            uint64_t buf = tf->rsi;
            uint64_t len = tf->rdx;
            if (len > 65536 || !vmm_user_range_ok(buf, len)) {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
                break;
            }
            /* Minimal stdin: EOF so bash exits after "bash\n". */
            tf->rax = 0;
        }
        break;
    }

    case 3: { /* Linux close(fd) */
        if (linux_abi) {
            tf->rax = 0;
        }
        break;
    }

    case 19: { /* Linux readv(fd, iov, iovcnt): same EOF policy as read */
        if (linux_abi) {
            tf->rax = 0;
        }
        break;
    }

    case 20: { /* Linux writev(fd, iov, iovcnt) */
        if (linux_abi) {
            struct user_iovec {
                uint64_t base;
                uint64_t len;
            };
            uint64_t iov = tf->rsi;
            uint64_t iovcnt = tf->rdx;
            if (iovcnt > 1024) {
                tf->rax = (uint64_t)-14;   /* -EINVAL */
                break;
            }
            uint64_t total = 0;
            for (uint64_t i = 0; i < iovcnt; i++) {
                uint64_t ent = iov + i * 16;
                if (!vmm_user_range_ok(ent, 16)) {
                    tf->rax = (uint64_t)-14;   /* -EFAULT */
                    break;
                }
                struct user_iovec *vec =
                    (struct user_iovec *)(uintptr_t)ent;
                if (vec->len > 65536 ||
                    (vec->len > 0 && !vmm_user_range_ok(vec->base, vec->len))) {
                    tf->rax = (uint64_t)-14;   /* -EFAULT */
                    break;
                }
                if (vec->len > 0)
                    console_write((const char *)(uintptr_t)vec->base,
                                  (size_t)vec->len);
                total += vec->len;
            }
            tf->rax = total;
        }
        break;
    }

    case 12: { /* Linux brk(void *addr) */
        if (linux_abi) {
            uint64_t addr = tf->rdi;
            if (addr == 0) {
                tf->rax = user_brk;
            } else if (addr < user_brk) {
                user_brk = addr;
                tf->rax = addr;
            } else {
                if (user_brk_extend(addr) != 0)
                    tf->rax = (uint64_t)-12;   /* -ENOMEM */
                else
                    tf->rax = addr;
            }
        }
        break;
    }

    case 9: { /* Linux mmap(addr, len, prot, flags, fd, off): anonymous only */
        if (linux_abi) {
            uint64_t len = tf->rsi;
            uint64_t flags = tf->r10;
            uint64_t fd = tf->r8;
            (void)tf->rdi;   /* hint ignored */
            if ((flags & 0x20) == 0 || fd != (uint64_t)-1) {
                tf->rax = (uint64_t)-38;   /* -ENOSYS */
                break;
            }
            if (len == 0 || len > 0x10000000) {
                tf->rax = (uint64_t)-22;   /* -EINVAL */
                break;
            }
            uint64_t page = UCS_PAGE_SIZE;
            uint64_t pages = (len + page - 1) / page;
            uint64_t start = user_mmap_next;
            uint64_t end = start + pages * page;
            if (end >= USER_HIGH_LIMIT) {
                tf->rax = (uint64_t)-12;   /* -ENOMEM */
                break;
            }
            for (uint64_t a = start; a < end; a += page) {
                if (map_user_page(a) != 0) {
                    tf->rax = (uint64_t)-12;   /* -ENOMEM */
                    break;
                }
            }
            if (tf->rax == (uint64_t)-12)
                break;
            user_mmap_next = end;
            tf->rax = start;
        }
        break;
    }

    case 11: { /* Linux munmap(addr, len): pages stay until process exit */
        if (linux_abi) {
            tf->rax = 0;
        }
        break;
    }

    case 63: { /* Linux uname(struct utsname *name) */
        if (linux_abi) {
            uint64_t ptr = tf->rsi;
            if (!vmm_user_range_ok(ptr, 65536)) {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
                break;
            }
            uint8_t *u = (uint8_t *)(uintptr_t)ptr;
            memset(u, 0, 65536);
            memcpy(u, "ucs", 3);
            memcpy(u + 65, "ucs", 3);
            memcpy(u + 65 * 2, "unstable", 8);
            memcpy(u + 65 * 4, "x86_64", 6);
            tf->rax = 0;
        }
        break;
    }

    case 79: { /* Linux getcwd(buf, size) */
        if (linux_abi) {
            uint64_t buf = tf->rdi;
            uint64_t size = tf->rsi;
            const char *cwd = "/";
            size_t need = strlen(cwd) + 1;
            if (size < need) {
                tf->rax = (uint64_t)-34;   /* -ERANGE */
                break;
            }
            if (!vmm_user_range_ok(buf, size)) {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
                break;
            }
            memcpy((void *)(uintptr_t)buf, cwd, need);
            tf->rax = need;
        } else {
            tf->rax = (uint64_t)-38;   /* -ENOSYS */
        }
        break;
    }

    case 119: { /* Linux gethostname(name, len) */
        if (linux_abi) {
            uint64_t ptr = tf->rdi;
            uint64_t len = tf->rsi;
            if (len == 0 || !vmm_user_range_ok(ptr, len)) {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
                break;
            }
            memcpy((void *)(uintptr_t)ptr, "ucs", 3);
            if (len > 3)
                ((char *)(uintptr_t)ptr)[3] = '\0';
            tf->rax = 0;
        }
        break;
    }

    case 110: { /* Linux getppid() */
        if (linux_abi) {
            tf->rax = 1;
        }
        break;
    }

    case 228: { /* Linux clock_gettime(clk, tp) */
        if (linux_abi) {
            uint64_t tp = tf->rsi;
            if (tp != 0 && vmm_user_range_ok(tp, 16)) {
                *(uint64_t *)(uintptr_t)(tp + 0) = 0;
                *(uint64_t *)(uintptr_t)(tp + 8) = 0;
            }
            tf->rax = 0;
        }
        break;
    }

    case 72: { /* Linux fcntl(fd, cmd, ...) */
        if (linux_abi) {
            tf->rax = 0;
        }
        break;
    }

    case 4:   /* Linux stat(path, buf): path=rdi, buf=rsi */
        if (linux_abi) {
            uint64_t path = tf->rdi;
            uint64_t buf = tf->rsi;
            (void)path;
            if (buf != 0 && vmm_user_range_ok(buf, 48)) {
                uint8_t sbuf[48];
                memset(sbuf, 0, sizeof(sbuf));
                *(uint64_t *)sbuf = 1;               /* st_dev */
                *(uint64_t *)(sbuf + 8) = 1;         /* st_ino */
                *(uint32_t *)(sbuf + 16) = 0x41EDu;  /* st_mode = S_IFDIR | 0755 */
                *(uint32_t *)(sbuf + 20) = 2;        /* st_nlink */
                memcpy((void *)(uintptr_t)buf, sbuf, 48);
                tf->rax = 0;
            } else {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
            }
        } else {
            tf->rax = (uint64_t)-38;   /* -ENOSYS */
        }
        break;

    case 5:   /* Linux fstat(fd, buf): fd=rdi, buf=rsi */
        if (linux_abi) {
            uint64_t fd = tf->rdi;
            uint64_t buf = tf->rsi;
            if (buf > 0 && vmm_user_range_ok(buf, 48)) {
                uint8_t sbuf[48];
                memset(sbuf, 0, sizeof(sbuf));
                *(uint64_t *)sbuf = 1;               /* st_dev */
                *(uint64_t *)(sbuf + 8) = 1;         /* st_ino */
                *(uint32_t *)(sbuf + 16) = 0x41EDu;  /* st_mode = S_IFDIR | 0755 */
                *(uint32_t *)(sbuf + 20) = 2;        /* st_nlink */
                memcpy((void *)(uintptr_t)buf, sbuf, 48);
                tf->rax = 0;
            } else {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
            }
        } else {
            tf->rax = (uint64_t)-38;   /* -ENOSYS */
        }
        break;

    case 6:   /* Linux lstat(path, buf): path=rdi, buf=rsi */
        if (linux_abi) {
            uint64_t buf = tf->rsi;
            if (buf > 0 && vmm_user_range_ok(buf, 48)) {
                uint8_t sbuf[48];
                memset(sbuf, 0, sizeof(sbuf));
                *(uint64_t *)sbuf = 1;               /* st_dev */
                *(uint64_t *)(sbuf + 8) = 1;         /* st_ino */
                *(uint32_t *)(sbuf + 16) = 0x41EDu;  /* st_mode = S_IFDIR | 0755 */
                *(uint32_t *)(sbuf + 20) = 2;        /* st_nlink */
                memcpy((void *)(uintptr_t)buf, sbuf, 48);
                tf->rax = 0;
            } else {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
            }
        } else {
            tf->rax = (uint64_t)-38;   /* -ENOSYS */
        }
        break;

    case 262: /* Linux fstatat(dirfd, path, buf, flags): dirfd=rdi, path=rsi, buf=rdx, flags=r10 */
        if (linux_abi) {
            uint64_t dirfd = tf->rdi;
            uint64_t path = tf->rsi;
            uint64_t buf = tf->rdx;
            int flags = (int)tf->r10;
            (void)dirfd; (void)path; (void)flags;
            if (buf > 0 && vmm_user_range_ok(buf, 48)) {
                uint8_t sbuf[48];
                memset(sbuf, 0, sizeof(sbuf));
                *(uint64_t *)sbuf = 1;               /* st_dev */
                *(uint64_t *)(sbuf + 8) = 1;         /* st_ino */
                *(uint32_t *)(sbuf + 16) = 0x41EDu;  /* st_mode = S_IFDIR | 0755 */
                *(uint32_t *)(sbuf + 20) = 2;        /* st_nlink */
                memcpy((void *)(uintptr_t)buf, sbuf, 48);
                tf->rax = 0;
            } else {
                tf->rax = (uint64_t)-14;   /* -EFAULT */
            }
        } else {
            tf->rax = (uint64_t)-38;   /* -ENOSYS */
        }
        break;

    case 269: /* Linux faccessat(path, mode, flags): path=rsi, mode=rdx, flags=r10 */
        if (linux_abi) {
            tf->rax = 0;
        } else {
            tf->rax = (uint64_t)-38;   /* -ENOSYS */
        }
        break;

    case 439: /* Linux faccessat2(path, mode, flags): path=rsi, mode=rdx, flags=r10 */
        if (linux_abi) {
            tf->rax = 0;
        } else {
            tf->rax = (uint64_t)-38;   /* -ENOSYS */
        }
        break;

    case 8: { /* Linux lseek(fd, offset, whence): fd=rdi, offset=rsi, whence=rdx */
        if (linux_abi) {
            tf->rax = (uint64_t)-29;   /* -ESPIPE: console i/o is not seekable */
        }
        break;
    }

    case 13: /* Linux rt_sigaction */
    case 14: /* Linux rt_sigprocmask */
    case 21: /* Linux access */
    case 22: /* Linux pipe */
    case 35: /* Linux nanosleep */
    case 39: /* Linux getpid */
    case 57: /* Linux fork */
    case 59: /* Linux execve */
    case 61: /* Linux wait4 */
    case 62: /* Linux kill */
    case 78: /* Linux getdents */
    case 80: /* Linux chdir */
    case 95: /* Linux umask */
    case 99: /* Linux sysinfo */
    case 100: /* Linux times */
    case 102: /* Linux getuid */
    case 104: /* Linux getgid */
    case 107: /* Linux geteuid */
    case 108: /* Linux getegid */
    case 218: /* Linux set_tid_address */
        if (linux_abi) {
            tf->rax = (uint64_t)-38;   /* -ENOSYS stub */
        }
        break;

    case 16: { /* Linux ioctl(fd, request, arg): fd=rdi, request=rsi, arg=rdx */
        if (linux_abi) {
            uint64_t fd = tf->rdi;
            uint64_t request = tf->rsi;
            uint64_t arg = tf->rdx;
            (void)fd;
            if (request == TIOCGWINSZ) {
                /* Report the active terminal size (framebuffer grid or VGA). */
                int rows = console_rows();
                int cols = console_columns();
                if (rows <= 0)
                    rows = 25;
                if (cols <= 0)
                    cols = 80;
                if (arg != 0 && vmm_user_range_ok(arg, sizeof(struct winsize))) {
                    struct winsize *ws = (struct winsize *)(uintptr_t)arg;
                    ws->ws_row = (uint16_t)rows;
                    ws->ws_col = (uint16_t)cols;
                    ws->ws_xpixel = 0;
                    ws->ws_ypixel = 0;
                }
                tf->rax = 0;
            } else {
                tf->rax = (uint64_t)-38;   /* -ENOSYS: unsupported ioctl */
            }
        }
        break;
    }

    default:
        klog_write("user: unknown syscall %lu\n", number);
        tf->rax = (uint64_t)-1;
        break;
    }
}


static int user_enter(uint64_t entry, uint64_t user_rsp)
{
    user_exit_code = 0;
    user_active = true;

    tss_set_rsp0((uint64_t)(uintptr_t)(user_syscall_stack +
                                        sizeof(user_syscall_stack)));
    user_mode_enter(entry, user_rsp);

    user_active = false;
    tss_set_rsp0((uint64_t)(uintptr_t)boot_stack_top);

    cleanup_user_mappings();
    return (int)user_exit_code;
}

/* Map and initialize the user stack with argc/argv. */
static int user_setup_stack(int argc, char **argv, uint64_t *rsp_out)
{
    if (argc < 0 || argc > USER_MAX_ARGC)
        return -1;

    for (uint64_t i = 0; i < USER_STACK_PAGES; i++) {
        if (map_user_page(USER_STACK_BASE + i * UCS_PAGE_SIZE) != 0) {
            klog_printf("exec: failed to map user stack\n");
            return -1;
        }
    }

    uint64_t arg_ptrs[USER_MAX_ARGC];
    uint64_t sp = USER_STACK_TOP;

    /* Copy argument strings downward from the top of the stack. */
    for (int i = argc - 1; i >= 0; i--) {
        const char *arg = argv[i] ? argv[i] : "";
        size_t len = strlen(arg) + 1;
        if (len > sp - USER_STACK_BASE) {
            klog_printf("exec: arguments do not fit on user stack\n");
            return -1;
        }
        sp -= len;
        memcpy((void *)(uintptr_t)sp, arg, len);
        arg_ptrs[i] = sp;
    }

    /* Reserve argc, argv[], terminating NULL and an empty envp[]. */
    size_t words = 1 + (size_t)argc + 2;
    if (words * sizeof(uint64_t) > sp - USER_STACK_BASE) {
        klog_printf("exec: arguments do not fit on user stack\n");
        return -1;
    }
    sp = (sp - words * sizeof(uint64_t)) & ~0xFULL;

    uint64_t *frame = (uint64_t *)(uintptr_t)sp;
    frame[0] = (uint64_t)argc;
    for (int i = 0; i < argc; i++)
        frame[1 + (size_t)i] = arg_ptrs[i];
    frame[1 + (size_t)argc] = 0;       /* argv[argc] */
    frame[2 + (size_t)argc] = 0;       /* envp[0] */

    *rsp_out = sp;
    return 0;
}

static bool user_elf_range_ok(uint64_t start, uint64_t end)
{
    if (end <= start || end > USER_HIGH_LIMIT)
        return false;
    if (start >= USER_PROGRAM_BASE && end <= USER_STACK_BASE)
        return true;
    if (start >= USER_HIGH_MIN && end <= USER_HIGH_LIMIT)
        return true;
    return false;
}

struct loaded_segment {
    uint64_t start;
    uint64_t end;
    uint64_t vaddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t offset;
    uint32_t flags;
};

static void exec_error(const char *path, const char *reason)
{
    klog_printf("exec: %s: %s\n", path, reason);
}

/* Validate and map a static ET_EXEC ELF64 image. On success returns 0 and
 * stores its entry point; on failure all mappings are left for the caller's
 * cleanup_user_mappings() call. */
static int user_load_elf(const uint8_t *image, size_t size, const char *path,
                         uint64_t *entry_out)
{
    if (size < sizeof(struct elf64_ehdr)) {
        exec_error(path, "not an ELF executable");
        return -1;
    }

    const struct elf64_ehdr *eh = (const struct elf64_ehdr *)image;
    if (eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' ||
        eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F') {
        exec_error(path, "not an ELF executable");
        return -1;
    }
    if (eh->e_ident[4] != 2 || eh->e_ident[5] != 1) {
        exec_error(path, "not a 64-bit little-endian ELF");
        return -1;
    }
    if (eh->e_machine != ELF_MACHINE_X86_64) {
        exec_error(path, "not an x86_64 ELF");
        return -1;
    }
    if (eh->e_type == ELF_ET_DYN) {
        exec_error(path, "position-independent (PIE) executables are not supported");
        return -1;
    }
    if (eh->e_type != ELF_ET_EXEC) {
        exec_error(path, "not a static executable (ET_EXEC)");
        return -1;
    }
    if (eh->e_phentsize != sizeof(struct elf64_phdr) ||
        eh->e_phnum == 0 || eh->e_phnum > 64 ||
        eh->e_phoff > size ||
        (uint64_t)eh->e_phnum * sizeof(struct elf64_phdr) >
            size - eh->e_phoff) {
        exec_error(path, "invalid ELF program headers");
        return -1;
    }

    const struct elf64_phdr *phdrs =
        (const struct elf64_phdr *)(image + eh->e_phoff);
    struct loaded_segment segs[16];
    size_t seg_count = 0;
    bool entry_ok = false;

    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        const struct elf64_phdr *ph = &phdrs[i];
        if (ph->p_type == ELF_PT_INTERP) {
            exec_error(path, "dynamic executables are not supported yet");
            return -1;
        }
        if (ph->p_type != ELF_PT_LOAD || ph->p_memsz == 0)
            continue;
        if (seg_count >= ARRAY_LEN(segs)) {
            exec_error(path, "too many ELF load segments");
            return -1;
        }
        if (ph->p_filesz > ph->p_memsz || ph->p_offset > size ||
            ph->p_filesz > size - ph->p_offset) {
            exec_error(path, "truncated ELF segment");
            return -1;
        }
        if (ph->p_vaddr + ph->p_memsz < ph->p_vaddr) {
            exec_error(path, "ELF segment address overflow");
            return -1;
        }

        uint64_t start = ALIGN_DOWN(ph->p_vaddr, UCS_PAGE_SIZE);
        uint64_t end = ALIGN_UP(ph->p_vaddr + ph->p_memsz, UCS_PAGE_SIZE);
        if (!user_elf_range_ok(start, end)) {
            exec_error(path, "ELF segment outside user address space");
            return -1;
        }
        for (size_t j = 0; j < seg_count; j++) {
            if (start < segs[j].end && end > segs[j].start) {
                exec_error(path, "overlapping ELF segments");
                return -1;
            }
        }

        if ((ph->p_flags & ELF_PF_X) &&
            eh->e_entry >= ph->p_vaddr &&
            eh->e_entry < ph->p_vaddr + ph->p_memsz) {
            entry_ok = true;
        }

        segs[seg_count].start = start;
        segs[seg_count].end = end;
        segs[seg_count].vaddr = ph->p_vaddr;
        segs[seg_count].filesz = ph->p_filesz;
        segs[seg_count].memsz = ph->p_memsz;
        segs[seg_count].offset = ph->p_offset;
        segs[seg_count].flags = ph->p_flags;
        seg_count++;
    }

    if (seg_count == 0) {
        exec_error(path, "ELF has no loadable segments");
        return -1;
    }
    if (!entry_ok) {
        exec_error(path, "ELF entry point is not in an executable segment");
        return -1;
    }

    for (size_t s = 0; s < seg_count; s++) {
        const struct loaded_segment *seg = &segs[s];
        for (uint64_t addr = seg->start; addr < seg->end;
             addr += UCS_PAGE_SIZE) {
            if (map_user_page(addr) != 0) {
                exec_error(path, "out of memory mapping ELF segment");
                return -1;
            }
        }
        uint8_t *dst = (uint8_t *)(uintptr_t)seg->vaddr;
        if (seg->filesz > 0)
            memcpy(dst, image + seg->offset, (size_t)seg->filesz);
        if (seg->memsz > seg->filesz)
            memset(dst + seg->filesz, 0,
                   (size_t)(seg->memsz - seg->filesz));
    }

    *entry_out = eh->e_entry;
    return 0;
}

int user_run_embedded_hello(void)
{
    size_t size = (size_t)(user_hello_end - user_hello_start);
    if (size == 0 || size > 1024 * 1024) {
        klog_printf("user: invalid embedded image size %lu\n", (unsigned long)size);
        return -1;
    }

    user_mapped_count = 0;

    uint64_t program_pages = (size + UCS_PAGE_SIZE - 1) / UCS_PAGE_SIZE;
    for (uint64_t i = 0; i < program_pages; i++) {
        if (map_user_page(USER_PROGRAM_BASE + i * UCS_PAGE_SIZE) != 0) {
            klog_printf("user: failed to map program page %lu\n", i);
            cleanup_user_mappings();
            return -1;
        }
        uint64_t offset = i * UCS_PAGE_SIZE;
        size_t chunk = size - offset;
        if (chunk > UCS_PAGE_SIZE)
            chunk = UCS_PAGE_SIZE;
        memcpy((void *)(uintptr_t)(USER_PROGRAM_BASE + offset),
               user_hello_start + offset, chunk);
    }

    uint64_t user_rsp = USER_STACK_TOP;
    int stack_argc = 0;
    char *stack_argv[1] = { NULL };
    if (user_setup_stack(stack_argc, stack_argv, &user_rsp) != 0) {
        cleanup_user_mappings();
        return -1;
    }

    klog_printf("user: entering ring 3 at %p, stack %p, image %lu bytes\n",
            (void *)(uintptr_t)USER_PROGRAM_BASE,
            (void *)(uintptr_t)user_rsp, (unsigned long)size);

    return user_enter(USER_PROGRAM_BASE, user_rsp);
}

int user_exec_path(const char *path, int argc, char **argv)
{
    if (!path || !path[0]) {
        klog_printf("exec: empty path\n");
        return -1;
    }

    void *image_data = NULL;
    size_t image_size = 0;
    if (fs_read_file(path, &image_data, &image_size) != 0) {
        exec_error(path, "cannot read file");
        return -1;
    }

    user_mapped_count = 0;
    uint64_t entry = 0;
    int rc = user_load_elf((const uint8_t *)image_data, image_size, path,
                           &entry);
    kfree(image_data);
    if (rc != 0) {
        cleanup_user_mappings();
        return -1;
    }

    uint64_t user_rsp = USER_STACK_TOP;
    if (user_setup_stack(argc, argv, &user_rsp) != 0) {
        cleanup_user_mappings();
        return -1;
    }

    return user_enter(entry, user_rsp);
}
