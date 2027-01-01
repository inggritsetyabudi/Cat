# Stdlib surface ratified for 0.4

The author ratified the stdlib surface recommendations on 2027-01-01
(decision record: `docs/design/stdlib-surface-ratification-0.4.md`;
contract: `spec/abstraction-surface.md`). Every ratified item carries
`@since(version = "0.4.0", edition = "0.4")`; the stdlib version is the
language version for 0.x. Canonical builtin spelling in docs and
examples is the lowercase `claw fmt` spelling.

Breaking renames/removals landed in the cheap pre-0.4 window, with no
alias twins: `append_show` removed (spell
`builder.append_string(value.show())`); `IoError.category()` is
`kind()`; `DirEntryKind.directory` is `dir`; read-to-EOF names carry
`_to_end` (`File.read_binary_to_end`, `File.read_text_to_end`,
`stdin_read_binary_to_end`, `stdin_read_text_to_end`) while counted
`BufferedReader.read_binary(byte_count)` keeps its name;
`read_line` is `read_text_line`; `File.create` is
`File.create_truncate` and `File.append` is `File.open_append`.

Behavior fixes ratified with the names: `File.size()` is one `fstat`
(same semantics as `Metadata.size()`, position never touched) and
`IoError` reserves `seek_failed(code)` so a future seek surface does
not break exhaustive `pick`; `args_lossy()` returns
`result[vec[string], ProcessError]` — lossy softens only UTF-8
decoding, absence is still `unavailable`.

Byte-range views widen from `Range[Int32]` to `Range[USize]`, the same
unit as `len()`: `text[0..text.len()]` needs no cast, negative
endpoints are unrepresentable, a stored range of another integer type
is a tutored compile error, and an inclusive end at `USize` maximum
is invalid (defect reports the saturated end). The stdlib's own
`as int32` slice casts and their 2 GiB bound are gone.

`has_capacity` (any receiver) and `capacity()` on `Map`/`Set`/`Queue`
are removed from the planned surface permanently, tutored to
`capacity() >= n` / `len()`; they are not registered even as staged.
`clear`/`reserve`/`shrink_to_fit`/`truncate` names and semantics are
ratified with implementation staged. `text_from_utf8` is the one
byte-to-text path (`String.from(Span[UInt8])` closed), `IoError`
keeps its `std.fs` home, and the recorded bounds (one `File` type,
text paths, Unix-shaped `std.path`, stream tiers, exhaustive-choice
rule) are stated in the spec.
