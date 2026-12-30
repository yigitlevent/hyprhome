#pragma once

#include "Session.hpp"

#include <map>
#include <set>

// Which open window is which saved one.
struct Claims {
    std::map<int, std::string>    window; // number of the saved window -> address
    std::map<std::string, double> since;  // address -> when it was first matched

    bool taken(const std::string& address) const;
    // Finds saved windows for new ones, and returns the saved windows that got
    // one (or got another one than before). Forgets windows that have closed.
    std::vector<int> update(const std::vector<Entry>& entries, const std::vector<Hyprland::Window>& open, const std::set<std::string>& canvases);
};
