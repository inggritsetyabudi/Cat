#include "claw_native/src/runtime_ir_internal.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace claw::native::runtime::detail {
namespace {

// std.fs/std.io runtime boundary (cat_fs_*). The Cat stdlib
// declares these helpers foreign, exactly like the
// cat_process_* boundary, so no OS pointer, flag value, or
// struct layout reaches the Cat surface: paths cross as the
// confined raw CStr borrow (UTF-8 text), buffers as the
// confined raw Bytes/MutBytes pointer+length pair, and every
// return is a scalar. Failures return -1 (or, for read_dir,
// -1 - code) with errno set to the Linux-numbered code the
// IoError contract states, on both targets:
//
// - GNU/Linux: the POSIX libc surface directly (open with
//   the Linux flag values, read/write/close, unlink, mkdir,
//   rmdir, rename, stat/fstat, getdents64). errno is already
//   Linux-numbered.
// - Windows x86_64 MSVC/UCRT: UTF-8 path text converts to
//   UTF-16 (MultiByteToWideChar, strict), files open through
//   CreateFileW + _open_osfhandle in binary mode, data moves
//   through _read/_write/_close, metadata through
//   _wstat64/_fstat64, directory listing through
//   FindFirstFileW/FindNextFileW, and the scalar path calls
//   through _wunlink/_wmkdir/_wrmdir/MoveFileExW. Win32 and
//   UCRT error codes map to the Linux numbering (table in
//   map_win32/map_ucrt below), including the context cases
//   where Windows reports a different failure than Linux for
//   the same operation (unlink a directory, rmdir a file,
//   truncate a directory, rename across kinds, a path
//   through a regular file).
//
// Normalized stat record written into the caller's buffer
// (32 bytes, little-endian on both x86_64 targets): mode
// i32 at 0 (the st_mode file-type bits share values:
// regular 32768, directory 16384, mask 61440), size i64 at
// 8, modification seconds i64 at 16, modification
// nanoseconds i64 at 24. Windows _stat64 has second
// resolution, so the nanosecond field comes from the
// FILETIME last-write time (GetFileTime, 100 ns ticks)
// instead; it is 0 only when that query fails.
//
// read_dir serializes one snapshot into the caller's
// buffer under the copy-out contract (full length returned,
// min(capacity, length) bytes copied, caller grows and
// retries with a fresh snapshot): each record is a kind
// byte (8 file, 4 dir, 10 symlink, 0 unknown, other values
// for other types), a little-endian u32 name length, and
// the name bytes (UTF-8; on Windows converted from UTF-16
// strictly, an unpaired surrogate returns the
// invalid-UTF-8 sentinel -(1<<62) instead of a lossy name).
// "." and ".." are skipped here; ordering is the OS's.

constexpr std::int64_t kInvalidUtf8 = -(std::int64_t{1} << 62);

// Small IR builder over allocas: every mutable local is an
// alloca created in the entry block, branches are explicit
// blocks, and loads/stores use alignment 1 so a Cat byte
// buffer at any offset is safe to read scalars from.
struct B {
    RuntimeIr& rt;
    llvm::IRBuilder<>& builder;
    llvm::Function* fn;
    llvm::Type* i8;
    llvm::Type* i16;
    llvm::Type* i32;
    llvm::Type* i64;
    llvm::PointerType* ptr;

    B(RuntimeIr& runtime, llvm::Function* function)
        : rt(runtime), builder(runtime.builder), fn(function),
          i8(runtime.i8Ty), i16(runtime.i16Ty),
          i32(runtime.i32Ty), i64(runtime.i64Ty), ptr(runtime.ptrTy) {}

    llvm::Value* c32(std::int64_t v) {
        return llvm::ConstantInt::get(i32, static_cast<std::uint64_t>(v));
    }
    llvm::Value* c64(std::int64_t v) {
        return llvm::ConstantInt::get(i64, static_cast<std::uint64_t>(v));
    }
    llvm::Value* c8(std::int64_t v) {
        return llvm::ConstantInt::get(i8, static_cast<std::uint64_t>(v));
    }
    llvm::Value* c16(std::int64_t v) {
        return llvm::ConstantInt::get(i16, static_cast<std::uint64_t>(v));
    }
    llvm::Value* nullp() { return llvm::ConstantPointerNull::get(ptr); }
    llvm::BasicBlock* bb(const char* name) {
        return llvm::BasicBlock::Create(rt.context, name, fn);
    }
    void at(llvm::BasicBlock* block) { rt.builder.SetInsertPoint(block); }
    llvm::AllocaInst* var(llvm::Type* type, llvm::Value* init = nullptr) {
        auto* slot = rt.builder.CreateAlloca(type);
        if (init != nullptr) store(init, slot);
        return slot;
    }
    llvm::AllocaInst* varArray(llvm::Type* elem, std::uint64_t count) {
        return rt.builder.CreateAlloca(llvm::ArrayType::get(elem, count));
    }
    llvm::Value* load(llvm::Type* type, llvm::Value* slot) {
        auto* value = rt.builder.CreateLoad(type, slot);
        value->setAlignment(llvm::Align(1));
        return value;
    }
    void store(llvm::Value* value, llvm::Value* slot) {
        rt.builder.CreateStore(value, slot)->setAlignment(llvm::Align(1));
    }
    llvm::Value* call(llvm::Function* callee, std::vector<llvm::Value*> args) {
        return rt.builder.CreateCall(callee, args);
    }
    void br(llvm::BasicBlock* block) { rt.builder.CreateBr(block); }
    void cond(llvm::Value* value, llvm::BasicBlock* yes,
              llvm::BasicBlock* no) {
        rt.builder.CreateCondBr(value, yes, no);
    }
    void ret(llvm::Value* value) { rt.builder.CreateRet(value); }
    void retVoid() { rt.builder.CreateRetVoid(); }
    llvm::Value* gep8(llvm::Value* base, llvm::Value* index) {
        return rt.builder.CreateInBoundsGEP(i8, base, index);
    }
    llvm::Value* gep16(llvm::Value* base, llvm::Value* index) {
        return rt.builder.CreateInBoundsGEP(i16, base, index);
    }
    llvm::Value* load8(llvm::Value* base, llvm::Value* index) {
        return load(i8, gep8(base, index));
    }
    llvm::Value* load16(llvm::Value* base, llvm::Value* index) {
        return load(i16, gep16(base, index));
    }
    llvm::Value* load16at(llvm::Value* base, std::int64_t byteOffset) {
        return load(i16, gep8(base, c64(byteOffset)));
    }
    llvm::Value* load32at(llvm::Value* base, std::int64_t byteOffset) {
        return load(i32, gep8(base, c64(byteOffset)));
    }
    llvm::Value* load64at(llvm::Value* base, std::int64_t byteOffset) {
        return load(i64, gep8(base, c64(byteOffset)));
    }
    llvm::Value* eq(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateICmpEQ(a, b);
    }
    llvm::Value* ne(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateICmpNE(a, b);
    }
    llvm::Value* slt(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateICmpSLT(a, b);
    }
    llvm::Value* sle(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateICmpSLE(a, b);
    }
    llvm::Value* sgt(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateICmpSGT(a, b);
    }
    llvm::Value* sge(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateICmpSGE(a, b);
    }
    llvm::Value* and_(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateAnd(a, b);
    }
    llvm::Value* or_(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateOr(a, b);
    }
    llvm::Value* add(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateAdd(a, b);
    }
    llvm::Value* sub(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateSub(a, b);
    }
    llvm::Value* mul(llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateMul(a, b);
    }
    llvm::Value* sext32(llvm::Value* a) {
        return rt.builder.CreateSExt(a, i64);
    }
    llvm::Value* zext(llvm::Value* a, llvm::Type* type) {
        return rt.builder.CreateZExt(a, type);
    }
    llvm::Value* trunc(llvm::Value* a, llvm::Type* type) {
        return rt.builder.CreateTrunc(a, type);
    }
    llvm::Value* select(llvm::Value* c, llvm::Value* a, llvm::Value* b) {
        return rt.builder.CreateSelect(c, a, b);
    }
};

struct Fs {
    RuntimeIr& rt;
    bool win;
    // Shared.
    llvm::Function* errnoLoc = nullptr;
    llvm::Function* setErrnoFn = nullptr;
    llvm::Function* getErrnoFn = nullptr;
    // Windows only.
    llvm::Function* mapUcrtFn = nullptr;
    llvm::Function* mapWin32Fn = nullptr;
    llvm::Function* utf8ToWideFn = nullptr;
    llvm::Function* wideUtf8LenFn = nullptr;
    llvm::Function* wideCopyOutFn = nullptr;
    llvm::Function* classifyMissingFn = nullptr;
    llvm::Function* validateWideFn = nullptr;
    llvm::Function* longPathFn = nullptr;
    llvm::Function* pathMtimeNanosFn = nullptr;
    llvm::Function* handleMtimeNanosFn = nullptr;
    llvm::Function* getLastErrorFn = nullptr;
    llvm::Function* getAttrsFn = nullptr;
    llvm::Function* multiByteToWideFn = nullptr;
    llvm::Function* wideToMultiByteFn = nullptr;
    llvm::Function* wcslenFn = nullptr;
    llvm::Function* wcscmpFn = nullptr;

    explicit Fs(RuntimeIr& runtime) : rt(runtime), win(runtime.windows) {}

    llvm::Function* declare(const char* name, llvm::Type* result,
                            std::vector<llvm::Type*> params,
                            bool variadic = false) {
        return rt.declareLibc(name, result, std::move(params), variadic);
    }
    llvm::Function* internal(const char* name, llvm::Type* result,
                             std::vector<llvm::Type*> params) {
        return rt.defineInternal(name, result, std::move(params));
    }
    llvm::Function* pub(const char* name, llvm::Type* result,
                        std::vector<llvm::Type*> params) {
        return rt.defineRuntime(name, result, std::move(params));
    }

