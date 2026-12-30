#pragma once

#include "Files.hpp"
#include "Hyprland.hpp"

// How to start the app behind a window again.
namespace Apps {
    // Set for everything the restore starts, so its windows can be told apart.
    inline const std::string TAG = "HYPRHOME_RESTORE_ID";

    struct Start {
        std::string program; // what ran in the terminal, if anything
        Command     command; // empty: no way to start it
    };

    Start       startOf(const Hyprland::Window& window);
    bool        isTerminal(const std::string& type);
    std::string tagOf(int pid);
    bool        anyWithTag(const std::string& tag);            // is something it started still running
    bool        runsProgram(int pid, const std::string& name); // inside this terminal
}
