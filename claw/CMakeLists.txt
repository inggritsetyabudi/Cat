cmake_minimum_required(VERSION 3.20)
project(claw CXX)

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

include(cmake/FrontendSources.cmake)
add_library(claw_frontend ${CLAW_FRONTEND_SOURCES})
target_include_directories(claw_frontend PUBLIC src)

include(cmake/DriverSources.cmake)
add_executable(claw ${CLAW_DRIVER_SOURCES})
target_link_libraries(claw PRIVATE claw_frontend Threads::Threads)

if(CLAW_WITH_LLVM)
    include(cmake/NativeObject.cmake)
else()
    message(STATUS "Cat no-LLVM legacy-only variant: product default backend unavailable; use --native-backend=clang explicitly")
    include(CTest)
    if(BUILD_TESTING)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        add_test(NAME native-no-llvm-rejection COMMAND "${Python3_EXECUTABLE}"
            "${PROJECT_SOURCE_DIR}/tests/native/run_no_llvm_rejection_tests.py"
            --compiler "$<TARGET_FILE:claw>"
            --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-no-llvm-rejection-artifacts")
        set_tests_properties(native-no-llvm-rejection PROPERTIES TIMEOUT 240)
    endif()
endif()

set(CLAW_NATIVE_RUNTIME_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/native_runtime.c")
set_property(TARGET claw APPEND PROPERTY LINK_DEPENDS "${CLAW_NATIVE_RUNTIME_SOURCE}")
add_custom_command(TARGET claw POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:claw>/runtime"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CLAW_NATIVE_RUNTIME_SOURCE}"
            "$<TARGET_FILE_DIR:claw>/runtime/native_runtime.c"
    COMMENT "Bundling Claw native runtime"
    VERBATIM
)
