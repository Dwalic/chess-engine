#include "engine_process.hpp"

#include <sstream>
#include <vector>

namespace chess_ui
{

    EngineProcess::~EngineProcess()
    {
        shutdown();
    }

    bool EngineProcess::start(const std::wstring &executable, std::string &error)
    {
        shutdown();

        SECURITY_ATTRIBUTES inherit{};
        inherit.nLength = sizeof(inherit);
        inherit.bInheritHandle = TRUE;

        HANDLE childStdinRead = nullptr;
        HANDLE childStdoutWrite = nullptr;

        if (!CreatePipe(&childStdinRead, &toEngine_, &inherit, 0) ||
            !CreatePipe(&fromEngine_, &childStdoutWrite, &inherit, 0))
        {
            error = "cannot create pipes";

            if (childStdinRead != nullptr)
            {
                CloseHandle(childStdinRead);
            }

            shutdown();
            return false;
        }

        // Our ends must not be inherited by the child.
        SetHandleInformation(toEngine_, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(fromEngine_, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = childStdinRead;
        startup.hStdOutput = childStdoutWrite;
        startup.hStdError = childStdoutWrite;

        std::wstring commandLine = L"\"" + executable + L"\"";
        std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
        mutableCommand.push_back(L'\0');

        PROCESS_INFORMATION info{};
        const BOOL created = CreateProcessW(
            executable.c_str(),
            mutableCommand.data(),
            nullptr,
            nullptr,
            TRUE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &startup,
            &info);

        CloseHandle(childStdinRead);
        CloseHandle(childStdoutWrite);

        if (!created)
        {
            std::ostringstream message;
            message << "cannot start engine (Win32 error " << GetLastError() << ")";
            error = message.str();
            shutdown();
            return false;
        }

        CloseHandle(info.hThread);
        process_ = info.hProcess;
        buffer_.clear();

        if (!send("uci") || !waitFor("uciok") ||
            !send("isready") || !waitFor("readyok"))
        {
            error = "engine did not answer the UCI handshake";
            shutdown();
            return false;
        }

        return true;
    }

    bool EngineProcess::send(const std::string &command)
    {
        std::lock_guard<std::mutex> lock(writeMutex_);

        if (toEngine_ == nullptr)
        {
            return false;
        }

        const std::string line = command + "\n";
        DWORD written = 0;

        return WriteFile(toEngine_, line.data(), static_cast<DWORD>(line.size()),
                         &written, nullptr) &&
               written == line.size();
    }

    bool EngineProcess::readLine(std::string &line)
    {
        for (;;)
        {
            const std::size_t newline = buffer_.find('\n');

            if (newline != std::string::npos)
            {
                line = buffer_.substr(0, newline);
                buffer_.erase(0, newline + 1);

                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }

                return true;
            }

            if (fromEngine_ == nullptr)
            {
                return false;
            }

            char chunk[4096];
            DWORD read = 0;

            if (!ReadFile(fromEngine_, chunk, sizeof(chunk), &read, nullptr) || read == 0)
            {
                return false;
            }

            buffer_.append(chunk, read);
        }
    }

    bool EngineProcess::waitFor(const std::string &prefix, std::string *line)
    {
        std::string current;

        while (readLine(current))
        {
            if (current.compare(0, prefix.size(), prefix) == 0)
            {
                if (line != nullptr)
                {
                    *line = current;
                }

                return true;
            }
        }

        return false;
    }

    std::string EngineProcess::bestMove(const std::string &positionCommand,
                                        const std::string &goCommand,
                                        SearchInfo *info)
    {
        if (!send(positionCommand) || !send(goCommand))
        {
            return {};
        }

        std::string line;
        bool done = false;

        while (readLine(line))
        {
            if (line.compare(0, 8, "bestmove") == 0)
            {
                done = true;
                break;
            }

            if (info != nullptr)
            {
                parseSearchInfo(line, *info);
            }
        }

        if (!done)
        {
            return {};
        }

        std::istringstream in(line);
        std::string keyword, move;
        in >> keyword >> move;

        return move == "(none)" || move == "0000" ? std::string{} : move;
    }

    bool EngineProcess::loadEvalFile(const std::string &path, std::string &message)
    {
        message.clear();

        if (!send("setoption name EvalFile value " + path) || !send("isready"))
        {
            message = "cannot talk to the engine";
            return false;
        }

        const std::string loaded = "info string NNUE network loaded";
        bool ok = false;
        std::string line;

        while (readLine(line))
        {
            if (line.compare(0, loaded.size(), loaded) == 0)
            {
                ok = true;
                message = line;
            }
            else if (line.compare(0, 12, "info string ") == 0 && !ok)
            {
                message = line; // e.g. "info string error: cannot load EvalFile ..."
            }
            else if (line.compare(0, 7, "readyok") == 0)
            {
                if (message.empty())
                {
                    message = "engine did not confirm the net (no info string)";
                }

                return ok;
            }
        }

        message = "engine exited while loading the net";
        return false;
    }

    void EngineProcess::shutdown()
    {
        if (process_ != nullptr)
        {
            send("quit");

            if (WaitForSingleObject(process_, 1000) != WAIT_OBJECT_0)
            {
                TerminateProcess(process_, 0);
            }

            CloseHandle(process_);
            process_ = nullptr;
        }

        {
            std::lock_guard<std::mutex> lock(writeMutex_);

            if (toEngine_ != nullptr)
            {
                CloseHandle(toEngine_);
                toEngine_ = nullptr;
            }
        }

        if (fromEngine_ != nullptr)
        {
            CloseHandle(fromEngine_);
            fromEngine_ = nullptr;
        }

        buffer_.clear();
    }

    namespace
    {

        // Directory of the running executable, with a trailing separator.
        std::wstring executableDirectory()
        {
            std::wstring path(MAX_PATH, L'\0');

            for (;;)
            {
                const DWORD length = GetModuleFileNameW(
                    nullptr, path.data(), static_cast<DWORD>(path.size()));

                if (length < path.size())
                {
                    path.resize(length);
                    break;
                }

                path.resize(path.size() * 2);
            }

            const std::size_t slash = path.find_last_of(L"\\/");
            return slash == std::wstring::npos ? L"" : path.substr(0, slash + 1);
        }

        bool isFile(const std::wstring &path)
        {
            const DWORD attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES &&
                   (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
        }

        std::wstring absolutePath(const std::wstring &path)
        {
            const DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);

            if (needed == 0)
            {
                return path;
            }

            std::wstring full(needed, L'\0');
            const DWORD length =
                GetFullPathNameW(path.c_str(), needed, full.data(), nullptr);
            full.resize(length);
            return full;
        }

    } // namespace

    std::wstring defaultEnginePath()
    {
        return executableDirectory() + L"basic_search.exe";
    }

    std::wstring defaultNnuePath()
    {
        const std::wstring relative = L"nets\\nn_hka512_v1.nnue";
        std::vector<std::wstring> candidates;

        // The exe directory and up to four parents: a build folder such as
        // <project>/cmake-build-play-nnue/ finds <project>/nets/.
        std::wstring directory = executableDirectory();

        for (int level = 0; level < 5 && !directory.empty(); ++level)
        {
            candidates.push_back(directory + relative);

            const std::size_t end = directory.find_last_not_of(L"\\/");

            if (end == std::wstring::npos)
            {
                break;
            }

            const std::size_t slash = directory.find_last_of(L"\\/", end);

            if (slash == std::wstring::npos)
            {
                break;
            }

            directory.resize(slash + 1);
        }

#ifdef CHESS_SOURCE_DIR
        {
            const std::string source = CHESS_SOURCE_DIR;
            candidates.push_back(std::wstring(source.begin(), source.end()) +
                                 L"\\" + relative);
        }
#endif

        for (const std::wstring &candidate : candidates)
        {
            if (isFile(candidate))
            {
                std::wstring full = absolutePath(candidate);

                for (wchar_t &c : full)
                {
                    if (c == L'\\')
                    {
                        c = L'/';
                    }
                }

                return full;
            }
        }

        return {};
    }

} // namespace chess_ui
