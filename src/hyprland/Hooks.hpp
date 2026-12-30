#pragma once

#include <string>

// Finds the functions to hook; throws when Hyprland does not have one of them.
void createHooks();
void notifyFailure(const std::string& reason);

// While true, Hyprland's own workspace drawing runs instead of the canvas.
extern bool renderingOverview;
