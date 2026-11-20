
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

# Engine executable (native Win32 GUI rendered with GDI+)
enable_language(RC)

add_executable(chess_engine WIN32
    engine_ui/main.cpp
    engine_ui/chess_app.cpp
    engine_ui/resources.rc
)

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
