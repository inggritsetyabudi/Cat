# Product SDK boundary: the default build links LLVM exactly 23.1.3.
# The explicit no-LLVM variant (-DCLAW_WITHOUT_LLVM=ON) never includes this file.
if(CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR
   NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    message(FATAL_ERROR "The Cat product build (LLVM) currently requires native Linux x86_64 GNU; other platforms are not validated. For the explicit no-LLVM legacy-only variant, configure with -DCLAW_WITHOUT_LLVM=ON")
endif()
set(CLAW_LLVM_CONFIG "" CACHE FILEPATH "Explicit path to LLVM 23.1.3 llvm-config")
if(NOT CLAW_LLVM_CONFIG OR NOT IS_ABSOLUTE "${CLAW_LLVM_CONFIG}" OR NOT EXISTS "${CLAW_LLVM_CONFIG}")
    message(FATAL_ERROR "The Cat product build requires an explicit absolute CLAW_LLVM_CONFIG path to the exact LLVM 23.1.3 SDK (e.g. -DCLAW_LLVM_CONFIG=/path/to/llvm-23.1.3/bin/llvm-config). For the explicit no-LLVM legacy-only variant, configure with -DCLAW_WITHOUT_LLVM=ON")
endif()
function(cat_object_sdk_query result)
    execute_process(COMMAND "${CLAW_LLVM_CONFIG}" ${ARGN}
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "Cat LLVM SDK query ${ARGN} failed (${status}): ${error}")
    endif()
    set(${result} "${output}" PARENT_SCOPE)
endfunction()
cat_object_sdk_query(version --version)
if(NOT version STREQUAL "23.1.3")
    message(FATAL_ERROR "Cat native object migration requires exact LLVM 23.1.3; got '${version}'")
endif()
cat_object_sdk_query(headers --includedir)
cat_object_sdk_query(libdir --libdir)
cat_object_sdk_query(host --host-target)
cat_object_sdk_query(rtti --has-rtti)
cat_object_sdk_query(flags --cppflags)
# lto/dtlto/option are required by liblldELF (LTO/opt APIs). all-targets
# is deliberately NOT requested: Cat only emits x86_64, and the LLD
# driver's InitializeAllTargets references to non-X86 initializers are
# satisfied by src/native/link/target_stubs.cpp instead of linking all
# 97 non-X86 backend archives (+87 MB measured, 13 Dec 2026 probe).
cat_object_sdk_query(archives --link-static --libfiles core asmparser passes codegen mc target x86codegen x86desc x86info x86asmparser lto dtlto option)
cat_object_sdk_query(system_libs --link-static --system-libs)
if(NOT host MATCHES "^x86_64.*linux.*gnu" OR NOT EXISTS "${headers}/llvm/Config/llvm-config.h")
    message(FATAL_ERROR "Cat native object SDK must provide native GNU/Linux x86_64 headers and archives")
endif()
file(READ "${headers}/llvm/Config/llvm-config.h" header_contract)
if(NOT header_contract MATCHES "#define LLVM_VERSION_STRING \"23\\.1\\.3\"")
    message(FATAL_ERROR "Cat native object SDK headers do not match LLVM 23.1.3")
endif()
separate_arguments(archive_list NATIVE_COMMAND "${archives}")
if(NOT archive_list)
    message(FATAL_ERROR "Cat native object SDK returned no LLVM component archives")
endif()
foreach(archive IN LISTS archive_list)
    if(NOT IS_ABSOLUTE "${archive}" OR NOT EXISTS "${archive}" OR
       NOT archive MATCHES "(libLLVM[^/]+|libPolly[^/]*)\\.a$" OR archive MATCHES "\\.dll\\.a$")
        message(FATAL_ERROR "Cat native object SDK requires existing explicit static LLVM component archives: ${archive}")
    endif()
endforeach()
# llvm-config has no lld component; validate the LLD archives and the one
# public LLD header explicitly, same contract as the LLVM archives.
set(lld_archive_list "${libdir}/liblldELF.a" "${libdir}/liblldCommon.a")
foreach(archive IN LISTS lld_archive_list)
    if(NOT EXISTS "${archive}")
        message(FATAL_ERROR "Cat LLD link requires the SDK LLD archive: ${archive}")
    endif()
endforeach()
if(NOT EXISTS "${headers}/lld/Common/Driver.h")
    message(FATAL_ERROR "Cat LLD link requires the SDK header lld/Common/Driver.h under ${headers}")
endif()
# Runtime: defined as LLVM IR by Claw itself (native/runtime/runtime_*.cpp,
# libc calls only). No C runtime source is compiled at Claw build time and
# no precompiled runtime object is embedded on the LLVM paths.
add_library(claw_native_object STATIC
    src/codegen/native_object.cpp
    src/codegen/llvm_direct.cpp
    src/codegen/direct/admission_helpers.cpp
    src/codegen/direct/admission_types.cpp
    src/codegen/direct/admission_values.cpp
    src/codegen/direct/admission_instructions.cpp
    src/codegen/direct/admission_builtin.cpp
    src/codegen/direct/admission_foreign.cpp
    src/codegen/direct/admission_iteration.cpp
    src/codegen/direct/admission_function.cpp
    src/codegen/direct/admission_ownership.cpp
    src/codegen/direct/admission_program.cpp
    src/codegen/direct/type_names.cpp
    src/codegen/direct/types.cpp
    src/codegen/direct/builder.cpp
    src/codegen/direct/builder_types.cpp
    src/codegen/direct/builder_values.cpp
    src/codegen/direct/builder_ownership.cpp
    src/codegen/direct/builder_builtin.cpp
    src/codegen/direct/builder_foreign.cpp
    src/codegen/direct/builder_iteration.cpp
    src/native/runtime/runtime_object.cpp
    src/native/runtime/runtime_ir.cpp
    src/native/runtime/runtime_print.cpp
    src/native/runtime/runtime_memory.cpp
    src/native/runtime/runtime_string.cpp
    src/native/link/crt_discovery.cpp
    src/native/link/elf_linker.cpp)
target_include_directories(claw_native_object PRIVATE src)
target_include_directories(claw_native_object SYSTEM PRIVATE "${headers}")
if(rtti STREQUAL "NO")
    target_compile_options(claw_native_object PRIVATE -fno-rtti)
elseif(NOT rtti STREQUAL "YES")
    message(FATAL_ERROR "Cat native object SDK returned unknown RTTI contract '${rtti}'")
endif()
separate_arguments(flag_list NATIVE_COMMAND "${flags}")
foreach(flag IN LISTS flag_list)
    if(flag STREQUAL "-fno-exceptions")
        message(FATAL_ERROR "Cat native object boundary requires C++ exceptions")
    elseif(flag MATCHES "^-D(.+)$")
        target_compile_definitions(claw_native_object PRIVATE "${CMAKE_MATCH_1}")
    elseif(NOT flag MATCHES "^-I")
        target_compile_options(claw_native_object PRIVATE "${flag}")
    endif()
endforeach()
separate_arguments(system_list NATIVE_COMMAND "${system_libs}")
target_link_libraries(claw_native_object PRIVATE claw_frontend
    "-Wl,--start-group" ${lld_archive_list} ${archive_list} "-Wl,--end-group" ${system_list})
target_link_libraries(claw PRIVATE claw_native_object)
# Stub object must reach the final link unconditionally: inside the
# static archive it would not be pulled before LLD's undefined
# LLVMInitialize* references appear.
target_sources(claw PRIVATE src/native/link/target_stubs.cpp)
target_link_options(claw PRIVATE -Wl,--gc-sections)
target_compile_definitions(claw PRIVATE CLAW_ENABLE_LLVM_OBJECT=1)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/native-object-sdk.txt"
    "llvm-config=${CLAW_LLVM_CONFIG}\nversion=${version}\nheaders=${headers}\nhost=${host}\nrtti=${rtti}\narchives=${archives}\nlld-archives=${lld_archive_list}\nsystem-libraries=${system_libs}\n")
