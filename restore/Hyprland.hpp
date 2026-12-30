#pragma once

#include "Json.hpp"

#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// Talking to the running Hyprland, and through it to the plugin.
namespace Hyprland {
    // Thrown once Hyprland no longer answers.
    struct Gone : std::runtime_error {
        using std::runtime_error::runtime_error;
    };

    struct Box {
        double x = 0, y = 0, w = 0, h = 0;
    };

    struct Window {
        std::string address, id, type, title, workspace; // type is the app's class
        int         pid = 0, fullscreen = 0;
        Box         box;
        bool        floating = false, pinned = false;
    };

    std::string request(const std::string& command);
    Json        query(const std::string& what);
    bool        dispatch(const std::string& code); // hl.dsp...
    // Lua that runs in one go, so nothing is drawn halfway. Stops at an error.
    bool run(const std::string& code);

    std::string lua(const std::string& text); // as a Lua string
    std::string moveCode(const std::string& address, const std::string& workspace);
    std::string canvasCode(const std::string& action);

    std::vector<Window> everyWindow();
    std::vector<Window> worthSaving(std::vector<Window> all);
    std::vector<Window> windows();                             // those of them that are open
    std::vector<Window> spots(const std::vector<Window>& all); // see Spots.hpp
    // Workspaces shown on a screen with an open canvas. Its windows float, so
    // where they are says nothing about the layout.
    std::set<std::string> canvasWorkspaces();

    int listen(); // a socket that has something to read when anything changes
}
