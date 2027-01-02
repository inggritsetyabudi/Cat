# Abstraction surface (permukaan abstraksi)

Status: author direction, 2027-01-01; **surface ratified for 0.4** by
the author on 2027-01-01 (decision record:
`docs/design/stdlib-surface-ratification-0.4.md`). This is a separate
spec file so the contract is not buried in longer documents. The
behavior stated here is the behavior the implementation is tested
against. Every ratified stdlib item carries
`@since(version = "0.4.0", edition = "0.4")`; the stdlib version is the
language version for 0.x. A project targeting edition `"0.3"`
that uses a ratified item gets `error[CAT0120]` tutoring it to raise
its edition; the stamp is the dating contract, not decoration. Canonical builtin spelling in docs and
examples is the lowercase `claw fmt` spelling (`usize`, `vec[uint8]`,
`result[...]`); `Str`/`String`/`Char` remain the taught names of the
text types.

## Principle

Bytes are the foundation of data representation, not a bolt-on feature.
`String`/`Str`, `File`, and the buffered reader/writer are abstractions
over that foundation: they exist so a programmer does not have to manage
bytes one by one for ordinary work. The byte layer stays available beside
the abstraction for work that really is binary or raw. Nothing here hides
a second, silent behavior behind a name: every method below states its
unit, its failure channel, and its side effect explicitly.

This is how the three slogans apply:

- **Fast** — runtime speed that rivals or exceeds Rust/C/C++, fast
  compilation without sacrificing what matters, and an efficient, small
  binary. Byte-exact storage (UTF-8 text, `vec[uint8]` binary data) is
  what makes the abstraction cheap; no abstraction below copies or scans
  more than its entry states.
- **Safe** — memory safety guaranteed by the compiler and by us as the
  makers. In particular a `String`/`Str` always holds valid UTF-8: no
  public operation can leave invalid UTF-8 inside one (see
  `as_mut_bytes` below).
- **Simple** — one best-practice way to do each thing, with syntax that
  is simple to understand. "One way" names the official, taught path;
  it does not forbid a type from having more than one method. Counting
  bytes by hand is exactly the difficulty the abstraction removes, so
  the taught path answers text questions in text terms and reserves
  byte terms for byte questions.

## Units, stated once

- `len()` on `Str`/`String` counts **UTF-8 bytes**, in O(1). It is the
  storage length, consistent with `capacity()`, `File.size()`, and
  `Metadata.size()`, which are also bytes.
- `text.chars_count()` counts **Unicode scalar values** (`Char`s), in
  O(n) time and O(1) extra space, with no allocation. It is the one
  official way to ask for a character count; there is no stdlib
  `chars_count(text)`/`char_count(text)` function twin. It is not a
  grapheme-cluster count:
  a flag or a letter plus combining mark is more than one scalar.
  `chars(text)` returns those scalars as an owned `Vec[Char]` when the
  caller needs them, at O(n) space.
- Binary I/O returns and accepts `vec[uint8]` / `span[uint8]` and never
  interprets the data as text. Text I/O decodes strict UTF-8 and fails
  by name instead of guessing; lossy decoding exists only where the
  name says `lossy`, and replaces each invalid byte with one U+FFFD.
- Write methods return the number of **bytes written**. For
  `write_text` that is the UTF-8 byte count of the text, not a scalar
  count. A successful write has written all of its input (partial
  writes are resumed internally; interruption by signal is retried,
  except `close`, which is never retried).

## Byte categories

| Category | Method | Role |
| --- | --- | --- |
| Binary I/O | `File.read_binary_to_end` | read bytes to end of file |
| Binary I/O | `stdin_read_binary_to_end` | read input bytes to end of input |
| Binary I/O | `write_binary` | write bytes, return byte count |
| Text I/O | `write_text` | write text, return UTF-8 byte count |
| Buffering | `BufferedReader.read_binary` | read up to a byte count through the buffer |
| Buffering | `BufferedWriter.write_binary` | write bytes through the buffer |
| Byte metadata | `File.size` | file size in bytes |
| Byte metadata | `Metadata.size` | metadata file size in bytes |
| String | `String.len` | length in UTF-8 bytes |
| String | `String.capacity` | allocated capacity in bytes |
| Byte access | `as_bytes` | borrow the byte representation |
| Raw access | `as_mut_bytes` | borrow bytes mutably (never on text) |
| C interoperability | `as_c_str` | C-compatible string representation |

## Builtin type methods

