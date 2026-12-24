# compiler/claw_runtime/startup

Startup saat ini CRT platform + runtime IR. Wrapper `main` yang
diemit builder (`compiler/claw_backend/codegen/direct/builder.cpp`)
memanggil `claw.runtime.stack_guard.install` sekali sebelum entry
pengguna (guard stack-overflow, lihat `../stack/README.md`);
selain itu tidak ada runtime init lain. Startup khusus platform
di luar GNU/Linux x86_64 tetap staged.
