#pragma once

// Provisioned compiler stack.
//
// The parser bounds source nesting (256) and binary/postfix
// chains (512), so the AST depth every later recursive pass
// walks is bounded -- but the bound is far past what the
// default 8 MB main-thread stack holds in a Debug (-O0)
// build, where each recursion level of the semantic,
// ownership, and MIR walkers carries kilobytes of locals
// even after the per-node-kind frame splits. A legal
// 128-deep unary chain segfaulted `claw check` in the
// no-LLVM Debug build while the Release build accepted it:
// acceptance must not depend on the compiler's own build
// mode. The driver (and the fuzz harness, which drives the
// same stages) therefore runs the pipeline on a thread with
// a stack sized for the guarded depth, the way rustc
// provisions its main thread. This is not a substitute for
// the depth guards: the guards are what make the required
// size finite and the rejection a named diagnostic; the
// provisioned stack is what makes every program inside the
// guards check identically in every build mode. 512 MiB is
// virtual reservation only -- pages commit as the recursion
// actually descends -- and holds the worst guarded depth
// (combined nesting plus chains, ~1.3k levels) at the
// largest measured -O0/ASan per-level frame with an order
// of magnitude to spare.

#include <cstddef>
#include <exception>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__unix__) || defined(__APPLE__)
#include <pthread.h>
#endif

namespace claw::frontend {

inline constexpr std::size_t kCompilerStackBytes =
    std::size_t{512} * 1024 * 1024;

namespace compiler_stack_detail {

inline bool& onProvisionedStack() {
    thread_local bool value = false;
    return value;
}

template <typename Fn>
struct StackTask {
    Fn fn;
    int result = 1;
    std::exception_ptr error;
};

template <typename Fn>
void runStackTask(StackTask<Fn>& task) {
    onProvisionedStack() = true;
    try {
        task.result = task.fn();
    } catch (...) {
        task.error = std::current_exception();
    }
}

} // namespace compiler_stack_detail

// Runs `fn` (returning an exit code) on a thread with
// kCompilerStackBytes of stack, propagating its return
// value and any exception. Already on the provisioned
// stack, or if the thread cannot be created, runs inline:
// the depth guards still bound the work, only the headroom
// is the host stack's.
template <typename Fn>
int runWithCompilerStack(Fn&& fn) {
    using namespace compiler_stack_detail;
    if (onProvisionedStack()) {
        return fn();
    }
    StackTask<std::decay_t<Fn>> task{std::forward<Fn>(fn), 1, nullptr};
#if defined(_WIN32)
    const auto threadMain = [](void* raw) -> DWORD {
        runStackTask(*static_cast<StackTask<std::decay_t<Fn>>*>(raw));
        return 0;
    };
    HANDLE thread = CreateThread(
        nullptr, kCompilerStackBytes, threadMain, &task,
        STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (thread == nullptr) {
        return task.fn();
    }
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
#elif defined(__unix__) || defined(__APPLE__)
    const auto threadMain = [](void* raw) -> void* {
        runStackTask(*static_cast<StackTask<std::decay_t<Fn>>*>(raw));
        return nullptr;
    };
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        return task.fn();
    }
    pthread_attr_setstacksize(&attr, kCompilerStackBytes);
    pthread_t thread;
    const int created = pthread_create(&thread, &attr, threadMain, &task);
    pthread_attr_destroy(&attr);
    if (created != 0) {
        return task.fn();
    }
    pthread_join(thread, nullptr);
#else
    return task.fn();
#endif
    if (task.error) {
        std::rethrow_exception(task.error);
    }
    return task.result;
}

} // namespace claw::frontend