- `Str.len()` / `String.len()` — UTF-8 byte count, O(1). For a scalar
  count use the method below; the two questions have two names and
  neither silently answers the other.
- `Str.chars_count()` / `String.chars_count()` — number of Unicode
  scalar values, O(n) time, O(1) extra space, no allocation. Not
  graphemes: a combining mark and a ZWJ each count as their own
  scalar. This method is the one official character-count path.
- `Str.is_empty()` / `String.is_empty()` — whether the byte length is
  zero, which for text is also zero scalars.
- `String.capacity()` — bytes of allocation behind the string. It is a
  representation fact for capacity planning, not a length; programs
  must not depend on an exact value. `Vec.capacity()` is the same fact
  for a vector's element slots.
- `Str.starts_with` / `ends_with` / `contains` — text predicates over a
  `Str` pattern; they answer in text terms and expose no byte offset.
  `String` reaches them through `as_str()`.
- `Str.as_str()` — identity borrow, no copy. `String.as_str()` — borrow
  of the owned text, no copy, tied to the owner. `Str.to_string()` —
  owned copy. There is no `String.to_string()`; use `clone()` or
  `as_str().to_string()`, so a copy is always spelled.
- `as_bytes()` on `Str`/`String`/`Vec[UInt8]`/`Array[UInt8, N]`/
  `Span[UInt8]` — a `raw Bytes` borrow, usable only inside
  `raw`/`foreign c` confinement: it cannot be stored, returned, or
  scanned as ordinary data.
- `as_mut_bytes()` on `Vec[UInt8]`/`Array[UInt8, N]` — a `raw MutBytes`
  borrow under the same confinement. There is deliberately **no**
  `as_mut_bytes` on `Str`/`String`: mutable byte access could leave
  invalid UTF-8 inside a text value and break the invariant every
  other text operation relies on. Build new text with `StringBuilder`
  or decode bytes with `text_from_utf8` instead.
- `Str.as_c_str()` / `String.as_c_str()` — `Result[raw CStr, CStrError]`
  for `foreign c` calls: a borrowed NUL-terminated view, or an error
  when the text contains an interior NUL. It never copies and never
  silently truncates at an interior NUL.
- `text[a..b]` / `Str.get(range)` — a byte-range view over
  `Range[USize]`: endpoints are byte offsets in the same unit as
  `len()` (so `text[0..text.len()]` needs no cast) and must fall on
  scalar boundaries. Negative endpoints are unrepresentable. This is the
  explicit byte-addressed form; whole-text comparison is
  `starts_with`/`ends_with`/`contains`, and there are no
  byte-position methods on text.
- `Vec.clear()` / `Set.clear()` / `Map.clear()` / `Queue.clear()` —
  drop every live element/entry exactly once, in reverse insertion
  order (a Map pair drops key then value), keep the allocated
  capacity for reuse, and leave `len() == 0`. The empty state is
  published before element `Drop` code runs, so a drop observes the
  cleared container and nothing can drop twice. `ref mut` receiver:
  a live borrow (span, scan, `get`) blocks it like any mutation.
- `Vec.reserve(additional)` / `Set.reserve(additional)` /
  `Map.reserve(additional)` / `Queue.reserve(additional)` — additive:
  after the call, `additional` more elements/entries can be added
  without reallocating (on `Vec`, `capacity() >= len() + additional`;
  `Set`/`Map`/`Queue` capacity itself stays internal policy and is
  not queryable). Contents, length, and order are unchanged.
  Allocation failure aborts with the collection OOM diagnostic,
  exactly like `push`/`insert`; an unreasonable request (for example
  `USize` maximum) fails the same way, deterministically and
  immediately, with no hang and no wild allocation. This is a
  promise of room, not the bounded hint `StringBuilder.reserve`
  makes, so it never silently reserves less.
- `try_reserve(additional) -> Maybe[Unit]` on the same four
  receivers — the failure channel mirroring `try_push`: `Some(())`
  when the room is reserved, `None` when allocation failed or the
  request was unreasonable, with the container unchanged. The result
  is must-use like every `Maybe`.
- `shrink_to_fit()` on the same four receivers — release spare
  capacity; it may reallocate (contents, length, and order are
  unchanged) and promises no exact capacity afterwards. A failed
  shrink allocation keeps the old capacity and is never fatal.
- `Vec.truncate(n)` / `Queue.truncate(n)` — keep the front `n`
  elements, drop the tail exactly once in reverse order, keep
  capacity; `n >= len()` is a no-op. There is no `Map`/`Set`
  `truncate`: neither is an ordered tail to cut, so removal is
  `remove(ref key)` per entry or `clear()` for all of them.
