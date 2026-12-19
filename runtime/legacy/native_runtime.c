#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct claw_slice {
    const unsigned char* ptr;
    int64_t len;
} claw_slice;

typedef struct claw_buffer {
    unsigned char* ptr;
    int64_t len;
    int64_t cap;
} claw_buffer;

static void claw_write_bytes(const unsigned char* ptr, int64_t len) {
    if (ptr == NULL || len <= 0) {
        return;
    }
    fwrite(ptr, 1, (size_t)len, stdout);
}

static void claw_write_u128(unsigned __int128 magnitude) {
    if (magnitude == 0) {
        fputc('0', stdout);
        return;
    }

    char buffer[48];
    size_t count = 0;
    while (magnitude > 0) {
        buffer[count++] = (char)('0' + (magnitude % 10));
        magnitude /= 10;
    }
    while (count > 0) {
        fputc(buffer[--count], stdout);
    }
}

static void claw_write_i128(__int128 value) {
    if (value < 0) {
        fputc('-', stdout);
        claw_write_u128((unsigned __int128)(-(value + 1)) + 1);
    } else {
        claw_write_u128((unsigned __int128)value);
    }
}

#if defined(__APPLE__)
#define CLAW_RT_ASM(sym) "_" #sym
#else
#define CLAW_RT_ASM(sym) #sym
#endif

void* claw_runtime_anchor_alloc(int64_t size) __asm__(CLAW_RT_ASM(claw.runtime.anchor.alloc));
void claw_runtime_anchor_free(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.anchor.free));
void* claw_runtime_string_alloc(int64_t capacity) __asm__(CLAW_RT_ASM(claw.runtime.string.alloc));
void claw_runtime_string_copy(void* destination, const unsigned char* source, int64_t length) __asm__(CLAW_RT_ASM(claw.runtime.string.copy));
void claw_runtime_string_free(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.string.free));

_Noreturn void claw_runtime_division_by_zero(void) __asm__(CLAW_RT_ASM(claw.runtime.defect.division_by_zero));

_Noreturn void claw_runtime_division_by_zero(void) {
    fputs("fatal: integer division or remainder by zero; the divisor must be nonzero.\n", stderr);
    fflush(stderr);
    abort();
}

_Noreturn void claw_runtime_shift_out_of_range(void) __asm__(CLAW_RT_ASM(claw.runtime.defect.shift_out_of_range));

_Noreturn void claw_runtime_shift_out_of_range(void) {
    fputs("fatal: shift count is negative or at least the integer width; the shift count must be smaller than the width.\n", stderr);
    fflush(stderr);
    abort();
}

_Noreturn void claw_runtime_integer_overflow(void) __asm__(CLAW_RT_ASM(claw.runtime.defect.integer_overflow));

_Noreturn void claw_runtime_integer_overflow(void) {
    fputs("fatal: integer overflow; the result does not fit the integer type. Use checked_*, wrapping_* or saturating_* to choose another behaviour.\n", stderr);
    fflush(stderr);
    abort();
}

void* claw_runtime_anchor_alloc(int64_t size) {
    const size_t request = size <= 0 ? 1u : (size_t)size;
    void* ptr = malloc(request);
    if (ptr == NULL) {
        fputs("fatal: Anchor allocation failed.\n", stderr);
        fflush(stderr);
        abort();
    }
    return ptr;
}

void claw_runtime_anchor_free(void* ptr) {
    free(ptr);
}

void* claw_runtime_string_alloc(int64_t capacity) {
    if (capacity < 0 || (uint64_t)capacity > (uint64_t)SIZE_MAX) {
        fputs("fatal: String capacity is outside the platform allocation range.\n", stderr);
        fflush(stderr);
        abort();
    }
    const size_t request = capacity == 0 ? 1u : (size_t)capacity;
    void* ptr = malloc(request);
    if (ptr == NULL) {
        fputs("fatal: String allocation failed.\n", stderr);
        fflush(stderr);
        abort();
    }
    return ptr;
}

