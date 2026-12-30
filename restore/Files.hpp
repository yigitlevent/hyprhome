#pragma once

#include <string>
#include <vector>

// Where things are kept, and small helpers for files, time and commands.

using Command = std::vector<std::string>; // a program and its arguments

namespace Files {
    std::string home();
    std::string state();   // ~/.local/state/hyprhome
    std::string session(); // the saved session in it
    std::string runtime(); // the folder of the running Hyprland
    std::string read(const std::string& path);
    void        write(const std::string& path, const std::string& text); // all or nothing
}

double      now();                           // seconds since 1970
std::string instance();                      // the running Hyprland, or empty
void        say(const std::string& message); // to the log

Command     splitCommand(const std::string& line); // as a shell would
std::string joinCommand(const Command& command);
std::string runAndRead(const Command& command, const std::string& folder, int seconds); // what it printed, empty if it failed
bool        isProgram(const std::string& name);