- Builtin methods carry no `@since` stamp mechanism (the stdlib
  items above do; `chars_count` has none either), so the capacity
  family is dated by this ratified contract and its changelog:
  available from 0.4.0 / edition `"0.4"`.
- `scan byte over text` — iterates the UTF-8 bytes of a `Str` as
  `UInt8`. This is the explicit byte-level iteration; the abstraction
  for characters is `chars(text)` plus `scan` over the result, or
  `text.chars_count()` when only the count is needed. `scan` over a
  collection iterates its elements in their documented order.

## `std.string`

- `StringBuilder` — accumulates text in owned chunks; all appended
  text stays UTF-8 by construction.
- `StringBuilder.new()` — an empty builder.
- `StringBuilder.with_capacity(expected_bytes)` — an empty builder
  with chunk room reserved for about that many more appended bytes
  (`expected_bytes` is additional bytes, not a total);
  a hint, bounded per call, never a hang or out-of-memory abort.
- `StringBuilder.len()` — total appended UTF-8 bytes, like `Str.len()`,
  not a scalar count.
- `StringBuilder.is_empty()` — whether nothing (or only empty text)
  has been appended.
- `StringBuilder.reserve(expected_bytes)` — reserve chunk room for
  about that many more bytes; never changes the accumulated text.
- `StringBuilder.append_str(text)` — append a borrowed `Str`, copying
  it once into a chunk; empty text is a no-op.
- `StringBuilder.append_string(text)` — append an owned `String` by
  moving it in; a large string becomes a chunk with no copy.
- `StringBuilder.append_char(c)` — append one `Char` scalar.
- `StringBuilder.clear()` — drop the accumulated text, keeping the
  reserved chunk capacity for reuse.
- `StringBuilder.finish()` — consume the builder and join the chunks
  into one owned `String`; an empty builder finishes to `""`.
- There is no `append_show`: append a rendering with
  `builder.append_string(value.show())`, the one taught spelling
  (removed at ratification; f-string interpolation is the other
  rendering surface).
- `chars(text)` — the Unicode scalars of already-valid text as an
  owned `Vec[Char]` (not grapheme clusters). A `Str` is valid UTF-8
  by construction, so invalid bytes cannot arise from safe code; if
  one ever did, each invalid byte becomes one U+FFFD rather than
  being dropped silently.
- `text_from_utf8(data)` — strict decoding of bytes to text:
  `Some(String)` only for valid UTF-8; overlong forms, surrogates,
  values above U+10FFFF, and truncated sequences are `None`, never a
  `String` with a broken invariant.
- `text_from_utf8_lossy(data)` — decoding that replaces each invalid
  byte with one U+FFFD and drops nothing. The loss is in the name.

## `std.fs`

- `IoError` / `IoErrorKind` — the named failure channel for file and
  standard-stream I/O; its home is `std.fs`, and `std.io` returns it
  too (one error type, ratified). `IoError.code()` is the exact OS
  error code when one exists (`None` for `bad_path`/`invalid_utf8`,
  which no syscall produced; code 0 means zero progress or an
  impossible count with no OS error). `IoError.kind()` is its coarse
  kind: ENOENT is `not_found`, EPERM/EACCES `permission_denied`,
  EINTR `interrupted`, EEXIST `already_exists`, EINVAL and the
  non-syscall failures `invalid_input`, everything else `other` with
  the exact code still in `code()`. `bad_path` means an interior NUL
  in the path, nothing else. `seek_failed(code)` is reserved in the
  choice now so a future seek surface does not break exhaustive
  `pick`; no current operation produces it. Failures are values,
  never silent defaults.
- `File` — an owned file handle. Dropping it closes the descriptor
  exactly once (a drop-close failure is ignored); explicit `close()`
  is the reporting path and never double-closes.
- `File.create_truncate(path)` — create or truncate for writing.
- `File.open_append(path)` — open for appending, creating if absent.
- `File.open_read(path)` — open for reading.
- `File.write_binary(data)` — write all bytes at the current position;
  returns bytes written. The data is not interpreted as text.
- `File.write_text(text)` — write the text's UTF-8 bytes; returns the
  byte count written, not a scalar count.
- `File.read_binary_to_end()` — read from the current position to end of
  file as `vec[uint8]`, exactly as stored, with no text decoding.
- `File.read_text_to_end()` — read to end of file and decode strict UTF-8;
  invalid UTF-8 is an `IoError`, never replacement text.
