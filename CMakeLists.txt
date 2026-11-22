
cmake_minimum_required(VERSION 3.20)

project(chess_engine LANGUAGES CXX)

# Default to an optimised build when no build type is given (single-config
# generators such as "MinGW Makefiles"). Unoptimised builds run the move
# generator about five times slower. IDEs like CLion set their own type.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Release builds use AVX2 so the NNUE accumulator / output loops
# auto-vectorise (measured about 2.6x faster NNUE search than plain SSE2; the
# piece-square search is unchanged). -march=native was only ~10% faster than
# -mavx2 on the Ryzen 7600X but would make the exe CPU specific. Set
# -DCHESS_RELEASE_ARCH= (empty) to build without it.
set(CHESS_RELEASE_ARCH "-mavx2" CACHE STRING "Extra arch flags for Release builds")
if(CHESS_RELEASE_ARCH)
    separate_arguments(CHESS_RELEASE_ARCH_LIST NATIVE_COMMAND "${CHESS_RELEASE_ARCH}")
    add_compile_options("$<$<CONFIG:Release>:${CHESS_RELEASE_ARCH_LIST}>")
endif()

# Link the MinGW runtime (libstdc++, libgcc, winpthread) statically so the
# executables run without the compiler's bin directory on PATH.
if(MINGW)
    add_link_options(-static)
endif()

# Core chess engine library
add_library(chess_engine_core
    engine/src/position.cpp
    engine/src/fen.cpp
    engine/src/move_generator.cpp
    engine/src/notation.cpp
    engine/src/game.cpp
)

target_include_directories(chess_engine_core PUBLIC
    engine/include
)

# NNUE evaluation (768 -> 512x2 -> 1 SCReLU, int16): loader, accumulator
# refresh / incremental update and output layer. Used by the search only
# when a network is loaded with "setoption name EvalFile value <path>".
add_library(chess_nnue
    nnue/src/nnue.cpp
)

target_include_directories(chess_nnue PUBLIC
    nnue/include
)

# The NNUE kernels are ~50x slower unoptimised, which made NNUE search in
# Debug builds (CLion's default profile) crawl at ~150k nps. Optimise this
# one small library in every configuration; nnue.cpp then also picks its
# AVX2 kernels at run time when the CPU has AVX2 (no -mavx2 needed).
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(chess_nnue PRIVATE $<$<CONFIG:Debug>:-O2>)
endif()

# Basic search: piece-value * square-weight evaluation with fixed-depth
# negamax + alpha-beta, plus its UCI front end. Depends only on the engine
# core (and threads, for searching while still reading "stop"/"isready").
add_library(chess_search
    search/src/basic_search.cpp
    search/src/move_classifier.cpp
    search/src/opening_book.cpp
    search/src/uci.cpp
)

find_package(Threads REQUIRED)

target_include_directories(chess_search PUBLIC
    search/include
)

target_link_libraries(chess_search PUBLIC
    chess_engine_core
    chess_nnue
    Threads::Threads
)

# Console front end for the basic search ("basic_go depth 3" etc.)
add_executable(basic_search
    search/src/basic_search_main.cpp
)

target_link_libraries(basic_search PRIVATE
    chess_search
)

# Engine executable (native Win32 GUI rendered with GDI+)
enable_language(RC)

add_executable(chess_engine WIN32
    engine_ui/main.cpp
    engine_ui/chess_app.cpp
    engine_ui/engine_process.cpp
    engine_ui/resources.rc
)

# The GUI can play against basic_search.exe (Opponent button), which it runs
# as a UCI engine from its own directory, so build the engine with it.
add_dependencies(chess_engine basic_search)

# engine_ui/ is on the include path so resources.rc can find resource.h and
# the embedded piece images under engine_ui/assets/.
target_include_directories(chess_engine PRIVATE
    engine_ui
)

# chess_search: the GUI's move classifier ("Classify" button, default off)
# runs fixed-depth basic_search searches in-process on a worker thread
# (search/include/search/move_classifier.hpp).
target_link_libraries(chess_engine PRIVATE
    chess_engine_core
    chess_search
    user32
    gdi32
    gdiplus
    dwmapi
    shlwapi
    ole32
)

