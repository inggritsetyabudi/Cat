# Product SDK boundary: the default build links LLVM exactly 23.1.3.
# The explicit no-LLVM variant (-DCLAW_WITHOUT_LLVM=ON) never includes this file.
# Proven product hosts: GNU/Linux x86_64 (ELF) and, expanding,
# Windows x86_64 MSVC/UCRT (COFF). Anything else is refused by
# name; the no-LLVM frontend-only variant stays available.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CLAW_PRODUCT_WINDOWS OFF)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set(CLAW_PRODUCT_WINDOWS ON)
else()
    message(FATAL_ERROR "The Cat product build (LLVM) currently requires native Linux x86_64 GNU or Windows x86_64 MSVC; other platforms are not validated. For the explicit no-LLVM frontend-only variant, configure with -DCLAW_WITHOUT_LLVM=ON")
endif()
if(CMAKE_CROSSCOMPILING OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
   NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    message(FATAL_ERROR "The Cat product build (LLVM) currently requires a native x86_64 host; cross-compiling is not validated. For the explicit no-LLVM frontend-only variant, configure with -DCLAW_WITHOUT_LLVM=ON")
endif()
if(CLAW_PRODUCT_WINDOWS AND NOT MSVC)
    message(FATAL_ERROR "The Cat Windows product build requires the MSVC ABI (clang-cl or cl with the MSVC STL and Windows SDK); the MinGW/GNU ABI is not validated")
endif()
set(CLAW_LLVM_CONFIG "" CACHE FILEPATH "Explicit path to LLVM 23.1.3 llvm-config")
if(NOT CLAW_LLVM_CONFIG OR NOT IS_ABSOLUTE "${CLAW_LLVM_CONFIG}" OR NOT EXISTS "${CLAW_LLVM_CONFIG}")
    message(FATAL_ERROR "The Cat product build requires an explicit absolute CLAW_LLVM_CONFIG path to the exact LLVM 23.1.3 SDK (e.g. -DCLAW_LLVM_CONFIG=/path/to/llvm-23.1.3/bin/llvm-config). For the explicit no-LLVM frontend-only variant, configure with -DCLAW_WITHOUT_LLVM=ON")
endif()
function(cat_object_sdk_query result)
    execute_process(COMMAND "${CLAW_LLVM_CONFIG}" ${ARGN}
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "LLVM SDK query ${ARGN} failed (${status}): ${error}")
    endif()
    set(${result} "${output}" PARENT_SCOPE)
endfunction()
cat_object_sdk_query(version --version)
if(NOT version STREQUAL "23.1.3")
    message(FATAL_ERROR "The Cat product build requires exactly LLVM 23.1.3; got '${version}'")
endif()
cat_object_sdk_query(headers --includedir)
cat_object_sdk_query(bindir --bindir)
cat_object_sdk_query(libdir --libdir)
cat_object_sdk_query(host --host-target)
cat_object_sdk_query(rtti --has-rtti)
cat_object_sdk_query(flags --cppflags)
# lto/dtlto/option are required by liblldELF (LTO/opt APIs); linker/ipo
# are used directly by the release whole-program merge (llvm::Linker,
# internalize, globaldce) and irreader by the test-only whole-program
# sanitizer IR path (llvm::parseIRFile); all were already pulled in
# transitively. objcopy is used directly by the release strip
# (elf_linker.cpp removes .comment through the LLVM ObjCopy ELF API
# in-process; LLD --strip-all alone keeps .comment and no external
# objcopy is ever spawned).
# all-targets
# is deliberately NOT requested: Cat only emits x86_64, and the LLD
# driver's InitializeAllTargets references to non-X86 initializers are
# satisfied by compiler/claw_backend/linker/target_stubs.cpp instead of linking all
# 97 non-X86 backend archives (+87 MB measured, 13 Dec 2026 probe).
cat_object_sdk_query(archives --link-static --libfiles core asmparser passes codegen mc target x86codegen x86desc x86info x86asmparser lto dtlto option linker ipo irreader objcopy windowsdriver libdriver)
cat_object_sdk_query(system_libs --link-static --system-libs)
if(CLAW_PRODUCT_WINDOWS)
    if(NOT host MATCHES "^x86_64.*windows.*msvc" OR NOT EXISTS "${headers}/llvm/Config/llvm-config.h")
        message(FATAL_ERROR "The LLVM SDK must provide native Windows x86_64 MSVC headers and archives (host target x86_64-pc-windows-msvc)")
    endif()
elseif(NOT host MATCHES "^x86_64.*linux.*gnu" OR NOT EXISTS "${headers}/llvm/Config/llvm-config.h")
    message(FATAL_ERROR "The LLVM SDK must provide native GNU/Linux x86_64 headers and archives")
endif()
file(READ "${headers}/llvm/Config/llvm-config.h" header_contract)
if(NOT header_contract MATCHES "#define LLVM_VERSION_STRING \"23\\.1\\.3\"")
    message(FATAL_ERROR "The LLVM SDK headers do not match LLVM 23.1.3")
endif()
separate_arguments(archive_list NATIVE_COMMAND "${archives}")
if(NOT archive_list)
    message(FATAL_ERROR "The LLVM SDK returned no LLVM component archives")
endif()
foreach(archive IN LISTS archive_list)
    if(CLAW_PRODUCT_WINDOWS)
        # MSVC SDK archives are LLVMCore.lib style; llvm-config
        # may print them with backslashes.
        string(REPLACE "\\" "/" archive_norm "${archive}")
        if(NOT EXISTS "${archive}" OR
           NOT archive_norm MATCHES "(^|/)(LLVM|Polly)[^/]*\\.lib$")
            message(FATAL_ERROR "The LLVM SDK is missing a required static component archive: ${archive}")
        endif()
    elseif(NOT IS_ABSOLUTE "${archive}" OR NOT EXISTS "${archive}" OR
       NOT archive MATCHES "(libLLVM[^/]+|libPolly[^/]*)\\.a$" OR archive MATCHES "\\.dll\\.a$")
        message(FATAL_ERROR "The LLVM SDK is missing a required static component archive: ${archive}")
    endif()
endforeach()
# llvm-config has no lld component; validate the LLD archives and the one
# public LLD header explicitly, same contract as the LLVM archives.
if(CLAW_PRODUCT_WINDOWS)
    set(lld_archive_list "${libdir}/lldCOFF.lib" "${libdir}/lldCommon.lib")
else()
    set(lld_archive_list "${libdir}/liblldELF.a" "${libdir}/liblldCommon.a")
endif()
foreach(archive IN LISTS lld_archive_list)
    if(NOT EXISTS "${archive}")
        message(FATAL_ERROR "Linking with LLD requires the SDK LLD archive: ${archive}")
    endif()
endforeach()
if(NOT EXISTS "${headers}/lld/Common/Driver.h")
    message(FATAL_ERROR "Linking with LLD requires the SDK header lld/Common/Driver.h under ${headers}")
endif()
# Runtime: defined as LLVM IR by Claw itself (compiler/claw_native/src/runtime_*.cpp,
# libc calls only). No C runtime source is compiled at Claw build time and
# no precompiled runtime object is embedded on the LLVM paths.
add_library(claw_native_object STATIC
    compiler/claw_backend/codegen/native_object.cpp
    compiler/claw_backend/codegen/llvm_direct.cpp
    compiler/claw_backend/codegen/direct/admission_helpers.cpp
    compiler/claw_backend/codegen/direct/admission_types.cpp
    compiler/claw_backend/codegen/direct/admission_values.cpp
    compiler/claw_backend/codegen/direct/admission_instructions.cpp
    compiler/claw_backend/codegen/direct/admission_builtin.cpp
    compiler/claw_backend/codegen/direct/admission_show.cpp
    compiler/claw_backend/codegen/direct/admission_drop.cpp
    compiler/claw_backend/codegen/direct/admission_hash_equal.cpp
    compiler/claw_backend/codegen/direct/admission_closure.cpp
    compiler/claw_backend/codegen/direct/admission_foreign.cpp
    compiler/claw_backend/codegen/direct/admission_iteration.cpp
    compiler/claw_backend/codegen/direct/admission_function.cpp
    compiler/claw_backend/codegen/direct/admission_ownership.cpp
    compiler/claw_backend/codegen/direct/admission_program.cpp
    compiler/claw_backend/codegen/direct/monomorphize.cpp
    compiler/claw_backend/codegen/direct/type_names.cpp
    compiler/claw_backend/codegen/direct/types.cpp
    compiler/claw_backend/codegen/direct/builder.cpp
    compiler/claw_backend/codegen/direct/builder_types.cpp
    compiler/claw_backend/codegen/direct/builder_values.cpp
    compiler/claw_backend/codegen/direct/builder_ownership.cpp
    compiler/claw_backend/codegen/direct/builder_builtin.cpp
    compiler/claw_backend/codegen/direct/builder_fstring.cpp
    compiler/claw_backend/codegen/direct/builder_show.cpp
    compiler/claw_backend/codegen/direct/builder_smq.cpp
    compiler/claw_backend/codegen/direct/builder_closure.cpp
    compiler/claw_backend/codegen/direct/builder_foreign.cpp
    compiler/claw_backend/codegen/direct/builder_iteration.cpp
    compiler/claw_native/src/runtime_object.cpp
    compiler/claw_native/src/runtime_ir.cpp
    compiler/claw_native/src/runtime_print.cpp
    compiler/claw_native/src/runtime_memory.cpp
    compiler/claw_native/src/runtime_vec.cpp
    compiler/claw_native/src/runtime_smq.cpp
    compiler/claw_native/src/runtime_string.cpp
    compiler/claw_native/src/runtime_stack_guard.cpp
    compiler/claw_native/src/runtime_process.cpp
    compiler/claw_native/src/runtime_fs.cpp
    compiler/claw_backend/linker/crt_discovery.cpp
    compiler/claw_backend/linker/elf_linker.cpp
    compiler/claw_backend/linker/coff_linker.cpp
    compiler/claw_backend/linker/windows_stack_chk_shim.cpp
    compiler/claw_backend/linker/windows_manifest_shim.cpp)
if(CLAW_PRODUCT_WINDOWS)
    set_source_files_properties(
        compiler/claw_backend/linker/crt_discovery.cpp
        compiler/claw_backend/linker/elf_linker.cpp
        PROPERTIES HEADER_FILE_ONLY ON)
else()
    set_source_files_properties(
        compiler/claw_backend/linker/coff_linker.cpp
        compiler/claw_backend/linker/windows_stack_chk_shim.cpp
        compiler/claw_backend/linker/windows_manifest_shim.cpp
        PROPERTIES HEADER_FILE_ONLY ON)
endif()
if(CLAW_PRODUCT_WINDOWS)
    # The official LLVM Windows archives are built with the
    # static CRT (/MT); mixing /MD objects fails the link
    # with a RuntimeLibrary mismatch. Every target that links
    # LLVM (claw, the frontend library it contains, and the
    # native object library) uses the same static runtime.
    foreach(target IN ITEMS claw claw_frontend claw_native_object
            claw-mir-analysis-tests claw-driver-fs-tests)
        set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY
            "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endforeach()
endif()
target_include_directories(claw_native_object PRIVATE src)
target_include_directories(claw_native_object SYSTEM PRIVATE "${headers}")
if(rtti STREQUAL "NO" AND MSVC)
    target_compile_options(claw_native_object PRIVATE /GR-)
elseif(rtti STREQUAL "NO")
    target_compile_options(claw_native_object PRIVATE -fno-rtti)
elseif(NOT rtti STREQUAL "YES")
    message(FATAL_ERROR "The LLVM SDK returned an unknown RTTI setting '${rtti}'")
endif()
separate_arguments(flag_list NATIVE_COMMAND "${flags}")
foreach(flag IN LISTS flag_list)
    if(flag STREQUAL "-fno-exceptions")
        message(FATAL_ERROR "The Cat product build requires C++ exceptions to be enabled")
    elseif(flag MATCHES "^-D(.+)$")
        target_compile_definitions(claw_native_object PRIVATE "${CMAKE_MATCH_1}")
    elseif(NOT flag MATCHES "^-I")
        target_compile_options(claw_native_object PRIVATE "${flag}")
    endif()
endforeach()
separate_arguments(system_list NATIVE_COMMAND "${system_libs}")
if(CLAW_PRODUCT_WINDOWS)
    # The official LLVM Windows package names zstd/libxml2
    # archives that are not shipped in its lib directory
    # (zs.lib, xml2s.lib, an absolute build-machine path).
    # Drop system-lib entries that do not resolve to a file
    # here; if a symbol truly needs them the link fails by
    # name instead of at configure time. Plain names
    # (psapi.lib, kernel32-style) resolve through the SDK
    # library paths of the vcvars environment.
    set(system_list_filtered "")
    foreach(lib IN LISTS system_list)
        if(lib STREQUAL "zs.lib" OR lib STREQUAL "xml2s.lib" OR
           (lib MATCHES "[/\\\\]" AND NOT EXISTS "${lib}"))
            message(STATUS "Cat Windows product: dropping unshipped LLVM system lib ${lib}")
        else()
            list(APPEND system_list_filtered "${lib}")
        endif()
    endforeach()
    set(system_list "${system_list_filtered}")
    # LLVMSupport references zlib/zstd decompression, so the
    # dropped archives must be replaced, not just omitted.
    # Locate COFF archives (MSYS2 UCRT64 ships libz.a /
    # libzstd.a; lld-link links them directly) or take
    # explicit CLAW_WINDOWS_ZLIB_LIB / CLAW_WINDOWS_ZSTD_LIB
    # paths. Missing both is a named configure failure.
    foreach(pair IN ITEMS "CLAW_WINDOWS_ZLIB_LIB;libz.a"
                          "CLAW_WINDOWS_ZSTD_LIB;libzstd.a"
                          "CLAW_WINDOWS_GCC_LIB;libgcc.a"
)
        list(GET pair 0 cache_name)
        list(GET pair 1 archive_name)
        set(${cache_name} "" CACHE FILEPATH
            "Path to ${archive_name} (COFF) for the Windows product link")
        if(NOT ${cache_name})
            foreach(root IN ITEMS "$ENV{MSYSTEM_PREFIX}"
                                  "D:/msys64/ucrt64" "C:/msys64/ucrt64")
                if(root AND EXISTS "${root}/lib/${archive_name}")
                    set(${cache_name} "${root}/lib/${archive_name}")
                    break()
                endif()
                # libgcc.a lives under lib/gcc/<triple>/<version>.
                if(root)
                    file(GLOB gcc_candidates
                        "${root}/lib/gcc/*/*/${archive_name}")
                    if(gcc_candidates)
                        list(GET gcc_candidates 0 found_archive)
                        set(${cache_name} "${found_archive}")
                        break()
                    endif()
                endif()
            endforeach()
        endif()
        if(NOT ${cache_name} OR NOT EXISTS "${${cache_name}}")
            message(FATAL_ERROR "The Cat Windows product build needs ${archive_name} (LLVM support compression); install MSYS2 UCRT64 zlib/zstd or pass -D${cache_name}=<path to ${archive_name}>")
        endif()
        list(APPEND system_list "${${cache_name}}")
    endforeach()
    target_link_libraries(claw_native_object PRIVATE claw_frontend
        ${lld_archive_list} ${archive_list} ${system_list})
else()
    target_link_libraries(claw_native_object PRIVATE claw_frontend
        "-Wl,--start-group" ${lld_archive_list} ${archive_list} "-Wl,--end-group" ${system_list})
endif()
target_link_libraries(claw PRIVATE claw_native_object)
# Stub object must reach the final link unconditionally: inside the
# static archive it would not be pulled before LLD's undefined
# LLVMInitialize* references appear.
target_sources(claw PRIVATE compiler/claw_backend/linker/target_stubs.cpp)
if(NOT CLAW_PRODUCT_WINDOWS)
    target_link_options(claw PRIVATE -Wl,--gc-sections)
endif()
target_compile_definitions(claw PRIVATE CLAW_ENABLE_LLVM_OBJECT=1)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/native-object-sdk.txt"
    "llvm-config=${CLAW_LLVM_CONFIG}\nversion=${version}\nheaders=${headers}\nhost=${host}\nrtti=${rtti}\narchives=${archives}\nlld-archives=${lld_archive_list}\nsystem-libraries=${system_libs}\n")
