/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/storage.h>

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(watch_storage, LOG_LEVEL_INF);
FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(sd_fatfs));

static bool storage_ready;

int watch_storage_init(void)
{
	struct fs_mount_t *mount = &FS_FSTAB_ENTRY(DT_NODELABEL(sd_fatfs));
	int ret = fs_mount(mount);

	storage_ready = (ret == 0 || ret == -EBUSY);
	LOG_INF("Micro SD mount %s (%d)", storage_ready ? "ready" : "failed", ret);
	return storage_ready ? 0 : ret;
}

bool watch_storage_is_ready(void)
{
	return storage_ready;
}

int watch_storage_self_test(void)
{
	static const uint8_t pattern[] = {0x53, 0x46, 0x35, 0x32, 0xa5, 0x5a, 0x12, 0x34};
	uint8_t readback[sizeof(pattern)] = {0};
	struct fs_file_t file;
	const char *path = WATCH_STORAGE_MOUNT_POINT "/SD_TEST.BIN";
	int ret;

	if (!storage_ready) {
		return -ENODEV;
	}
	fs_file_t_init(&file);
	ret = fs_open(&file, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);
	if (ret < 0) {
		return ret;
	}
	ssize_t count = fs_write(&file, pattern, sizeof(pattern));
	ret = count == sizeof(pattern) ? fs_sync(&file) : -EIO;
	(void)fs_close(&file);
	if (ret < 0) {
		return ret;
	}
	fs_file_t_init(&file);
	ret = fs_open(&file, path, FS_O_READ);
	if (ret < 0) {
		return ret;
	}
	count = fs_read(&file, readback, sizeof(readback));
	(void)fs_close(&file);
	ret = (count == sizeof(readback) && memcmp(pattern, readback, sizeof(pattern)) == 0) ? 0 : -EIO;
	LOG_INF("Micro SD read/write self-test %s", ret == 0 ? "PASS" : "FAIL");
	return ret;
}

int watch_storage_open_unique(struct fs_file_t *file, const char *stem,
			      const char *extension, char *path, size_t path_size)
{
	struct fs_dirent entry;

	if (!storage_ready) {
		return -ENODEV;
	}
	for (uint32_t index = 0; index < 1000; index++) {
		snprintk(path, path_size, WATCH_STORAGE_MOUNT_POINT "/%s_%03u.%s",
			 stem, index, extension);
		if (fs_stat(path, &entry) == -ENOENT) {
			fs_file_t_init(file);
			return fs_open(file, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);
		}
	}
	return -ENOSPC;
}
