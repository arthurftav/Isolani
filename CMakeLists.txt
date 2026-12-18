cmake_minimum_required(VERSION 3.20)

project(Isolani
        VERSION 3.0.0
        DESCRIPTION "From-scratch UCI chess engine: correctness first, speed always"
        LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Language settings
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# A plain `cmake -S . -B build` should give an optimised binary, not -O0.
# For GCC/Clang, Release maps to -O3 -DNDEBUG; for MSVC it maps to /O2.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (Debug, Release, RelWithDebInfo)" FORCE)
endif()

set(ISOLANI_WARNINGS
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wshadow>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive->)

include(CheckCXXCompilerFlag)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    check_cxx_compiler_flag("-mavx2" ISOLANI_HAS_AVX2_FLAG)
endif()

# ---------------------------------------------------------------------------
# Core library
# ---------------------------------------------------------------------------
# One file per layer of the engine.
find_package(Threads REQUIRED)

add_library(isolani_core STATIC
    src/bitboard.cpp
    src/board.cpp
    src/movegen.cpp
    src/perft.cpp
    src/zobrist.cpp
    src/book.cpp
    src/nnue.cpp
    src/datagen.cpp
    src/tt.cpp
    src/eval.cpp
    src/search.cpp
    src/timeman.cpp
    src/uci.cpp
)

target_include_directories(isolani_core PUBLIC src)
target_compile_options(isolani_core PRIVATE ${ISOLANI_WARNINGS})
if(ISOLANI_HAS_AVX2_FLAG)
    set_source_files_properties(src/nnue.cpp PROPERTIES
        COMPILE_OPTIONS "$<$<CONFIG:Release>:-mavx2>")
endif()
# std::thread/std::mutex: needs -pthread on Linux, winpthread on MinGW.
target_link_libraries(isolani_core PUBLIC Threads::Threads)

# ---------------------------------------------------------------------------
# Perft driver
# ---------------------------------------------------------------------------
# The driver is picked up automatically once src/main.cpp exists, so older
# checkouts without it still build the library and the tests.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
    add_executable(isolani src/main.cpp)
    target_link_libraries(isolani PRIVATE isolani_core)
    target_compile_options(isolani PRIVATE ${ISOLANI_WARNINGS})
    if(WIN32)
        target_sources(isolani PRIVATE "${CMAKE_SOURCE_DIR}/assets/isolani.rc")
        if(MINGW)
            target_link_options(isolani PRIVATE -static -static-libgcc -static-libstdc++)
        endif()
    endif()
endif()
# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
include(CTest)

if(BUILD_TESTING)
    # Board representation: FEN round trip, make/unmake, state stack, attacks.
    add_executable(board_test tests/board_test.cpp)
    target_link_libraries(board_test PRIVATE isolani_core)
    target_compile_options(board_test PRIVATE ${ISOLANI_WARNINGS})
    add_test(NAME board COMMAND board_test)
    set_tests_properties(board PROPERTIES TIMEOUT 600)

    # Move generation: the six standard perft positions.
    #
    # The perft_deep test is the full validation run (~40M nodes). CTest runs
    # every test without label filtering; use -LE full for the quick suite:
    #
    #   ctest --test-dir build                 # all tests
    #   ctest --test-dir build -LE full        # quick suite
    #   ctest --test-dir build -L full         # deep perft only
    add_executable(perft_test tests/perft_test.cpp)
    target_link_libraries(perft_test PRIVATE isolani_core)
    target_compile_options(perft_test PRIVATE ${ISOLANI_WARNINGS})
    add_test(NAME perft COMMAND perft_test)
    set_tests_properties(perft PROPERTIES TIMEOUT 600)
    add_test(NAME perft_deep COMMAND perft_test --deep)
    set_tests_properties(perft_deep PROPERTIES TIMEOUT 3600 LABELS full)

    # Incremental Zobrist hashing vs. recomputation from scratch.
    add_executable(zobrist_test tests/zobrist_test.cpp)
    target_link_libraries(zobrist_test PRIVATE isolani_core)
    target_compile_options(zobrist_test PRIVATE ${ISOLANI_WARNINGS})
    add_test(NAME zobrist COMMAND zobrist_test)
    set_tests_properties(zobrist PROPERTIES TIMEOUT 600)

    # Search: mate finding, material wins, quiescence, draw detection.
    add_executable(search_test tests/search_test.cpp)
    target_link_libraries(search_test PRIVATE isolani_core)
    target_compile_options(search_test PRIVATE ${ISOLANI_WARNINGS})
    add_test(NAME search COMMAND search_test)
    set_tests_properties(search PROPERTIES TIMEOUT 600)

    add_executable(nnue_test tests/nnue_test.cpp)
    target_link_libraries(nnue_test PRIVATE isolani_core)
    target_compile_options(nnue_test PRIVATE ${ISOLANI_WARNINGS})
    add_test(NAME nnue COMMAND nnue_test)
    set_tests_properties(nnue PROPERTIES TIMEOUT 600)

    # UCI protocol sessions, threading, time management.
    add_executable(uci_test tests/uci_test.cpp)
    target_link_libraries(uci_test PRIVATE isolani_core)
    target_compile_options(uci_test PRIVATE ${ISOLANI_WARNINGS})
    add_test(NAME uci COMMAND uci_test)
    set_tests_properties(uci PROPERTIES TIMEOUT 600)

    # Native Polyglot opening book: standard Zobrist keys and weighted moves.
    add_executable(book_test tests/book_test.cpp)
    target_link_libraries(book_test PRIVATE isolani_core)
    target_compile_options(book_test PRIVATE ${ISOLANI_WARNINGS})
    add_test(NAME book COMMAND book_test)
    set_tests_properties(book PROPERTIES TIMEOUT 600)

    add_executable(datagen_test tests/datagen_test.cpp)
    target_link_libraries(datagen_test PRIVATE isolani_core)
    target_compile_options(datagen_test PRIVATE ${ISOLANI_WARNINGS})
    add_test(NAME datagen COMMAND datagen_test)
    set_tests_properties(datagen PROPERTIES TIMEOUT 600)
endif()
