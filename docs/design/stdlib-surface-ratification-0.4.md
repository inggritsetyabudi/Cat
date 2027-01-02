# Stdlib surface ratification for 0.4 — decision document

Status: **ratified by the author 2027-01-01** ("oke aku setuju dengan
rekomendednya" — the recommendations below are the decisions), prepared
2027-01-01 on main `69cff54b` and implemented in the same slice:
`append_show` removed (75 public items remain), D14 `fstat` +
reserved `seek_failed`, D15 `args_lossy` Result, D16 renames,
`Range[USize]` byte-range views (D3), `@since(version = "0.4.0",
edition = "0.4")` stamped on all 75 items (D12), canonical lowercase
fmt spelling, and `has_capacity` / `Map`/`Set`/`Queue` `capacity()`
removed from the planned surface permanently. D5 collection-method
names/semantics are ratified and implemented end to end
(2027-01-02: `clear`/`reserve`/`try_reserve`/`shrink_to_fit` on
`Vec`/`Map`/`Set`/`Queue`, `truncate` on `Vec`/`Queue` only,
`try_reserve(additional) -> Maybe[Unit]` mirroring `try_push`;
explicit contract in the spec, changelog
`2027-01-02-collection-capacity`); D4/D13 remain recorded future
additive candidates, not implemented. The text below is the audit and
recommendation record as presented for the decision. The behavior contract being ratified
is [`spec/abstraction-surface.md`](../../spec/abstraction-surface.md);
this document only records which names are ready to lock, which should
change first, and which need an author decision.

Scope audited: all 76 public (`share`) stdlib items —
`std.fs` 33, `std.io` 16, `std.process` 7, `std.string` 15,
`std.path` 5 — plus the 27 choice variants and the builtin compiler
methods (`len`/`chars_count`/`capacity`, text predicates and
conversions, `as_bytes`/`as_mut_bytes`/`as_c_str`, byte-range `get`,
collection `len`/`is_empty`/`capacity`, the staged collection methods,
and the `checked_`/`wrapping_`/`saturating_` families).

## Cost frame (applies to every group)

- **Now, before 0.4.0:** public names are explicitly provisional.
  Renaming or removing one breaks only alpha/provisional users, needs
  no deprecation cycle and no alias twin. This is the cheapest window
  that will ever exist; measured repo call sites per name are in the
  single digits to teens.
- **After 0.4.0:** a rename costs one deprecation release
  (`@deprecated`, warning `CAT0118`) plus removal in the next breaking
  release (0.x: minor), and during the transition there are two ways
  to do one thing, against Simple. A permanent alias is worse.
- **Additive is always cheap:** a new method after 0.4 needs only
  `@since`. Only existing names/semantics must be decided now.
- No stdlib item carries `@since` yet. Ratification should stamp
  `@since(version = "0.4.0", edition = "0.4")` on the ratified set so
  API dating and `claw doc` are truthful from the first release.
- The manifest already says `version = "0.4.0"`, `edition = "0.4"`.
  Ratifying the surface ratifies that version number with it; if the
  author wants the stdlib versioned independently of the language,
  that is decision D12 below.

## Group 1 — ready to ratify as-is

These already satisfy Fast/Safe/Simple with explicit units, failure
channels, and side effects in the spec:

- **Text length pair:** `len()` UTF-8 bytes O(1) +
  `chars_count()` Unicode scalars O(n), no allocation, no function
  twin. Two questions, two names.
- **Byte foundation:** `read_binary`/`write_binary` family,
  `write_text` returning UTF-8 byte count, `File.size()`/
  `Metadata.size()` bytes, `as_bytes` raw-confined, **no
  `as_mut_bytes` on text** (UTF-8 invariant), `as_c_str` must-use
  `Result` with named interior-NUL failure.
- **`std.path` all five** (`is_absolute`, `join`, `parent`,
  `file_name`, `extension`): pure lexical, no filesystem, no
  normalization, owned results, edge semantics stated. Caveat D9.
- **`std.string` builder core:** `StringBuilder`, `new`, `len`,
  `is_empty`, `append_str`/`append_string`/`append_char` (name shows
  borrowed-copy vs owned-move vs scalar), `clear`, `finish`,
  `chars`, `text_from_utf8_lossy` (loss in the name).
- **`std.fs` core:** `File` close-on-drop, `create`/`append`,
  `read_binary`/`read_text`, `close`, `remove_file`, `create_dir`/
  `remove_dir`, `rename`, `read_dir`, `DirEntry`/`DirEntryKind`,
  `metadata`/`Metadata` accessors, `IoError.code()`/`category()`.
- **`std.io` buffered pair:** `BufferedReader`/`BufferedWriter`,
  `read_line`, `read_binary(count)`, `write_binary`/`write_text`,
  `flush`, flush-on-drop.
- **`std.process` strict/lossy pairs:** `args`/`args_lossy`,
  `env_get`/`env_get_lossy`, `current_dir`, `exit` (no-Drop stated).
- **Builtin methods:** `is_empty`/`len` uniform across receivers,
  `starts_with`/`ends_with`/`contains` on `Str` with no byte offset,
  `as_str`/`to_string`/`clone` conversion spelling, `capacity()` as
  a documented representation fact, and the 198
  `checked_`/`wrapping_`/`saturating_` integer methods (ratified
  2026-12-19; `wrapping_div` by zero still panics — recorded, must
  stay documented).

## Group 2 — fix before ratifying (cheap now, expensive later)

Prepared in this slice where the fix is not a material name decision:

1. **`expected_length` → `expected_bytes`** on
   `StringBuilder.with_capacity`/`reserve`: the unit is additional
   bytes and the name now says so. Calls are positional-only, so a
   parameter rename is non-breaking at any time. *(done in slice)*
2. **`///` documentation on all 76 items.** Before this slice the
   modules had zero `///` comments, so `claw doc` on any stdlib
   module reported no documented items and `claw doc stdlib/` showed
   only the gate intros. Ratifying a surface `claw doc` cannot show
   would repeat the silent-`claw doc` failure. *(done in slice)*
3. **Spec wording:** `chars(text)` was called "strict" while the
   implementation replaces impossible invalid bytes with U+FFFD;
   spec now states the real contract. *(done in slice)*
4. **Canonical casing:** `std.string` signatures use PascalCase
   builtins (`USize`, `Bool`, `Vec[Char]`), the other modules use
   lowercase (`usize`, `bool`, `vec[uint8]`), and the spec mixes
   both. Builtins are case-free and `claw fmt` normalizes to
   lowercase, so this is not an API rename — but ratification must
   name one taught spelling for docs/examples. Recommendation:
   lowercase fmt spelling is canonical; align `std.string`
   signatures and the spec in the ratification slice.
5. **`has_capacity(n)`** (staged, never callable): the name is
   ambiguous (`capacity() >= n` vs room for `n` more) and both
   readings are already spelled with `len()`/`capacity()`.
   Recommendation: remove from the planned surface permanently,
   together with staged `capacity()` on `Map`/`Set`/`Queue` (hash
   table capacity is internal; the tutor already says capacity
   policy is not part of the surface). Removing a staged
   registration is non-breaking at any time, but doing it at
   ratification stops the names reading as promises.

## Group 3 — author decisions, one at a time

Each with a recommendation; none is implemented unilaterally.

- **D1 `append_show(builder, value)`** — free function only because
  methods cannot declare type parameters yet; identical effect to
  `builder.append_string(value.show())`, and f-strings are a third
  way. *Recommend: remove before ratification* (9 repo call sites),
  or ratify knowingly as official convenience that a future generic
  method will deprecate.
- **D2 `text_from_utf8` vs staged `String.from`.** Ratifying
  `text_from_utf8` closes `String.from(Span[UInt8])` forever (good
  for one-way). *Recommend: ratify the name and write that closure
  down*, unless the author wants constructor-style
  `String.from_utf8`/`from_utf8_lossy` for all decoding.
- **D3 `Str.get(Range[Int32])` / `text[a..b]` endpoints are
  `Int32`** while `len()` is `USize`: text over 2 GiB cannot be
  sliced, and `std.path` inherits the bound. Widening after 0.4 is
  a breaking signature change. *Recommend: decide now; widen to
  `Int64`/`USize` before 0.4 unless `Int32` has a reason beyond
  history.*
- **D4 `String` has no `starts_with`/`ends_with`/`contains`/`get`**
  (must go through `as_str()`), while size methods are direct.
  Adding delegations later is additive and non-breaking.
  *Recommend: ratify `Str`-only now, record `String` delegation as
  a future `@since` candidate.*
- **D5 Staged collection methods** `clear`/`reserve`/
  `shrink_to_fit` on `Vec`/`Map`/`Set`/`Queue` (plus `truncate`):
  `StringBuilder.clear/reserve` are live while `vec.clear/reserve`
  are rejected by name, and the stdlib itself spells builder
  reserve with push/pop placeholders for lack of `Vec.reserve`.
  *Recommend: ratify names+semantics now* (`clear` keeps capacity
  and drops each element once; `reserve(additional)` additive with
  a `try_reserve` failure channel mirroring `try_push`;
  `shrink_to_fit` may reallocate, exact capacity not promised),
  implement before or after 0.4 — or explicitly defer, since
  adding them later is non-breaking. What ratification must not do
  is leave their status unstated.
- **D6 `IoError` lives in `std.fs`** but `std.io` returns it, so
  stream-only users import from `std.fs`. Moving it (e.g. to a
  shared home) is an import-path break, free now, deprecation
  later. *Recommend: decide the home now; keeping `std.fs` is
  defensible (one error type, stated in the spec), moving is
  cleaner only if a real `std.io`-only audience is expected.*
- **D7 `File.open_read` vs `create`/`append` asymmetry**, and
  `create` truncates. *Recommend: keep* — the names state the
  mode, and `open` alone would hide which mode; record that
  `create` is create-or-truncate in the ratified contract (already
  in spec/`///`). Alternative `File.open` + mode argument is a
  second way to spell three operations.
- **D8 `exists`/`is_file`/`is_dir`** are three separate `stat`
  calls beside one-`stat` `metadata`. *Recommend: keep as the
  taught convenience path* (missing is `Ok(false)`, stated), with
  `metadata` as the one-snapshot form; removing them later would
  be breaking, keeping them costs one documented overlap.
- **D9 `std.path` semantics are Unix-only** (`/` separator,
  backslash ordinary, `is_absolute` = leading `/`). Windows
  semantics will force a breaking change in a future edition.
  *Recommend: ratify names now with the proven-target caveat
  already in the spec; Windows path semantics are a future edition
  decision, never a silent patch.*
- **D10 Free-function stream I/O** (`stdout_write_text`,
  `stdin_read_binary`, `stdin_reader()`…) vs handle objects.
  The buffered pair already provides handles; the free functions
  are the unbuffered one-shot path. *Recommend: ratify both
  layers as named* (unbuffered free functions, buffered handles),
  since merging them would invent a handle type whose buffering
  behavior is the silent kind this surface forbids.
- **D11 `Metadata.modified_seconds`/`modified_nanoseconds`**
  split vs a future instant type, and `size` as `int64` (OS signed
  value, never silently wrapped). *Recommend: ratify the split
  and `int64` now*; an instant type can be added additively, but
  changing `size` to `usize` later would be breaking.
- **D12 Stdlib version `0.4.0` in `stdlib/claw.toml`** and `@since`
  stamping: ratify stdlib version = language version for 0.x, and
  stamp `@since(version = "0.4.0", edition = "0.4")` on the
  ratified set in the ratification slice.
- **D13 Builder symmetry gaps** (no `chars_count()`/`as_str()`/
  `capacity()`/`Default`/`Show` on `StringBuilder`; no `clone` on
  `Vec`): all additive later. *Recommend: record, do not block
  ratification.*

- **D14 `File.size()` behavior does not match the spec.** The spec
  says "size in bytes from one `stat`"; the implementation is three
  `lseek` calls, exact only for regular files (a seekable directory
  or device reports an end offset that is not a byte size, a pipe
  fails). The name is ready; the behavior is not ratifiable as
  written. *Recommend: implement via `fstat` (one syscall, same
  semantics as `Metadata.size()`), or correct the spec to the lseek
  semantics. Never ratify a wrong spec.* Related: the lseek failure
  is currently reported as `read_failed`; a `seek_failed(code)`
  variant should be added before ratification, because adding a
  choice variant after 0.4 breaks exhaustive `pick` with no
  deprecation path.
- **D15 `args_lossy() -> vec[string]` swallows failure.** The lossy
  form drops the failure channel entirely: `unavailable` becomes an
  empty vec (indistinguishable from empty argv) and an argument
  that fails to fetch is inserted as `""` silently — asymmetric
  with `env_get_lossy`, which keeps `Result`. Lossy should soften
  only UTF-8 decoding, not absence of data. *Recommend: return
  `result[vec[string], ProcessError]` before 0.4*; after 0.4 this
  return-type change has no equivalent alias.
- **D16 Naming asymmetries in fs/io** (each cheap now, one
  deprecated alias each after 0.4; taste decisions for the author):
  `IoError.category()` → `kind()` (return type is `IoErrorKind`,
  matching `DirEntry.kind()`); `DirEntryKind.directory` → `dir`
  (the module otherwise says `dir` everywhere; a variant rename
  cannot be aliased later); read-to-EOF names gain `_to_end`
  (`File.read_binary_to_end`, `stdin_read_text_to_end`, …) so EOF
  is in the name and `BufferedReader.read_binary(byte_count)` keeps
  its counted meaning; `read_line` → `read_text_line` (it is
  strict UTF-8 and can fail `invalid_utf8`, like every other
  text-named operation); `File.create` → `create_truncate` and
  `File.append` → `open_append` so the destructive/create effects
  are in the names, matching explicit `open_read`.
- **D17 Contracts to state before ratifying, names unchanged:**
  one `File` type for read/write directions (wrong-direction use
  fails `read_failed(9)` at runtime, not compile time — splitting
  the type later is a large break, so ratify knowingly); `File`
  methods take `ref` while buffered/builder take `ref mut` (shared
  OS position aliasing must be stated); `current_dir` is
  strict-only despite the spec's strict+lossy principle (a lossy
  path cannot be reopened — fix the principle sentence); paths are
  `ref str`, so non-UTF-8 filenames are unreachable from safe Cat
  (ratify as a conscious Safe/Simple bound; a byte-path API can be
  additive later); buffered types wrap only standard streams and
  multiple handles alias invisibly (state ordering/flush contract);
  `exit` returns `unit`, not `Never` (recorded debt); exhaustive
  choices have no non-exhaustive marker, so any future variant is
  a breaking minor — ratify that rule in writing.
- **D18 Spec explicitness gaps** (names ready, spec text not):
  creation modes before umask, `rename` replacing the destination,
  symlink following per operation, `exists` also answering
  `Ok(false)` for ENOTDIR, `bad_path` meaning interior NUL only,
  `code()` 0 meaning zero-progress, the `category()` mapping table,
  `read_line` CRLF/invalid-line consumption, buffered
  `read_binary` being exactly-count-or-EOF (spec says "up to"),
  `exit` low-8-bits. Also teach the tiers: `print` vs
  `stdout_write_text` vs `BufferedWriter`, and `exists`→`open` as
  a TOCTOU pattern to avoid.

## What this slice does and does not do

Does: this decision document; `///` on all 76 items;
`expected_length` → `expected_bytes`; spec `chars` wording.
Does not: rename or remove any material public name, stamp `@since`,
change casing, or touch staged registrations — those wait for the
author's decisions above, one at a time.
