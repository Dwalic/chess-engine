#pragma once

// Runs a UCI engine executable (basic_search.exe) as a child process and
// talks to it over its stdin / stdout pipes. Used by the GUI to play against
// the engine and by tests/engine_play_tests.cpp. Win32 only, no GUI code.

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
        std::string bestMove(const std::string &positionCommand,
                             const std::string &goCommand);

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

} // namespace chess_ui
