# compiler/claw_semantic/trait_resolution

Staged penanda: tidak ada permukaan `trait` terpisah — kontrak (`contract`/`implements`/`with`, orphan rule, `@derive`) adalah permukaannya, dan resolusinya saat ini hidup di `compiler/claw_semantic/type_checking/`. Jangan mengarang semantik trait di luar kontrak itu.
