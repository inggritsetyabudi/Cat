; Deliberate signed-overflow IR sealing the UBSan limit of the
; whole-program sanitizer gate (run_whole_program_sanitizer_tests.py).
; Test-only IR, not a Cat program (Cat arithmetic panics on overflow
; in every mode instead of producing poison). Run with one extra
; argument, argc is 2 and the nsw multiply overflows. LLVM 23 has
; no IR-level UBSan pass or sanitize_undefined attribute -- UBSan
; checks are inserted by the C frontend from source semantics -- so
; `-fsanitize=undefined` on this IR creates no __ubsan_handle check
; and the wrapped result prints. The gate pins that absence so the
; documented limit cannot silently turn into a claim.
target triple = "x86_64-unknown-linux-gnu"

@.str = private unnamed_addr constant [4 x i8] c"%d\0A\00"

define i32 @main(i32 %argc, ptr %argv) {
entry:
  %slot = alloca i32
  store volatile i32 %argc, ptr %slot
  %a = load volatile i32, ptr %slot
  %x = mul nsw i32 %a, 2147483647
  call i32 (ptr, ...) @printf(ptr @.str, i32 %x)
  ret i32 0
}

declare i32 @printf(ptr, ...)
