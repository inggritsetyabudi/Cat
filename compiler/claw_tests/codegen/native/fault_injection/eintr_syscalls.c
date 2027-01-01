/* Test-only EINTR fault injection for generated Cat programs.
 *
 * Loaded with LD_PRELOAD by run_eintr_fault_tests.py; never
 * linked into the compiler or shipped in a generated program.
 * It fails the first N matching calls of one selected syscall
 * wrapper with -1/EINTR so the std.fs retry contract (retry
 * open/read/write/fstat/unlink, never retry close) is executed
 * instead of only code-reviewed:
 *
 *   CLAW_TEST_EINTR=open|read|write|fstat|unlink|close[:<count>]
 *   CLAW_TEST_EINTR=stdin|stdout[:<count>]   (std.io, i67 union)
 *
 * Matching is narrow so process startup and printing are never
 * the victim: open/unlink only fail for a path containing
 * "i67-eintr", read/write/fstat/close only fail on a
 * descriptor above stderr, stdin only fails reads on
 * descriptor 0, and stdout only fails writes on descriptor
 * 1/2 whose buffer contains the "i67-eintr-io" marker (the
 * builtin print path never writes that marker). The close case deliberately does
 * not close the descriptor before reporting EINTR: on Linux a
 * real interrupted close has already released it, and the
 * point under test is that std.fs reports close_failed(4)
 * instead of retrying (a retry here would succeed and turn
 * the expected failure into a false Ok).
 */
#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

typedef int (*open_fn)(const char *, int, ...);
typedef ssize_t (*read_fn)(int, void *, size_t);
typedef ssize_t (*write_fn)(int, const void *, size_t);
typedef int (*fstat_fn)(int, struct stat *);
typedef int (*unlink_fn)(const char *);
typedef int (*close_fn)(int);

static int initialized;
static char target[16];
static long remaining;

static void initialize(void) {
    if (initialized) {
        return;
    }
    initialized = 1;
    const char *spec = getenv("CLAW_TEST_EINTR");
    if (spec == NULL) {
        return;
    }
    const char *colon = strchr(spec, ':');
    const size_t length = colon != NULL ? (size_t)(colon - spec)
                                        : strlen(spec);
    if (length == 0 || length >= sizeof(target)) {
        return;
    }
    memcpy(target, spec, length);
    target[length] = '\0';
    remaining = colon != NULL ? strtol(colon + 1, NULL, 10) : 1;
    if (remaining < 0) {
        remaining = 0;
    }
}

static int should_fail(const char *name) {
    initialize();
    if (remaining > 0 && strcmp(target, name) == 0) {
        --remaining;
        errno = EINTR;
        return 1;
    }
    return 0;
}

static int path_matches(const char *path) {
    return path != NULL && strstr(path, "i67-eintr") != NULL;
}

int open(const char *path, int flags, ...) {
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }
    if (path_matches(path) && should_fail("open")) {
        return -1;
    }
    static open_fn real_open;
    if (real_open == NULL) {
        real_open = (open_fn)dlsym(RTLD_NEXT, "open");
    }
    return real_open(path, flags, mode);
}

ssize_t read(int fd, void *buf, size_t count) {
    if (fd > STDERR_FILENO && should_fail("read")) {
        return -1;
    }
    if (fd == STDIN_FILENO && should_fail("stdin")) {
        return -1;
    }
    static read_fn real_read;
    if (real_read == NULL) {
        real_read = (read_fn)dlsym(RTLD_NEXT, "read");
    }
    return real_read(fd, buf, count);
}

ssize_t write(int fd, const void *buf, size_t count) {
    if (fd > STDERR_FILENO && should_fail("write")) {
        return -1;
    }
    if ((fd == STDOUT_FILENO || fd == STDERR_FILENO) &&
        memmem(buf, count, "i67-eintr-io", 12) != NULL &&
        should_fail("stdout")) {
        return -1;
    }
    static write_fn real_write;
    if (real_write == NULL) {
        real_write = (write_fn)dlsym(RTLD_NEXT, "write");
    }
    return real_write(fd, buf, count);
}

int fstat(int fd, struct stat *buf) {
    if (fd > STDERR_FILENO && should_fail("fstat")) {
        return -1;
    }
    static fstat_fn real_fstat;
    if (real_fstat == NULL) {
        real_fstat = (fstat_fn)dlsym(RTLD_NEXT, "fstat");
    }
    return real_fstat(fd, buf);
}

int unlink(const char *path) {
    if (path_matches(path) && should_fail("unlink")) {
        return -1;
    }
    static unlink_fn real_unlink;
    if (real_unlink == NULL) {
        real_unlink = (unlink_fn)dlsym(RTLD_NEXT, "unlink");
    }
    return real_unlink(path);
}

int close(int fd) {
    if (fd > STDERR_FILENO && should_fail("close")) {
        return -1;
    }
    static close_fn real_close;
    if (real_close == NULL) {
        real_close = (close_fn)dlsym(RTLD_NEXT, "close");
    }
    return real_close(fd);
}
