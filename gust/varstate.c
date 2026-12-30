// iOS's data folder, which is empty at every start: kept once, and there from the beginning after that.
//   varstate save DEVICE OFFSET   everything under /private/var onto the raw disk, every minute, to one of two places in turn
//   varstate load FILE            back into /private/var, before launchd starts
// An entry is a header, the path, where a link points to, the attributes and the data, filled up to 8 bytes.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/xattr.h>
#include <unistd.h>

#define ROOT    "/private/var"
#define PLACE   (128ll << 20)
#define START   0x3154535455534756ull           // "VGSUTST1"
#define ENTRY   0x59525445u                     // "ETRY"

struct start { uint64_t magic, turn, bytes, entries; };
struct entry { uint32_t magic, mode, uid, gid, path, link, attributes, zero; int64_t mtime; uint64_t size; };

static uint8_t buffer[1 << 20];
static size_t held;
static off_t at, end;
static int out;
static uint64_t entries;
static bool bad;

static void
put(const void *data, size_t size)
{
	while (size != 0 && !bad) {
		size_t n = size < sizeof(buffer) - held ? size : sizeof(buffer) - held;

		memcpy(buffer + held, data, n);
		held += n;
		data = (const uint8_t *)data + n;
		size -= n;
		if (held == sizeof(buffer)) {
			bad = at + (off_t)held > end || pwrite(out, buffer, held, at) != (ssize_t)held;
			at += held;
			held = 0;
		}
	}
}

static void
fill(size_t size)
{
	put("\0\0\0\0\0\0\0", -size & 7);
}

// Logs, scratch files, what init makes itself at every start.
static bool
wanted(const char *path)
{
	static const char *const no[] = { "/tmp", "/jb", "/run", "/log", "/logs", "/vm", "/db/diagnostics", "/db/uuidtext", "/mobile/Library/Logs", "/root/Library/Logs" };

	for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++) {
		size_t n = strlen(no[i]);
		if (strncmp(path, no[i], n) == 0 && (path[n] == 0 || path[n] == '/')) {
			return false;
		}
	}
	return true;
}

static void
keep(const char *path)
{
	static uint8_t attributes[1 << 16], data[1 << 16];
	char full[PATH_MAX], link[PATH_MAX], names[4096];
	struct entry e = { .magic = ENTRY };
	struct stat st;
	ssize_t n;
	int fd = -1;

	snprintf(full, sizeof(full), ROOT "%s", path);
	if (lstat(full, &st) != 0 || !(S_ISREG(st.st_mode) || S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode))) {
		return;
	}
	if (S_ISREG(st.st_mode) && (fd = open(full, O_RDONLY | O_NOFOLLOW)) < 0) {
		printf("varstate: %s: %s\n", path, strerror(errno));
		return;
	}
	e.mode = st.st_mode, e.uid = st.st_uid, e.gid = st.st_gid, e.mtime = st.st_mtime;
	e.path = (uint32_t)strlen(path) + 1;
	if (S_ISLNK(st.st_mode) && (n = readlink(full, link, sizeof(link))) > 0) {
		e.link = (uint32_t)n;
	}
	n = listxattr(full, names, sizeof(names), XATTR_NOFOLLOW);
	for (char *name = names; n > 0 && name < names + n; name += strlen(name) + 1) {
		size_t head = 4 + strlen(name) + 1;
		ssize_t got = e.attributes + head < sizeof(attributes) ?
		    getxattr(full, name, attributes + e.attributes + head, sizeof(attributes) - e.attributes - head, 0, XATTR_NOFOLLOW) : -1;
		if (got >= 0) {
			memcpy(attributes + e.attributes, &(uint32_t){ (uint32_t)got }, 4);
			memcpy(attributes + e.attributes + 4, name, strlen(name) + 1);
			e.attributes += head + (size_t)got;
		}
	}
	e.size = fd >= 0 ? (uint64_t)st.st_size : 0;
	put(&e, sizeof(e));
	put(path, e.path), fill(e.path);
	put(link, e.link), fill(e.link);
	put(attributes, e.attributes), fill(e.attributes);
	for (uint64_t left = e.size; left != 0 && !bad; left -= (uint64_t)n) {
		n = read(fd, data, left < sizeof(data) ? left : sizeof(data));
		if (n <= 0) {                           // shorter by now
			n = (ssize_t)(left < sizeof(data) ? left : sizeof(data));
			memset(data, 0, (size_t)n);
		}
		put(data, (size_t)n);
	}
	fill(e.size);
	entries++;
	if (fd >= 0) {
		close(fd);
	}
	if (strstr(path, "csstore") != NULL) {
		printf("varstate: %s, %lld bytes\n", path, (long long)st.st_size);
	}
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(full);
		struct dirent *de;

		while (d != NULL && (de = readdir(d)) != NULL) {
			char below[PATH_MAX];

			snprintf(below, sizeof(below), "%s/%s", path, de->d_name);
			if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0 && wanted(below)) {
				keep(below);
			}
		}
		if (d != NULL) {
			closedir(d);
		}
	}
}