    // errno is set last on every failure path, after any
    // free/close cleanup that could overwrite it.
    void emitSetErrno(B& b, llvm::Value* code) { b.call(setErrnoFn, {code}); }
    llvm::Value* emitGetErrno(B& b) { return b.call(getErrnoFn, {}); }
    llvm::Value* emitMapUcrt(B& b, llvm::Value* code) {
        return b.call(mapUcrtFn, {code});
    }
    // Win32 error -> Linux code, with the not-found family
    // (2/3) classified through the path's ancestors so a
    // path through a regular file is ENOTDIR (20) exactly
    // like Linux, not ENOENT.
    llvm::Value* emitWin32PathCode(B& b, llvm::Value* wide,
                                   llvm::Value* winErr) {
        auto* mapped = b.var(b.i32);
        auto* classify = b.bb("classify");
        auto* mappedBlock = b.bb("mapped");
        auto* done = b.bb("code.done");
        b.cond(b.or_(b.eq(winErr, b.c32(2)), b.eq(winErr, b.c32(3))), classify,
               mappedBlock);
        b.at(classify);
        b.store(b.call(classifyMissingFn, {wide}), mapped);
        b.br(done);
        b.at(mappedBlock);
        b.store(b.call(mapWin32Fn, {winErr}), mapped);
        b.br(done);
        b.at(done);
        return b.load(b.i32, mapped);
    }
    // UCRT errno -> Linux code, same not-found classification.
    llvm::Value* emitUcrtPathCode(B& b, llvm::Value* wide) {
        auto* code = emitMapUcrt(b, emitGetErrno(b));
        auto* mapped = b.var(b.i32, code);
        auto* classify = b.bb("classify");
        auto* done = b.bb("code.done");
        b.cond(b.eq(code, b.c32(2)), classify, done);
        b.at(classify);
        b.store(b.call(classifyMissingFn, {wide}), mapped);
        b.br(done);
        b.at(done);
        return b.load(b.i32, mapped);
    }
    // Convert a UTF-8 path and validate it for Windows.
    // Returns the wide pointer (caller frees) or null with
    // the error code stored into errSlot: empty path is
    // ENOENT (2) like Linux, a character Windows cannot
    // name (< > : " | ? *, control bytes, a colon outside
    // the drive position) is EINVAL (22) instead of the
    // misleading not-found CreateFileW reports for it.
    llvm::Value* emitWidePath(B& b, llvm::Value* path,
                              llvm::AllocaInst* errSlot) {
        auto* wideSlot = b.var(b.ptr, b.nullp());
        auto* empty = b.bb("path.empty");
        auto* convert = b.bb("path.convert");
        auto* converted = b.bb("path.converted");
        auto* validate = b.bb("path.validate");
        auto* invalid = b.bb("path.invalid");
        auto* longPath = b.bb("path.long");
        auto* longFailed = b.bb("path.long.failed");
        auto* done = b.bb("path.done");
        b.cond(b.eq(b.load8(path, b.c64(0)), b.c8(0)), empty, convert);
        b.at(empty);
        b.store(b.c32(2), errSlot);
        b.br(done);
        b.at(convert);
        auto* wide = b.call(utf8ToWideFn, {path});
        b.store(wide, wideSlot);
        b.cond(b.eq(wide, b.nullp()), converted, validate);
        b.at(converted);
        b.store(emitGetErrno(b), errSlot);
        b.br(done);
        b.at(validate);
        auto* verdict = b.call(validateWideFn, {b.load(b.ptr, wideSlot)});
        b.cond(b.eq(verdict, b.c32(0)), longPath, invalid);
        b.at(invalid);
        b.store(verdict, errSlot);
        b.br(done);
        b.at(longPath);
        // MAX_PATH: a path whose absolute form reaches the
        // legacy limit (248 for CreateDirectory, 260
        // elsewhere) is rewritten to the extended-length
        // form by long_path_wide; shorter paths keep their exact
        // spelling and Windows naming semantics.
        auto* extended = b.call(longPathFn, {b.load(b.ptr, wideSlot)});
        b.store(extended, wideSlot);
        b.cond(b.eq(extended, b.nullp()), longFailed, done);
        b.at(longFailed);
        b.store(emitGetErrno(b), errSlot);
        b.br(done);
        b.at(done);
        return b.load(b.ptr, wideSlot);
    }
    void emitFreeIf(B& b, llvm::Value* pointer) {
        auto* freeBlock = b.bb("free");
        auto* done = b.bb("free.done");
        b.cond(b.ne(pointer, b.nullp()), freeBlock, done);
        b.at(freeBlock);
        b.call(rt.freeFn, {pointer});
        b.br(done);
        b.at(done);
    }
    // Normalized stat record (see header comment).
    void emitStoreStat(B& b, llvm::Value* out, llvm::Value* mode,
                       llvm::Value* size, llvm::Value* seconds,
                       llvm::Value* nanoseconds) {
        b.store(mode, b.gep8(out, b.c64(0)));
        b.store(size, b.gep8(out, b.c64(8)));
        b.store(seconds, b.gep8(out, b.c64(16)));
        b.store(nanoseconds, b.gep8(out, b.c64(24)));
    }
};

// i32 -> i32 table lookup as a branch chain.
void emitMap(RuntimeIr& rt, llvm::Function* fn,
             const std::vector<std::pair<std::int64_t, std::int64_t>>& pairs,
             std::int64_t fallback) {
    B b(rt, fn);
    auto* entry = b.bb("entry");
    auto* done = b.bb("done");
    b.at(entry);
    auto* result = b.var(b.i32, b.c32(fallback));
    auto* input = fn->getArg(0);
    for (const auto& [from, to] : pairs) {
        auto* hit = b.bb("hit");
        auto* next = b.bb("next");
        b.cond(b.eq(input, b.c32(from)), hit, next);
        b.at(hit);
        b.store(b.c32(to), result);
        b.br(done);
        b.at(next);
    }
    b.br(done);
    b.at(done);
    b.ret(b.load(b.i32, result));
}

void addInternal(Fs& fs) {
    RuntimeIr& rt = fs.rt;
    fs.errnoLoc = fs.declare(fs.win ? "_errno" : "__errno_location", rt.ptrTy,
                             {});
    fs.setErrnoFn = fs.internal("claw.runtime.internal.fs_set_errno",
                                rt.voidTy, {rt.i32Ty});
    {
        B b(rt, fs.setErrnoFn);
        b.at(b.bb("entry"));
        b.store(fs.setErrnoFn->getArg(0), b.call(fs.errnoLoc, {}));
        b.retVoid();
    }
    fs.getErrnoFn = fs.internal("claw.runtime.internal.fs_get_errno",
                                rt.i32Ty, {});
    {
        B b(rt, fs.getErrnoFn);
        b.at(b.bb("entry"));
        b.ret(b.load(b.i32, b.call(fs.errnoLoc, {})));
    }
    if (!fs.win) return;

    fs.getLastErrorFn = fs.declare("GetLastError", rt.i32Ty, {});
    fs.getAttrsFn = fs.declare("GetFileAttributesW", rt.i32Ty, {rt.ptrTy});
    fs.multiByteToWideFn = fs.declare(
        "MultiByteToWideChar", rt.i32Ty,
        {rt.i32Ty, rt.i32Ty, rt.ptrTy, rt.i32Ty, rt.ptrTy, rt.i32Ty});
    fs.wideToMultiByteFn = fs.declare(
        "WideCharToMultiByte", rt.i32Ty,
        {rt.i32Ty, rt.i32Ty, rt.ptrTy, rt.i32Ty, rt.ptrTy, rt.i32Ty,
         rt.ptrTy, rt.ptrTy});
    fs.wcslenFn = fs.declare("wcslen", rt.i64Ty, {rt.ptrTy});
    fs.wcscmpFn = fs.declare("wcscmp", rt.i32Ty, {rt.ptrTy, rt.ptrTy});

    // UCRT errno -> Linux errno. Most values already agree
    // (EPERM 1, ENOENT 2, EINTR 4, EIO 5, EBADF 9, EAGAIN
    // 11, ENOMEM 12, EACCES 13, EFAULT 14, EBUSY 16, EEXIST
    // 17, EXDEV 18, ENODEV 19, ENOTDIR 20, EISDIR 21, EINVAL
    // 22, ENFILE 23, EMFILE 24, EFBIG 27, ENOSPC 28, ESPIPE
    // 29, EROFS 30, EPIPE 32, ERANGE 34; verified against
    // the laptop's UCRT headers). The tail diverges:
    fs.mapUcrtFn = fs.internal("claw.runtime.internal.map_ucrt_errno",
                               rt.i32Ty, {rt.i32Ty});
    emitMap(rt, fs.mapUcrtFn,
            {{36, 35},  // EDEADLK
             {38, 36},  // ENAMETOOLONG
             {39, 37},  // ENOLCK
             {40, 38},  // ENOSYS
             {41, 39},  // ENOTEMPTY
             {42, 84},  // EILSEQ
             {80, 22}}, // STRUNCATE -> EINVAL
            -1);
    // Identity fallback for every code not in the table:
    // the wrapper returns the input when the table reports
    // its -1 sentinel.
    auto* mapUcrtTable = fs.mapUcrtFn;
    fs.mapUcrtFn = fs.internal("claw.runtime.internal.map_ucrt_errno_wrap",
                               rt.i32Ty, {rt.i32Ty});
    {
        B b(rt, fs.mapUcrtFn);
        b.at(b.bb("entry"));
        auto* mapped = b.call(mapUcrtTable, {fs.mapUcrtFn->getArg(0)});
        b.ret(b.select(b.eq(mapped, b.c32(-1)), fs.mapUcrtFn->getArg(0),
                       mapped));
    }
    rt.mapUcrtErrnoFn = fs.mapUcrtFn;

    // Win32 error -> Linux errno. 2/3 (file/path not found)
    // never reach here from path calls: the caller
    // classifies them through the ancestors first. They map
    // to ENOENT for non-path callers.
    fs.mapWin32Fn = fs.internal("claw.runtime.internal.map_win32_error",
                                rt.i32Ty, {rt.i32Ty});
    emitMap(rt, fs.mapWin32Fn,
            {{2, 2},    // ERROR_FILE_NOT_FOUND -> ENOENT
             {3, 2},    // ERROR_PATH_NOT_FOUND -> ENOENT
             {4, 24},   // ERROR_TOO_MANY_OPEN_FILES -> EMFILE
             {5, 13},   // ERROR_ACCESS_DENIED -> EACCES
             {6, 9},    // ERROR_INVALID_HANDLE -> EBADF
             {8, 12},   // ERROR_NOT_ENOUGH_MEMORY -> ENOMEM
             {14, 12},  // ERROR_OUTOFMEMORY -> ENOMEM
             {17, 18},  // ERROR_NOT_SAME_DEVICE -> EXDEV
             {18, 2},   // ERROR_NO_MORE_FILES -> ENOENT
             {19, 30},  // ERROR_WRITE_PROTECT -> EROFS
             {21, 5},   // ERROR_NOT_READY -> EIO
             {25, 5},   // ERROR_SEEK -> EIO
             {29, 5},   // ERROR_WRITE_FAULT -> EIO
             {30, 5},   // ERROR_READ_FAULT -> EIO
             {32, 13},  // ERROR_SHARING_VIOLATION -> EACCES
             {33, 13},  // ERROR_LOCK_VIOLATION -> EACCES
             {36, 24},  // ERROR_SHARING_BUFFER_EXCEEDED -> EMFILE
             {50, 38},  // ERROR_NOT_SUPPORTED -> ENOSYS
             {80, 17},  // ERROR_FILE_EXISTS -> EEXIST
             {82, 17},  // ERROR_CANNOT_MAKE -> EEXIST
             {87, 22},  // ERROR_INVALID_PARAMETER -> EINVAL
             {108, 16}, // ERROR_DRIVE_LOCKED -> EBUSY
             {112, 28}, // ERROR_DISK_FULL -> ENOSPC
             {120, 38}, // ERROR_CALL_NOT_IMPLEMENTED -> ENOSYS
             {123, 22}, // ERROR_INVALID_NAME -> EINVAL
             {145, 39}, // ERROR_DIR_NOT_EMPTY -> ENOTEMPTY
             {183, 17}, // ERROR_ALREADY_EXISTS -> EEXIST
             {206, 36}, // ERROR_FILENAME_EXCED_RANGE -> ENAMETOOLONG
             {267, 20}, // ERROR_DIRECTORY -> ENOTDIR
             {995, 5},  // ERROR_OPERATION_ABORTED -> EIO (never
                        // EINTR: the Cat retry loop must not
                        // spin on a persistent Windows abort)
             {1113, 22}, // ERROR_NO_UNICODE_TRANSLATION -> EINVAL
             {1117, 5}}, // ERROR_IO_DEVICE -> EIO
            5);          // anything else -> EIO, kind other

    // utf8_to_wide(ptr) -> ptr: strict UTF-8 to malloc'd
    // UTF-16, null on failure with Linux-numbered errno.
    fs.utf8ToWideFn = fs.internal("claw.runtime.internal.utf8_to_wide",
                                  rt.ptrTy, {rt.ptrTy});
    rt.utf8ToWideFn = fs.utf8ToWideFn;
    {
        B b(rt, fs.utf8ToWideFn);
        auto* entry = b.bb("entry");
        auto* nullSrc = b.bb("null.src");
        auto* size = b.bb("size");
        auto* sizeFail = b.bb("size.fail");
        auto* alloc = b.bb("alloc");
        auto* allocFail = b.bb("alloc.fail");
        auto* convert = b.bb("convert");
        auto* convertFail = b.bb("convert.fail");
        auto* done = b.bb("done");
        b.at(entry);
        auto* src = fs.utf8ToWideFn->getArg(0);
        auto* wide = b.var(b.ptr, b.nullp());
        auto* countSlot = b.var(b.i32, b.c32(0));
        b.cond(b.eq(src, b.nullp()), nullSrc, size);
        b.at(nullSrc);
        fs.emitSetErrno(b, b.c32(22));
        b.ret(b.nullp());
        b.at(size);
        // CP_UTF8 65001, MB_ERR_INVALID_CHARS 8, -1 = whole
        // NUL-terminated string, count includes the NUL.
        auto* count = b.call(fs.multiByteToWideFn,
                             {b.c32(65001), b.c32(8), src, b.c32(-1),
                              b.nullp(), b.c32(0)});
        b.store(count, countSlot);
        b.cond(b.sle(count, b.c32(0)), sizeFail, alloc);
        b.at(sizeFail);
        fs.emitSetErrno(
            b, b.call(fs.mapWin32Fn, {b.call(fs.getLastErrorFn, {})}));
        b.ret(b.nullp());
        b.at(alloc);
        auto* bytes = b.mul(b.sext32(b.load(b.i32, countSlot)), b.c64(2));
        b.store(b.call(rt.mallocFn, {bytes}), wide);
        b.cond(b.eq(b.load(b.ptr, wide), b.nullp()), allocFail, convert);
        b.at(allocFail);
        fs.emitSetErrno(b, b.c32(12));
        b.ret(b.nullp());
        b.at(convert);
        auto* written = b.call(
            fs.multiByteToWideFn,
            {b.c32(65001), b.c32(8), src, b.c32(-1), b.load(b.ptr, wide),
             b.load(b.i32, countSlot)});
        b.cond(b.eq(written, b.c32(0)), convertFail, done);
        b.at(convertFail);
        auto* code = b.call(fs.mapWin32Fn, {b.call(fs.getLastErrorFn, {})});
        auto* codeSlot = b.var(b.i32, code);
        fs.emitFreeIf(b, b.load(b.ptr, wide));
        fs.emitSetErrno(b, b.load(b.i32, codeSlot));
        b.ret(b.nullp());
        b.at(done);
        b.ret(b.load(b.ptr, wide));
    }

    // wide_utf8_len(ptr, strict) -> i64: UTF-8 byte length
    // of a UTF-16 string excluding the NUL. Strict form:
    // the invalid-UTF-8 sentinel for an unpaired surrogate,
    // never a replacement character. Lossy form (strict=0,
    // std.process args_lossy/env_get_lossy): the length of
    // the replacement-character conversion.
    fs.wideUtf8LenFn = fs.internal("claw.runtime.internal.wide_utf8_len",
                                   rt.i64Ty, {rt.ptrTy, rt.i32Ty});
    {
        B b(rt, fs.wideUtf8LenFn);
        auto* entry = b.bb("entry");
        auto* measure = b.bb("measure");
        auto* invalid = b.bb("invalid");
        auto* done = b.bb("done");
        b.at(entry);
        auto* wide = fs.wideUtf8LenFn->getArg(0);
        b.cond(b.eq(wide, b.nullp()), invalid, measure);
        b.at(measure);
        // CP_UTF8; WC_ERR_INVALID_CHARS 0x80 in strict form.
        auto* flags = b.select(b.ne(fs.wideUtf8LenFn->getArg(1), b.c32(0)),
                               b.c32(0x80), b.c32(0));
        auto* count = b.call(fs.wideToMultiByteFn,
                             {b.c32(65001), flags, wide, b.c32(-1),
                              b.nullp(), b.c32(0), b.nullp(), b.nullp()});
        auto* countSlot = b.var(b.i32, count);
        b.cond(b.sle(count, b.c32(0)), invalid, done);
        b.at(invalid);
        b.ret(b.c64(kInvalidUtf8));
        b.at(done);
        b.ret(b.sub(b.sext32(b.load(b.i32, countSlot)), b.c64(1)));
    }

    // wide_copy_out(wide, buf, cap) -> i64: the copy-out
    // contract over UTF-8 bytes (full length returned,
    // min(capacity, length) copied), the invalid-UTF-8
    // sentinel, or -13 (ENOMEM encoded) on allocation
    // failure.
    fs.wideCopyOutFn = fs.internal(
        "claw.runtime.internal.wide_copy_out", rt.i64Ty,
        {rt.ptrTy, rt.ptrTy, rt.i64Ty, rt.i32Ty});
    rt.wideCopyOutFn = fs.wideCopyOutFn;
    {
        B b(rt, fs.wideCopyOutFn);
        auto* entry = b.bb("entry");
        auto* measured = b.bb("measured");
        auto* copy = b.bb("copy");
        auto* allocFail = b.bb("alloc.fail");
        auto* convert = b.bb("convert");
        auto* convertFail = b.bb("convert.fail");
        auto* finish = b.bb("finish");
        b.at(entry);
        auto* wide = fs.wideCopyOutFn->getArg(0);
        auto* buf = fs.wideCopyOutFn->getArg(1);
        auto* cap = fs.wideCopyOutFn->getArg(2);
        auto* lenSlot = b.var(b.i64, b.c64(0));
        auto* temp = b.var(b.ptr, b.nullp());
        auto* len = b.call(fs.wideUtf8LenFn,
                           {wide, fs.wideCopyOutFn->getArg(3)});
        b.store(len, lenSlot);
        b.cond(b.slt(len, b.c64(0)), finish, measured);
        b.at(measured);
        auto* usable = b.and_(
            b.ne(buf, b.nullp()),
            b.and_(b.sgt(cap, b.c64(0)), b.sgt(len, b.c64(0))));
        b.cond(usable, copy, finish);
        b.at(copy);
        b.store(b.call(rt.mallocFn, {b.add(b.load(b.i64, lenSlot), b.c64(1))}),
                temp);
        b.cond(b.eq(b.load(b.ptr, temp), b.nullp()), allocFail, convert);
        b.at(allocFail);
        fs.emitSetErrno(b, b.c32(12));
        b.ret(b.c64(-13));
        b.at(convert);
        auto* convFlags =
            b.select(b.ne(fs.wideCopyOutFn->getArg(3), b.c32(0)),
                     b.c32(0x80), b.c32(0));
        auto* written = b.call(
            fs.wideToMultiByteFn,
            {b.c32(65001), convFlags, wide, b.c32(-1),
             b.load(b.ptr, temp),
             b.trunc(b.add(b.load(b.i64, lenSlot), b.c64(1)), b.i32),
             b.nullp(), b.nullp()});
        b.cond(b.eq(written, b.c32(0)), convertFail, finish);
        b.at(convertFail);
        fs.emitFreeIf(b, b.load(b.ptr, temp));
        b.store(b.nullp(), temp);
        b.store(b.c64(kInvalidUtf8), lenSlot);
        b.br(finish);
        b.at(finish);
        auto* finalLen = b.load(b.i64, lenSlot);
        auto* doCopy = b.bb("finish.copy");
        auto* retBlock = b.bb("finish.ret");
        auto* hasTemp = b.and_(b.ne(b.load(b.ptr, temp), b.nullp()),
                               b.sge(finalLen, b.c64(0)));
        b.cond(hasTemp, doCopy, retBlock);
        b.at(doCopy);
        auto* count = b.select(b.sle(finalLen, cap), finalLen, cap);
        b.call(rt.memcpyFn, {buf, b.load(b.ptr, temp), count});
        fs.emitFreeIf(b, b.load(b.ptr, temp));
        b.br(retBlock);
        b.at(retBlock);
        b.ret(b.load(b.i64, lenSlot));
    }

    // classify_missing(wide) -> i32: ENOTDIR (20) when the
    // nearest existing ancestor of the path is not a
    // directory, else ENOENT (2). Windows reports both as
    // file/path-not-found; Linux distinguishes them, and
    // exists() treats both as Ok(false) while metadata()
    // reports the exact code.
    fs.classifyMissingFn = fs.internal(
        "claw.runtime.internal.classify_missing", rt.i32Ty, {rt.ptrTy});
    {
        B b(rt, fs.classifyMissingFn);
        auto* entry = b.bb("entry");
        auto* alloc = b.bb("alloc");
        auto* loop = b.bb("loop");
        auto* scan = b.bb("scan");
        auto* scanStep = b.bb("scan.step");
        auto* foundSep = b.bb("found.sep");
        auto* check = b.bb("check");
        auto* exists = b.bb("exists");
        auto* finish = b.bb("finish");
        b.at(entry);
        auto* wide = fs.classifyMissingFn->getArg(0);
        auto* work = b.var(b.ptr, b.nullp());
        auto* result = b.var(b.i32, b.c32(2));
        auto* index = b.var(b.i64, b.c64(0));
        auto* len = b.call(fs.wcslenFn, {wide});
        auto* lenSlot = b.var(b.i64, len);
        b.cond(b.sle(len, b.c64(1)), finish, alloc);
        b.at(alloc);
        auto* bytes = b.mul(b.add(b.load(b.i64, lenSlot), b.c64(1)), b.c64(2));
        b.store(b.call(rt.mallocFn, {bytes}), work);
        b.cond(b.eq(b.load(b.ptr, work), b.nullp()), finish, loop);
        b.at(loop);
        b.call(rt.memcpyFn, {b.load(b.ptr, work), wide, bytes});
        b.br(scan);
        b.at(scan);
        auto* curLen = b.call(fs.wcslenFn, {b.load(b.ptr, work)});
        b.store(b.sub(curLen, b.c64(1)), index);
        b.cond(b.sle(curLen, b.c64(1)), finish, scanStep);
        b.at(scanStep);
        auto* i = b.load(b.i64, index);
        auto* atZero = b.bb("scan.zero");
        auto* readChar = b.bb("scan.char");
        b.cond(b.sle(i, b.c64(0)), atZero, readChar);
        b.at(atZero);
        b.br(finish);
        b.at(readChar);
        auto* ch = b.load16(b.load(b.ptr, work), b.load(b.i64, index));
        auto* isSep = b.or_(b.eq(ch, b.c16('\\')), b.eq(ch, b.c16('/')));
        auto* advance = b.bb("scan.advance");
        b.cond(isSep, foundSep, advance);
        b.at(advance);
        b.store(b.sub(b.load(b.i64, index), b.c64(1)), index);
        b.br(scanStep);
        b.at(foundSep);
        // Truncate at the separator; a bare drive prefix
        // ("C:") is a directory boundary, not a file.
        b.store(b.c16(0),
                b.gep16(b.load(b.ptr, work), b.load(b.i64, index)));
        auto* driveCheck = b.bb("drive.check");
        b.cond(b.eq(b.load(b.i64, index), b.c64(2)), driveCheck, check);
        b.at(driveCheck);
        auto* colon = b.load16(b.load(b.ptr, work), b.c64(1));
        b.cond(b.eq(colon, b.c16(':')), finish, check);
        b.at(check);
        auto* attrs = b.call(fs.getAttrsFn, {b.load(b.ptr, work)});
        auto* attrsSlot = b.var(b.i32, attrs);
        b.cond(b.eq(attrs, b.c32(-1)), scan, exists);
        b.at(exists);
        auto* isDir = b.ne(
            b.and_(b.load(b.i32, attrsSlot), b.c32(0x10)), b.c32(0));
        b.store(b.select(isDir, b.c32(2), b.c32(20)), result);
        b.br(finish);
        b.at(finish);
        fs.emitFreeIf(b, b.load(b.ptr, work));
        b.ret(b.load(b.i32, result));
    }

    // validate_wide(wide) -> i32: 0 when Windows can name
    // the path, ENOENT (2) for the empty path, EINVAL (22)
    // for a character Windows forbids in a name. The drive
    // colon ("C:\...") is the one allowed colon.
    fs.validateWideFn = fs.internal("claw.runtime.internal.validate_wide",
                                    rt.i32Ty, {rt.ptrTy});
    {
        B b(rt, fs.validateWideFn);
        auto* entry = b.bb("entry");
        auto* loop = b.bb("loop");
        auto* step = b.bb("step");
        auto* colon = b.bb("colon");
        auto* colonOk = b.bb("colon.ok");
        auto* invalid = b.bb("invalid");
        auto* ok = b.bb("ok");
        b.at(entry);
        auto* wide = fs.validateWideFn->getArg(0);
        auto* index = b.var(b.i64, b.c64(0));
        b.cond(b.eq(wide, b.nullp()), invalid, loop);
        b.at(loop);
        auto* ch = b.load16(wide, b.load(b.i64, index));
        auto* chSlot = b.var(b.i16, ch);
        auto* check = b.bb("check");
        b.cond(b.eq(ch, b.c16(0)), ok, check);
        b.at(check);
        auto* c = b.load(b.i16, chSlot);
        auto* bad = b.or_(
            b.slt(b.zext(c, b.i32), b.c32(32)),
            b.or_(b.eq(c, b.c16('<')),
                  b.or_(b.eq(c, b.c16('>')),
                        b.or_(b.eq(c, b.c16('"')),
                              b.or_(b.eq(c, b.c16('|')),
                                    b.or_(b.eq(c, b.c16('?')),
                                          b.eq(c, b.c16('*'))))))));
        auto* colonCheck = b.bb("colon.check");
        b.cond(bad, invalid, colonCheck);
        b.at(colonCheck);
        b.cond(b.eq(b.load(b.i16, chSlot), b.c16(':')), colon, step);
        b.at(colon);
        // Allowed only at index 1 after a drive letter,
        // followed by a separator or the end.
        auto* first = b.load16(wide, b.c64(0));
        auto* next = b.load16(wide, b.c64(2));
        auto* alpha = b.or_(
            b.and_(b.sge(b.zext(first, b.i32), b.c32('A')),
                   b.sle(b.zext(first, b.i32), b.c32('Z'))),
            b.and_(b.sge(b.zext(first, b.i32), b.c32('a')),
                   b.sle(b.zext(first, b.i32), b.c32('z'))));
        auto* tail = b.or_(b.eq(next, b.c16(0)),
                           b.or_(b.eq(next, b.c16('\\')),
                                 b.eq(next, b.c16('/'))));
        auto* allowed = b.and_(
            b.eq(b.load(b.i64, index), b.c64(1)), b.and_(alpha, tail));
        b.cond(allowed, colonOk, invalid);
        b.at(colonOk);
        b.br(step);
        b.at(step);
        b.store(b.add(b.load(b.i64, index), b.c64(1)), index);
        b.br(loop);
        b.at(invalid);
        b.ret(b.c32(22));
        b.at(ok);
        // The empty path was handled by the caller (ENOENT)
        // before conversion.
        b.ret(b.c32(0));
    }

    // long_path_wide(wide) -> ptr: the extended-length form
    // of a validated wide path when its absolute form
    // reaches 240 wide chars (CreateDirectory stops at 248,
    // most other calls at MAX_PATH 260; measured on the
    // laptop, a 256-char absolute _wmkdir already fails
    // ENOENT). Shorter paths return the input pointer
    // unchanged, so Windows naming semantics (trailing
    // dots/spaces, reserved device names) apply exactly as
    // before. The extended form is absolute, backslash-only
    // and dot-component-free, as the \\?\ prefix requires:
    // GetFullPathNameW absolutizes and resolves "." / ".."
    // lexically, forward slashes convert here, and a UNC
    // \\server\share becomes \\?\UNC\server\share. A device
    // path (\\.\...) is returned unchanged. Ownership: the
    // result is the caller's to free; a replaced input is
    // freed here. Null only on allocation failure (errno
    // ENOMEM); a GetFullPathNameW failure returns the input
    // so the downstream call reports its own error.
    fs.longPathFn = fs.internal("claw.runtime.internal.long_path_wide",
                                rt.ptrTy, {rt.ptrTy});
    {
        auto* getFullPathFn = fs.declare(
            "GetFullPathNameW", rt.i32Ty,
            {rt.ptrTy, rt.i32Ty, rt.ptrTy, rt.ptrTy});
        B b(rt, fs.longPathFn);
        auto* entry = b.bb("entry");
        auto* allocAbs = b.bb("abs.alloc");
        auto* absAllocFail = b.bb("abs.alloc.fail");
        auto* fillAbs = b.bb("abs.fill");
        auto* checkAbs = b.bb("abs.check");
        auto* keepInput = b.bb("keep.input");
        auto* build = b.bb("build");
        auto* outAllocFail = b.bb("out.alloc.fail");
        auto* fillPrefix = b.bb("fill.prefix");
        auto* copyLoop = b.bb("copy.loop");
        auto* copyStep = b.bb("copy.step");
        auto* finish = b.bb("finish");
        b.at(entry);
        auto* wide = fs.longPathFn->getArg(0);
        auto* abs = b.var(b.ptr, b.nullp());
        auto* out = b.var(b.ptr, b.nullp());
        auto* neededSlot = b.var(b.i32, b.c32(0));
        auto* absLenSlot = b.var(b.i64, b.c64(0));
        auto* prefixLenSlot = b.var(b.i64, b.c64(4));
        auto* srcStartSlot = b.var(b.i64, b.c64(0));
        auto* indexSlot = b.var(b.i64, b.c64(0));
        // Fast path: an already-absolute short path needs
        // no absolutizing call at all.
        auto* wideLen = b.call(fs.wcslenFn, {wide});
        // Clamped indices: a one- or two-char path must not
        // read past its NUL terminator.
        auto* w0 = b.load16(wide, b.c64(0));
        auto* w1 = b.load16(
            wide, b.select(b.slt(wideLen, b.c64(1)), wideLen, b.c64(1)));
        auto* w2 = b.load16(
            wide, b.select(b.slt(wideLen, b.c64(2)), wideLen, b.c64(2)));
        auto* driveAbsolute = b.and_(
            b.eq(w1, b.c16(':')),
            b.or_(b.eq(w2, b.c16('\\')), b.eq(w2, b.c16('/'))));
        auto* uncAbsolute = b.and_(b.eq(w0, b.c16('\\')),
                                   b.eq(w1, b.c16('\\')));
        auto* measure = b.bb("measure");
        b.cond(b.and_(b.slt(wideLen, b.c64(240)),
                      b.or_(driveAbsolute, uncAbsolute)),
               keepInput, measure);
        b.at(measure);
        auto* needed = b.call(getFullPathFn,
                              {wide, b.c32(0), b.nullp(), b.nullp()});
        b.store(needed, neededSlot);
        b.cond(b.sle(needed, b.c32(0)), keepInput, allocAbs);
        b.at(allocAbs);
        b.store(b.call(rt.mallocFn,
                       {b.mul(b.sext32(b.load(b.i32, neededSlot)),
                              b.c64(2))}),
                abs);
        b.cond(b.eq(b.load(b.ptr, abs), b.nullp()), absAllocFail, fillAbs);
        b.at(absAllocFail);
        b.call(rt.freeFn, {wide});
        fs.emitSetErrno(b, b.c32(12));
        b.ret(b.nullp());
        b.at(fillAbs);
        auto* written = b.call(
            getFullPathFn,
            {wide, b.load(b.i32, neededSlot), b.load(b.ptr, abs),
             b.nullp()});
        b.store(b.sext32(written), absLenSlot);
        auto* badWrite = b.or_(b.sle(written, b.c32(0)),
                               b.sge(written, b.load(b.i32, neededSlot)));
        b.cond(badWrite, keepInput, checkAbs);
        b.at(checkAbs);
        auto* first = b.load16(b.load(b.ptr, abs), b.c64(0));
        auto* second = b.load16(b.load(b.ptr, abs), b.c64(1));
        auto* third = b.load16(
            b.load(b.ptr, abs),
            b.select(b.slt(b.load(b.i64, absLenSlot), b.c64(2)),
                     b.load(b.i64, absLenSlot), b.c64(2)));
        auto* device = b.and_(
            b.eq(first, b.c16('\\')),
            b.and_(b.eq(second, b.c16('\\')),
                   b.or_(b.eq(third, b.c16('.')),
                         b.eq(third, b.c16('?')))));
        auto* shortPath = b.slt(b.load(b.i64, absLenSlot), b.c64(240));
        b.cond(b.or_(device, shortPath), keepInput, build);
        b.at(keepInput);
        fs.emitFreeIf(b, b.load(b.ptr, abs));
        b.ret(wide);
        b.at(build);
        auto* unc = b.and_(b.eq(first, b.c16('\\')),
                           b.eq(second, b.c16('\\')));
        b.store(b.select(unc, b.c64(8), b.c64(4)), prefixLenSlot);
        b.store(b.select(unc, b.c64(2), b.c64(0)), srcStartSlot);
        auto* total = b.add(
            b.load(b.i64, prefixLenSlot),
            b.sub(b.load(b.i64, absLenSlot), b.load(b.i64, srcStartSlot)));
        auto* totalSlot = b.var(b.i64, total);
        b.store(b.call(rt.mallocFn,
                       {b.mul(b.add(b.load(b.i64, totalSlot), b.c64(1)),
                              b.c64(2))}),
                out);
        b.cond(b.eq(b.load(b.ptr, out), b.nullp()), outAllocFail,
               fillPrefix);
        b.at(outAllocFail);
        fs.emitFreeIf(b, b.load(b.ptr, abs));
        b.call(rt.freeFn, {wide});
        fs.emitSetErrno(b, b.c32(12));
        b.ret(b.nullp());
        b.at(fillPrefix);
        // The \\?\ prefix, plus UNC\ for a UNC path.
        const char prefix[8] = {'\\', '\\', '?', '\\',
                                'U',  'N',  'C', '\\'};
        for (std::int64_t i = 0; i < 8; ++i) {
            auto* write = b.bb("prefix.write");
            auto* skip = b.bb("prefix.skip");
            b.cond(b.slt(b.c64(i), b.load(b.i64, prefixLenSlot)), write,
                   skip);
            b.at(write);
            b.store(b.c16(prefix[i]),
                    b.gep16(b.load(b.ptr, out), b.c64(i)));
            b.br(skip);
            b.at(skip);
        }
        b.store(b.load(b.i64, srcStartSlot), indexSlot);
        b.br(copyLoop);
        b.at(copyLoop);
        b.cond(b.slt(b.load(b.i64, indexSlot), b.load(b.i64, absLenSlot)),
               copyStep, finish);
        b.at(copyStep);
        auto* ch = b.load16(b.load(b.ptr, abs), b.load(b.i64, indexSlot));
        auto* converted =
            b.select(b.eq(ch, b.c16('/')), b.c16('\\'), ch);
        auto* destIndex = b.add(
            b.load(b.i64, prefixLenSlot),
            b.sub(b.load(b.i64, indexSlot), b.load(b.i64, srcStartSlot)));
        b.store(converted, b.gep16(b.load(b.ptr, out), destIndex));
        b.store(b.add(b.load(b.i64, indexSlot), b.c64(1)), indexSlot);
        b.br(copyLoop);
        b.at(finish);
        b.store(b.c16(0),
                b.gep16(b.load(b.ptr, out), b.load(b.i64, totalSlot)));
        fs.emitFreeIf(b, b.load(b.ptr, abs));
        b.call(rt.freeFn, {wide});
        b.ret(b.load(b.ptr, out));
    }

    // path_mtime_nanos(wide) / handle_mtime_nanos(handle)
    // -> i64: the sub-second part of the last-write time in
    // nanoseconds, from the FILETIME (100 ns ticks since
    // 1601; the 11644473600-second epoch offset is a whole
    // number of seconds, so ticks mod 10^7 is the
    // sub-second part). The path form opens with no access
    // requested and full sharing plus backup semantics, so
    // files and directories both answer and a symbolic link
    // reports its target, matching _wstat64. Any failure
    // answers 0, the previous stated resolution, never an
    // error: the seconds field already succeeded.
    fs.pathMtimeNanosFn = fs.internal(
        "claw.runtime.internal.path_mtime_nanos", rt.i64Ty, {rt.ptrTy});
    fs.handleMtimeNanosFn = fs.internal(
        "claw.runtime.internal.handle_mtime_nanos", rt.i64Ty, {rt.i64Ty});
    {
        auto* createFileFn = fs.declare(
            "CreateFileW", rt.ptrTy,
            {rt.ptrTy, rt.i32Ty, rt.i32Ty, rt.ptrTy, rt.i32Ty, rt.i32Ty,
             rt.ptrTy});
        auto* getFileTimeFn = fs.declare(
            "GetFileTime", rt.i32Ty,
            {rt.ptrTy, rt.ptrTy, rt.ptrTy, rt.ptrTy});
        auto* closeHandleFn =
            fs.declare("CloseHandle", rt.i32Ty, {rt.ptrTy});
        {
            B b(rt, fs.pathMtimeNanosFn);
            auto* entry = b.bb("entry");
            auto* query = b.bb("query");
            auto* failed = b.bb("failed");
            auto* done = b.bb("done");
            b.at(entry);
            auto* wide = fs.pathMtimeNanosFn->getArg(0);
            auto* fileTime = b.varArray(b.i8, 8);
            auto* nanos = b.var(b.i64, b.c64(0));
            auto* handle = b.call(
                createFileFn,
                {wide, b.c32(0), b.c32(7), b.nullp(), b.c32(3),
                 b.c32(0x02000000), b.nullp()});
            auto* handleSlot = b.var(b.ptr, handle);
            auto* invalid = b.builder.CreateIntToPtr(b.c64(-1), b.ptr);
            b.cond(b.eq(handle, invalid), failed, query);
            b.at(query);
            auto* rc = b.call(getFileTimeFn,
                              {b.load(b.ptr, handleSlot), b.nullp(),
                               b.nullp(), fileTime});
            auto* rcSlot = b.var(b.i32, rc);
            b.call(closeHandleFn, {b.load(b.ptr, handleSlot)});
            b.cond(b.eq(b.load(b.i32, rcSlot), b.c32(0)), failed, done);
            b.at(done);
            auto* ticks = b.load64at(fileTime, 0);
            auto* remainder =
                b.builder.CreateSRem(ticks, b.c64(10000000));
            b.store(b.mul(remainder, b.c64(100)), nanos);
            b.br(failed);
            b.at(failed);
            b.ret(b.load(b.i64, nanos));
        }
        {
            B b(rt, fs.handleMtimeNanosFn);
            auto* entry = b.bb("entry");
            auto* query = b.bb("query");
            auto* failed = b.bb("failed");
            auto* done = b.bb("done");
            b.at(entry);
            auto* handleInt = fs.handleMtimeNanosFn->getArg(0);
            auto* fileTime = b.varArray(b.i8, 8);
            auto* nanos = b.var(b.i64, b.c64(0));
            auto* invalid = b.or_(b.eq(handleInt, b.c64(-1)),
                                  b.eq(handleInt, b.c64(-2)));
            b.cond(invalid, failed, query);
            b.at(query);
            auto* handle =
                b.builder.CreateIntToPtr(handleInt, b.ptr);
            auto* rc = b.call(getFileTimeFn,
                              {handle, b.nullp(), b.nullp(), fileTime});
            b.cond(b.eq(rc, b.c32(0)), failed, done);
            b.at(done);
            auto* ticks = b.load64at(fileTime, 0);
            auto* remainder =
                b.builder.CreateSRem(ticks, b.c64(10000000));
            b.store(b.mul(remainder, b.c64(100)), nanos);
            b.br(failed);
            b.at(failed);
            b.ret(b.load(b.i64, nanos));
        }
    }
}

// cat_fs_open(path, mode) -> i32 fd or -1/errno.
// mode: 0 read, 1 create/truncate write, 2 append write.
void addOpen(Fs& fs) {
    RuntimeIr& rt = fs.rt;
    auto* fn = fs.pub("cat_fs_open", rt.i32Ty, {rt.ptrTy, rt.i32Ty});
    B b(rt, fn);
    auto* entry = b.bb("entry");
    auto* done = b.bb("done");
    b.at(entry);
    auto* path = fn->getArg(0);
    auto* mode = fn->getArg(1);
    auto* result = b.var(b.i32, b.c32(-1));
    auto* err = b.var(b.i32, b.c32(0));
    auto* wide = b.var(b.ptr, b.nullp());
    if (!fs.win) {
        auto* openFn = fs.declare("open", rt.i32Ty,
                                  {rt.ptrTy, rt.i32Ty, rt.i32Ty}, true);
        auto* flags = b.var(b.i32, b.c32(0));
        auto* modeCheck = b.bb("mode.check");
        auto* invalidMode = b.bb("mode.invalid");
        auto* call = b.bb("call");
        // Linux flags: O_RDONLY 0; O_WRONLY|O_CREAT|O_TRUNC
        // 577; O_WRONLY|O_CREAT|O_APPEND 1089; mode 0644.
        b.store(b.select(b.eq(mode, b.c32(1)), b.c32(577),
                         b.select(b.eq(mode, b.c32(2)), b.c32(1089),
                                  b.c32(0))),
                flags);
        auto* valid = b.or_(b.eq(mode, b.c32(0)),
                            b.or_(b.eq(mode, b.c32(1)), b.eq(mode, b.c32(2))));
        b.cond(valid, modeCheck, invalidMode);
        b.at(invalidMode);
        b.store(b.c32(22), err);
        b.br(done);
        b.at(modeCheck);
        auto* empty = b.bb("empty");
        b.cond(b.eq(b.load8(path, b.c64(0)), b.c8(0)), empty, call);
        b.at(empty);
        b.store(b.c32(2), err);
        b.br(done);
        b.at(call);
        auto* fd = b.call(openFn, {path, b.load(b.i32, flags), b.c32(420)});
        auto* failed = b.bb("failed");
        auto* ok = b.bb("ok");
        b.cond(b.slt(fd, b.c32(0)), failed, ok);
        b.at(failed);
        b.store(fs.emitGetErrno(b), err);
        b.br(done);
        b.at(ok);
        b.store(fd, result);
        b.br(done);
    } else {
        auto* createFileFn = fs.declare(
            "CreateFileW", rt.ptrTy,
            {rt.ptrTy, rt.i32Ty, rt.i32Ty, rt.ptrTy, rt.i32Ty, rt.i32Ty,
             rt.ptrTy});
        auto* closeHandleFn = fs.declare("CloseHandle", rt.i32Ty, {rt.ptrTy});
        auto* openOsfFn =
            fs.declare("_open_osfhandle", rt.i32Ty, {rt.i64Ty, rt.i32Ty});
        auto* valid = b.or_(b.eq(mode, b.c32(0)),
                            b.or_(b.eq(mode, b.c32(1)), b.eq(mode, b.c32(2))));
        auto* invalidMode = b.bb("mode.invalid");
        auto* convert = b.bb("convert");
        auto* call = b.bb("call");
        auto* failed = b.bb("failed");
        auto* wrap = b.bb("wrap");
        auto* wrapFailed = b.bb("wrap.failed");
        auto* ok = b.bb("ok");
        b.cond(valid, convert, invalidMode);
        b.at(invalidMode);
        b.store(b.c32(22), err);
        b.br(done);
        b.at(convert);
        b.store(fs.emitWidePath(b, path, err), wide);
        b.cond(b.eq(b.load(b.i32, err), b.c32(0)), call, done);
        b.at(call);
        // GENERIC_READ/WRITE, share read/write/delete so a
        // second opener, a rename, or an unlink of an open
        // file behaves as it does on Linux; OPEN_EXISTING /
        // CREATE_ALWAYS / OPEN_ALWAYS; FILE_FLAG_BACKUP_
        // SEMANTICS on the read form so opening a directory
        // succeeds and the read reports EISDIR, like Linux.
        auto* access = b.select(b.eq(mode, b.c32(0)),
                                b.c32(static_cast<std::int64_t>(0x80000000LL)),
                                b.c32(0x40000000));
        auto* disposition = b.select(
            b.eq(mode, b.c32(0)), b.c32(3),
            b.select(b.eq(mode, b.c32(1)), b.c32(2), b.c32(4)));
        auto* flags = b.select(b.eq(mode, b.c32(0)), b.c32(0x02000000),
                               b.c32(0x80));
        auto* handle = b.call(createFileFn,
                              {b.load(b.ptr, wide), access, b.c32(7),
                               b.nullp(), disposition, flags, b.nullp()});
        auto* handleSlot = b.var(b.ptr, handle);
        auto* invalid = b.builder.CreateIntToPtr(b.c64(-1), b.ptr);
        b.cond(b.eq(handle, invalid), failed, wrap);
        b.at(failed);
        auto* winErr = b.call(fs.getLastErrorFn, {});
        auto* winErrSlot = b.var(b.i32, winErr);
        // Truncating/appending a directory is EISDIR on
        // Linux; CreateFileW reports access denied.
        auto* attrs = b.call(fs.getAttrsFn, {b.load(b.ptr, wide)});
        auto* isDir = b.and_(
            b.ne(mode, b.c32(0)),
            b.and_(b.ne(attrs, b.c32(-1)),
                   b.ne(b.and_(attrs, b.c32(0x10)), b.c32(0))));
        auto* dirBlock = b.bb("failed.dir");
        auto* mapBlock = b.bb("failed.map");
        b.cond(isDir, dirBlock, mapBlock);
        b.at(dirBlock);
        b.store(b.c32(21), err);
        b.br(done);
        b.at(mapBlock);
        b.store(fs.emitWin32PathCode(b, b.load(b.ptr, wide),
                                     b.load(b.i32, winErrSlot)),
                err);
        b.br(done);
        b.at(wrap);
        // _O_BINARY always: Cat file data is bytes, never
        // LF/CRLF translated. _O_APPEND seeks to the end
        // before every write, the O_APPEND contract.
        auto* osfFlags = b.select(
            b.eq(mode, b.c32(0)), b.c32(0x8000),
            b.select(b.eq(mode, b.c32(2)), b.c32(0x8000 | 0x0008 | 0x0001),
                     b.c32(0x8000 | 0x0001)));
        auto* handleInt = b.builder.CreatePtrToInt(b.load(b.ptr, handleSlot),
                                                   b.i64);
        auto* fd = b.call(openOsfFn, {handleInt, osfFlags});
        auto* fdSlot = b.var(b.i32, fd);
        b.cond(b.slt(fd, b.c32(0)), wrapFailed, ok);
        b.at(wrapFailed);
        b.store(fs.emitMapUcrt(b, fs.emitGetErrno(b)), err);
        b.call(closeHandleFn, {b.load(b.ptr, handleSlot)});
        b.br(done);
        b.at(ok);
        b.store(b.load(b.i32, fdSlot), result);
        b.br(done);
    }
    b.at(done);
    fs.emitFreeIf(b, b.load(b.ptr, wide));
    auto* code = b.load(b.i32, err);
    auto* setBlock = b.bb("done.set.errno");
    auto* retBlock = b.bb("done.ret");
    b.cond(b.ne(code, b.c32(0)), setBlock, retBlock);
    b.at(setBlock);
    fs.emitSetErrno(b, code);
    b.br(retBlock);
    b.at(retBlock);
    b.ret(b.load(b.i32, result));
}

// cat_fs_read(fd, buf, cap) -> i64 count or -1/errno;
// cat_fs_write likewise. One syscall: partial counts are
// the caller's resume loop, EINTR the caller's retry.
void addReadWrite(Fs& fs, bool isRead) {
    RuntimeIr& rt = fs.rt;
    auto* fn = fs.pub(isRead ? "cat_fs_read" : "cat_fs_write", rt.i64Ty,
                      {rt.i32Ty, rt.ptrTy, rt.i64Ty});
    B b(rt, fn);
    auto* entry = b.bb("entry");
    auto* done = b.bb("done");
    b.at(entry);
    auto* fd = fn->getArg(0);
    auto* buf = fn->getArg(1);
    auto* cap = fn->getArg(2);
    auto* result = b.var(b.i64, b.c64(-1));
    auto* err = b.var(b.i32, b.c32(0));
    auto* empty = b.bb("empty");
    auto* call = b.bb("call");
    b.cond(b.sle(cap, b.c64(0)), empty, call);
    b.at(empty);
    b.store(b.c64(0), result);
    b.br(done);
    b.at(call);
    if (!fs.win) {
        auto* ioFn = fs.declare(isRead ? "read" : "write", rt.i64Ty,
                                {rt.i32Ty, rt.ptrTy, rt.i64Ty});
        auto* n = b.call(ioFn, {fd, buf, cap});
        auto* failed = b.bb("failed");
        auto* ok = b.bb("ok");
        b.cond(b.slt(n, b.c64(0)), failed, ok);
        b.at(failed);
        b.store(fs.emitGetErrno(b), err);
        b.br(done);
        b.at(ok);
        b.store(n, result);
        b.br(done);
    } else {
        auto* ioFn = fs.declare(isRead ? "_read" : "_write", rt.i32Ty,
                                {rt.i32Ty, rt.ptrTy, rt.i32Ty});
        // _read/_write take a 32-bit count and return int;
        // clamp one syscall to 1 GiB, the caller resumes.
        auto* count = b.select(b.sgt(cap, b.c64(1073741824)),
                               b.c32(1073741824), b.trunc(cap, b.i32));
        auto* n = b.call(ioFn, {fd, buf, count});
        auto* nSlot = b.var(b.i32, n);
        auto* failed = b.bb("failed");
        auto* ok = b.bb("ok");
        b.cond(b.slt(n, b.c32(0)), failed, ok);
        b.at(failed);
        b.store(fs.emitMapUcrt(b, fs.emitGetErrno(b)), err);
        if (isRead) {
            // Reading a directory: _read reports EINVAL,
            // Linux reports EISDIR. The descriptor's own
            // _fstat64 tells them apart.
            auto* checkDir = b.bb("failed.check.dir");
            auto* statBuf = b.varArray(b.i8, 56);
            auto* fstatFn =
                fs.declare("_fstat64", rt.i32Ty, {rt.i32Ty, rt.ptrTy});
            b.cond(b.eq(b.load(b.i32, err), b.c32(22)), checkDir, done);
            b.at(checkDir);
            auto* rc = b.call(fstatFn, {fd, statBuf});
            auto* mode = b.zext(b.load16at(statBuf, 6), b.i32);
            auto* isDir = b.and_(
                b.eq(rc, b.c32(0)),
                b.eq(b.and_(mode, b.c32(61440)), b.c32(16384)));
            auto* dirBlock = b.bb("failed.dir");
            b.cond(isDir, dirBlock, done);
            b.at(dirBlock);
            b.store(b.c32(21), err);
            b.br(done);
        } else {
            b.br(done);
        }
        b.at(ok);
        b.store(b.sext32(b.load(b.i32, nSlot)), result);
        b.br(done);
    }
    b.at(done);
    auto* code = b.load(b.i32, err);
    auto* setBlock = b.bb("done.set.errno");
    auto* retBlock = b.bb("done.ret");
    b.cond(b.ne(code, b.c32(0)), setBlock, retBlock);
    b.at(setBlock);
    fs.emitSetErrno(b, code);
    b.br(retBlock);
    b.at(retBlock);
    b.ret(b.load(b.i64, result));
}

// cat_fs_close(fd) -> i32 0 or -1/errno. Never retried by
// the caller, on either target.
void addClose(Fs& fs) {
    RuntimeIr& rt = fs.rt;
    auto* fn = fs.pub("cat_fs_close", rt.i32Ty, {rt.i32Ty});
    B b(rt, fn);
    b.at(b.bb("entry"));
    auto* closeFn = fs.declare(fs.win ? "_close" : "close", rt.i32Ty,
                               {rt.i32Ty});
    auto* rc = b.call(closeFn, {fn->getArg(0)});
    auto* rcSlot = b.var(b.i32, rc);
    auto* failed = b.bb("failed");
    auto* ok = b.bb("ok");
    b.cond(b.ne(rc, b.c32(0)), failed, ok);
    b.at(failed);
    auto* code = fs.win ? fs.emitMapUcrt(b, fs.emitGetErrno(b))
                        : fs.emitGetErrno(b);
    fs.emitSetErrno(b, code);
    b.ret(b.c32(-1));
    b.at(ok);
    (void)rcSlot;
    b.ret(b.c32(0));
}

// cat_fs_remove_file / cat_fs_create_dir /
// cat_fs_remove_dir (path) -> i32 0 or -1/errno.
enum class ScalarOp { RemoveFile, CreateDir, RemoveDir };

void addScalarPath(Fs& fs, ScalarOp op) {
    RuntimeIr& rt = fs.rt;
    const char* name = op == ScalarOp::RemoveFile
                           ? "cat_fs_remove_file"
                           : op == ScalarOp::CreateDir
                                 ? "cat_fs_create_dir"
                                 : "cat_fs_remove_dir";
    auto* fn = fs.pub(name, rt.i32Ty, {rt.ptrTy});
    B b(rt, fn);
    auto* entry = b.bb("entry");
    auto* done = b.bb("done");
    b.at(entry);
    auto* path = fn->getArg(0);
    auto* result = b.var(b.i32, b.c32(-1));
    auto* err = b.var(b.i32, b.c32(0));
    auto* wide = b.var(b.ptr, b.nullp());
    if (!fs.win) {
        auto* call = b.bb("call");
        auto* empty = b.bb("empty");
        b.cond(b.eq(b.load8(path, b.c64(0)), b.c8(0)), empty, call);
        b.at(empty);
        b.store(b.c32(2), err);
        b.br(done);
        b.at(call);
        llvm::Value* rc = nullptr;
        if (op == ScalarOp::RemoveFile) {
            rc = b.call(fs.declare("unlink", rt.i32Ty, {rt.ptrTy}), {path});
        } else if (op == ScalarOp::CreateDir) {
            rc = b.call(
                fs.declare("mkdir", rt.i32Ty, {rt.ptrTy, rt.i32Ty}),
                {path, b.c32(511)});
        } else {
            rc = b.call(fs.declare("rmdir", rt.i32Ty, {rt.ptrTy}), {path});
        }
        auto* failed = b.bb("failed");
        auto* ok = b.bb("ok");
        b.cond(b.ne(rc, b.c32(0)), failed, ok);
        b.at(failed);
        b.store(fs.emitGetErrno(b), err);
        b.br(done);
        b.at(ok);
        b.store(b.c32(0), result);
        b.br(done);
    } else {
        auto* convert = b.bb("convert");
        auto* precheck = b.bb("precheck");
        auto* call = b.bb("call");
        b.br(convert);
        b.at(convert);
        b.store(fs.emitWidePath(b, path, err), wide);
        b.cond(b.eq(b.load(b.i32, err), b.c32(0)), precheck, done);
        b.at(precheck);
        if (op == ScalarOp::CreateDir) {
            b.br(call);
        } else {
            // unlink a directory is EISDIR on Linux (UCRT
            // says EACCES); rmdir a non-directory, including
            // a symlink to one, is ENOTDIR (UCRT says
            // EINVAL, and _wrmdir would remove the link).
            auto* attrs = b.call(fs.getAttrsFn, {b.load(b.ptr, wide)});
            auto* attrsSlot = b.var(b.i32, attrs);
            auto* existsBlock = b.bb("precheck.exists");
            b.cond(b.ne(attrs, b.c32(-1)), existsBlock, call);
            b.at(existsBlock);
            auto* a = b.load(b.i32, attrsSlot);
            auto* isDir = b.ne(b.and_(a, b.c32(0x10)), b.c32(0));
            auto* isLink = b.ne(b.and_(a, b.c32(0x400)), b.c32(0));
            auto* refuse = b.bb("precheck.refuse");
            if (op == ScalarOp::RemoveFile) {
                b.cond(b.and_(isDir, b.eq(isLink, b.builder.getFalse())),
                       refuse, call);
                b.at(refuse);
                b.store(b.c32(21), err);
                b.br(done);
            } else {
                auto* plainDir =
                    b.and_(isDir, b.eq(isLink, b.builder.getFalse()));
                b.cond(plainDir, call, refuse);
                b.at(refuse);
                b.store(b.c32(20), err);
                b.br(done);
            }
        }
        b.at(call);
        const char* symbol = op == ScalarOp::RemoveFile
                                 ? "_wunlink"
                                 : op == ScalarOp::CreateDir ? "_wmkdir"
                                                             : "_wrmdir";
        auto* rc = b.call(fs.declare(symbol, rt.i32Ty, {rt.ptrTy}),
                          {b.load(b.ptr, wide)});
        auto* failed = b.bb("failed");
        auto* ok = b.bb("ok");
        b.cond(b.ne(rc, b.c32(0)), failed, ok);
        b.at(failed);
        b.store(fs.emitUcrtPathCode(b, b.load(b.ptr, wide)), err);
        b.br(done);
        b.at(ok);
        b.store(b.c32(0), result);
        b.br(done);
    }
    b.at(done);
    fs.emitFreeIf(b, b.load(b.ptr, wide));
    auto* code = b.load(b.i32, err);
    auto* setBlock = b.bb("done.set.errno");
    auto* retBlock = b.bb("done.ret");
    b.cond(b.ne(code, b.c32(0)), setBlock, retBlock);
    b.at(setBlock);
    fs.emitSetErrno(b, code);
    b.br(retBlock);
    b.at(retBlock);
    b.ret(b.load(b.i32, result));
}

// cat_fs_rename(from, to) -> i32 0 or -1/errno. Linux
// rename replaces an existing destination file atomically;
// MoveFileExW with MOVEFILE_REPLACE_EXISTING is the Windows
// form, without MOVEFILE_COPY_ALLOWED so a cross-volume
// rename fails EXDEV like Linux instead of copying.
void addRename(Fs& fs) {
    RuntimeIr& rt = fs.rt;
    auto* fn = fs.pub("cat_fs_rename", rt.i32Ty, {rt.ptrTy, rt.ptrTy});
    B b(rt, fn);
    auto* entry = b.bb("entry");
    auto* done = b.bb("done");
    b.at(entry);
    auto* from = fn->getArg(0);
    auto* to = fn->getArg(1);
    auto* result = b.var(b.i32, b.c32(-1));
    auto* err = b.var(b.i32, b.c32(0));
    auto* wideFrom = b.var(b.ptr, b.nullp());
    auto* wideTo = b.var(b.ptr, b.nullp());
    if (!fs.win) {
        auto* empty = b.bb("empty");
        auto* call = b.bb("call");
        auto* eitherEmpty = b.or_(b.eq(b.load8(from, b.c64(0)), b.c8(0)),
                                  b.eq(b.load8(to, b.c64(0)), b.c8(0)));
        b.cond(eitherEmpty, empty, call);
        b.at(empty);
        b.store(b.c32(2), err);
        b.br(done);
        b.at(call);
        auto* rc = b.call(
            fs.declare("rename", rt.i32Ty, {rt.ptrTy, rt.ptrTy}), {from, to});
        auto* failed = b.bb("failed");
        auto* ok = b.bb("ok");
        b.cond(b.ne(rc, b.c32(0)), failed, ok);
        b.at(failed);
        b.store(fs.emitGetErrno(b), err);
        b.br(done);
        b.at(ok);
        b.store(b.c32(0), result);
        b.br(done);
    } else {
        auto* convertFrom = b.bb("convert.from");
        auto* convertTo = b.bb("convert.to");
        auto* sameCheck = b.bb("same.check");
        auto* call = b.bb("call");
        b.br(convertFrom);
        b.at(convertFrom);
        b.store(fs.emitWidePath(b, from, err), wideFrom);
        b.cond(b.eq(b.load(b.i32, err), b.c32(0)), convertTo, done);
        b.at(convertTo);
        b.store(fs.emitWidePath(b, to, err), wideTo);
        b.cond(b.eq(b.load(b.i32, err), b.c32(0)), sameCheck, done);
        b.at(sameCheck);
        // Renaming a path onto itself succeeds on Linux
        // when it exists and is ENOENT when it does not;
        // MoveFileExW does not promise either.
        auto* same = b.call(fs.wcscmpFn,
                            {b.load(b.ptr, wideFrom), b.load(b.ptr, wideTo)});
        auto* sameBlock = b.bb("same");
        b.cond(b.eq(same, b.c32(0)), sameBlock, call);
        b.at(sameBlock);
        auto* attrs = b.call(fs.getAttrsFn, {b.load(b.ptr, wideFrom)});
        auto* existsBlock = b.bb("same.exists");
        auto* missingBlock = b.bb("same.missing");
        b.cond(b.ne(attrs, b.c32(-1)), existsBlock, missingBlock);
        b.at(existsBlock);
        b.store(b.c32(0), result);
        b.br(done);
        b.at(missingBlock);
        b.store(b.call(fs.classifyMissingFn, {b.load(b.ptr, wideFrom)}),
                err);
        b.br(done);
        b.at(call);
        auto* moveFn = fs.declare("MoveFileExW", rt.i32Ty,
                                  {rt.ptrTy, rt.ptrTy, rt.i32Ty});
        auto* rc = b.call(moveFn, {b.load(b.ptr, wideFrom),
                                   b.load(b.ptr, wideTo), b.c32(1)});
        auto* failed = b.bb("failed");
        auto* ok = b.bb("ok");
        b.cond(b.eq(rc, b.c32(0)), failed, ok);
        b.at(ok);
        b.store(b.c32(0), result);
        b.br(done);
        b.at(failed);
        auto* winErr = b.call(fs.getLastErrorFn, {});
        auto* winErrSlot = b.var(b.i32, winErr);
        // Kind mismatches carry the Linux codes: a file
        // onto a directory EISDIR, a directory onto a file
        // ENOTDIR, a directory onto a non-empty directory
        // ENOTEMPTY (an empty destination directory is
        // replaced, like Linux, by the retry below).
        // A symlink counts as a file kind, as on Linux.
        auto* fromAttrs = b.call(fs.getAttrsFn, {b.load(b.ptr, wideFrom)});
        auto* toAttrs = b.call(fs.getAttrsFn, {b.load(b.ptr, wideTo)});
        auto* fromSlot = b.var(b.i32, fromAttrs);
        auto* toSlot = b.var(b.i32, toAttrs);
        auto* fromDir = b.and_(
            b.ne(b.load(b.i32, fromSlot), b.c32(-1)),
            b.and_(b.ne(b.and_(b.load(b.i32, fromSlot), b.c32(0x10)),
                        b.c32(0)),
                   b.eq(b.and_(b.load(b.i32, fromSlot), b.c32(0x400)),
                        b.c32(0))));
        auto* toDir = b.and_(
            b.ne(b.load(b.i32, toSlot), b.c32(-1)),
            b.and_(b.ne(b.and_(b.load(b.i32, toSlot), b.c32(0x10)),
                        b.c32(0)),
                   b.eq(b.and_(b.load(b.i32, toSlot), b.c32(0x400)),
                        b.c32(0))));
        auto* fromExists = b.ne(b.load(b.i32, fromSlot), b.c32(-1));
        auto* toExists = b.ne(b.load(b.i32, toSlot), b.c32(-1));
        auto* fileToDir = b.and_(fromExists, b.and_(b.eq(fromDir, b.builder.getFalse()), toDir));
        auto* dirToFile = b.and_(fromDir, b.and_(toExists, b.eq(toDir, b.builder.getFalse())));
        auto* dirToDir = b.and_(fromDir, toDir);
        auto* kindBlock = b.bb("failed.kind");
        auto* mapBlock = b.bb("failed.map");
        auto* anyKind = b.or_(fileToDir, b.or_(dirToFile, dirToDir));
        // Only an access-denied style failure is a kind
        // mismatch; a missing source stays not-found even
        // when the destination is a directory.
        auto* kindFailure = b.and_(
            anyKind, b.or_(b.eq(b.load(b.i32, winErrSlot), b.c32(5)),
                           b.eq(b.load(b.i32, winErrSlot), b.c32(145))));
        // A directory onto a directory is the one kind case
        // Linux allows when the destination is empty, and
        // MoveFileExW never replaces a directory. Remove
        // the destination directory and retry the move
        // once: RemoveDirectoryW itself refuses a non-empty
        // directory (145), so the empty check cannot race a
        // file appearing inside, and a cross-volume rename
        // never reaches here (it fails 17, not 5/145), so
        // the destination is never removed for a move that
        // could not have succeeded anyway.
        auto* retryBlock = b.bb("failed.dir.retry");
        auto* retryMove = b.bb("failed.dir.retry.move");
        auto* retryOk = b.bb("failed.dir.retry.ok");
        auto* retryFailed = b.bb("failed.dir.retry.failed");
        auto* kindCheck = b.bb("failed.kind.check");
        auto* dirRetry = b.and_(
            dirToDir, b.or_(b.eq(b.load(b.i32, winErrSlot), b.c32(5)),
                            b.eq(b.load(b.i32, winErrSlot), b.c32(145))));
        b.cond(dirRetry, retryBlock, kindCheck);
        b.at(retryBlock);
        auto* removeDirFn =
            fs.declare("RemoveDirectoryW", rt.i32Ty, {rt.ptrTy});
        auto* removed = b.call(removeDirFn, {b.load(b.ptr, wideTo)});
        b.cond(b.ne(removed, b.c32(0)), retryMove, kindBlock);
        b.at(retryMove);
        auto* moved = b.call(moveFn, {b.load(b.ptr, wideFrom),
                                      b.load(b.ptr, wideTo), b.c32(1)});
        b.cond(b.ne(moved, b.c32(0)), retryOk, retryFailed);
        b.at(retryOk);
        b.store(b.c32(0), result);
        b.br(done);
        b.at(retryFailed);
        // The empty destination is already removed; report
        // the move's own mapped error honestly.
        b.store(b.call(fs.mapWin32Fn, {b.call(fs.getLastErrorFn, {})}),
                err);
        b.br(done);
        b.at(kindCheck);
        b.cond(kindFailure, kindBlock, mapBlock);
        b.at(kindBlock);
        b.store(b.select(fileToDir, b.c32(21),
                         b.select(dirToFile, b.c32(20), b.c32(39))),
                err);
        b.br(done);
        b.at(mapBlock);
        // Not-found classifies through the source first,
        // then the destination parent.
        auto* notFound = b.or_(b.eq(b.load(b.i32, winErrSlot), b.c32(2)),
                               b.eq(b.load(b.i32, winErrSlot), b.c32(3)));
        auto* classifyBlock = b.bb("failed.classify");
        auto* plainMap = b.bb("failed.plain.map");
        b.cond(notFound, classifyBlock, plainMap);
        b.at(classifyBlock);
        auto* fromCode =
            b.call(fs.classifyMissingFn, {b.load(b.ptr, wideFrom)});
        auto* fromCodeSlot = b.var(b.i32, fromCode);
        auto* toClassify = b.bb("failed.classify.to");
        auto* classified = b.bb("failed.classified");
        // Source missing through a file, or source simply
        // absent while the destination parent is a file:
        // ENOTDIR either way; plain absence is ENOENT.
        b.cond(b.and_(b.eq(fromCode, b.c32(2)), fromExists), toClassify,
               classified);
        b.at(toClassify);
        b.store(b.call(fs.classifyMissingFn, {b.load(b.ptr, wideTo)}), err);
        b.br(done);
        b.at(classified);
        b.store(b.load(b.i32, fromCodeSlot), err);
        b.br(done);
        b.at(plainMap);
        b.store(b.call(fs.mapWin32Fn, {b.load(b.i32, winErrSlot)}), err);
        b.br(done);
    }
    b.at(done);
    fs.emitFreeIf(b, b.load(b.ptr, wideFrom));
    fs.emitFreeIf(b, b.load(b.ptr, wideTo));
    auto* code = b.load(b.i32, err);
    auto* setBlock = b.bb("done.set.errno");
    auto* retBlock = b.bb("done.ret");
    b.cond(b.ne(code, b.c32(0)), setBlock, retBlock);
    b.at(setBlock);
    fs.emitSetErrno(b, code);
    b.br(retBlock);
    b.at(retBlock);
    b.ret(b.load(b.i32, result));
}

// cat_fs_stat(path, buf, cap) / cat_fs_fstat(fd, buf, cap)
// -> i32 0 or -1/errno, writing the normalized 32-byte
// record (see header comment). Links are followed.
void addStat(Fs& fs, bool byFd) {
    RuntimeIr& rt = fs.rt;
    auto* fn = fs.pub(byFd ? "cat_fs_fstat" : "cat_fs_stat", rt.i32Ty,
                      {byFd ? rt.i32Ty : rt.ptrTy, rt.ptrTy, rt.i64Ty});
    B b(rt, fn);
    auto* entry = b.bb("entry");
    auto* done = b.bb("done");
    b.at(entry);
    auto* subject = fn->getArg(0);
    auto* buf = fn->getArg(1);
    auto* cap = fn->getArg(2);
    auto* result = b.var(b.i32, b.c32(-1));
    auto* err = b.var(b.i32, b.c32(0));
    auto* wide = b.var(b.ptr, b.nullp());
    auto* capCheck = b.bb("cap.check");
    auto* badCap = b.bb("cap.bad");
    b.cond(b.or_(b.eq(buf, b.nullp()), b.slt(cap, b.c64(32))), badCap,
           capCheck);
    b.at(badCap);
    b.store(b.c32(22), err);
    b.br(done);
    b.at(capCheck);
    if (!fs.win) {
        // Linux x86_64 struct stat, 144 bytes: mode at 24,
        // size at 48, mtime seconds at 88, nanoseconds 96.
        auto* statBuf = b.varArray(b.i8, 144);
        auto* call = b.bb("call");
        if (byFd) {
            b.br(call);
            b.at(call);
            auto* rc = b.call(
                fs.declare("fstat", rt.i32Ty, {rt.i32Ty, rt.ptrTy}),
                {subject, statBuf});
            auto* failed = b.bb("failed");
            auto* ok = b.bb("ok");
            b.cond(b.ne(rc, b.c32(0)), failed, ok);
            b.at(failed);
            b.store(fs.emitGetErrno(b), err);
            b.br(done);
            b.at(ok);
            fs.emitStoreStat(b, buf, b.load32at(statBuf, 24),
                             b.load64at(statBuf, 48), b.load64at(statBuf, 88),
                             b.load64at(statBuf, 96));
            b.store(b.c32(0), result);
            b.br(done);
        } else {
            auto* empty = b.bb("empty");
            b.cond(b.eq(b.load8(subject, b.c64(0)), b.c8(0)), empty, call);
            b.at(empty);
            b.store(b.c32(2), err);
            b.br(done);
            b.at(call);
            auto* rc = b.call(
                fs.declare("stat", rt.i32Ty, {rt.ptrTy, rt.ptrTy}),
                {subject, statBuf});
            auto* failed = b.bb("failed");
            auto* ok = b.bb("ok");
            b.cond(b.ne(rc, b.c32(0)), failed, ok);
            b.at(failed);
            b.store(fs.emitGetErrno(b), err);
            b.br(done);
            b.at(ok);
            fs.emitStoreStat(b, buf, b.load32at(statBuf, 24),
                             b.load64at(statBuf, 48), b.load64at(statBuf, 88),
                             b.load64at(statBuf, 96));
            b.store(b.c32(0), result);
            b.br(done);
        }
    } else {
        // MSVC x86_64 struct _stat64, 56 bytes: st_mode
        // (unsigned short) at 6, st_size at 24, st_mtime at
        // 40 (verified on the Windows laptop). _stat64 is
        // second-resolution, so the nanosecond field is the
        // FILETIME sub-second part (path/handle_mtime_nanos).
        auto* statBuf = b.varArray(b.i8, 56);
        auto* call = b.bb("call");
        if (byFd) {
            b.br(call);
            b.at(call);
            auto* rc = b.call(
                fs.declare("_fstat64", rt.i32Ty, {rt.i32Ty, rt.ptrTy}),
                {subject, statBuf});
            auto* failed = b.bb("failed");
            auto* ok = b.bb("ok");
            b.cond(b.ne(rc, b.c32(0)), failed, ok);
            b.at(failed);
            b.store(fs.emitMapUcrt(b, fs.emitGetErrno(b)), err);
            b.br(done);
            b.at(ok);
            auto* osfHandle = b.call(
                fs.declare("_get_osfhandle", rt.i64Ty, {rt.i32Ty}),
                {subject});
            fs.emitStoreStat(
                b, buf, b.zext(b.load16at(statBuf, 6), b.i32),
                b.load64at(statBuf, 24), b.load64at(statBuf, 40),
                b.call(fs.handleMtimeNanosFn, {osfHandle}));
            b.store(b.c32(0), result);
            b.br(done);
        } else {
            auto* convert = b.bb("convert");
            b.br(convert);
            b.at(convert);
            b.store(fs.emitWidePath(b, subject, err), wide);
            b.cond(b.eq(b.load(b.i32, err), b.c32(0)), call, done);
            b.at(call);
            auto* rc = b.call(
                fs.declare("_wstat64", rt.i32Ty, {rt.ptrTy, rt.ptrTy}),
                {b.load(b.ptr, wide), statBuf});
            auto* failed = b.bb("failed");
            auto* ok = b.bb("ok");
            b.cond(b.ne(rc, b.c32(0)), failed, ok);
            b.at(failed);
            b.store(fs.emitUcrtPathCode(b, b.load(b.ptr, wide)), err);
            b.br(done);
            b.at(ok);
            fs.emitStoreStat(
                b, buf, b.zext(b.load16at(statBuf, 6), b.i32),
                b.load64at(statBuf, 24), b.load64at(statBuf, 40),
                b.call(fs.pathMtimeNanosFn, {b.load(b.ptr, wide)}));
            b.store(b.c32(0), result);
            b.br(done);
        }
    }
    b.at(done);
    fs.emitFreeIf(b, b.load(b.ptr, wide));
    auto* code = b.load(b.i32, err);
    auto* setBlock = b.bb("done.set.errno");
    auto* retBlock = b.bb("done.ret");
    b.cond(b.ne(code, b.c32(0)), setBlock, retBlock);
    b.at(setBlock);
    fs.emitSetErrno(b, code);
    b.br(retBlock);
    b.at(retBlock);
    b.ret(b.load(b.i32, result));
}

// Append src[0..len) to the growing snapshot buffer
// (out/outLen/outCap allocas), branching to failBlock with
// errSlot = ENOMEM when growth fails. On return the insert
// point is a fresh continuation block.
void emitAppend(Fs& fs, B& b, llvm::AllocaInst* out, llvm::AllocaInst* outLen,
                llvm::AllocaInst* outCap, llvm::Value* src, llvm::Value* len,
                llvm::BasicBlock* failBlock, llvm::AllocaInst* errSlot,
                llvm::AllocaInst* needed, llvm::AllocaInst* newCap,
                llvm::AllocaInst* grownSlot) {
    auto* ensure = b.bb("append.ensure");
    auto* grow = b.bb("append.grow");
    auto* growLoop = b.bb("append.grow.loop");
    auto* reallocBlock = b.bb("append.realloc");
    auto* copy = b.bb("append.copy");
    auto* done = b.bb("append.done");
    b.store(b.add(b.load(b.i64, outLen), len), needed);
    b.br(ensure);
    b.at(ensure);
    b.cond(b.sle(b.load(b.i64, needed), b.load(b.i64, outCap)), copy, grow);
    b.at(grow);
    auto* capNow = b.load(b.i64, outCap);
    b.store(b.select(b.sgt(capNow, b.c64(0)), capNow, b.c64(8192)), newCap);
    b.br(growLoop);
    b.at(growLoop);
    auto* doubleBlock = b.bb("append.double");
    b.cond(b.slt(b.load(b.i64, newCap), b.load(b.i64, needed)), doubleBlock,
           reallocBlock);
    b.at(doubleBlock);
    b.store(b.mul(b.load(b.i64, newCap), b.c64(2)), newCap);
    b.br(growLoop);
    b.at(reallocBlock);
    auto* grown = b.call(fs.rt.reallocFn,
                         {b.load(b.ptr, out), b.load(b.i64, newCap)});
    b.store(grown, grownSlot);
    auto* growFail = b.bb("append.grow.fail");
    auto* growOk = b.bb("append.grow.ok");
    b.cond(b.eq(grown, b.nullp()), growFail, growOk);
    b.at(growFail);
    b.store(b.c32(12), errSlot);
    b.br(failBlock);
    b.at(growOk);
    b.store(b.load(b.ptr, grownSlot), out);
    b.store(b.load(b.i64, newCap), outCap);
    b.br(copy);
    b.at(copy);
    b.call(fs.rt.memcpyFn,
           {b.gep8(b.load(b.ptr, out), b.load(b.i64, outLen)), src, len});
    b.store(b.load(b.i64, needed), outLen);
    b.br(done);
    b.at(done);
}

// Store one serialized record header (kind byte + u32
// little-endian name length) into the 5-byte header alloca.
void emitHeader(B& b, llvm::AllocaInst* header, llvm::Value* kind,
                llvm::Value* nameLen) {
    b.store(b.trunc(kind, b.i8), b.gep8(header, b.c64(0)));
    auto* len32 = b.trunc(nameLen, b.i32);
    for (int i = 0; i < 4; ++i) {
        auto* shifted = i == 0
                            ? len32
                            : b.builder.CreateLShr(len32, b.c32(i * 8));
        b.store(b.trunc(shifted, b.i8), b.gep8(header, b.c64(1 + i)));
    }
}

// cat_fs_read_dir(path, buf, cap) -> i64 total length, or
// -1 - code on failure, or the invalid-UTF-8 sentinel.
void addReadDir(Fs& fs) {
    RuntimeIr& rt = fs.rt;
    auto* fn = fs.pub("cat_fs_read_dir", rt.i64Ty,
                      {rt.ptrTy, rt.ptrTy, rt.i64Ty});
    B b(rt, fn);
    auto* entry = b.bb("entry");
    auto* done = b.bb("done");
    auto* fail = b.bb("fail");
    auto* invalid = b.bb("invalid");
    b.at(entry);
    auto* path = fn->getArg(0);
    auto* buf = fn->getArg(1);
    auto* cap = fn->getArg(2);
    // Every local is an entry alloca: the entry loop below
    // must not grow the stack per directory entry.
    auto* err = b.var(b.i32, b.c32(0));
    auto* out = b.var(b.ptr, b.nullp());
    auto* outLen = b.var(b.i64, b.c64(0));
    auto* outCap = b.var(b.i64, b.c64(0));
    auto* header = b.varArray(b.i8, 5);
    auto* wide = b.var(b.ptr, b.nullp());
    auto* pattern = b.var(b.ptr, b.nullp());
    auto* temp = b.var(b.ptr, b.nullp());
    auto* fdSlot = b.var(b.i32, b.c32(-1));
    auto* chunk = b.var(b.ptr, b.nullp());
    auto* findHandle = b.var(b.ptr, b.nullp());
    auto* findData = b.varArray(b.i8, 592);
    auto* needed = b.var(b.i64, b.c64(0));
    auto* newCap = b.var(b.i64, b.c64(0));
    auto* grownSlot = b.var(b.ptr, b.nullp());
    auto* nSlot = b.var(b.i64, b.c64(0));
    auto* offset = b.var(b.i64, b.c64(0));
    auto* reclen = b.var(b.i64, b.c64(0));
    auto* nameEnd = b.var(b.i64, b.c64(0));
    auto* nameLen = b.var(b.i64, b.c64(0));
    auto* winErrSlot = b.var(b.i32, b.c32(0));
    auto* patternLen = b.var(b.i64, b.c64(0));
    auto* patternIdx = b.var(b.i64, b.c64(0));
    auto* nameSlot = b.var(b.ptr, b.nullp());

    auto cleanup = [&]() {
        fs.emitFreeIf(b, b.load(b.ptr, out));
        fs.emitFreeIf(b, b.load(b.ptr, chunk));
        fs.emitFreeIf(b, b.load(b.ptr, wide));
        fs.emitFreeIf(b, b.load(b.ptr, pattern));
        fs.emitFreeIf(b, b.load(b.ptr, temp));
        if (!fs.win) {
            auto* closeBlock = b.bb("cleanup.close");
            auto* closeDone = b.bb("cleanup.close.done");
            b.cond(b.sge(b.load(b.i32, fdSlot), b.c32(0)), closeBlock,
                   closeDone);
            b.at(closeBlock);
            b.call(fs.declare("close", rt.i32Ty, {rt.i32Ty}),
                   {b.load(b.i32, fdSlot)});
            b.br(closeDone);
            b.at(closeDone);
        } else {
            auto* closeBlock = b.bb("cleanup.findclose");
            auto* closeDone = b.bb("cleanup.findclose.done");
            auto* handle = b.load(b.ptr, findHandle);
            auto* invalidHandle = b.builder.CreateIntToPtr(b.c64(-1), b.ptr);
            b.cond(b.and_(b.ne(handle, b.nullp()),
                          b.ne(handle, invalidHandle)),
                   closeBlock, closeDone);
            b.at(closeBlock);
            b.call(fs.declare("FindClose", rt.i32Ty, {rt.ptrTy}),
                   {b.load(b.ptr, findHandle)});
            b.br(closeDone);
            b.at(closeDone);
        }
    };
    auto append = [&](llvm::Value* src, llvm::Value* len) {
        emitAppend(fs, b, out, outLen, outCap, src, len, fail, err, needed,
                   newCap, grownSlot);
    };

    if (!fs.win) {
        auto* openFn = fs.declare("open", rt.i32Ty,
                                  {rt.ptrTy, rt.i32Ty, rt.i32Ty}, true);
        auto* getdentsFn = fs.declare("getdents64", rt.i64Ty,
                                      {rt.i32Ty, rt.ptrTy, rt.i64Ty});
        auto* empty = b.bb("empty");
        auto* openLoop = b.bb("open.loop");
        auto* openCheck = b.bb("open.check");
        auto* allocChunk = b.bb("alloc.chunk");
        auto* allocFail = b.bb("alloc.fail");
        auto* readLoop = b.bb("read.loop");
        auto* readCheck = b.bb("read.check");
        auto* parseInit = b.bb("parse.init");
        auto* recordLoop = b.bb("record.loop");
        auto* recordHead = b.bb("record.head");
        auto* nameScanInit = b.bb("name.scan.init");
        auto* nameScan = b.bb("name.scan");
        auto* nameFound = b.bb("name.found");
        auto* dotCheck = b.bb("dot.check");
        auto* skipRecord = b.bb("record.skip");
        auto* appendRecord = b.bb("record.append");
        auto* malformed = b.bb("record.malformed");
        b.cond(b.eq(b.load8(path, b.c64(0)), b.c8(0)), empty, openLoop);
        b.at(empty);
        b.store(b.c32(2), err);
        b.br(fail);
        b.at(openLoop);
        // O_DIRECTORY 65536: a regular file is ENOTDIR, a
        // missing path ENOENT, exactly the read_dir codes.
        // EINTR retries here because the whole listing is
        // one helper call.
        auto* fd = b.call(openFn, {path, b.c32(65536), b.c32(0)});
        b.store(fd, fdSlot);
        b.cond(b.sge(fd, b.c32(0)), allocChunk, openCheck);
        b.at(openCheck);
        auto* code = fs.emitGetErrno(b);
        b.store(code, err);
        b.cond(b.eq(code, b.c32(4)), openLoop, fail);
        b.at(allocChunk);
        b.store(b.call(rt.mallocFn, {b.c64(8192)}), chunk);
        b.cond(b.eq(b.load(b.ptr, chunk), b.nullp()), allocFail, readLoop);
        b.at(allocFail);
        b.store(b.c32(12), err);
        b.br(fail);
        b.at(readLoop);
        auto* n = b.call(getdentsFn,
                         {b.load(b.i32, fdSlot), b.load(b.ptr, chunk),
                          b.c64(8192)});
        b.store(n, nSlot);
        auto* readEof = b.bb("read.eof");
        b.cond(b.slt(n, b.c64(0)), readCheck, readEof);
        b.at(readCheck);
        auto* readCode = fs.emitGetErrno(b);
        b.store(readCode, err);
        b.cond(b.eq(readCode, b.c32(4)), readLoop, fail);
        b.at(readEof);
        b.cond(b.eq(b.load(b.i64, nSlot), b.c64(0)), done, parseInit);
        b.at(parseInit);
        b.store(b.c64(0), offset);
        b.br(recordLoop);
        b.at(recordLoop);
        auto* remaining = b.sub(b.load(b.i64, nSlot), b.load(b.i64, offset));
        auto* remainingSlot = needed; // scratch, reused below
        b.store(remaining, remainingSlot);
        b.cond(b.sle(remaining, b.c64(0)), readLoop, recordHead);
        b.at(recordHead);
        // linux_dirent64: reclen u16 at 16, type byte at
        // 18, NUL-terminated name at 19. Every field is
        // bounds-checked before it is trusted; a malformed
        // record is read_dir_failed(0), never a guess.
        auto* headCheck = b.bb("record.head.check");
        b.cond(b.slt(b.load(b.i64, remainingSlot), b.c64(20)), malformed,
               headCheck);
        b.at(headCheck);
        auto* recBase = b.gep8(b.load(b.ptr, chunk), b.load(b.i64, offset));
        b.store(b.zext(b.load16at(recBase, 16), b.i64), reclen);
        auto* reclenBad = b.or_(
            b.slt(b.load(b.i64, reclen), b.c64(20)),
            b.sgt(b.load(b.i64, reclen), b.load(b.i64, remainingSlot)));
        b.cond(reclenBad, malformed, nameScanInit);
        b.at(nameScanInit);
        b.store(b.add(b.load(b.i64, offset), b.c64(19)), nameEnd);
        b.br(nameScan);
        b.at(nameScan);
        auto* scanLimit = b.add(b.load(b.i64, offset), b.load(b.i64, reclen));
        auto* scanByte = b.bb("name.scan.byte");
        b.cond(b.sge(b.load(b.i64, nameEnd), scanLimit), malformed, scanByte);
        b.at(scanByte);
        auto* byte = b.load8(b.load(b.ptr, chunk), b.load(b.i64, nameEnd));
        auto* scanAdvance = b.bb("name.scan.advance");
        b.cond(b.eq(byte, b.c8(0)), nameFound, scanAdvance);
        b.at(scanAdvance);
        b.store(b.add(b.load(b.i64, nameEnd), b.c64(1)), nameEnd);
        b.br(nameScan);
        b.at(nameFound);
        b.store(b.sub(b.load(b.i64, nameEnd),
                      b.add(b.load(b.i64, offset), b.c64(19))),
                nameLen);
        b.cond(b.eq(b.load(b.i64, nameLen), b.c64(0)), malformed, dotCheck);
        b.at(dotCheck);
        auto* nameBase = b.gep8(b.load(b.ptr, chunk),
                                b.add(b.load(b.i64, offset), b.c64(19)));
        auto* first = b.load8(nameBase, b.c64(0));
        auto* second = b.load8(nameBase, b.c64(1));
        auto* isDot = b.and_(
            b.eq(first, b.c8('.')),
            b.or_(b.eq(b.load(b.i64, nameLen), b.c64(1)),
                  b.and_(b.eq(b.load(b.i64, nameLen), b.c64(2)),
                         b.eq(second, b.c8('.')))));
        b.cond(isDot, skipRecord, appendRecord);
        b.at(skipRecord);
        b.store(b.add(b.load(b.i64, offset), b.load(b.i64, reclen)), offset);
        b.br(recordLoop);
        b.at(appendRecord);
        auto* recBase2 = b.gep8(b.load(b.ptr, chunk), b.load(b.i64, offset));
        auto* kind = b.zext(b.load8(recBase2, b.c64(18)), b.i32);
        emitHeader(b, header, kind, b.load(b.i64, nameLen));
        append(header, b.c64(5));
        append(b.gep8(b.load(b.ptr, chunk),
                      b.add(b.load(b.i64, offset), b.c64(19))),
               b.load(b.i64, nameLen));
        b.store(b.add(b.load(b.i64, offset), b.load(b.i64, reclen)), offset);
        b.br(recordLoop);
        b.at(malformed);
        b.store(b.c32(0), err);
        b.br(fail);
    } else {
        auto* findFirstFn = fs.declare("FindFirstFileW", rt.ptrTy,
                                       {rt.ptrTy, rt.ptrTy});
        auto* findNextFn = fs.declare("FindNextFileW", rt.i32Ty,
                                      {rt.ptrTy, rt.ptrTy});
        auto* convert = b.bb("convert");
        auto* patternBuild = b.bb("pattern.build");
        auto* patternAllocFail = b.bb("pattern.alloc.fail");
        auto* patternFill = b.bb("pattern.fill");
        auto* findFirst = b.bb("find.first");
        auto* findFail = b.bb("find.fail");
        auto* entryLoop = b.bb("entry.loop");
        auto* convertName = b.bb("name.convert");
        auto* allocTemp = b.bb("temp.alloc");
        auto* tempAllocFail = b.bb("temp.alloc.fail");
        auto* convertTemp = b.bb("temp.convert");
        auto* appendEntry = b.bb("entry.append");
        auto* nextEntry = b.bb("entry.next");
        auto* nextCheck = b.bb("entry.next.check");
        b.br(convert);
        b.at(convert);
        b.store(fs.emitWidePath(b, path, err), wide);
        b.cond(b.eq(b.load(b.i32, err), b.c32(0)), patternBuild, fail);
        b.at(patternBuild);
        auto* len = b.call(fs.wcslenFn, {b.load(b.ptr, wide)});
        b.store(len, patternLen);
        auto* bytes = b.mul(b.add(len, b.c64(3)), b.c64(2));
        b.store(b.call(rt.mallocFn, {bytes}), pattern);
        b.cond(b.eq(b.load(b.ptr, pattern), b.nullp()), patternAllocFail,
               patternFill);
        b.at(patternAllocFail);
        b.store(b.c32(12), err);
        b.br(fail);
        b.at(patternFill);
        b.call(rt.memcpyFn, {b.load(b.ptr, pattern), b.load(b.ptr, wide),
                             b.mul(b.load(b.i64, patternLen), b.c64(2))});
        b.store(b.load(b.i64, patternLen), patternIdx);
        auto* last = b.load16(b.load(b.ptr, wide),
                              b.sub(b.load(b.i64, patternLen), b.c64(1)));
        auto* hasSep = b.or_(b.eq(last, b.c16('\\')),
                             b.or_(b.eq(last, b.c16('/')),
                                   b.eq(last, b.c16(':'))));
        auto* addSep = b.bb("pattern.sep");
        auto* addStar = b.bb("pattern.star");
        b.cond(hasSep, addStar, addSep);
        b.at(addSep);
        b.store(b.c16('\\'),
                b.gep16(b.load(b.ptr, pattern), b.load(b.i64, patternIdx)));
        b.store(b.add(b.load(b.i64, patternIdx), b.c64(1)), patternIdx);
        b.br(addStar);
        b.at(addStar);
        b.store(b.c16('*'),
                b.gep16(b.load(b.ptr, pattern), b.load(b.i64, patternIdx)));
        b.store(b.add(b.load(b.i64, patternIdx), b.c64(1)), patternIdx);
        b.store(b.c16(0),
                b.gep16(b.load(b.ptr, pattern), b.load(b.i64, patternIdx)));
        b.br(findFirst);
        b.at(findFirst);
        // WIN32_FIND_DATAW is 592 bytes: attributes at 0,
        // cFileName (260 wide chars) at 44.
        auto* handle = b.call(findFirstFn,
                              {b.load(b.ptr, pattern), findData});
        b.store(handle, findHandle);
        auto* invalidHandle = b.builder.CreateIntToPtr(b.c64(-1), b.ptr);
        b.cond(b.eq(handle, invalidHandle), findFail, entryLoop);
        b.at(findFail);
        b.store(b.call(fs.getLastErrorFn, {}), winErrSlot);
        auto* notDir = b.bb("find.fail.notdir");
        auto* mapFail = b.bb("find.fail.map");
        b.cond(b.eq(b.load(b.i32, winErrSlot), b.c32(267)), notDir, mapFail);
        b.at(notDir);
        b.store(b.c32(20), err);
        b.br(fail);
        b.at(mapFail);
        b.store(fs.emitWin32PathCode(b, b.load(b.ptr, wide),
                                     b.load(b.i32, winErrSlot)),
                err);
        b.br(fail);
        b.at(entryLoop);
        b.store(b.gep8(findData, b.c64(44)), nameSlot);
        auto* first = b.load16(b.load(b.ptr, nameSlot), b.c64(0));
        auto* second = b.load16(b.load(b.ptr, nameSlot), b.c64(1));
        auto* third = b.load16(b.load(b.ptr, nameSlot), b.c64(2));
        auto* isDot = b.and_(
            b.eq(first, b.c16('.')),
            b.or_(b.eq(second, b.c16(0)),
                  b.and_(b.eq(second, b.c16('.')), b.eq(third, b.c16(0)))));
        b.cond(isDot, nextEntry, convertName);
        b.at(convertName);
        auto* utf8Len = b.call(fs.wideUtf8LenFn,
                               {b.load(b.ptr, nameSlot), b.c32(1)});
        b.store(utf8Len, nameLen);
        b.cond(b.slt(utf8Len, b.c64(0)), invalid, allocTemp);
        b.at(allocTemp);
        b.store(b.call(rt.mallocFn, {b.add(b.load(b.i64, nameLen), b.c64(1))}),
                temp);
        b.cond(b.eq(b.load(b.ptr, temp), b.nullp()), tempAllocFail,
               convertTemp);
        b.at(tempAllocFail);
        b.store(b.c32(12), err);
        b.br(fail);
        b.at(convertTemp);
        auto* written = b.call(
            fs.wideToMultiByteFn,
            {b.c32(65001), b.c32(0x80), b.load(b.ptr, nameSlot), b.c32(-1),
             b.load(b.ptr, temp),
             b.trunc(b.add(b.load(b.i64, nameLen), b.c64(1)), b.i32),
             b.nullp(), b.nullp()});
        b.cond(b.eq(written, b.c32(0)), invalid, appendEntry);
        b.at(appendEntry);
        auto* attrs = b.load32at(findData, 0);
        auto* isLink = b.ne(b.and_(attrs, b.c32(0x400)), b.c32(0));
        auto* isDir = b.ne(b.and_(attrs, b.c32(0x10)), b.c32(0));
        auto* kind = b.select(isLink, b.c32(10),
                              b.select(isDir, b.c32(4), b.c32(8)));
        emitHeader(b, header, kind, b.load(b.i64, nameLen));
        append(header, b.c64(5));
        append(b.load(b.ptr, temp), b.load(b.i64, nameLen));
        fs.emitFreeIf(b, b.load(b.ptr, temp));
        b.store(b.nullp(), temp);
        b.br(nextEntry);
        b.at(nextEntry);
        auto* rc = b.call(findNextFn, {b.load(b.ptr, findHandle), findData});
        b.cond(b.ne(rc, b.c32(0)), entryLoop, nextCheck);
        b.at(nextCheck);
        b.store(b.call(fs.getLastErrorFn, {}), winErrSlot);
        auto* nextFail = b.bb("entry.next.fail");
        b.cond(b.eq(b.load(b.i32, winErrSlot), b.c32(18)), done, nextFail);
        b.at(nextFail);
        b.store(b.call(fs.mapWin32Fn, {b.load(b.i32, winErrSlot)}), err);
        b.br(fail);
    }

    b.at(done);
    auto* total = b.load(b.i64, outLen);
    auto* totalSlot = needed;
    b.store(total, totalSlot);
    auto* copyBlock = b.bb("done.copy");
    auto* retBlock = b.bb("done.ret");
    auto* usable = b.and_(b.ne(buf, b.nullp()),
                          b.and_(b.sgt(cap, b.c64(0)),
                                 b.and_(b.ne(b.load(b.ptr, out), b.nullp()),
                                        b.sgt(total, b.c64(0)))));
    b.cond(usable, copyBlock, retBlock);
    b.at(copyBlock);
    auto* count = b.select(b.sle(b.load(b.i64, totalSlot), cap),
                           b.load(b.i64, totalSlot), cap);
    b.call(rt.memcpyFn, {buf, b.load(b.ptr, out), count});
    b.br(retBlock);
    b.at(retBlock);
    cleanup();
    b.ret(b.load(b.i64, totalSlot));

    b.at(fail);
    auto* code = b.load(b.i32, err);
    auto* codeSlot = winErrSlot;
    b.store(code, codeSlot);
    cleanup();
    fs.emitSetErrno(b, b.load(b.i32, codeSlot));
    b.ret(b.sub(b.c64(-1), b.sext32(b.load(b.i32, codeSlot))));

    b.at(invalid);
    cleanup();
    b.ret(b.c64(kInvalidUtf8));
}

} // namespace

void addFsDefinitions(RuntimeIr& rt) {
    Fs fs(rt);
    addInternal(fs);
    addOpen(fs);
    addReadWrite(fs, true);
    addReadWrite(fs, false);
    addClose(fs);
    addScalarPath(fs, ScalarOp::RemoveFile);
    addScalarPath(fs, ScalarOp::CreateDir);
    addScalarPath(fs, ScalarOp::RemoveDir);
    addRename(fs);
    addStat(fs, false);
    addStat(fs, true);
    addReadDir(fs);
}

} // namespace claw::native::runtime::detail
