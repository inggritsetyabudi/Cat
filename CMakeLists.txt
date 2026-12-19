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
# Product default (Setya, 13 Dec 2026): LLVM is part of the compiler;
# `claw build` defaults to llvm-direct-lld with no external clang.
# The no-LLVM build is an explicit legacy-only variant, opted into by
# name: -DCLAW_WITHOUT_LLVM=ON (frontend + explicit clang backend).
option(CLAW_WITHOUT_LLVM "Build the explicit no-LLVM legacy-only variant (no product default backend)" OFF)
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
        message(FATAL_ERROR "CLAW_ENABLE_LLVM_OBJECT=OFF no longer selects the no-LLVM variant silently; configure with -DCLAW_WITHOUT_LLVM=ON for the explicit legacy-only build, or drop the alias for the product build")
    endif()
    set(CLAW_WITH_LLVM ${CLAW_ENABLE_LLVM_OBJECT})
    message(STATUS "CLAW_ENABLE_LLVM_OBJECT is a legacy alias; prefer the product default or -DCLAW_WITHOUT_LLVM=ON")
endif()

include(compiler/cmake/FrontendSources.cmake)
add_library(claw_frontend ${CLAW_FRONTEND_SOURCES})
target_include_directories(claw_frontend PUBLIC compiler)

include(compiler/cmake/DriverSources.cmake)
add_executable(claw ${CLAW_DRIVER_SOURCES})

# MIR CFG/validation/drop-dataflow unit tests over hand-built MIR.
# Frontend-only, so both build variants register it.
include(CTest)
if(BUILD_TESTING)
    add_executable(claw-mir-analysis-tests tests/ir/mir_analysis_tests.cpp)
    target_link_libraries(claw-mir-analysis-tests PRIVATE claw_frontend)
    add_test(NAME mir-analysis COMMAND claw-mir-analysis-tests)
    # CI builds the claw target before ctest; keep the registered test
    # executable present for that workflow.
    add_dependencies(claw claw-mir-analysis-tests)
endif()
target_compile_definitions(claw PRIVATE CLAW_VERSION="${PROJECT_VERSION}")
target_link_libraries(claw PRIVATE claw_frontend Threads::Threads)

if(CLAW_WITH_LLVM)
    include(compiler/cmake/NativeObject.cmake)
else()
    message(STATUS "Cat no-LLVM legacy-only variant: product default backend unavailable; use --native-backend=clang explicitly")
    include(CTest)
    if(BUILD_TESTING)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        add_test(NAME native-no-llvm-rejection COMMAND "${Python3_EXECUTABLE}"
            "${PROJECT_SOURCE_DIR}/tests/codegen/native/run_no_llvm_rejection_tests.py"
            --compiler "$<TARGET_FILE:claw>"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-no-llvm-rejection-artifacts")
        set_tests_properties(native-no-llvm-rejection PROPERTIES TIMEOUT 240)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            # Same allocation-failure contracts on the explicit legacy
            # backend; the runner detects the no-LLVM variant and
            # reports legacy-only scope.
            add_test(NAME native-alloc-fault COMMAND "${Python3_EXECUTABLE}"
                "${PROJECT_SOURCE_DIR}/tests/codegen/native/run_alloc_fault_tests.py"
                --compiler "$<TARGET_FILE:claw>"
                --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-alloc-fault-artifacts")
            set_tests_properties(native-alloc-fault PROPERTIES TIMEOUT 240)
        endif()
    endif()
endif()

set(CLAW_NATIVE_RUNTIME_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/legacy/native_runtime.c")
set_property(TARGET claw APPEND PROPERTY LINK_DEPENDS "${CLAW_NATIVE_RUNTIME_SOURCE}")
add_custom_command(TARGET claw POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:claw>/runtime"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CLAW_NATIVE_RUNTIME_SOURCE}"
            "$<TARGET_FILE_DIR:claw>/runtime/native_runtime.c"
    COMMENT "Bundling Claw native runtime"
    VERBATIM
)
