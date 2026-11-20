
cmake_minimum_required(VERSION 3.20)

project(chess_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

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

# Engine executable (native Win32 GUI)
add_executable(chess_engine WIN32
    engine_ui/main.cpp
    engine_ui/chess_app.cpp
)

target_link_libraries(chess_engine PRIVATE
    chess_engine_core
    user32
    gdi32
)

target_compile_definitions(chess_engine PRIVATE
    _WIN32_WINNT=0x0601
    UNICODE
    _UNICODE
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
