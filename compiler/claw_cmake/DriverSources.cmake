# Satu sumber kebenaran daftar source executable claw (driver).
set(CLAW_DRIVER_SOURCES
    compiler/claw_driver/main.cpp
    compiler/claw_driver/driver_output.cpp
    compiler/claw_driver/driver_paths.cpp
    compiler/claw_driver/driver_entry.cpp
    compiler/claw_driver/driver_dead_code.cpp
    compiler/claw_driver/driver_dead_code_imports.cpp
    compiler/claw_driver/driver_dead_code_decls.cpp
    compiler/claw_driver/driver_dead_code_diverge.cpp
    compiler/claw_driver/driver_cli.cpp
    compiler/claw_driver/driver_clean.cpp
    compiler/claw_driver/driver_init.cpp
    compiler/claw_driver/driver_fmt.cpp
    compiler/claw_driver/driver_fmt_format.cpp
    compiler/claw_driver/driver_run.cpp
    compiler/claw_driver/native_build.cpp
)
