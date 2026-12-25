; Deliberate heap-buffer-overflow for the whole-program sanitizer
; gate (run_whole_program_sanitizer_tests.py). Test-only IR, not a
; Cat program: malloc(argc) is 1 byte with no extra arguments, the
; store/load at offset argc+7 is 7 bytes past it, and the pointer
; escapes through printf so neither the whole-program O2 transform
; nor the sanitizer relink can elide the accesses. The combined
; sanitizer module must report this under ASan; the historical
; separate-module relink (no sanitize_address attribute anywhere)
; must not, which is the negative control pinning why the attribute
; on the merged module is load-bearing.
target triple = "x86_64-unknown-linux-gnu"

@.str = private unnamed_addr constant [7 x i8] c"%p %d\0A\00"

define i32 @main(i32 %argc, ptr %argv) {
entry:
  %n = sext i32 %argc to i64
  %p = call ptr @malloc(i64 %n)
  %idx = add i64 %n, 7
  %q = getelementptr i8, ptr %p, i64 %idx
  store i8 65, ptr %q
  call i32 (ptr, ...) @printf(ptr @.str, ptr %p, i32 0)
  %v = load i8, ptr %q
  %r = zext i8 %v to i32
  call i32 (ptr, ...) @printf(ptr @.str, ptr %p, i32 %r)
  call void @free(ptr %p)
  ret i32 0
}

declare ptr @malloc(i64)
declare void @free(ptr)
declare i32 @printf(ptr, ...)
