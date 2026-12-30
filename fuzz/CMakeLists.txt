# SPDX-FileCopyrightText: 2026 Jarosław Pelczar
#
# SPDX-License-Identifier: BSD-2-Clause

# Fuzz harnesses for microfmt's runtime parsers (see docs/fuzzing.md). Included from the top-level CMakeLists.txt when
# JPLCZ_MICROFMT_BUILD_FUZZERS is ON.
#
# JPLCZ_MICROFMT_FUZZ_ENGINE picks how each harness is linked:
#   libfuzzer:  with -fsanitize=fuzzer (Clang only), for real fuzzing; add sanitizers with
#               JPLCZ_MICROFMT_FUZZ_SANITIZERS.
#   standalone: with standalone_main.cpp, which only replays the inputs it is given. Works with any compiler.
# Either way, each harness is registered with CTest to replay its seed corpus (fuzz/corpus/<name>), so the seeds
# and every crash reproducer added there run as regression tests.

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(_microfmt_default_fuzz_engine libfuzzer)
else()
    set(_microfmt_default_fuzz_engine standalone)
endif()
set(JPLCZ_MICROFMT_FUZZ_ENGINE "${_microfmt_default_fuzz_engine}" CACHE STRING
    "How fuzz harnesses are linked: libfuzzer (Clang) or standalone (replays inputs only)")
set_property(CACHE JPLCZ_MICROFMT_FUZZ_ENGINE PROPERTY STRINGS libfuzzer standalone)
set(JPLCZ_MICROFMT_FUZZ_SANITIZERS "address,undefined" CACHE STRING
    "Sanitizers for the libfuzzer engine (-fsanitize=fuzzer,<these>); empty for none")

if(JPLCZ_MICROFMT_FUZZ_ENGINE STREQUAL "libfuzzer" AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "JPLCZ_MICROFMT_FUZZ_ENGINE=libfuzzer needs Clang; use standalone with ${CMAKE_CXX_COMPILER_ID}")
endif()

if(JPLCZ_MICROFMT_FUZZ_ENGINE STREQUAL "standalone")
    add_library(jplcz_microfmt_fuzz_standalone_main OBJECT standalone_main.cpp)
    set_target_properties(jplcz_microfmt_fuzz_standalone_main PROPERTIES
        CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
endif()

set(JPLCZ_MICROFMT_FUZZ_TARGETS "")

# add_jplcz_microfmt_fuzzer(<name> <source>)
function(add_jplcz_microfmt_fuzzer NAME SOURCE)
    set(target jplcz_microfmt_${NAME})
    add_executable(${target} ${SOURCE})
    target_link_libraries(${target} PRIVATE jplcz_microfmt::microfmt)
    target_compile_definitions(${target} PRIVATE RELOCO_ENABLE_FLOAT)
    jplcz_microfmt_enable_warnings(${target})
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
        OUTPUT_NAME ${NAME}
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fuzz")

    if(JPLCZ_MICROFMT_FUZZ_ENGINE STREQUAL "libfuzzer")
        if(JPLCZ_MICROFMT_FUZZ_SANITIZERS)
            set(flags "-fsanitize=fuzzer,${JPLCZ_MICROFMT_FUZZ_SANITIZERS}")
        else()
            set(flags "-fsanitize=fuzzer")
        endif()
        target_compile_options(${target} PRIVATE ${flags} -fno-omit-frame-pointer -fno-sanitize-recover=all)
        target_link_options(${target} PRIVATE ${flags})
        # Replay the corpus and stop: -runs=0 runs every input once and fuzzes nothing.
        set(replay_args -runs=0)
    else()
        target_sources(${target} PRIVATE $<TARGET_OBJECTS:jplcz_microfmt_fuzz_standalone_main>)
        set(replay_args "")
    endif()

    add_test(NAME Fuzz.${NAME}.corpus COMMAND ${target} ${replay_args} "${CMAKE_CURRENT_SOURCE_DIR}/corpus/${NAME}")
    set(JPLCZ_MICROFMT_FUZZ_TARGETS ${JPLCZ_MICROFMT_FUZZ_TARGETS} ${target} PARENT_SCOPE)
endfunction()

add_jplcz_microfmt_fuzzer(fuzz_format fuzz_format.cpp)
add_jplcz_microfmt_fuzzer(fuzz_printf fuzz_printf.cpp)
add_jplcz_microfmt_fuzzer(fuzz_scan fuzz_scan.cpp)
add_jplcz_microfmt_fuzzer(fuzz_numbers fuzz_numbers.cpp)
add_jplcz_microfmt_fuzzer(fuzz_lexer fuzz_lexer.cpp)
add_jplcz_microfmt_fuzzer(fuzz_sealed_log fuzz_sealed_log.cpp)
add_jplcz_microfmt_fuzzer(fuzz_captures fuzz_captures.cpp)
add_jplcz_microfmt_fuzzer(fuzz_deferred fuzz_deferred.cpp)
add_jplcz_microfmt_fuzzer(fuzz_gdb fuzz_gdb.cpp)
add_jplcz_microfmt_fuzzer(fuzz_unwind fuzz_unwind.cpp)

add_custom_target(jplcz_microfmt_fuzzers DEPENDS ${JPLCZ_MICROFMT_FUZZ_TARGETS})