void claw_runtime_string_copy(void* destination, const unsigned char* source, int64_t length) {
    if (length > 0) {
        if (destination == NULL || source == NULL || (uint64_t)length > (uint64_t)SIZE_MAX) {
            fputs("fatal: invalid String copy range.\n", stderr);
            fflush(stderr);
            abort();
        }
        memcpy(destination, source, (size_t)length);
    }
}

void claw_runtime_string_free(void* ptr) {
    free(ptr);
}

// Arena Runtime Support (final Arena[T] / Id[T], spec/memory_model/arena.md)
//
// The arena value is a pointer to this header. Payloads live in
// fixed-size slots inside heap blocks; blocks are never moved, so a
// payload address is stable for the payload's whole life. The block
// directory may realloc, payloads do not. `tag` is unique per arena
// for the life of the process (never reused, so the debug foreign-id
// check has no ABA); `generation` starts at 1 and rises on reset.
// Typed drop of payloads is codegen glue: reset/free here only move
// counters and release storage after the glue has dropped payloads
// in reverse allocation order.
typedef struct claw_arena {
    unsigned char** blocks;
    int64_t len;
    int64_t cap;        // slots across all blocks
    int64_t generation;
    int64_t tag;
    int64_t stride;     // payload size rounded up to alignment, >= 1
    int64_t alignment;
    int64_t block_slots;
} claw_arena;

static _Atomic int64_t claw_arena_next_tag = 1;

static _Noreturn void claw_arena_oom(void) {
    fputs("fatal: Arena memory allocation failed.\n", stderr);
    fflush(stderr);
    abort();
}

static _Noreturn void claw_arena_panic(const char* message) {
    fputs(message, stderr);
    fflush(stderr);
    abort();
}

// One block: over-allocate by the alignment, align the slot base up,
// and stash the raw malloc pointer in the word just before it so
// free can recover it. Slot i sits at base + i * stride.
static unsigned char* claw_arena_allocate_block(claw_arena* arena) {
    if (arena->block_slots > INT64_MAX / arena->stride) {
        return NULL;
    }
    const int64_t bytes = arena->block_slots * arena->stride;
    if (bytes > INT64_MAX - arena->alignment - 8) {
        return NULL;
    }
    unsigned char* raw = (unsigned char*)malloc((size_t)(bytes + arena->alignment + 8));
    if (raw == NULL) {
        return NULL;
    }
    uintptr_t addr = (uintptr_t)(raw + 8);
    const uintptr_t align = (uintptr_t)arena->alignment;
    addr = (addr + align - 1) & ~(align - 1);
    ((void**)addr)[-1] = raw;
    return (unsigned char*)addr;
}

// Grow capacity by one block. Returns false on allocation failure
// with the arena unchanged (try_alloc reports None).
static bool claw_arena_grow(claw_arena* arena) {
    const int64_t blocks_now = arena->cap / arena->block_slots;
    if (blocks_now + 1 > INT64_MAX / (int64_t)sizeof(unsigned char*)) {
        return false;
    }
    unsigned char** directory = (unsigned char**)realloc(
        arena->blocks, (size_t)(blocks_now + 1) * sizeof(unsigned char*));
    if (directory == NULL) {
        return false;
    }
    arena->blocks = directory;
    unsigned char* block = claw_arena_allocate_block(arena);
    if (block == NULL) {
        return false; // directory keeps one spare entry; cap unchanged
    }
    arena->blocks[blocks_now] = block;
    arena->cap += arena->block_slots;
    return true;
}

static unsigned char* claw_arena_slot(claw_arena* arena, int64_t index) {
    return arena->blocks[index / arena->block_slots] +
           (index % arena->block_slots) * arena->stride;
}

