# i70 buffered `std.io`: `BufferedReader` / `BufferedWriter` (2026-12-31)

Lane on basis `b0219c30` (i69; main `c64d3662`, same tree).
`std.io` had only the unbuffered descriptor surface: reading
stdin meant reading to end of input, so an interactive
program could not answer before EOF, and every write was a
syscall. This slice implements the researched option A:
concrete buffered types over the standard descriptors,
written in Cat itself in `stdlib/std/io.cat` on the confined
foreign byte-buffer boundary. No syntax or ratified
semantics changed; public names are provisional until the
author ratifies the 0.4 stdlib surface, exactly as the other
stdlib names are.

## The surface

- `BufferedReader` / `BufferedWriter` are concrete,
  move-only `share shape`s with the descriptor and buffer in
  private fields: copying a handle is a use-of-moved error
  and `reader.fd` / `writer.fd` are rejected by name
  (`CAT0110`). Constructors are the whole entry surface:
  `stdin_reader()`, `stdout_writer()`, `stderr_writer()`.
  The descriptors are not owned: dropping a reader never
  closes stdin, dropping a writer flushes but never closes
  stdout/stderr.
- Buffer capacity is 8192 bytes on both sides. Syscall
  failures share the `std.fs` `IoError` contract: errno
  captured in the same `raw { }` block, EINTR retried,
  zero-progress or impossible counts code 0.
- `read_line() -> Result[Maybe[String], IoError]`: `None`
  is clean end of input (remembered; asking again is still
  `None`), an empty line is `Some("")`, a final line without
  a newline is `Some`, the `\n` terminator is not included,
  exactly one `\r` of a CRLF terminator is stripped, and a
  lone trailing `\r` with no `\n` is content. The assembled
  line is decoded strict UTF-8 after assembly, so a
  multibyte character split across the 8192-byte refill
  boundary is exact; overlong forms, surrogates, values
  above U+10FFFF and truncated sequences are
  `invalid_utf8`, and a line that fails validation is
  consumed, so the next call continues after its terminator.
- `read_bytes(count) -> Result[Vec[UInt8], IoError]` returns
  exactly `count` bytes, or fewer only at end of input; a
  zero count returns empty without a syscall. Leftover
  buffered bytes stay buffered, so `read_bytes` and
  `read_line` interleave in stream order.
- `write_text` / `write_bytes` return the accepted byte
  count. A write that would overflow the buffer flushes
  first; a single write of 8192 bytes or more flushes and
  then bypasses the buffer, written out in full; a buffer
  that lands exactly full by accumulation stays buffered
  until the next nonempty write, `flush()`, or drop. An
  empty write flushes nothing.
- `flush() -> Result[Unit, IoError]` writes every buffered
  byte now. Buffered stdout bytes order after any
  `print`/`println` issued while they sat in the buffer
  (the builtin flushes on every call) and in program order
  once flushed; the module comment states this where a user
  will read it. A failed flush drops the buffered bytes
  instead of keeping them for a resend, because a partial
  write may already have sent a prefix and a retry would
  duplicate it.
- Flush-on-drop through the builtin `Drop` contract:
  dropping a writer (scope exit, assign-over, container
  drop) writes its buffered bytes out and ignores a
  failure, which has nowhere to be reported; explicit
  `flush()` is the reporting path. Dropping a reader
  discards its buffered-but-unread bytes.

## Deferred, recorded not hidden

- Wrapping a `std.fs` `File` is deferred. `File`'s
  descriptor is private to `std.fs`, and one reader type
  spanning stdin and files would need a generic or choice
  surface, or a second duplicated pair of types; that form
  is the author's decision, not invented here.
- A read failure mid-line or mid-`read_bytes` returns the
  `IoError` and discards the partial accumulation already
  consumed for that call; bytes still in the buffer stay
  buffered. There is no caller-owned accumulation buffer to
  preserve it in, unlike Rust's `read_line(&mut String)`.
- One reader and one writer per descriptor at a time is the
  documented use: a second reader cannot see bytes the
  first has buffered, and two writers interleave at flush
  granularity.

## Evidence

- `revise_std_io_buffered_native.cat` exact in debug and
  release under controlled stdin/stdout/stderr: multi-line,
  empty line, CRLF, lone-CR content, final line without
  newline, immediate and repeated EOF, a 20000-byte line,
  2-byte and 4-byte UTF-8 split at the refill boundary,
  invalid UTF-8 consumed and recovered, invalid split at
  the boundary, truncated UTF-8 at EOF, binary and
  above-buffer `read_bytes` short only at EOF, line/bytes
  interleave and exact-boundary consumption, writer
  ordering against `println`, explicit and empty flush,
  interior NUL, empty write, stderr writer, drop flush,
  assign-over flush, auto-flush, bypass, exactly-full
  accumulation vs exactly-8192 bypass, and closed
  descriptors reporting `read_failed(9)` /
  `write_failed(9)` category `other` with drop-flush
  failure ignored. The idle form (no mode variable, stdin
  untouched) is pinned in the admitted sweep.
- Selected scenarios (invalid line, 4-byte split, large
  `read_bytes`, writer, writer-big, writer-exact, closed)
  exact under the whole-program ASan/UBSan/LSan merge in
  the direct native runner.
- EINTR fault injection: the buffered refill read and the
  flush write each survive two consecutive interruptions
  with the exact success output, debug and release
  (`native-eintr-fault`).
- Frontend negatives: copying a reader/writer is a
  use-of-moved error and the private descriptor field is
  rejected by name; the native fixture also lowers through
  the MIR gate with no definite findings.
- Ledger: one new G2 label `G2-STDLIB-IO-BUFFERED`
  `[diterima compiler]` (513 IDs, 105 accepted). Syntax
  appendix: no new entry or status (201 entries
  131N/6C/62R/2?); the bundled-stdlib entry's coverage
  extends to the buffered types.