message(STATUS "Cat product build: exact LLVM ${version}; ${host}; default backend llvm-direct-lld")

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_executable(claw-native-object-tests tests/native/native_object_tests.cpp
        src/native/link/target_stubs.cpp)
    target_link_options(claw-native-object-tests PRIVATE -Wl,--gc-sections)
    target_include_directories(claw-native-object-tests PRIVATE src)
    target_link_libraries(claw-native-object-tests PRIVATE claw_native_object claw_frontend)
    add_test(NAME native-object-api COMMAND claw-native-object-tests
        "${CMAKE_CURRENT_BINARY_DIR}/native-object-api-artifacts")
    add_test(NAME native-object-integration COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/tests/native/run_llvm_object_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-object-integration-artifacts")
    add_test(NAME native-direct-integration COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/tests/native/run_llvm_direct_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-direct-integration-artifacts")
    add_test(NAME native-direct-lld-integration COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/tests/native/run_llvm_direct_lld_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-direct-lld-integration-artifacts")
    add_test(NAME public-examples-default COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/tests/docs/run_example_tests.py"
        --compiler "$<TARGET_FILE:claw>")
    add_test(NAME native-direct-sweep COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/tests/native/run_direct_sweep.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-direct-sweep-artifacts")
    set_tests_properties(native-object-api native-object-integration native-direct-integration native-direct-lld-integration PROPERTIES TIMEOUT 240)
    set_tests_properties(native-direct-sweep PROPERTIES TIMEOUT 1200)
endif()