void* claw_runtime_arena_new(int64_t elem_size, int64_t elem_align) __asm__(CLAW_RT_ASM(claw.runtime.arena.new));
void claw_runtime_arena_free(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.arena.free));
int64_t claw_runtime_arena_len(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.arena.len));
int64_t claw_runtime_arena_generation(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.arena.generation));
int64_t claw_runtime_arena_tag(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.arena.tag));
void* claw_runtime_arena_reserve(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.arena.reserve));
void* claw_runtime_arena_try_reserve(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.arena.try_reserve));
void claw_runtime_arena_commit(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.arena.commit));
void* claw_runtime_arena_slot_at(void* ptr, int64_t index) __asm__(CLAW_RT_ASM(claw.runtime.arena.slot));
void claw_runtime_arena_reset(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.arena.reset));
void* claw_runtime_arena_check(void* ptr, int64_t index, int64_t generation, int64_t tag, int64_t debug) __asm__(CLAW_RT_ASM(claw.runtime.arena.check));
int64_t claw_runtime_arena_try_check(void* ptr, int64_t index, int64_t generation, int64_t tag) __asm__(CLAW_RT_ASM(claw.runtime.arena.try_check));

void* claw_runtime_arena_new(int64_t elem_size, int64_t elem_align) {
    if (elem_size < 1) elem_size = 1;
    if (elem_align < 1) elem_align = 1;
    // Alignment from codegen is a power of two; round the stride up
    // to it so every slot is aligned. Reject wraps as OOM (abort).
    if (elem_size > INT64_MAX - (elem_align - 1)) {
        claw_arena_oom();
    }
    const int64_t stride = (elem_size + elem_align - 1) & ~(elem_align - 1);
    claw_arena* arena = (claw_arena*)malloc(sizeof(claw_arena));
    if (arena == NULL) {
        claw_arena_oom();
    }
    arena->blocks = NULL;
    arena->len = 0;
    arena->cap = 0;
    arena->generation = 1;
    arena->tag = claw_arena_next_tag++;
    arena->stride = stride;
    arena->alignment = elem_align;
    // Roughly 64 KiB of payload per block, at least one slot.
    arena->block_slots = stride >= 65536 ? 1 : 65536 / stride;
    return arena;
}

void claw_runtime_arena_free(void* ptr) {
    claw_arena* arena = (claw_arena*)ptr;
    if (arena == NULL) {
        return;
    }
    const int64_t blocks_now = arena->cap / arena->block_slots;
    for (int64_t i = 0; i < blocks_now; ++i) {
        free(((void**)arena->blocks[i])[-1]);
    }
    free(arena->blocks);
    free(arena);
}

int64_t claw_runtime_arena_len(void* ptr) {
    return ((claw_arena*)ptr)->len;
}

int64_t claw_runtime_arena_generation(void* ptr) {
    return ((claw_arena*)ptr)->generation;
}

int64_t claw_runtime_arena_tag(void* ptr) {
    return ((claw_arena*)ptr)->tag;
}

// Slot for the next payload, growing if needed; len moves only on
// commit, after codegen has stored the payload. reserve aborts on
// OOM (alloc); try_reserve returns NULL (try_alloc -> None).
void* claw_runtime_arena_reserve(void* ptr) {
    claw_arena* arena = (claw_arena*)ptr;
    if (arena->len == arena->cap && !claw_arena_grow(arena)) {
        claw_arena_oom();
    }
    return claw_arena_slot(arena, arena->len);
}

void* claw_runtime_arena_try_reserve(void* ptr) {
    claw_arena* arena = (claw_arena*)ptr;
    if (arena->len == arena->cap && !claw_arena_grow(arena)) {
        return NULL;
    }
    return claw_arena_slot(arena, arena->len);
}

void claw_runtime_arena_commit(void* ptr) {
    ((claw_arena*)ptr)->len += 1;
}

void* claw_runtime_arena_slot_at(void* ptr, int64_t index) {
    return claw_arena_slot((claw_arena*)ptr, index);
}

// Payloads were already dropped (reverse order) by codegen glue.
void claw_runtime_arena_reset(void* ptr) {
    claw_arena* arena = (claw_arena*)ptr;
    arena->len = 0;
    arena->generation += 1;
}

// get/get_mut: debug checks tag then generation then bounds and
// panics in English; release keeps only the bounds check, so a stale
// or foreign in-bounds slot reads the live payload now in that slot
// (logically wrong, never memory-unsafe).
void* claw_runtime_arena_check(void* ptr, int64_t index, int64_t generation, int64_t tag, int64_t debug) {
    claw_arena* arena = (claw_arena*)ptr;
    if (debug != 0) {
        if (tag != arena->tag) {
            claw_arena_panic("panic: arena id belongs to a different arena\n");
        }
        if (generation != arena->generation) {
            claw_arena_panic("panic: arena id is stale: it was issued before the last `reset()`\n");
        }
    }
    if (index < 0 || index >= arena->len) {
        claw_arena_panic("panic: arena id is out of bounds for this arena\n");
    }
    return claw_arena_slot(arena, index);
}