message(STATUS "Cat product build: LLVM ${version}; ${host}; default backend llvm-direct-lld")

# Test-only artifact generator (product build only): writes the
# runtime IR text (emitRuntimeIrText) to argv[1] for test relink
# plumbing, and with --whole-program-sanitizer <program.ll> <out.ll>
# writes the merged program+runtime module after the exact release
# whole-program transform, marked sanitize_address, for the target
# sanitizer gates. Not installed and not user surface; it builds
# beside claw so test runners can find it next to the compiler
# binary.
add_executable(claw-runtime-ir
    compiler/claw_native/src/claw_runtime_ir_main.cpp
    compiler/claw_backend/linker/target_stubs.cpp)
target_include_directories(claw-runtime-ir PRIVATE compiler)
if(NOT CLAW_PRODUCT_WINDOWS)
    target_link_options(claw-runtime-ir PRIVATE -Wl,--gc-sections)
endif()
target_link_libraries(claw-runtime-ir PRIVATE claw_native_object claw_frontend)
add_dependencies(claw claw-runtime-ir)
if(CLAW_PRODUCT_WINDOWS)
    set_property(TARGET claw-runtime-ir PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_executable(claw-native-object-tests compiler/claw_tests/codegen/native/native_object_tests.cpp
        compiler/claw_backend/linker/target_stubs.cpp)
    if(NOT CLAW_PRODUCT_WINDOWS)
        target_link_options(claw-native-object-tests PRIVATE -Wl,--gc-sections)
    endif()
    target_include_directories(claw-native-object-tests PRIVATE src)
    target_link_libraries(claw-native-object-tests PRIVATE claw_native_object claw_frontend)
    add_test(NAME native-object-api COMMAND claw-native-object-tests
        "${CMAKE_CURRENT_BINARY_DIR}/native-object-api-artifacts")
    add_test(NAME native-direct-integration COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_llvm_direct_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-direct-integration-artifacts")
    add_test(NAME native-direct-lld-integration COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_llvm_direct_lld_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-direct-lld-integration-artifacts")
    add_test(NAME fingerprint-cache COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/cli/run_fingerprint_cache_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/fingerprint-cache-artifacts")
    set_tests_properties(fingerprint-cache PROPERTIES TIMEOUT 300)
    add_test(NAME package-path-dependency COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/cli/run_package_tests.py"
        --compiler "$<TARGET_FILE:claw>")
    set_tests_properties(package-path-dependency PROPERTIES TIMEOUT 300)
    # Paw fetch stage one: local git fixtures (file://, no
    # network) fetched into a temp PAW_HOME, then the consumer
    # builds/runs offline through paw.lock + cache.
    add_test(NAME paw-fetch COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/cli/run_paw_fetch_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --paw "$<TARGET_FILE:paw>")
    set_tests_properties(paw-fetch PROPERTIES TIMEOUT 300)
    add_test(NAME claw-installer COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/cli/run_installer_tests.py"
        --compiler "$<TARGET_FILE:claw>")
    set_tests_properties(claw-installer PROPERTIES TIMEOUT 300)
    add_test(NAME public-examples-default COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/docs/run_example_tests.py"
        --compiler "$<TARGET_FILE:claw>")
    add_test(NAME composition-default COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/integration/run_composition_tests.py")
    # Relink tests parse LLVM 23 runtime IR; pin the SDK clang so a
    # bare ctest run does not probe an older system clang (CI apt
    # clang cannot parse the IR). Full-suite jobs already export
    # CLAW_SANITIZER_CLANG; ctest jobs rely on this property.
    set(claw_ctest_env "CLAW_EXE=$<TARGET_FILE:claw>")
    if(EXISTS "${bindir}/clang")
        list(APPEND claw_ctest_env "CLAW_SANITIZER_CLANG=${bindir}/clang")
    endif()
    set_tests_properties(composition-default PROPERTIES
        ENVIRONMENT "${claw_ctest_env}" TIMEOUT 600)
    # v0.1-v0.3 matrix rows on the no-flag default + target sanitizer
    # relink of the combined whole-program module (program IR merged
    # with the IR runtime through the release transform and marked
    # sanitize_address by the claw-runtime-ir helper beside claw;
    # relinking the separate IR files instruments no memory access).
    # The sanitizer relink parses LLVM 23 IR, so it needs a clang from
    # the same SDK generation with a working compiler-rt; the first
    # clang on PATH may be older (cannot parse the IR) or lack ASan.
    set(claw_sanitizer_clang_args "")
    if(EXISTS "${bindir}/clang")
        set(claw_sanitizer_clang_args --sanitizer-clang "${bindir}/clang")
    endif()
    add_test(NAME native-default-matrix COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_default_matrix_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-default-matrix-artifacts"
        ${claw_sanitizer_clang_args})
    set_tests_properties(native-default-matrix PROPERTIES TIMEOUT 600)
    # Whole-program sanitizer proof: combined-module IR properties
    # (preserve list, globaldce, sanitize_address coverage),
    # __asan_report_* symbols in the sanitized object, exact runs,
    # deliberate heap-overflow/leak findings, the separate-module
    # negative control, and the sealed no-IR-level-UBSan limit.
    add_test(NAME native-whole-program-sanitizer COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_whole_program_sanitizer_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-whole-program-sanitizer-artifacts"
        ${claw_sanitizer_clang_args})
    set_tests_properties(native-whole-program-sanitizer PROPERTIES TIMEOUT 300)
    add_test(NAME native-direct-sweep COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_direct_sweep.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-direct-sweep-artifacts")
    # Allocation-failure contracts executed by LD_PRELOAD fault
    # injection into generated programs (default backend).
    set(claw_alloc_fault_cc_args "")
    if(EXISTS "${bindir}/clang")
        set(claw_alloc_fault_cc_args --cc "${bindir}/clang")
    endif()
    add_test(NAME native-alloc-fault COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_alloc_fault_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-alloc-fault-artifacts"
        ${claw_alloc_fault_cc_args})
    # std.fs/std.io EINTR retry contract (i67): LD_PRELOAD
    # interposer fails the first open/read/write/lseek/unlink/
    # close and std.io stdin/stdout with EINTR; all are
    # retried except close, which reports close_failed(4).
    # Debug+release exact.
    add_test(NAME native-eintr-fault COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_eintr_fault_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-eintr-fault-artifacts"
        ${claw_alloc_fault_cc_args})
    set_tests_properties(native-eintr-fault PROPERTIES TIMEOUT 240)
    # std.fs close-on-drop leak proof (i68): 5000 open/drop
    # without explicit close under ulimit -n 64, debug+release
    # exact; before the builtin Drop contract every open past
    # the descriptor limit failed.
    add_test(NAME native-drop-ulimit COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_drop_ulimit_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-drop-ulimit-artifacts")
    set_tests_properties(native-drop-ulimit PROPERTIES TIMEOUT 240)
    # Set/Map dense berlubang model fuzz (i48): seeded mixed
    # insert/remove/get/get_mut vs a naive insertion-order
    # model, exact in debug+release.
    add_test(NAME native-smq-dense-fuzz COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_smq_dense_fuzz_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-smq-dense-fuzz-artifacts")
    set_tests_properties(native-smq-dense-fuzz PROPERTIES TIMEOUT 300)
    # PRD section 22 points 12-13: overflow panic in debug+release on
    # native backends, checked_/wrapping_/saturating_ exact results.
    add_test(NAME native-overflow COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_overflow_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-overflow-artifacts")
    set_tests_properties(native-overflow PROPERTIES TIMEOUT 600)
    # Stack-overflow guard: named fatal + exit 101 on main-thread
    # exhaustion, non-overflow SIGSEGV keeps its original behaviour.
    add_test(NAME native-stack-guard COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/compiler/claw_tests/codegen/native/run_stack_guard_tests.py"
        --compiler "$<TARGET_FILE:claw>"
        --artifacts "${CMAKE_CURRENT_BINARY_DIR}/native-stack-guard-artifacts")
    set_tests_properties(native-stack-guard PROPERTIES TIMEOUT 300)
    set_tests_properties(native-alloc-fault PROPERTIES TIMEOUT 240)
    set_tests_properties(native-object-api native-direct-lld-integration PROPERTIES TIMEOUT 240)
    # ASan native-direct-integration measured 206.95s locally against a
    # 240s cap and timed out on a slower CI runner; same 600s budget as
    # property-fuzz/overflow. No case is skipped or weakened.
    set_tests_properties(native-direct-integration PROPERTIES TIMEOUT 600)
    set_tests_properties(native-direct-sweep PROPERTIES TIMEOUT 1200)
    if(EXISTS "${bindir}/clang")
        set_tests_properties(native-object-api
            native-direct-integration native-direct-lld-integration
            public-examples-default native-default-matrix
            native-whole-program-sanitizer
            native-direct-sweep
            native-alloc-fault native-overflow native-stack-guard PROPERTIES
            ENVIRONMENT "CLAW_SANITIZER_CLANG=${bindir}/clang")
    endif()
endif()
