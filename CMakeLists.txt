cmake_minimum_required(VERSION 3.20)
# Single source of truth for the compiler version: bump here only.
# `claw --version` prints it via the CLAW_VERSION compile definition
# below; docs describe how to check it instead of restating a number.
# 0.3.0 matches the documented v0.1-v0.3 surface; it is a development
# version, not a tagged/stable release claim (see docs/compiler/STATUS.md).
project(claw VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Threads REQUIRED)
# Product default (ratified design decision, 13 Dec 2026): LLVM is part of the compiler;
# `claw build` defaults to llvm-direct-lld with no external clang.
# The no-LLVM build is an explicit frontend-only variant, opted into
# by name: -DCLAW_WITHOUT_LLVM=ON (frontend only; build/run are
# rejected, check/fmt/doc/inspection commands keep working).
option(CLAW_WITHOUT_LLVM "Build the explicit no-LLVM frontend-only variant (no native backend)" OFF)
# Coverage-guided fuzz harness (libFuzzer over the frontend check
# pipeline, compiler/claw_tests/fuzz/fuzz_check.cpp). Opt-in and
# meant for a dedicated build directory (build-fuzz): enabling it
# instruments claw_frontend with SanitizerCoverage + ASan/UBSan in
# that build, which the product and no-LLVM builds must never
# carry. Requires Clang (libFuzzer ships with it; no extra
# dependency). The gate form is the coverage-fuzz-gate ctest:
# fixed seed, fixed run count, generated seed corpus.
option(CLAW_BUILD_FUZZ_HARNESS "Build the libFuzzer frontend harness (dedicated build directory; instruments claw_frontend)" OFF)
if(CLAW_BUILD_FUZZ_HARNESS AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "CLAW_BUILD_FUZZ_HARNESS=ON requires Clang (libFuzzer); configure a dedicated build directory with -DCMAKE_CXX_COMPILER=clang++")
endif()
set(CLAW_WITH_LLVM ON)
if(CLAW_WITHOUT_LLVM)
    set(CLAW_WITH_LLVM OFF)
endif()
# Legacy alias from the migration slices: honored only when given
# explicitly (or left in an existing build cache), never silently
# overriding the product default in a fresh build directory.
if(DEFINED CLAW_ENABLE_LLVM_OBJECT)
    if(CLAW_WITHOUT_LLVM AND CLAW_ENABLE_LLVM_OBJECT)
        message(FATAL_ERROR "CLAW_WITHOUT_LLVM=ON conflicts with CLAW_ENABLE_LLVM_OBJECT=ON; choose one")
    endif()
    if(NOT CLAW_ENABLE_LLVM_OBJECT AND NOT CLAW_WITHOUT_LLVM)
        # The legacy alias must not silently select the no-LLVM variant:
        # that choice is explicit and named.
        message(FATAL_ERROR "CLAW_ENABLE_LLVM_OBJECT=OFF no longer selects the no-LLVM variant silently; configure with -DCLAW_WITHOUT_LLVM=ON for the explicit frontend-only build, or drop the alias for the product build")
    endif()
    set(CLAW_WITH_LLVM ${CLAW_ENABLE_LLVM_OBJECT})
    message(STATUS "CLAW_ENABLE_LLVM_OBJECT is a legacy alias; prefer the product default or -DCLAW_WITHOUT_LLVM=ON")
endif()