// try_get/try_get_mut: never panics; tag and generation are checked
// in every profile. 0 = ok, 1 = StaleId, 2 = ForeignId,
// 3 = OutOfBounds (ArenaError case names; codegen maps by name).
int64_t claw_runtime_arena_try_check(void* ptr, int64_t index, int64_t generation, int64_t tag) {
    claw_arena* arena = (claw_arena*)ptr;
    if (tag != arena->tag) {
        return 2;
    }
    if (generation != arena->generation) {
        return 1;
    }
    if (index < 0 || index >= arena->len) {
        return 3;
    }
    return 0;
}

// Vec growth (ratified 2026-12-19, PRD section 2). The buffer header
// {ptr, len, cap} lives in the owner's slot; reserve/try_reserve
// grow it geometrically (cap 0 -> 4, else cap * 2) and return the
// slot for the next element, commit publishes it (len += 1) after
// codegen stores the element, and pop_slot moves len down and
// returns the vacated slot (NULL when empty). Element size/alignment
// come from codegen; the plain scalar or Id[T] element slice has
// alignment at most 16, which malloc/realloc guarantee, so growth is
// a plain realloc and a failed realloc leaves the old buffer
// untouched for try_push. This mirrors the IR runtime
// (compiler/native/src/runtime_vec.cpp) exactly.
static _Noreturn void claw_vec_oom(void) {
    fputs("fatal: Vec allocation failed.\n", stderr);
    fflush(stderr);
    abort();
}

static bool claw_vec_grow(claw_buffer* buffer, int64_t elem_size, int64_t elem_align) {
    if (elem_size < 1 || elem_align < 1 || elem_align > 16) {
        return false;
    }
    if (buffer->cap < 0 || buffer->cap > INT64_MAX / 2) {
        return false;
    }
    const int64_t next_cap = buffer->cap == 0 ? 4 : buffer->cap * 2;
    if (next_cap > INT64_MAX / elem_size) {
        return false;
    }
    unsigned char* moved = (unsigned char*)realloc(
        buffer->ptr, (size_t)(next_cap * elem_size));
    if (moved == NULL) {
        return false;
    }
    buffer->ptr = moved;
    buffer->cap = next_cap;
    return true;
}

void* claw_runtime_vec_reserve(void* ptr, int64_t elem_size, int64_t elem_align) __asm__(CLAW_RT_ASM(claw.runtime.vec.reserve));
void* claw_runtime_vec_try_reserve(void* ptr, int64_t elem_size, int64_t elem_align) __asm__(CLAW_RT_ASM(claw.runtime.vec.try_reserve));
void claw_runtime_vec_commit(void* ptr) __asm__(CLAW_RT_ASM(claw.runtime.vec.commit));
void* claw_runtime_vec_pop_slot(void* ptr, int64_t elem_size) __asm__(CLAW_RT_ASM(claw.runtime.vec.pop_slot));

void* claw_runtime_vec_reserve(void* ptr, int64_t elem_size, int64_t elem_align) {
    claw_buffer* buffer = (claw_buffer*)ptr;
    if (buffer->len >= buffer->cap && !claw_vec_grow(buffer, elem_size, elem_align)) {
        claw_vec_oom();
    }
    return buffer->ptr + buffer->len * elem_size;
}

void* claw_runtime_vec_try_reserve(void* ptr, int64_t elem_size, int64_t elem_align) {
    claw_buffer* buffer = (claw_buffer*)ptr;
    if (buffer->len >= buffer->cap && !claw_vec_grow(buffer, elem_size, elem_align)) {
        return NULL;
    }
    return buffer->ptr + buffer->len * elem_size;
}

void claw_runtime_vec_commit(void* ptr) {
    ((claw_buffer*)ptr)->len += 1;
}

