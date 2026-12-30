#pragma once

#include "Files.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

// What hl.plugin.<name>.restore({ ... }) was given; the plugin writes it down.
struct Settings {
    // A window the app does not reopen by itself, and the command that does.
    struct Extra {
        std::string type, title;
        Command     command;
    };

    // Started again inside the terminal; no command means repeat the old one.
    // Anything else that ran there is not: the terminal opens in its folder.
    std::map<std::string, std::optional<Command>> terminalPrograms;
    std::map<std::string, Command>                commands; // class -> how to start it
    std::vector<Extra>                            windows;
    std::vector<std::string>                      skip;      // classes never saved
    double                                        wait = 60; // seconds to keep the place of a slow app

    bool         skips(const std::string& type) const;
    const Extra* extra(const std::string& type, const std::string& title) const;

    static const Settings& get();
};
