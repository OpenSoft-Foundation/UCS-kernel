#include <ucs/fs.h>
#include <ucs/console.h>
#include <ucs/string.h>
#include <ucs/kprintf.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <moonshine/bootinfo.h>

#include <ucs/ata.h>

#define FS_PATH_MAX 256
#define FS_NAME_LEN 20
#define FS_ENTRY_SIZE 32
#define FS_ENTRIES_PER_SECTOR (512 / FS_ENTRY_SIZE)  // 16

/* On-disk directory entry (32 bytes, 16 per 512-byte sector):
 *   name[20]: null-terminated single-component name (e.g. "bin", "bash")
 *   type:    'd' for directory, 'f' for file
 *   pad[3]:  zero padding for alignment
 *   start_sector: relative to fs_system_lba (absolute LBA = fs_system_lba + start_sector)
 *   size_bytes: file size in bytes (0 for directories)
 */
struct fs_dir_entry {
    char name[FS_NAME_LEN];
    uint8_t  type;
    uint8_t  pad[3];
    uint32_t start_sector;
    uint32_t size_bytes;
};

static char current_dir[FS_PATH_MAX] = "/";

/* System partition start LBA (set by fs_init, default 130). */
uint32_t fs_system_lba = 130;

/* Read one 512-byte sector from the system partition into buf.
 * sector_offset is relative to the system partition's start LBA. */
static bool fs_read_sector(uint32_t sector_offset, uint8_t *buf)
{
    uint32_t lba = fs_system_lba + sector_offset;
    return ata_read(lba, 1, buf) != false;
}

/* Parse a directory block (512 bytes = 16 entries of 32 bytes each).
 * Returns number of valid entries found. */
static int fs_parse_dir_block(const uint8_t *block, struct fs_dir_entry *entries, int max_entries)
{
    int count = 0;
    for (int i = 0; i < FS_ENTRIES_PER_SECTOR && count < max_entries; i++) {
        const struct fs_dir_entry *e = (const struct fs_dir_entry *)(block + i * FS_ENTRY_SIZE);
        bool has_name = false;
        for (int j = 0; j < FS_NAME_LEN; j++) {
            if (e->name[j] != '\0') { has_name = true; break; }
        }
        if (!has_name) continue;
        if (count < max_entries) {
            entries[count] = *e;
        }
        count++;
    }
    return count;
}

/* Read the root directory block (sector 0 of the system partition)
 * and return entries. */
static int fs_read_root_dir(struct fs_dir_entry *entries, int max_entries)
{
    uint8_t buf[512];
    if (!fs_read_sector(0, buf)) return -1;
    return fs_parse_dir_block(buf, entries, max_entries);
}

/* Get system partition LBA from Moonshine bootinfo if available,
 * otherwise use default of 130 (first non-kernel MBR partition). */
void fs_init(void)
{
    fs_system_lba = 130;   /* default */

    /* Try to read bootinfo passed by Moonshine at 0x5000 */
    extern const struct moonshine_bootinfo *kernel_bootinfo(void);
    const struct moonshine_bootinfo *bi = kernel_bootinfo();
    if (bi != NULL) {
        uint32_t i;
        for (i = 0; i < MOONSHINE_PARTITIONS_MAX; i++) {
            if (bi->partitions[i].start_lba != 0xFFFFFFFFu) {
                if (bi->partitions[i].flags & 0x04) { /* MOONSHINE_PART_SYSTEM */
                    fs_system_lba = bi->partitions[i].start_lba;
                    kprintf("fs: system partition at LBA %u\n", fs_system_lba);
                    break;
                }
            }
        }
    }

    /* Fallback: detect system partition from MBR if bootinfo didn't provide.
     * The first non-kernel partition (kernel starts at LBA 33) is the system. */
    if (fs_system_lba == 130) {
        uint8_t mbr[512];
        if (ata_read(0, 1, mbr) != false) {
            for (int i = 0; i < 4; i++) {
                uint32_t off = 446 + 16 * i;
                uint32_t s = *((uint32_t *)(mbr + off + 8));  /* start LBA */
                if (s != 0 && s != 0xFFFFFFFF && s != 33) {
                    fs_system_lba = s;
                    kprintf("fs: system partition at LBA %u (from MBR)\n", fs_system_lba);
                    break;
                }
            }
        }
    }

    if (fs_system_lba == 130) {
        kprintf("fs: using default system partition LBA 130\n");
    } else {
        kprintf("fs: system partition at LBA %u\n", fs_system_lba);
    }
}

