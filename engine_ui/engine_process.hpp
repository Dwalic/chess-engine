#pragma once

// Runs a UCI engine executable (basic_search.exe) as a child process and
// talks to it over its stdin / stdout pipes. Used by the GUI to play against
// the engine and by tests/engine_play_tests.cpp. Win32 only, no GUI code.

#include "search_info.hpp"

#include <windows.h>

#include <mutex>
#include <string>

namespace chess_ui
{

    class EngineProcess
    {
    public:
        EngineProcess() = default;
        ~EngineProcess();

        EngineProcess(const EngineProcess &) = delete;
        EngineProcess &operator=(const EngineProcess &) = delete;

        // Starts the executable and runs the UCI handshake
        // (uci -> uciok, isready -> readyok). Returns false and fills error
        // when the process cannot be started or does not answer.
        bool start(const std::wstring &executable, std::string &error);

        bool running() const { return process_ != nullptr; }

        // Writes one command line (a newline is appended). Thread safe, so
        // "stop" can be sent while another thread waits for "bestmove".
        bool send(const std::string &command);

        // Blocks until a line starting with prefix arrives. Returns false if
        // the engine exits or the pipe breaks first.
        bool waitFor(const std::string &prefix, std::string *line = nullptr);

        // Sends "position ..." and "go ...", waits for the answer and returns
        // the move from "bestmove <move>" (empty on failure or "(none)").
        // When info is given it gets the depth and nodes of the last
        // "info ... depth ... nodes ..." line before "bestmove" (left
        // unchanged when the engine sent none).
        std::string bestMove(const std::string &positionCommand,
                             const std::string &goCommand,
                             SearchInfo *info = nullptr);

        // Loads an NNUE net: sends "setoption name EvalFile value <path>"
        // and "isready", then reads up to "readyok". Returns true only when
        // the engine answered "info string NNUE network loaded". message
        // gets the engine's info string (or a reason when nothing came back).
        // The path must be absolute: the engine resolves a relative one
        // against its own working directory and silently falls back to the
        // piece-square evaluation when the file is not found.
        bool loadEvalFile(const std::string &path, std::string &message);

        // Sends "quit", waits briefly, then terminates the process if needed.
        void shutdown();

    private:
        bool readLine(std::string &line);

        HANDLE process_{nullptr};
        HANDLE toEngine_{nullptr};
        HANDLE fromEngine_{nullptr};
        std::string buffer_;
        std::mutex writeMutex_;
    };

    // basic_search.exe next to the running executable.
    std::wstring defaultEnginePath();

    // Absolute path of the NNUE net (nets/nn_hka512_v1.nnue) used by the
    // "Opponent: NNUE" mode, with forward slashes. Looks in the executable's
    // directory and its parents (so a build folder inside the project finds
    // <project>/nets/), then in CHESS_SOURCE_DIR when that is defined at
    // compile time. Empty when the file is not found.
    std::wstring defaultNnuePath();

} // namespace chess_ui
