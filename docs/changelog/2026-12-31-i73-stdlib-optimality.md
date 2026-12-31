# 2026-12-31 — i73 stdlib optimality audit and fixes

Validation pass over the five bundled stdlib modules
(`std.string`, `std.fs`, `std.io`, `std.path`,
`std.process`; 2,303 lines before, 2,195 after) for
duplication, allocation, complexity and API shape. No
public name or semantics changed; the surface stays
provisional until the author ratifies the 0.4 stdlib.

## Fixes

- **`std.fs` `File.read_text` was quadratic.** It appended
  one scalar at a time to a growing `String`
  (`out = f"{out}{c}"`), recopying the whole text per
  scalar, through a fourth private copy of the UTF-8
  decoder. It now decodes the assembled bytes through the
  one shared `std.string` `decode_utf8` (StringBuilder
  backed, linear). Measured release, 20 reads of a
  200,000-byte file: 10.95 s before, 0.126 s after.
- **UTF-8 lead-byte classification existed three times**
  in `std.string` (`chars`, `decode_utf8`,
  `decode_utf8_lossy`), each spelling the overlong /
  surrogate / above-U+10FFFF ranges separately. One
  private `classify_lead` now serves all three decoders;
  edge-case output (invalid bytes, surrogates, truncated
  sequences, replacement counts) is byte-identical to the
  pre-change build on the audit probe.
- **`std.path` copied slices through a per-byte vector
  plus a full UTF-8 decode**, and `segment_is_dot` /
  `segment_is_dot_dot` scanned the whole path to inspect
  one or two bytes. Slices are now one byte-range view
  plus one copy, and the dot checks compare the bounded
  view. Measured release, 60,000
  parent/file_name/extension calls: 57 ms before, 5 ms
  after. The view index surface is `int32`, so paths over
  2 GiB stay outside the proven range, as with the
  `std.fs` write-resume cast.
- **`StringBuilder.finish` copied even the common case.**
  A single coalesced chunk now moves out through `pop`
  with no copy; the odd element of a join level and the
  final result move through `replace`/`pop` instead of
  cloning. The multi-chunk first level still clones,
  because partial moves of a shape field are not
  supported yet.
- **`StringBuilder.append_char` allocated twice per
  coalesced Char** (a one-Char `String`, then the merge).
  It now merges directly into the last chunk; this is the
  hot path of `decode_utf8`, whose builders also reserve
  chunk room up front. Measured release, strict+lossy
  decode of 20 x 200,000 bytes: 332 ms before, 212 ms
  after.
- **`std.process` spelled the copy-out buffer sizing
  three times** (argument, environment, current
  directory). One private `resize_to_reported` helper
  carries the grow/shrink/re-fetch rule.

## Recorded, not changed here

- The partial-write resume loop exists four times
  (`std.fs` `write_bytes`/`write_text`, `std.io`
  `write_all_bytes`/`write_all_text`) and the
  EINTR-retry/errno-capture pattern repeats at 21 raw
  sites. Deduplicating across `std.fs`/`std.io` needs a
  shared internal surface (or moving `IoError` out of
  `std.fs`), which is a surface decision for the author,
  not an audit fix.
- Per-byte `Vec.push` loops remain where the language has
  no bulk surface yet: `read_bytes` chunk assembly,
  buffered reader/writer copies, placeholder sizing in
  `reserve`/`clear`/buffer allocation (`Vec`
  clear/reserve/truncate are staged by name in the
  compiler). These are linear with a per-byte constant,
  not quadratic.
- API shape notes for the 0.4 ratification: `IoError`
  lives in `std.fs` but is the `std.io` error too;
  `decode_utf8`/`decode_utf8_lossy` are public in
  `std.string`; `exists`/`is_file`/`is_dir` are three
  separate `stat` calls with no combined metadata form;
  `BufferedReader`/`BufferedWriter` wrap only
  stdin/stdout/stderr, not `File`; casing style differs
  between modules (`StringBuilder`/`Vec[String]` in
  `std.string`, lowercase builtins elsewhere).
- Open PRs at audit time: #182 (i72, this slice's base)
  and #175 (Koda, `StringBuilder.reserve` huge panic).
  #175 predates the i68 bounded-reserve decision and
  conflicts with it semantically (panic above a 2^24-slot
  cap versus the merged 65,536-slot bounded hint that
  returns normally); it should be closed or rebased to
  the merged semantics, the author's decision.

## Gate

Build (clang 18.1.3 + LLVM SDK 23.1.3) rc 0, 0 warnings;
`run_all_tests.sh` rc 0, frontend 2197 counted cases;
ctest 22/22 (21 in the full run plus
`native-object-api` rerun after building its test
binary, which the first run had not built). Benchmarks
above are release builds on this machine against the
pre-change stdlib tree, same compiler binary.