static int
save(const char *device, off_t offset)
{
	out = open(device, O_RDWR);
	if (out < 0) {
		printf("varstate: %s: %s\n", device, strerror(errno));
		return 1;
	}
	for (uint64_t turn = 1;; turn++) {
		struct start s = { START, turn, 0, 0 };
		off_t place = offset + (off_t)(turn & 1) * PLACE;
		static uint8_t block[4096];

		sleep(60);
		memset(block, 0, sizeof(block));
		pwrite(out, block, sizeof(block), place);
		held = 0, entries = 0, bad = false, at = place + 4096, end = place + PLACE;
		keep("");
		s.bytes = (uint64_t)(at - place) - 4096 + held;
		s.entries = entries;
		held = (held + 4095) & ~4095ul;
		bad = bad || at + (off_t)held > end || pwrite(out, buffer, held, at) != (ssize_t)held;
		memcpy(block, &s, sizeof(s));
		if (!bad) {
			bad = pwrite(out, block, sizeof(block), place) != sizeof(block);
		}
		printf("varstate: turn %llu %s: %llu entries, %llu KB (%s)\n", turn, bad ? "FAILED" : "kept", entries, s.bytes >> 10, bad ? strerror(errno) : "good");
		fflush(stdout);
	}
}

static bool
make(const struct entry *e, const char *path, const uint8_t *link, const uint8_t *attributes, const uint8_t *data)
{
	char full[PATH_MAX], target[PATH_MAX] = "";
	struct timeval times[2] = { { e->mtime, 0 }, { e->mtime, 0 } };
	bool good = true;

	snprintf(full, sizeof(full), ROOT "%s", path);
	if (S_ISDIR(e->mode)) {
		good = mkdir(full, e->mode & 07777) == 0 || errno == EEXIST;
	} else if (S_ISLNK(e->mode)) {
		memcpy(target, link, e->link);
		target[e->link] = 0;
		return symlink(target, full) == 0 ? lchown(full, e->uid, e->gid) == 0 : errno == EEXIST;
	} else {
		int fd = open(full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);

		good = fd >= 0 && write(fd, data, e->size) == (ssize_t)e->size;
		if (fd >= 0) {
			close(fd);
		}
	}
	for (uint32_t i = 0; good && i < e->attributes;) {
		uint32_t n;
		const char *name = (const char *)attributes + i + 4;

		memcpy(&n, attributes + i, 4);
		i += 4 + (uint32_t)strlen(name) + 1;
		(void)setxattr(full, name, attributes + i, n, 0, XATTR_NOFOLLOW);
		i += n;
	}
	good = good && chown(full, e->uid, e->gid) == 0 && chmod(full, e->mode & 07777) == 0;
	(void)utimes(full, times);
	return good;
}

#define UP(n) (((size_t)(n) + 7) & ~(size_t)7)

static int
load(const char *file)
{
	int fd = open(file, O_RDONLY);
	struct stat st;
	const struct start *s;
	uint8_t *all;
	size_t i = 4096, stop, failed = 0;
	uint64_t done = 0;

	if (fd < 0 || fstat(fd, &st) != 0 || st.st_size < 4096 || (all = malloc((size_t)st.st_size)) == NULL) {
		printf("varstate: %s: %s\n", file, strerror(errno));
		return 1;
	}
	for (off_t have = 0; have < st.st_size;) {
		ssize_t n = read(fd, all + have, (size_t)(st.st_size - have));
		if (n <= 0) {
			printf("varstate: %s: read: %s\n", file, strerror(errno));
			return 1;
		}
		have += n;
	}
	s = (const void *)all;
	stop = 4096 + s->bytes;
	if (s->magic != START || stop > (size_t)st.st_size) {
		printf("varstate: %s is not whole\n", file);
		return 1;
	}
	while (i + sizeof(struct entry) <= stop) {
		const struct entry *e = (const void *)(all + i);
		const uint8_t *path = all + i + sizeof(*e), *link = path + UP(e->path), *attributes = link + UP(e->link), *data = attributes + UP(e->attributes);

		if (e->magic != ENTRY || data + e->size > all + stop) {
			break;
		}
		if (!make(e, (const char *)path, link, attributes, data)) {
			if (failed++ < 10) {
				printf("varstate: %s: %s\n", path, strerror(errno));
			}
		}
		done++;
		i = (size_t)(data - all) + UP(e->size);
	}
	printf("varstate: %llu of %llu entries back, %zu failed, %llu KB\n", done, s->entries, failed, s->bytes >> 10);
	return done == s->entries && failed == 0 ? 0 : 1;
}

int
main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc == 4 && strcmp(argv[1], "save") == 0) {
		return save(argv[2], strtoll(argv[3], NULL, 0));
	}
	if (argc == 3 && strcmp(argv[1], "load") == 0) {
		return load(argv[2]);
	}
	return 2;
}