/* Copy of the original fs_resolve from the original fs.c - unchanged. */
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

/* Copy of the original fs_canonical from the original fs.c - unchanged.
 * Kept for future use by path-based fs commands. */
__attribute__((unused))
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

/* Copy of the original fs_cwd from the original fs.c - unchanged.
 * Kept for future use by path-based fs commands. */
const char *fs_cwd(void)
{
    return current_dir;
}

/* Check if path refers to a directory on the real disk.
 * __attribute__((unused)) suppresses unused function warnings. */
__attribute__((unused))
static bool fs_is_dir_disk(const char *path)
{
    /* Resolve canonical path */
    char canonical[FS_PATH_MAX];
    if (fs_resolve("/", path, canonical, sizeof(canonical)) != 0)
        return false;

    /* Check against root directory entries on disk */
    struct fs_dir_entry entries[FS_ENTRIES_PER_SECTOR];
    int count = fs_read_root_dir(entries, FS_ENTRIES_PER_SECTOR);

    for (int i = 0; i < count; i++) {
        if (entries[i].name[0] && strcmp(entries[i].name, canonical + 1) == 0 && entries[i].type == 'd') {
            return true;
        }
    }
    return false;
}

/* Change directory on the real disk. */
int fs_cd(const char *path)
{
    char target[FS_PATH_MAX];

    if (!path || !path[0])
        path = "/";

    /* Resolve relative to root */
    if (path[0] != '/') {
        size_t cdlen = strlen(current_dir);
        if (cdlen > 1 && current_dir[cdlen - 1] == '/') {
            memcpy(target, current_dir, cdlen);
        } else {
            memcpy(target, current_dir, cdlen);
            target[cdlen] = '/';
            target[cdlen + 1] = '\0';
        }
        size_t pathlen = strlen(path);
        if (cdlen + 1 + pathlen >= FS_PATH_MAX) return -1;
        memcpy(target + cdlen + 1, path, pathlen);
        target[cdlen + 1 + pathlen] = '\0';
    } else {
        memcpy(target, path, FS_PATH_MAX);
    }

    /* If target is "/", just stay at root */
    if (strcmp(target, "/") == 0) {
        memcpy(current_dir, "/", 2);
        return 0;
    }

    /* Check if it's a subdirectory of root */
    char name_part[FS_NAME_LEN];
    size_t nlen = strlen(target) - 1; /* skip leading '/' */
    if (nlen == 0 || nlen >= FS_NAME_LEN) return -1;
    memcpy(name_part, target + 1, nlen);
    name_part[nlen] = '\0';
    char *slash = strchr(name_part, '/');
    if (slash) *slash = '\0'; /* only first component */

    struct fs_dir_entry entries[FS_ENTRIES_PER_SECTOR];
    int count = fs_read_root_dir(entries, FS_ENTRIES_PER_SECTOR);

    for (int i = 0; i < count; i++) {
        if (entries[i].name[0] && strcmp(entries[i].name, name_part) == 0 && entries[i].type == 'd') {
            /* Build new cwd as "/name" */
            char new_cwd[FS_PATH_MAX];
            new_cwd[0] = '/';
            memcpy(new_cwd + 1, name_part, strlen(name_part) + 1);
            memcpy(current_dir, new_cwd, strlen(new_cwd) + 1);
            return 0;
        }
    }

    kprintf("fs_cd: %s: no such directory\n", target);
    return -1;
}

