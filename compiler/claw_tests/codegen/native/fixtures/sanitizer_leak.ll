; Deliberate leak for the whole-program sanitizer gate
; (run_whole_program_sanitizer_tests.py). Test-only IR, not a Cat
; program: the allocation escapes through printf (so it cannot be
; elided), then the only pointer to it is overwritten, so LSan must
; report a direct leak at exit.
target triple = "x86_64-unknown-linux-gnu"

@.str = private unnamed_addr constant [4 x i8] c"%p\0A\00"

define i32 @main(i32 %argc, ptr %argv) {
entry:
  %slot = alloca ptr
  %n = sext i32 %argc to i64
  %size = add i64 %n, 16
  %p = call ptr @malloc(i64 %size)
  store ptr %p, ptr %slot
  call i32 (ptr, ...) @printf(ptr @.str, ptr %p)
  store ptr null, ptr %slot
  ret i32 0
}

declare ptr @malloc(i64)
declare i32 @printf(ptr, ...)
