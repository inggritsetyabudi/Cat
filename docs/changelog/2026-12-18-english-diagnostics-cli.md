# English diagnostics and CLI wording

User-facing compiler and CLI text is now consistently professional English
with tutor hints, and no lifetime jargon: internal terms such as "direct
admission", "LLVM lowering", "staged", "ratified surface", "scope parameter",
"outlive", and "drop glue" no longer reach the user. Unsupported programs are
rejected as "unsupported for native compilation: ..." with the unsupported
construct named; backend limits read "The native backend does not yet
support ...", and genuine internal invariants are labelled
"internal compiler error: native code generation ...". Scope errors talk
about scope names and values being destroyed before a scope ends. Plural
counts are grammatical ("1 argument", "2 arguments") instead of
"argument(s)". `claw --help` documents every command and its options
(build/run/init/clean/fmt/doc), build progress stages read Checking
ownership / Preparing / Generating code, and runtime `fatal:` messages are
complete sentences in both the IR runtime and the legacy C runtime.
Diagnostic codes (CATxxxx) are unchanged. No syntax, semantics, or backend
subset changed; Arena and f-strings were not touched.