- `File.size()` — size in bytes from one `fstat` on the descriptor,
  the same semantics as `Metadata.size()` (exact for a regular file;
  for a directory or device, whatever the OS reports); the read/write
  position is never touched.
- `File.close()` — consume the handle and close it, reporting failure.
- `remove_file(path)` — unlink one file.
- `exists(path)` / `is_file(path)` / `is_dir(path)` — one `stat` each;
  a missing path is `Ok(false)` (ENOENT and ENOTDIR alike), other OS
  failures are `IoError` with their code. These follow symlinks, as
  `stat` does. They are the taught convenience path; `metadata` is
  the one-snapshot form. Checking `exists` and then opening is a
  TOCTOU pattern: open and handle the failure instead.
- `create_dir(path)` / `remove_dir(path)` — create one directory
  (mode 0777 before umask; parents are not created) / remove one
  empty directory; neither recurses. `File.create_truncate` creates
  with mode 0644 before umask.
- `rename(from, to)` — rename one path with the OS semantics of
  `rename(2)` on the proven target, including replacing an existing
  destination file; a destination directory must be empty.
- `DirEntry` / `DirEntryKind` — one directory entry. `DirEntry.name()`
  borrows the entry name as text; `DirEntry.kind()` is the record's
  kind, so a symlink is reported as a symlink and never followed.
- `read_dir(path)` — list a directory: `.`/`..` skipped, OS order
  (unspecified, documented as such), strict UTF-8 names or
  `invalid_utf8`. The descriptor is closed on every path.
- `Metadata` — one `stat` snapshot. `Metadata.size()` is bytes;
  `Metadata.is_file()` / `Metadata.is_dir()` are its kind;
  `Metadata.modified_seconds()` and `Metadata.modified_nanoseconds()`
  are the modification time split into whole seconds and the
  nanosecond remainder, exact for pre-epoch times too.
- `metadata(path)` — take that snapshot; a missing path is
  `stat_failed(2)`, not a default value.

## `std.io`

- `stdout_write_binary(data)` / `stderr_write_binary(data)` — write all
  bytes to descriptor 1 / 2; return bytes written.
- `stdout_write_text(text)` / `stderr_write_text(text)` — write the
  text's UTF-8 bytes; return the byte count.
- `stdin_read_binary_to_end()` — read descriptor 0 to end of input as bytes,
  with no text decoding.
- `stdin_read_text_to_end()` — read to end of input and decode strict UTF-8.
- `BufferedReader` / `BufferedWriter` — an 8192-byte buffer over a
  standard stream. Dropping a writer flushes it; a drop-flush failure
  is ignored, explicit `flush()` reports.
- `stdin_reader()` / `stdout_writer()` / `stderr_writer()` — the
  buffered forms of descriptors 0 / 1 / 2.
- `BufferedReader.read_text_line()` — the next line as owned strict
  UTF-8 text without its terminator (`\n`, and a preceding `\r` is
  stripped), `None` at clean end of input; a final line without a
  terminator is returned as-is. Invalid UTF-8 is `invalid_utf8` and
  the offending line is consumed.
- `BufferedReader.read_binary(byte_count)` — exactly `byte_count`
  bytes through the buffer, fewer only at end of input. Bytes, not
  text. Its counted meaning is why the to-end forms carry `_to_end`.
- `BufferedWriter.write_binary(data)` — buffer bytes, flushing as
  needed; returns bytes accepted, which on success is all of them.
- `BufferedWriter.write_text(text)` — buffer the text's UTF-8 bytes;
  returns the byte count.
- `BufferedWriter.flush()` — write out everything buffered, reporting
  failure.

## `std.path`

Pure lexical operations: they read path text only, never touch the
filesystem, never normalize, and return owned `String` copies. The
separator is `/` on the proven target; a backslash is an ordinary byte.

- `is_absolute(path)` — whether the path starts with `/`. Lexical
  only; it says nothing about existence.
- `join(base, part)` — join lexically; an absolute `part` replaces
  `base`, an empty side yields the other unchanged, and `.`/`..`
  segments survive exactly as written.
- `parent(path)` — the lexical parent, or `None` when there is none
  to name (empty or root-only path).
- `file_name(path)` — the final naming segment, or `None` for empty,
  root-only, `.` alone, and any path ending in `..`.
- `extension(path)` — after the file name's last dot, without the dot;
  `None` when there is no such dot or it only leads the name.

## `std.process`