void* claw_runtime_vec_pop_slot(void* ptr, int64_t elem_size) {
    claw_buffer* buffer = (claw_buffer*)ptr;
    if (buffer->len <= 0) {
        return NULL;
    }
    buffer->len -= 1;
    return buffer->ptr + buffer->len * elem_size;
}

static void claw_finish_print(bool newline) {
    if (newline) {
        fputc('\n', stdout);
    }
    fflush(stdout);
}

#if defined(__APPLE__)
#define CLAW_RT_ASM(sym) "_" #sym
#else
#define CLAW_RT_ASM(sym) #sym
#endif

void claw_runtime_print_i1(_Bool value) __asm__(CLAW_RT_ASM(claw.runtime.print.i1));
void claw_runtime_print_i8(int8_t value) __asm__(CLAW_RT_ASM(claw.runtime.print.i8));
void claw_runtime_print_u8(uint8_t value) __asm__(CLAW_RT_ASM(claw.runtime.print.u8));
void claw_runtime_print_i16(int16_t value) __asm__(CLAW_RT_ASM(claw.runtime.print.i16));
void claw_runtime_print_u16(uint16_t value) __asm__(CLAW_RT_ASM(claw.runtime.print.u16));
void claw_runtime_print_i32(int32_t value) __asm__(CLAW_RT_ASM(claw.runtime.print.i32));
void claw_runtime_print_u32(uint32_t value) __asm__(CLAW_RT_ASM(claw.runtime.print.u32));
void claw_runtime_print_i64(int64_t value) __asm__(CLAW_RT_ASM(claw.runtime.print.i64));
void claw_runtime_print_u64(uint64_t value) __asm__(CLAW_RT_ASM(claw.runtime.print.u64));
void claw_runtime_print_usize(uint64_t value) __asm__(CLAW_RT_ASM(claw.runtime.print.usize));
void claw_runtime_print_i128(__int128 value) __asm__(CLAW_RT_ASM(claw.runtime.print.i128));
void claw_runtime_print_u128(unsigned __int128 value) __asm__(CLAW_RT_ASM(claw.runtime.print.u128));
void claw_runtime_print_float(float value) __asm__(CLAW_RT_ASM(claw.runtime.print.float));
void claw_runtime_print_double(double value) __asm__(CLAW_RT_ASM(claw.runtime.print.double));
void claw_runtime_print_ptr(void* value) __asm__(CLAW_RT_ASM(claw.runtime.print.ptr));
void claw_runtime_print_slice(const claw_slice* value) __asm__(CLAW_RT_ASM(claw.runtime.print.slice));
void claw_runtime_print_buffer(const claw_buffer* value) __asm__(CLAW_RT_ASM(claw.runtime.print.buffer));

