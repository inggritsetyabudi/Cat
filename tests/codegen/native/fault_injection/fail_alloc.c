/* Test-only allocation fault injection for generated Cat programs.
 *
 * Loaded with LD_PRELOAD by run_alloc_fault_tests.py; never linked
 * into the compiler or shipped in a generated program. It fails one
 * selected malloc/realloc call so the Vec/Arena OOM contracts are
 * executed instead of only code-reviewed:
 *
 *   CLAW_TEST_FAIL_ALLOC=malloc:<size>[:<count>]
 *   CLAW_TEST_FAIL_ALLOC=realloc:<size>[:<count>]
 *
 * <count> is the 1-based matching call to fail (default 1). A failed
 * realloc returns NULL and leaves the old block untouched, matching
 * the C contract the runtimes rely on.
 *
 * CLAW_TEST_ALLOC_REPORT_SIZE=<size> additionally counts successful
 * allocations and frees of that exact request size and reports them
 * on stderr at exit, which lets the Arena fixture prove its owned
 * payload String buffer was freed exactly once.
 */
#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_TRACKED 8192

typedef void *(*malloc_fn)(size_t);
typedef void *(*realloc_fn)(void *, size_t);
typedef void (*free_fn)(void *);

static malloc_fn real_malloc;
static realloc_fn real_realloc;
static free_fn real_free;
static int initialized;
static int fail_is_malloc;
static size_t fail_size;
static long fail_count;
static size_t report_size;
static long report_allocations;
static long report_frees;
static int tracking_overflow;

struct tracked {
    void *ptr;
    size_t size;
};
static struct tracked tracked[MAX_TRACKED];
static size_t tracked_count;

static void die(const char *message) {
    const size_t length = strlen(message);
    ssize_t written = write(STDERR_FILENO, message, length);
    (void)written;
    _exit(125);
}

static size_t parse_size(const char *text, const char **end) {
    if (*text < '0' || *text > '9') {
        die("alloc fault injection: malformed size\n");
    }
    size_t value = 0;
    while (*text >= '0' && *text <= '9') {
        const size_t digit = (size_t)(*text - '0');
        if (value > ((size_t)-1 - digit) / 10) {
            die("alloc fault injection: size overflow\n");
        }
        value = value * 10 + digit;
        ++text;
    }
    *end = text;
    return value;
}

static void initialize(void) {
    if (initialized) {
        return;
    }
    initialized = 1;
    real_malloc = (malloc_fn)dlsym(RTLD_NEXT, "malloc");
    real_realloc = (realloc_fn)dlsym(RTLD_NEXT, "realloc");
    real_free = (free_fn)dlsym(RTLD_NEXT, "free");
    if (!real_malloc || !real_realloc || !real_free) {
        die("alloc fault injection: allocator symbols unavailable\n");
    }

    const char *spec = getenv("CLAW_TEST_FAIL_ALLOC");
    if (spec) {
        const char *cursor = NULL;
        if (strncmp(spec, "malloc:", 7) == 0) {
            fail_is_malloc = 1;
            cursor = spec + 7;
        } else if (strncmp(spec, "realloc:", 8) == 0) {
            fail_is_malloc = 0;
            cursor = spec + 8;
        } else {
            die("alloc fault injection: expected malloc:<size> or realloc:<size>\n");
        }
        const char *end = NULL;
        fail_size = parse_size(cursor, &end);
        fail_count = 1;
        if (*end == ':') {
            const size_t count = parse_size(end + 1, &end);
            if (count == 0 || count > 1000000) {
                die("alloc fault injection: count out of range\n");
            }
            fail_count = (long)count;
        }
        if (*end != '\0' || fail_size == 0) {
            die("alloc fault injection: malformed failure spec\n");
        }
    }

    const char *report = getenv("CLAW_TEST_ALLOC_REPORT_SIZE");
    if (report) {
        const char *end = NULL;
        report_size = parse_size(report, &end);
        if (*end != '\0' || report_size == 0) {
            die("alloc fault injection: malformed report size\n");
        }
    }
}

static void track(void *ptr, size_t size) {
    if (!ptr) {
        return;
    }
    if (report_size && size == report_size) {
        ++report_allocations;
    }
    if (tracked_count == MAX_TRACKED) {
        tracking_overflow = 1;
        return;
    }
    tracked[tracked_count].ptr = ptr;
    tracked[tracked_count].size = size;
    ++tracked_count;
}

static void untrack(void *ptr, int count_free) {
    if (!ptr) {
        return;
    }
    for (size_t i = 0; i < tracked_count; ++i) {
        if (tracked[i].ptr == ptr) {
            if (count_free && report_size && tracked[i].size == report_size) {
                ++report_frees;
            }
            tracked[i] = tracked[tracked_count - 1];
            --tracked_count;
            return;
        }
    }
}

static int should_fail(int is_malloc, size_t size) {
    if (!fail_size || is_malloc != fail_is_malloc || size != fail_size) {
        return 0;
    }
    return --fail_count == 0;
}

void *malloc(size_t size) {
    initialize();
    if (should_fail(1, size)) {
        errno = ENOMEM;
        return NULL;
    }
    void *ptr = real_malloc(size);
    track(ptr, size);
    return ptr;
}

void *realloc(void *ptr, size_t size) {
    initialize();
    if (should_fail(0, size)) {
        errno = ENOMEM;
        return NULL;
    }
    void *moved = real_realloc(ptr, size);
    if (moved) {
        untrack(ptr, 0);
        track(moved, size);
    }
    return moved;
}

void free(void *ptr) {
    initialize();
    untrack(ptr, 1);
    real_free(ptr);
}

static void append_text(char **cursor, const char *text) {
    const size_t length = strlen(text);
    memcpy(*cursor, text, length);
    *cursor += length;
}

static void append_size(char **cursor, size_t value) {
    char digits[32];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (count != 0) {
        *(*cursor)++ = digits[--count];
    }
}

static void append_long(char **cursor, long value) {
    if (value < 0) {
        *(*cursor)++ = '-';
        append_size(cursor, (size_t)(-(value + 1)) + 1);
    } else {
        append_size(cursor, (size_t)value);
    }
}

__attribute__((destructor)) static void report(void) {
    if (!report_size) {
        return;
    }
    char buffer[160];
    char *cursor = buffer;
    append_text(&cursor, "alloc-report size=");
    append_size(&cursor, report_size);
    append_text(&cursor, " allocations=");
    append_long(&cursor, report_allocations);
    append_text(&cursor, " frees=");
    append_long(&cursor, report_frees);
    append_text(&cursor, " overflow=");
    append_long(&cursor, tracking_overflow);
    append_text(&cursor, "\n");
    ssize_t written = write(STDERR_FILENO, buffer, (size_t)(cursor - buffer));
    (void)written;
}
