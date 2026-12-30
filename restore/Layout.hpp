#pragma once

#include "Hyprland.hpp"

#include <functional>
#include <memory>
#include <vector>

// How a workspace was split, worked out from where its windows were.
struct Split {
    int                    window = -1;    // for a single window: its number in the list
    bool                   below  = false; // the second one, else beside the first
    double                 ratio  = 1;
    std::unique_ptr<Split> first, second;
};

struct Tile {
    Hyprland::Box box;
    int           window;
};

// Nothing if they overlap or don't fit together.
std::unique_ptr<Split> splitOf(const std::vector<Tile>& tiles);

// The plugin's way of writing it, see readTile() in src/restore/Spots.cpp.
std::string splitText(const Split& split, const std::function<std::string(int)>& addressOf);
