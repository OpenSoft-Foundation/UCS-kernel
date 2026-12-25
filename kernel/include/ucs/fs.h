#pragma once

#include <stddef.h>

/* UCShell filesystem interface.
 *
 * The root directory entries mirror the layout of the boot disk.
 * Navigation state (the current directory) lives here so that the
 * UCShell's `cd`, `ls` and `pwd` commands operate on the same view.
 */

void fs_init(void);

/* Current working directory ("/" after boot). */
const char *fs_cwd(void);

/* Change directory, Unix-style. Accepts absolute or relative paths,
 * "." and "..", and trailing slashes. Returns 0 on success, -1 if
 * path is not a directory on the disk. */
int fs_cd(const char *path);

/* List the entries directly inside the directory at `path`. With NULL
 * or ".", lists the current directory. */
void fs_list_dir(const char *path);

/* Look up a file entry by path. Returns its index in fs_entries, or -1
 * if not found (or if the path refers to "/"). */
int fs_lookup(const char *path);

/* Print the contents of file at `path`. Returns 0 on success, -1 if
 * path is not a regular file. */
int fs_cat(const char *path);
