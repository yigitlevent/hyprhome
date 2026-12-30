#include "Settings.hpp"
#include "Json.hpp"

#include <algorithm>
#include <stdexcept>

static Command commandIn(const Json& value) {
    if (value.isText())
        return splitCommand(value.text());
    Command out;
    for (const auto& word : value.items())
        out.push_back(word.text());
    return out;
}

static Settings readSettings(const std::string& text) {
    Settings out;
    for (const auto* program : {"btop", "htop", "nvtop", "nvim", "vim", "yazi", "lazygit"})
        out.terminalPrograms[program] = std::nullopt;
    out.terminalPrograms["opencode"] = Command{"opencode", "--continue"}; // or the exact conversation, see Apps.cpp
    out.terminalPrograms["claude"]   = Command{"claude", "--continue"};
    if (text.empty())
        return out;

    Json given;
    try {
        given = Json::parse(text);
    } catch (const std::runtime_error& e) {
        say(std::string{"settings: "} + e.what());
        return out;
    }
    for (const auto& [name, value] : given["terminal_programs"].members()) {
        if (!value.truth())
            out.terminalPrograms.erase(name);
        else if (const auto COMMAND = commandIn(value); COMMAND.empty())
            out.terminalPrograms[name] = std::nullopt;
        else
            out.terminalPrograms[name] = COMMAND;
    }
    for (const auto& [type, value] : given["commands"].members()) {
        if (const auto COMMAND = commandIn(value); !COMMAND.empty())
            out.commands[type] = COMMAND;
    }
    for (const auto& window : given["windows"].items()) {
        if (const auto COMMAND = commandIn(window["command"]); !COMMAND.empty())
            out.windows.push_back({window["class"].text(), window["title"].text(), COMMAND});
    }
    for (const auto& type : given["skip"].items())
        out.skip.push_back(type.text());
    out.wait = std::clamp(given["wait"].number(out.wait), 0.0, 600.0);
    return out;
}

bool Settings::skips(const std::string& type) const {
    return std::ranges::contains(skip, type);
}

const Settings::Extra* Settings::extra(const std::string& type, const std::string& title) const {
    const auto IT = std::ranges::find_if(windows, [&](const auto& w) { return w.type == type && w.title == title; });
    return IT == windows.end() ? nullptr : &*IT;
}

const Settings& Settings::get() {
    static std::string last;
    static Settings    settings = readSettings("");
    // A config reload can change them.
    if (const auto TEXT = Files::read(Files::runtime() + "/hyprhome-restore.json"); TEXT != last) {
        last     = TEXT;
        settings = readSettings(TEXT);
    }
    return settings;
}