include(compiler/claw_cmake/FrontendSources.cmake)
add_library(claw_frontend ${CLAW_FRONTEND_SOURCES})
target_include_directories(claw_frontend PUBLIC compiler)
if(CLAW_BUILD_FUZZ_HARNESS)
    # Instrument the frontend itself: coverage feedback and the
    # sanitizers must see the code under test, not only the
    # harness translation unit. -fno-sanitize-recover=all makes a
    # UBSan report a finding instead of a printed warning the
    # campaign would walk past. trace-cmp/indirect-calls are off:
    # their operands include pointer-derived values, so ASLR
    # alone changed the auto-dictionary and the campaign between
    # runs (measured cov drift on identical seed/runs); counter
    # coverage only keeps the pinned-seed gate replayable on the
    # same binary. A longer exploratory campaign that wants the
    # comparison dictionary can drop the -fno- flag in its own
    # build directory and accept non-replayable evolution.
    target_compile_options(claw_frontend PRIVATE
        -fsanitize=fuzzer-no-link,address,undefined
        -fno-sanitize-coverage=trace-cmp,indirect-calls
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    add_executable(claw-fuzz-check
        compiler/claw_tests/fuzz/fuzz_check.cpp)
    target_compile_options(claw-fuzz-check PRIVATE
        -fsanitize=fuzzer,address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(claw-fuzz-check PRIVATE
        -fsanitize=fuzzer,address,undefined)
    target_link_libraries(claw-fuzz-check PRIVATE claw_frontend)
endif()

include(compiler/claw_cmake/DriverSources.cmake)
add_executable(claw ${CLAW_DRIVER_SOURCES})
# Paw, the separate package manager (ratified 2026-12-31): its
# own binary beside claw, no LLVM, no frontend link. Stage one
# is `paw fetch` for git dependencies pinned by tag or rev; it
# owns ~/.paw and writes paw.lock so `claw build` stays offline.
add_executable(paw
    compiler/claw_tools/package_manager/paw_main.cpp
    compiler/claw_tools/package_manager/paw_fetch.cpp
    compiler/claw_tools/package_manager/paw_manifest.cpp
    compiler/claw_tools/package_manager/paw_sha256.cpp)
target_include_directories(paw PRIVATE compiler)
target_compile_definitions(paw PRIVATE PAW_VERSION="${PROJECT_VERSION}")
# CI builds the claw target before ctest; keep paw beside it so
# the package suites always find the matching fetch tool.
add_dependencies(claw paw)
if(WIN32)
    # UTF-8 active code page + long paths for both tools
    # (compiler/claw_cmake/windows_utf8.manifest): package,
    # cache and profile folders outside the ANSI codepage
    # are named exactly on the narrow CRT surface too, and
    # a deep cache path is not cut at MAX_PATH. /MANIFEST:NO
    # keeps the linker from embedding a second, default
    # manifest beside the resource one.
    enable_language(RC)
    foreach(cat_tool claw paw)
        target_sources(${cat_tool} PRIVATE
            compiler/claw_cmake/windows_utf8.rc)
        target_link_options(${cat_tool} PRIVATE /MANIFEST:NO)
    endforeach()
endif()
if(CLAW_BUILD_FUZZ_HARNESS)
    # The instrumented frontend is linked into claw in this build
    # directory; it needs the sanitizer runtimes at link time even
    # though the driver sources are not coverage-instrumented.
    target_link_options(claw PRIVATE -fsanitize=address,undefined)
endif()

# MIR CFG/validation/drop-dataflow unit tests over hand-built MIR.
# Frontend-only, so both build variants register it.
include(CTest)
if(BUILD_TESTING)
    add_executable(claw-mir-analysis-tests
        compiler/claw_tests/ir/mir_analysis_tests.cpp
        compiler/claw_tests/ir/mir_borrow_analysis_tests.cpp
        compiler/claw_tests/ir/mir_carrier_provenance_tests.cpp
        compiler/claw_tests/ir/mir_closure_provenance_tests.cpp)
    target_link_libraries(claw-mir-analysis-tests PRIVATE claw_frontend)
    add_test(NAME mir-analysis COMMAND claw-mir-analysis-tests)
    # Symlink-swap (TOCTOU) probes for the fd-pinned clean/init
    # filesystem primitives; POSIX-real, a printed skip elsewhere.
    add_executable(claw-driver-fs-tests
        compiler/claw_tests/cli/driver_fs_tests.cpp)
    target_include_directories(claw-driver-fs-tests PRIVATE compiler)
    add_test(NAME driver-fs COMMAND claw-driver-fs-tests)
    # Syntax-inventory guards: frontend-only checks over the tree, so
    # both build variants register them. A new AST node, token, or
    # keyword cannot land without an inventory classification.
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME syntax-form-inventory COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/semantic/run_syntax_inventory_guard.py"
        --root "${PROJECT_SOURCE_DIR}")
    add_test(NAME frontend-inventory-audit COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/semantic/audit_frontend_inventory.py"
        --root "${PROJECT_SOURCE_DIR}" --quiet)
    # Diagnostic quality: exact span/caret/help assertions over
    # `claw check`, so it runs in both build variants.
    add_test(NAME diagnostic-quality COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/semantic/run_diagnostic_quality_tests.py"
        "$<TARGET_FILE:claw>")
    # Compatibility editions + @since/@deprecated: check/doc in both
    # variants; the script skips only its --release artifact check
    # loudly on the no-LLVM frontend-only build.
    add_test(NAME compat-edition COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/cli/run_compat_tests.py"
        --compiler "$<TARGET_FILE:claw>")
    set_tests_properties(compat-edition PROPERTIES TIMEOUT 240)
    # Deterministic property/fuzz gate (fixed seed): structured
    # valid/reject/trap programs plus seeded mutation and garbage
    # inputs. The product build also builds and runs the structured
    # families; the no-LLVM frontend-only variant runs check-only.
    if(CLAW_WITH_LLVM)
        set(claw_fuzz_gate_mode "")
    else()
        set(claw_fuzz_gate_mode "--check-only")
    endif()
    add_test(NAME property-fuzz-gate COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/fuzz/run_property_fuzz_gate.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/property-fuzz-gate-artifacts"
        ${claw_fuzz_gate_mode})
    set_tests_properties(property-fuzz-gate PROPERTIES TIMEOUT 600)
    if(CLAW_BUILD_FUZZ_HARNESS)
        # Coverage-guided complement: libFuzzer over the frontend
        # check pipeline, fixed seed and run count, seed corpus
        # generated from the property gate's valid sources. Only
        # registered in the dedicated harness build; the product
        # and no-LLVM gates are unchanged.
        add_test(NAME coverage-fuzz-gate COMMAND "${Python3_EXECUTABLE}"
            "${PROJECT_SOURCE_DIR}/compiler/claw_tests/fuzz/run_coverage_fuzz_gate.py"
            --harness "$<TARGET_FILE:claw-fuzz-check>"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/coverage-fuzz-gate-artifacts")
        set_tests_properties(coverage-fuzz-gate PROPERTIES TIMEOUT 360)
        # Same sanitizer link requirement as claw above.
        target_link_options(claw-mir-analysis-tests PRIVATE
            -fsanitize=address,undefined)
    endif()
    # CI builds the claw target before ctest; keep the registered test
    # executable present for that workflow.
    add_dependencies(claw claw-mir-analysis-tests claw-driver-fs-tests)
endif()
target_compile_definitions(claw PRIVATE CLAW_VERSION="${PROJECT_VERSION}")
target_link_libraries(claw PRIVATE claw_frontend Threads::Threads)

if(CLAW_WITH_LLVM)
    include(compiler/claw_cmake/NativeObject.cmake)
else()
    message(STATUS "Cat no-LLVM frontend-only variant: no native backend included; build/run unavailable, check/fmt/doc/inspection commands only; rebuild with LLVM SDK 23.1.3 for the product default backend")
    include(CTest)
    if(BUILD_TESTING)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        add_test(NAME native-no-llvm-rejection COMMAND "${Python3_EXECUTABLE}"
            "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_no_llvm_rejection_tests.py"
            --compiler "$<TARGET_FILE:claw>"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-no-llvm-rejection-artifacts")
        set_tests_properties(native-no-llvm-rejection PROPERTIES TIMEOUT 240)
    endif()
endif()