The operating system hands arguments and environment values over as
bytes with no UTF-8 promise, so each text form comes in a strict and a
lossy spelling and the caller picks. There is no silent third behavior.

- `ProcessError` — the named failure channel: `invalid_utf8`,
  `bad_name`, `unavailable`, `current_dir_failed(code)`.
- `args()` — every program argument including argv[0], strict UTF-8;
  one invalid argument fails the whole call.
- `args_lossy()` — the same, each invalid byte replaced by one
  U+FFFD. Lossy softens only UTF-8 decoding, never absence of data:
  no capture, or an argument that cannot be fetched, is
  `Fail(unavailable)`, exactly as in `args()`.
- `env_get(name)` — `Ok(None)` when unset, `Ok(Some(value))` when set
  (empty is `Some("")`), `invalid_utf8` for non-UTF-8 bytes,
  `bad_name` for an empty name or one containing `=` or NUL.
- `env_get_lossy(name)` — the same, with replacement text instead of
  the UTF-8 failure.
- `current_dir()` — the working directory as strict UTF-8 text; an OS
  failure is `current_dir_failed(code)` with the exact errno.
- `exit(code)` — terminate the process with that code via libc `exit`
  (the OS keeps the low 8 bits): it never returns and no Cat `Drop`
  cleanup runs. Its return type is `unit`, not `Never` — recorded
  debt, stated here because it is the one operation whose cleanup
  behavior differs, and it differs by name and by this contract, not
  silently.

## Ratified contracts and recorded bounds (0.4)

- **One `File` type, both directions.** Wrong-direction use fails at
  runtime (`read_failed`/`write_failed` with the OS code), not at
  compile time. Ratified knowingly; splitting the type later would be
  a large break. `File` methods take `ref` (the OS position is shared
  state behind the handle), while buffered/builder methods take
  `ref mut` (their buffer is Cat-owned state).
- **Decoding has one home.** `text_from_utf8`/`text_from_utf8_lossy`
  are the byte-to-text path; `String.from(Span[UInt8])` is closed
  forever, so there is no second spelling.
- **`Str`-only text search.** `String` reaches
  `starts_with`/`ends_with`/`contains`/`get` through `as_str()`.
  Delegating methods on `String` are a future additive `@since`
  candidate, not part of 0.4.
- **Collection capacity names.** `clear`/`reserve`/`try_reserve`/
  `shrink_to_fit` names and semantics are ratified for
  `Vec`/`Map`/`Set`/`Queue`, with `truncate` on the ordered
  `Vec`/`Queue` only — `clear` keeps capacity and drops each
  element once, `reserve(additional)` is additive (aborting on
  allocation failure like `push`/`insert`) with a
  `try_reserve(additional) -> Maybe[Unit]` failure channel
  mirroring `try_push`, `shrink_to_fit` may reallocate and promises
  no exact capacity, `truncate(n)` drops the tail once and is a
  no-op at or past `len()` — and implemented end to end (D5,
  2027-01-02; explicit contracts under Builtin type methods
  above). `has_capacity` and `capacity()` on `Map`/`Set`/`Queue`
  are removed from the planned surface permanently: the first is
  ambiguous, the second is internal hash-table policy.
  `capacity()` stays a representation fact on `String`/`Vec` only.
- **Paths are text.** Path arguments are `ref str`; non-UTF-8
  filenames are unreachable from safe Cat. That is a conscious
  Safe/Simple bound; a byte-path API can be additive later.
  `current_dir` is strict-only for the same reason: a lossy path
  could not be reopened. `std.path` semantics are Unix-shaped (`/`
  separator, backslash ordinary) on the proven target; Windows path
  semantics are a future edition decision, never a silent patch.
- **Stream tiers.** `print`/`println` are the taught output path;
  `stdout_write_text`/`stderr_write_text` are the unbuffered one-shot
  forms returning byte counts and failures; `BufferedWriter` is the
  buffered handle. Buffered types wrap only the standard streams,
  and multiple handles on one descriptor alias invisibly: ordering
  between them is the caller's flush discipline, stated, not hidden.
- **Exhaustive choices.** There is no non-exhaustive marker: adding a
  variant to a public choice is a breaking change (0.x: minor), which
  is why `seek_failed` is reserved in `IoError` now.
- **Builder symmetry gaps** (`StringBuilder` has no
  `chars_count()`/`as_str()`/`capacity()`/`Default`/`Show`; `Vec` has
  no `clone`) are recorded, additive later, and do not block 0.4.
