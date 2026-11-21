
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

# Basic search: piece-value * square-weight evaluation with fixed-depth
# negamax + alpha-beta, plus its UCI front end. Depends only on the engine
# core (and threads, for searching while still reading "stop"/"isready").
add_library(chess_search
    search/src/basic_search.cpp
    search/src/uci.cpp
)

find_package(Threads REQUIRED)

target_include_directories(chess_search PUBLIC
    search/include
)

target_link_libraries(chess_search PUBLIC
    chess_engine_core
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

target_link_libraries(chess_engine PRIVATE
    chess_engine_core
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
)

add_dependencies(engine_play_tests basic_search)

add_test(NAME chess_engine_play
    COMMAND engine_play_tests $<TARGET_FILE:basic_search>)