void claw_runtime_println_i1(_Bool value) __asm__(CLAW_RT_ASM(claw.runtime.println.i1));
void claw_runtime_println_i8(int8_t value) __asm__(CLAW_RT_ASM(claw.runtime.println.i8));
void claw_runtime_println_u8(uint8_t value) __asm__(CLAW_RT_ASM(claw.runtime.println.u8));
void claw_runtime_println_i16(int16_t value) __asm__(CLAW_RT_ASM(claw.runtime.println.i16));
void claw_runtime_println_u16(uint16_t value) __asm__(CLAW_RT_ASM(claw.runtime.println.u16));
void claw_runtime_println_i32(int32_t value) __asm__(CLAW_RT_ASM(claw.runtime.println.i32));
void claw_runtime_println_u32(uint32_t value) __asm__(CLAW_RT_ASM(claw.runtime.println.u32));
void claw_runtime_println_i64(int64_t value) __asm__(CLAW_RT_ASM(claw.runtime.println.i64));
void claw_runtime_println_u64(uint64_t value) __asm__(CLAW_RT_ASM(claw.runtime.println.u64));
void claw_runtime_println_usize(uint64_t value) __asm__(CLAW_RT_ASM(claw.runtime.println.usize));
void claw_runtime_println_i128(__int128 value) __asm__(CLAW_RT_ASM(claw.runtime.println.i128));
void claw_runtime_println_u128(unsigned __int128 value) __asm__(CLAW_RT_ASM(claw.runtime.println.u128));
void claw_runtime_println_float(float value) __asm__(CLAW_RT_ASM(claw.runtime.println.float));
void claw_runtime_println_double(double value) __asm__(CLAW_RT_ASM(claw.runtime.println.double));
void claw_runtime_println_ptr(void* value) __asm__(CLAW_RT_ASM(claw.runtime.println.ptr));
void claw_runtime_println_slice(const claw_slice* value) __asm__(CLAW_RT_ASM(claw.runtime.println.slice));
void claw_runtime_println_buffer(const claw_buffer* value) __asm__(CLAW_RT_ASM(claw.runtime.println.buffer));
_Bool claw_runtime_str_eq(const claw_slice* a, const claw_slice* b) __asm__(CLAW_RT_ASM(claw.runtime.str.eq));
_Bool claw_runtime_str_starts_with(const claw_slice* text, const claw_slice* prefix) __asm__(CLAW_RT_ASM(claw.runtime.str.starts_with));
_Bool claw_runtime_str_ends_with(const claw_slice* text, const claw_slice* suffix) __asm__(CLAW_RT_ASM(claw.runtime.str.ends_with));
_Bool claw_runtime_str_contains(const claw_slice* text, const claw_slice* needle) __asm__(CLAW_RT_ASM(claw.runtime.str.contains));

void claw_runtime_print_i1(_Bool value) {
    fputs(value ? "true" : "false", stdout);
    claw_finish_print(false);
}

void claw_runtime_print_i8(int8_t value) {
    fprintf(stdout, "%d", (int)value);
    claw_finish_print(false);
}

void claw_runtime_print_u8(uint8_t value) {
    fprintf(stdout, "%u", (unsigned)value);
    claw_finish_print(false);
}

void claw_runtime_print_u16(uint16_t value) {
    fprintf(stdout, "%u", (unsigned)value);
    claw_finish_print(false);
}

void claw_runtime_print_i16(int16_t value) {
    fprintf(stdout, "%d", (int)value);
    claw_finish_print(false);
}

void claw_runtime_print_u32(uint32_t value) {
    fprintf(stdout, "%u", (unsigned)value);
    claw_finish_print(false);
}

void claw_runtime_print_i32(int32_t value) {
    fprintf(stdout, "%d", value);
    claw_finish_print(false);
}

void claw_runtime_print_u64(uint64_t value) {
    fprintf(stdout, "%llu", (unsigned long long)value);
    claw_finish_print(false);
}

void claw_runtime_print_usize(uint64_t value) {
    fprintf(stdout, "%llu", (unsigned long long)value);
    claw_finish_print(false);
}

void claw_runtime_print_i64(int64_t value) {
    fprintf(stdout, "%lld", (long long)value);
    claw_finish_print(false);
}

void claw_runtime_print_i128(__int128 value) {
    claw_write_i128(value);
    claw_finish_print(false);
}

void claw_runtime_print_u128(unsigned __int128 value) {
    claw_write_u128(value);
    claw_finish_print(false);
}

void claw_runtime_print_float(float value) {
    fprintf(stdout, "%.9g", (double)value);
    claw_finish_print(false);
}

void claw_runtime_print_double(double value) {
    fprintf(stdout, "%.17g", value);
    claw_finish_print(false);
}

void claw_runtime_print_ptr(void* value) {
    fprintf(stdout, "%p", value);
    claw_finish_print(false);
}

void claw_runtime_print_slice(const claw_slice* value) {
    if (value) claw_write_bytes(value->ptr, value->len);
    claw_finish_print(false);
}

void claw_runtime_print_buffer(const claw_buffer* value) {
    if (value) claw_write_bytes(value->ptr, value->len);
    claw_finish_print(false);
}

void claw_runtime_println_i1(_Bool value) {
    fputs(value ? "true" : "false", stdout);
    claw_finish_print(true);
}

void claw_runtime_println_i8(int8_t value) {
    fprintf(stdout, "%d\n", (int)value);
    fflush(stdout);
}

