# Text length: `len()` is bytes, `chars_count()` is characters

Author correction (2027-01-01), superseding the human-length
reading of the same day's byte-surface slice: bytes are not
deleted. `String`/`Str` are the abstraction that keeps users
from managing bytes one by one; UTF-8 bytes remain the
internal storage, which is what makes the fast paths fast
(Rust is the reference here, not a template to copy). Not
everything changes just because bytes exist underneath —
but no behaviour is silent either, so both length questions
are explicit:

- `Str.len()` / `String.len()` return the UTF-8 **byte**
  count, read from the header in O(1), exactly as before
  (the same contract as Rust's `String::len`).
- New builtin `Str.chars_count()` / `String.chars_count()`
  return the number of Unicode scalar values — not
  grapheme clusters, so a combining mark and a ZWJ each
  count as their own scalar. Lowering calls the runtime
  helper `claw.runtime.str.scalar_len`, which counts the
  non-continuation UTF-8 bytes (valid UTF-8 is guaranteed
  by construction; no allocation, no validation; empty
  text counts 0). Exact in debug and release, including
  empty, multibyte, emoji, combining-mark, ZWJ and
  interior-NUL text and `ref Str`/`ref String` parameters
  (`revise_str_chars_count_native.cat`).
- One way: the stdlib `char_count(text)` and
  `chars_count(text)` functions are removed;
  `.chars_count()` is the only character-count question
  (`chars(text)` stays the allocating decode to
  `Vec[Char]`). Importing either former function now gets
  the shared-surface diagnostic, pinned by frontend
  fixtures.
- Unchanged from the byte-surface basis, now stated
  explicitly in the active docs: `String.capacity()` (the
  byte-allocation size, not deprecated), `StringBuilder.len()`
  (appended UTF-8 bytes), and the `write_text`/`write_binary`
  returns (accepted byte count, `text.len()`/`data.len()` on
  success). No `byte_len` surface exists; `len()` already
  is the byte count.

Judged against Fast, Safe, Simple together: Fast — `len()`
stays O(1) and the scalar count is one tight byte scan with
no allocation; Safe — memory safety stays compiler-guaranteed,
the counter only reads the validated UTF-8 the type already
promises; Simple — one way per question, and the name says
which question it answers.

Ledger: `G2-TEXT-CHARS-COUNT` added `[diterima compiler]`
(521 IDs, 113 accepted); syntax appendix basis raised to
main `2b6f4cc9` plus this union, entries unchanged at 203
(132N/7C/62R/2?).
