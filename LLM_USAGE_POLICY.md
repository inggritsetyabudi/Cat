# LLM Usage Policy

This project is transparent about how it is built, and it asks the
same transparency from everyone who contributes to it.

C@ is an author-led project: **Inggrit Setya Budi** is the author and
maintainer, and owns the language design, the ratified decisions
recorded in the PRD, supervision of the work, and final review.
Implementation and audit work in this repository is AI-assisted under
that supervision. That is stated plainly — in the README, in
[CONTRIBUTING.md](./CONTRIBUTING.md), and here — rather than hidden,
and it is not presented as anything else.

## The rules for contributors

You may use an LLM or another AI assistant to help with a
contribution. Many people do, and there is no penalty for it. What
matters is honesty and ownership:

1. **Disclose material assistance.** If an AI tool materially helped
   write, design, or analyze a contribution — code, tests,
   documentation, translations, issue or pull-request text — say so
   in the pull request or issue. A short note is enough, for example:
   "Drafted with AI assistance; I reviewed and tested it." Trivial
   uses (spell-checking, formatting, a quick lookup) do not need
   disclosure.
2. **Understand what you submit.** You must be able to explain your
   change: what it does, why it is correct, and where its limits
   are. "The model wrote it" is not an explanation, and a change its
   author cannot explain will not be merged.
3. **Cross-check everything.** Verify AI output yourself before
   submitting: build it, run the relevant tests, check that cited
   files, functions, diagnostics, and numbers actually exist, and
   confirm the behavior with your own eyes. AI assistants invent
   plausible-looking details; catching those is the contributor's
   job, not the reviewer's.
4. **Never disguise AI work as solely human work.** Do not remove or
   hide disclosure, do not present generated text or code as written
   unaided by you, and do not use this project to circumvent another
   community's rules about AI-assisted work. If a venue forbids
   AI-assisted submissions, do not submit there, and do not reword
   material to slip past such a rule.
5. **Never fabricate evidence.** Test results, benchmarks, audit
   findings, citations, and claims of what the compiler does must
   come from actually running and reading things. Invented or
   unchecked evidence — from a human or a model — is grounds for
   closing a contribution and, if repeated, for enforcement under
   the [Code of Conduct](./CODE_OF_CONDUCT.md).
6. **Respect licenses and other people's work.** Only submit code
   and text you have the right to contribute under this project's
   Apache-2.0 license. If AI output reproduces someone else's
   copyrighted material, or you are unsure where it came from, do
   not submit it.
7. **Same gates for everyone.** AI-assisted changes pass the same
   build, test, fuzz/adversarial, documentation, and CI gates as any
   other change, and material semantic or syntax changes still need
   maintainer ratification before implementation. Assistance does not
   lower the evidence bar, and a feature is claimed as implemented
   only where code and tests prove it.

## Automated agents

If you point an automated coding agent at this repository, point it
at [`AGENTS.md`](./AGENTS.md), keep it within the scope you were
given, and review its output as your own work before submitting —
because, for the purposes of this policy, it is your work. Agents do
not get a separate, lower standard, and "my agent did it" does not
transfer responsibility.

## Why this policy exists

The point is not to keep AI out; this project itself is built with AI
assistance under the author's supervision. The point is that readers,
reviewers, and users can trust what the repository says about itself:
who decided what, what was actually tested, and what is proven
versus proposed. Transparency is what makes that trust possible, so
it is not optional.