target_compile_definitions(chess_engine PRIVATE
    _WIN32_WINNT=0x0601
    UNICODE
    _UNICODE
    NOMINMAX
    # Fallback location of nets/nn512_v1.nnue for "Opponent: NNUE" (the
    # app first looks next to the exe and in its parent folders).
    CHESS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

# Rebuild the resource object when a piece image changes.
set_source_files_properties(engine_ui/resources.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/engine_ui/resource.h"
)
file(GLOB CHESS_PIECE_IMAGES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/engine_ui/assets/pieces/*.png")
set_property(SOURCE engine_ui/resources.rc APPEND PROPERTY
    OBJECT_DEPENDS ${CHESS_PIECE_IMAGES}
)

# Testing
enable_testing()

add_executable(chess_tests
    tests/perft.cpp
)

target_link_libraries(chess_tests PRIVATE
    chess_engine_core
)

add_test(NAME chess_perft COMMAND chess_tests)

add_executable(game_tests
    tests/game_tests.cpp
)

target_link_libraries(game_tests PRIVATE
    chess_engine_core
)

add_test(NAME chess_game COMMAND game_tests)

add_executable(notation_tests
    tests/notation_tests.cpp
)

target_link_libraries(notation_tests PRIVATE
    chess_engine_core
)

add_test(NAME chess_notation COMMAND notation_tests)

add_executable(search_tests
    tests/search_tests.cpp
)

target_link_libraries(search_tests PRIVATE
    chess_search
)

add_test(NAME chess_search COMMAND search_tests)

# Plays a few moves against basic_search.exe through the same UCI process
# client the GUI uses (engine_ui/engine_process.cpp) and checks that every
# engine reply is legal.
add_executable(engine_play_tests
    tests/engine_play_tests.cpp
    engine_ui/engine_process.cpp
)

target_include_directories(engine_play_tests PRIVATE
    engine_ui
)

target_link_libraries(engine_play_tests PRIVATE
    chess_engine_core
)

target_compile_definitions(engine_play_tests PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    CHESS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

add_dependencies(engine_play_tests basic_search)

add_test(NAME chess_engine_play
    COMMAND engine_play_tests $<TARGET_FILE:basic_search>)

# View-only move navigation used by the GUI's move list and arrow keys
# (engine_ui/move_navigator.hpp, header only).
add_executable(navigation_tests
    tests/navigation_tests.cpp
)

target_include_directories(navigation_tests PRIVATE
    engine_ui
)

target_link_libraries(navigation_tests PRIVATE
    chess_engine_core
)

add_test(NAME chess_navigation COMMAND navigation_tests)

# Move classifier (MoveClassifiers option, GUI "Classify" button): label
# thresholds with synthetic scores, mate rules, the sacrifice check, a few
# real fixed-depth analyses and the default-off UCI option.
add_executable(move_classifier_tests
    tests/move_classifier_tests.cpp
)

target_link_libraries(move_classifier_tests PRIVATE
    chess_search
)

add_test(NAME chess_move_classifier COMMAND move_classifier_tests)

# NNUE training data converter. Streams the Lichess eval DB from stdin:
#   zstd -dc data/raw/lichess_db_eval.jsonl.zst | convert_lichess out.bin
add_executable(convert_lichess
    tools/nnue/convert_lichess.cpp
)

target_link_libraries(convert_lichess PRIVATE
    chess_search
)

add_executable(nnue_tests
    tests/nnue_tests.cpp
)

target_link_libraries(nnue_tests PRIVATE
    chess_search
)

add_test(NAME chess_nnue COMMAND nnue_tests
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# Option 2 (king buckets): same tests against the trained king-bucket net and
# its PyTorch reference positions (skipped if the files are missing).
add_test(NAME chess_nnue_hka COMMAND nnue_tests
    nets/nn_hka512_v1.nnue tools/nnue/test_positions_hka.txt
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

# Opening book (search/opening_book.hpp, lichess-org/chess-openings CC0 data
# compiled in from search/src/opening_book_data.inc): lookups, SAN parsing,
# the "book" label overriding eval labels and leaving the book.
add_executable(opening_book_tests
    tests/opening_book_tests.cpp
)

target_link_libraries(opening_book_tests PRIVATE
    chess_search
)

add_test(NAME chess_opening_book COMMAND opening_book_tests)

# Move variety (MoveVarietyCp / MoveVarietySeed, GUI "Variety" button):
# variety 0 equals the normal search, picks stay within the window (checked
# against exact plain alpha-beta scores), mate scores are never randomised,
# seeds are reproducible.
add_executable(move_variety_tests
    tests/move_variety_tests.cpp
)

target_include_directories(move_variety_tests PRIVATE
    engine_ui
)

target_link_libraries(move_variety_tests PRIVATE
    chess_search
)

add_test(NAME chess_move_variety COMMAND move_variety_tests)