void claw_runtime_println_u8(uint8_t value) {
    fprintf(stdout, "%u\n", (unsigned)value);
    fflush(stdout);
}

void claw_runtime_println_u16(uint16_t value) {
    fprintf(stdout, "%u\n", (unsigned)value);
    fflush(stdout);
}

void claw_runtime_println_i16(int16_t value) {
    fprintf(stdout, "%d\n", (int)value);
    fflush(stdout);
}

void claw_runtime_println_u32(uint32_t value) {
    fprintf(stdout, "%u\n", (unsigned)value);
    fflush(stdout);
}

void claw_runtime_println_i32(int32_t value) {
    fprintf(stdout, "%d\n", value);
    fflush(stdout);
}

void claw_runtime_println_u64(uint64_t value) {
    fprintf(stdout, "%llu\n", (unsigned long long)value);
    fflush(stdout);
}

void claw_runtime_println_usize(uint64_t value) {
    fprintf(stdout, "%llu\n", (unsigned long long)value);
    fflush(stdout);
}

void claw_runtime_println_i64(int64_t value) {
    fprintf(stdout, "%lld\n", (long long)value);
    fflush(stdout);
}

void claw_runtime_println_i128(__int128 value) {
    claw_write_i128(value);
    claw_finish_print(true);
}

void claw_runtime_println_u128(unsigned __int128 value) {
    claw_write_u128(value);
    claw_finish_print(true);
}

void claw_runtime_println_float(float value) {
    fprintf(stdout, "%.9g\n", (double)value);
    fflush(stdout);
}

void claw_runtime_println_double(double value) {
    fprintf(stdout, "%.17g\n", value);
    fflush(stdout);
}

void claw_runtime_println_ptr(void* value) {
    fprintf(stdout, "%p\n", value);
    fflush(stdout);
}

void claw_runtime_println_slice(const claw_slice* value) {
    if (value) claw_write_bytes(value->ptr, value->len);
    claw_finish_print(true);
}

void claw_runtime_println_buffer(const claw_buffer* value) {
    if (value) claw_write_bytes(value->ptr, value->len);
    claw_finish_print(true);
}

_Bool claw_runtime_str_eq(const claw_slice* a, const claw_slice* b) {
    if (a == b) return true;
    if (a == NULL || b == NULL) return false;
    if (a->len != b->len) return false;
    if (a->len == 0) return true;
    if (a->ptr == b->ptr) return true;
    return memcmp(a->ptr, b->ptr, (size_t)a->len) == 0;
}

static _Bool claw_runtime_slice_is_valid(const claw_slice* value) {
    return value != NULL && value->len >= 0 && (value->len == 0 || value->ptr != NULL);
}

_Bool claw_runtime_str_starts_with(const claw_slice* text, const claw_slice* prefix) {
    if (!claw_runtime_slice_is_valid(text) || !claw_runtime_slice_is_valid(prefix) || prefix->len > text->len) {
        return false;
    }
    return prefix->len == 0 || memcmp(text->ptr, prefix->ptr, (size_t)prefix->len) == 0;
}

_Bool claw_runtime_str_ends_with(const claw_slice* text, const claw_slice* suffix) {
    if (!claw_runtime_slice_is_valid(text) || !claw_runtime_slice_is_valid(suffix) || suffix->len > text->len) {
        return false;
    }
    if (suffix->len == 0) {
        return true;
    }
    const int64_t offset = text->len - suffix->len;
    return memcmp(text->ptr + offset, suffix->ptr, (size_t)suffix->len) == 0;
}

_Bool claw_runtime_str_contains(const claw_slice* text, const claw_slice* needle) {
    if (!claw_runtime_slice_is_valid(text) || !claw_runtime_slice_is_valid(needle)) {
        return false;
    }
    if (needle->len == 0) {
        return true;
    }
    if (needle->len > text->len) {
        return false;
    }
    const int64_t last_start = text->len - needle->len;
    for (int64_t start = 0; start <= last_start; ++start) {
        if (memcmp(text->ptr + start, needle->ptr, (size_t)needle->len) == 0) {
            return true;
        }
    }
    return false;
}
