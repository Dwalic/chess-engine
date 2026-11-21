// Console / UCI front end for the basic search engine.
//
// Run without arguments it is a UCI engine (for cutechess, Arena, ...):
//   uci, isready, ucinewgame, setoption (ignored), position, go, stop, quit
//   go depth <n> | movetime <ms> | wtime/btime/winc/binc/movestogo | infinite
//   A bare "go" searches to depth 4. Output ends with "bestmove <move>".
//
// The same loop also accepts console extras for interactive use:
//   basic_go depth <n>      best move at a fixed depth (also: basic_go <n>)
//   eval                    static evaluation of the current position
//   d                       print the current FEN
//   help
//
// Commands can also be passed on the command line, joined with ';':
//   basic_search.exe "position startpos; basic_go depth 3"

#include "search/uci.hpp"

#include <iostream>
#include <sstream>
#include <string>

int main(int argc, char **argv)
{
    std::ios::sync_with_stdio(false);

    search::UciEngine engine(std::cout);

    if (argc > 1)
    {
        std::string all;

        for (int i = 1; i < argc; ++i)
        {
            all += std::string(argv[i]) + " ";
        }

        std::istringstream commands(all);
        std::string line;

        while (std::getline(commands, line, ';'))
        {
            if (!engine.handleCommand(line))
            {
                break;
            }
        }

        engine.handleCommand("quit");
        return 0;
    }

    std::string line;

    while (std::getline(std::cin, line))
    {
        if (!engine.handleCommand(line))
        {
            break;
        }
    }

    // End of input behaves like "quit": a bounded search still prints its
    // bestmove, an infinite one is stopped.
    engine.handleCommand("quit");
    return 0;
}
