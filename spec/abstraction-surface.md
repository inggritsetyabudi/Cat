# Abstraction surface (permukaan abstraksi)

Status: author direction, 2027-01-01. This is a separate spec file so the
contract is not buried in longer documents. Public stdlib names remain
provisional until the 0.4 surface is ratified; the behavior stated here is
the behavior the current implementation is tested against.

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
| Binary I/O | `File.read_binary` | read bytes to end of file |
| Binary I/O | `stdin_read_binary` | read input bytes to end of input |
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
- `text[a..b]` / `Str.get(range)` — a byte-range view: endpoints are
  byte offsets and must fall on scalar boundaries. This is the
  explicit byte-addressed form; whole-text comparison is
  `starts_with`/`ends_with`/`contains`, and there are no
  byte-position methods on text.
- `scan byte over text` — iterates the UTF-8 bytes of a `Str` as
  `UInt8`. This is the explicit byte-level iteration; the abstraction
  for characters is `chars(text)` plus `scan` over the result, or
  `text.chars_count()` when only the count is needed. `scan` over a
  collection iterates its elements in their documented order.

## `std.string`

- `StringBuilder` — accumulates text in owned chunks; all appended
  text stays UTF-8 by construction.
- `StringBuilder.new()` — an empty builder.
- `StringBuilder.with_capacity(expected_length)` — an empty builder
  with chunk room reserved for about that many more appended bytes;
  a hint, bounded per call, never a hang or out-of-memory abort.
- `StringBuilder.len()` — total appended UTF-8 bytes, like `Str.len()`,
  not a scalar count.
- `StringBuilder.is_empty()` — whether nothing (or only empty text)
  has been appended.
- `StringBuilder.reserve(expected_length)` — reserve chunk room for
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
- `append_show(builder, value)` — append the `Show` rendering of a
  value, exactly `value.show()`.
- `chars(text)` — strict UTF-8 decoding to an owned `Vec[Char]` of
  Unicode scalars.
- `text_from_utf8(data)` — strict decoding of bytes to text:
  `Some(String)` only for valid UTF-8; overlong forms, surrogates,
  values above U+10FFFF, and truncated sequences are `None`, never a
  `String` with a broken invariant.
- `text_from_utf8_lossy(data)` — decoding that replaces each invalid
  byte with one U+FFFD and drops nothing. The loss is in the name.

## `std.fs`

- `IoError` / `IoErrorKind` — the named failure channel for file and
  standard-stream I/O. `IoError.code()` is the exact OS error code
  when one exists; `IoError.category()` is its coarse kind. Failures
  are values, never silent defaults.
- `File` — an owned file handle. Dropping it closes the descriptor
  exactly once (a drop-close failure is ignored); explicit `close()`
  is the reporting path and never double-closes.
- `File.create(path)` — create or truncate for writing.
- `File.append(path)` — open for appending, creating if absent.
- `File.open_read(path)` — open for reading.
- `File.write_binary(data)` — write all bytes at the current position;
  returns bytes written. The data is not interpreted as text.
- `File.write_text(text)` — write the text's UTF-8 bytes; returns the
  byte count written, not a scalar count.
- `File.read_binary()` — read from the current position to end of
  file as `vec[uint8]`, exactly as stored, with no text decoding.
- `File.read_text()` — read to end of file and decode strict UTF-8;
  invalid UTF-8 is an `IoError`, never replacement text.
- `File.size()` — size in bytes from one `stat`; the read/write
  position is preserved.
- `File.close()` — consume the handle and close it, reporting failure.
- `remove_file(path)` — unlink one file.
- `exists(path)` / `is_file(path)` / `is_dir(path)` — one `stat` each;
  a missing path is `Ok(false)`, other OS failures are `IoError` with
  their code. These follow symlinks, as `stat` does.
- `create_dir(path)` / `remove_dir(path)` — create one directory /
  remove one empty directory; neither recurses.
- `rename(from, to)` — rename one path, with the OS semantics of
  `rename(2)` on the proven target.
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
- `stdin_read_binary()` — read descriptor 0 to end of input as bytes,
  with no text decoding.
- `stdin_read_text()` — read to end of input and decode strict UTF-8.
- `BufferedReader` / `BufferedWriter` — an 8192-byte buffer over a
  standard stream. Dropping a writer flushes it; a drop-flush failure
  is ignored, explicit `flush()` reports.
- `stdin_reader()` / `stdout_writer()` / `stderr_writer()` — the
  buffered forms of descriptors 0 / 1 / 2.
- `BufferedReader.read_line()` — the next line as owned text without
  its terminator, `None` at end of input; invalid UTF-8 is an error.
- `BufferedReader.read_binary(count)` — up to `count` bytes through
  the buffer; fewer only at end of input. Bytes, not text.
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
  U+FFFD; no failure channel, so prefer `args()` when absence of
  capture must be distinguished.
- `env_get(name)` — `Ok(None)` when unset, `Ok(Some(value))` when set
  (empty is `Some("")`), `invalid_utf8` for non-UTF-8 bytes,
  `bad_name` for an empty name or one containing `=` or NUL.
- `env_get_lossy(name)` — the same, with replacement text instead of
  the UTF-8 failure.
- `current_dir()` — the working directory as strict UTF-8 text; an OS
  failure is `current_dir_failed(code)` with the exact errno.
- `exit(code)` — terminate the process with that code via libc `exit`:
  it never returns and no Cat `Drop` cleanup runs. That is stated
  here because it is the one operation whose cleanup behavior differs,
  and it differs by name and by this contract, not silently.