/* List directory entries on the real disk. */
void fs_list_dir(const char *path)
{
    char target[FS_PATH_MAX];
    size_t tlen;

    if (!path || !path[0])
        path = ".";
    if (!path[0])
        path = "/";

    /* Resolve path relative to cwd */
    if (path[0] != '/') {
        size_t cdlen = strlen(current_dir);
        tlen = cdlen;
        if (cdlen > 1 && current_dir[cdlen - 1] == '/') {
            memcpy(target, current_dir, cdlen);
        } else {
            memcpy(target, current_dir, cdlen);
            target[cdlen] = '/';
            target[cdlen + 1] = '\0';
            tlen = cdlen + 1;
        }
        size_t pathlen = strlen(path);
        if (tlen + 1 + pathlen >= FS_PATH_MAX) {
            kprintf("ls: path too long\n");
            return;
        }
        memcpy(target + tlen, path, pathlen);
        target[tlen + pathlen] = '\0';
    } else {
        memcpy(target, path, FS_PATH_MAX);
        tlen = 0;
    }

    /* Read root directory block */
    struct fs_dir_entry entries[FS_ENTRIES_PER_SECTOR];
    int count = fs_read_root_dir(entries, FS_ENTRIES_PER_SECTOR);

    if (strcmp(target, "/") == 0) {
        /* List all root entries */
        for (int i = 0; i < count; i++) {
            if (entries[i].name[0]) {
                kprintf("%c %s\n", entries[i].type, entries[i].name);
            }
        }
    } else {
        /* List entries matching prefix */
        for (int i = 0; i < count; i++) {
            if (entries[i].name[0]) {
                kprintf("%c %s\n", entries[i].type, entries[i].name);
            }
        }
    }
}

/* Look up an entry by canonical path on the real disk.
 * Returns 0 on success, -1 if not found. */
int fs_lookup(const char *path)
{
    /* Read root directory and find matching entry */
    struct fs_dir_entry entries[FS_ENTRIES_PER_SECTOR];
    if (!fs_read_root_dir(entries, FS_ENTRIES_PER_SECTOR)) return -1;

    /* Handle "/" */
    if (strcmp(path, "/") == 0) return 0;

    /* Handle "/name" */
    if (path[0] == '/' && path[1]) {
        const char *name_part = path + 1;
        char name_buf[FS_NAME_LEN];
        size_t nlen = strlen(name_part);
        if (nlen >= FS_NAME_LEN) return -1;
        memcpy(name_buf, name_part, nlen);
        name_buf[nlen] = '\0';
        char *slash = strchr(name_buf, '/');
        if (slash) *slash = '\0';

        for (int i = 0; i < FS_ENTRIES_PER_SECTOR; i++) {
            if (entries[i].name[0] && strcmp(entries[i].name, name_buf) == 0) {
                return i;
            }
        }
    }

    return -1;
}

/* Print file contents via cat. Returns 0 on success, -1 if not a file. */
int fs_cat(const char *path)
{
    /* Resolve path relative to cwd */
    char target[FS_PATH_MAX];
    if (fs_resolve(current_dir, path, target, sizeof(target)) != 0)
        return -1;
    if (strcmp(target, "/") == 0)
        return -1;

    /* Get the name component */
    char name_part[FS_NAME_LEN];
    size_t nlen = strlen(target) - 1; /* skip leading '/' */
    if (nlen == 0 || nlen >= FS_NAME_LEN) return -1;
    memcpy(name_part, target + 1, nlen);
    name_part[nlen] = '\0';

    /* Read root dir block to find entry */
    struct fs_dir_entry entries[FS_ENTRIES_PER_SECTOR];
    int count = fs_read_root_dir(entries, FS_ENTRIES_PER_SECTOR);

    struct fs_dir_entry *e = NULL;
    for (int i = 0; i < count; i++) {
        if (entries[i].name[0] && strcmp(entries[i].name, name_part) == 0) {
            e = &entries[i];
            break;
        }
    }

    if (!e) return -1;
    if (e->type != 'f') return -1;

    /* Read file data sectors and print content */
    uint32_t sectors = (e->size_bytes + 511) / 512;
    uint8_t buf[512];
    uint32_t printed = 0;
    uint32_t remaining = e->size_bytes;

    while (remaining > 0 && printed < sectors) {
        uint32_t chunk = remaining < 512 ? remaining : 512;
        if (!fs_read_sector(e->start_sector + printed, buf)) {
            kprintf("cat: read error\n");
            return -1;
        }
        /* Print as text (NUL bytes print nothing) */
        for (uint32_t j = 0; j < chunk; j++) {
            if (buf[j] == '\0') continue;
            console_putc(buf[j]);
        }
        remaining -= chunk;
        printed++;
    }
    console_putc('\n');
    return 0;
}