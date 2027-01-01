# Abstraction surface: bytes as foundation, binary by name

Author direction (2027-01-01), refined the same day: bytes are the
foundation of data representation, not a bolt-on feature and not
something to delete. `String`/`Str`, `File`, and the buffered
reader/writer are abstractions over that foundation so ordinary work
does not manage bytes one by one; the byte layer stays available beside
the abstraction for binary and raw work. The contract is the separate
spec [`spec/abstraction-surface.md`](../../spec/abstraction-surface.md):
every public method states its unit, failure channel, and side effect
explicitly, with no second silent behavior behind a name. "One way"
names the official best-practice path; a type may still have more than
one method.

- `File.read_chunk` (caller pre-sizes a placeholder buffer) is
  internal to `std.fs`; `read_binary`/`read_text` are the public reads.
- Public binary operations renamed from `*_bytes` to `*_binary`
  (`File`, `BufferedReader`/`BufferedWriter`, stdin/stdout/stderr):
  binary data is named as binary and is never interpreted as text.
- `decode_utf8`/`decode_utf8_lossy` renamed
  `text_from_utf8`/`text_from_utf8_lossy`: the result is text, strict
  by default and lossy only where the name says so.
- `StringBuilder` capacity hints renamed `extra_bytes` to
  `expected_length`.
- `Str`/`String.len()` stays the UTF-8 byte count (O(1), consistent
  with `capacity()` and `File.size()`); the scalar question is
  the builtin method `text.chars_count()` (O(n), no allocation,
  Unicode scalars, not graphemes); there is no stdlib
  `chars_count(text)` function twin. Byte and character counts are
  separate names answering separate questions.
- No `as_mut_bytes` on text: mutable byte access could leave invalid
  UTF-8 inside a `String`/`Str`. It stays on `Vec[UInt8]`/
  `Array[UInt8, N]` under `raw` confinement.
- A docs guard (`check_abstraction_surface.py`) requires every public
  stdlib item to be documented in the spec, so a new method cannot
  land undocumented.
