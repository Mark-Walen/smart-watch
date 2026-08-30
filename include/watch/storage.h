/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_STORAGE_H_
#define WATCH_STORAGE_H_

#include <stdbool.h>
#include <stddef.h>
#include <zephyr/fs/fs.h>

#define WATCH_STORAGE_MOUNT_POINT "/SD:"

int watch_storage_init(void);
bool watch_storage_is_ready(void);
int watch_storage_self_test(void);
int watch_storage_open_unique(struct fs_file_t *file, const char *stem,
			      const char *extension, char *path, size_t path_size);

#endif
