#include "Apps.hpp"
#include "Settings.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <regex>
#include <sstream>

static std::vector<std::string> parts(const std::string& text) {
    std::vector<std::string> out;
    std::stringstream        in{text};
    std::string              part;
    while (std::getline(in, part, '\0')) {
        if (!part.empty())
            out.push_back(part);
    }
    return out;
}

static std::string ofProcess(int pid, const std::string& file) {
    return Files::read(std::format("/proc/{}/{}", pid, file));
}

static Command argumentsOf(int pid) {
    auto out = parts(ofProcess(pid, "cmdline"));
    // Electron and Chromium rewrite their command line into a single string.
    if (out.size() == 1 && out[0].contains(' ') && !std::filesystem::exists(out[0]))
        out = splitCommand(out[0]);
    return out;
}

static std::string variableOf(int pid, const std::string& name) {
    for (const auto& entry : parts(ofProcess(pid, "environ"))) {
        if (entry.starts_with(name + "="))
            return entry.substr(name.size() + 1);
    }
    return "";
}

static std::vector<int> childrenOf(int pid) {
    std::vector<int> out;
    std::error_code  error;
    for (const auto& task : std::filesystem::directory_iterator{std::format("/proc/{}/task", pid), error}) {
        std::stringstream in{Files::read(task.path().string() + "/children")};
        for (int child; in >> child;)
            out.push_back(child);
    }
    return out;
}

static std::string nameOf(int pid) {
    auto name = ofProcess(pid, "comm");
    while (!name.empty() && std::isspace(uint8_t(name.back())))
        name.pop_back();
    return name;
}

static std::string folderOf(int pid) {
    std::error_code error;
    const auto      PATH = std::filesystem::read_symlink(std::format("/proc/{}/cwd", pid), error);
    return !error && std::filesystem::is_directory(PATH, error) ? PATH.string() : "";
}

// The conversation named in the window title ("OC | name"). It can belong to
// another folder than the one opencode runs in, so all of them are searched,
// without the archived ones. An opencode that can't do that lists its folder's.
static Command opencodeCommand(const std::string& title, const std::string& folder) {
    if (!title.starts_with("OC | "))
        return {"opencode"}; // nothing has been said in it yet
    auto name = title.substr(5);
    while (!name.empty() && name.back() == ' ')
        name.pop_back();
    auto start = name; // long names are cut short
    for (const std::string end : {"...", "…"}) {
        if (start.ends_with(end))
            start.resize(start.size() - end.size());
    }
    static const Command ALL    = {"opencode", "api", "get", "/api/session?archived=false&parentID=null&limit=500"};
    static const Command FOLDER = {"opencode", "session", "list", "--format", "json"};
    for (const auto& command : {ALL, FOLDER}) {
        try {
            const auto  REPLY    = Json::parse(runAndRead(command, folder, 3));
            const auto& SESSIONS = REPLY["data"].isNull() ? REPLY : REPLY["data"];
            for (const auto& session : SESSIONS.items()) {
                const auto TITLE = session["title"].text();
                if (TITLE == name || (start != name && TITLE.starts_with(start)))
                    return {"opencode", "--session", session["id"].text()};
            }
            if (!SESSIONS.items().empty())
                break;
        } catch (const std::runtime_error&) {}
    }
    return {"opencode"}; // not "the last one": that can be any other
}

static Apps::Start startOfTerminal(const Hyprland::Window& window) {
    std::string folder, program;
    Command     command;
    const auto& KNOWN  = Settings::get().terminalPrograms;
    auto        inside = childrenOf(window.pid);
    std::erase_if(inside, [](int pid) { return nameOf(pid) == "kitten"; });
    const auto SHELL = std::ranges::find_if(inside, [](int pid) {
        const auto NAME = nameOf(pid);
        return NAME == "zsh" || NAME == "bash" || NAME == "fish" || NAME == "sh";
    });
    if (SHELL != inside.end()) {
        folder             = folderOf(*SHELL);
        const auto RUNNING = childrenOf(*SHELL);
        inside.insert(inside.begin(), RUNNING.begin(), RUNNING.end());
    }
    for (const int pid : inside) {
        const auto NAME = nameOf(pid);
        const auto IT   = KNOWN.find(NAME);
        if (IT == KNOWN.end())
            continue;
        program = NAME;
        folder  = folderOf(pid);
        if (folder.empty())
            folder = Files::home();
        if (IT->second)
            command = NAME == "opencode" ? opencodeCommand(window.title, folder) : *IT->second;
        else {
            command = argumentsOf(pid);
            command.resize(std::max<size_t>(command.size(), 1));
            command[0] = NAME;
        }
        break;
    }
    if (folder.empty())
        folder = Files::home();
    if (command.empty())
        return {"", {"kitty", "-d", folder}};
    // Quitting the program leaves a normal shell behind.
    const char*       VARIABLE = std::getenv("SHELL");
    const std::string LOGIN    = VARIABLE && *VARIABLE ? VARIABLE : "/bin/sh";
    return {program, {"kitty", "-d", folder, LOGIN, "-ic", joinCommand(command) + "; exec " + LOGIN}};
}

static Command commandOfApp(const Hyprland::Window& window) {
    const auto& COMMANDS = Settings::get().commands;
    if (const auto IT = COMMANDS.find(window.type); IT != COMMANDS.end())
        return IT->second;

    std::stringstream flatpak{ofProcess(window.pid, "root/.flatpak-info")};
    for (std::string line; std::getline(flatpak, line);) {
        if (line.starts_with("name="))
            return {"flatpak", "run", line.substr(5)};
    }

    auto command = argumentsOf(window.pid);
    if (command.empty())
        return {};
    if (const auto IMAGE = variableOf(window.pid, "APPIMAGE"); !IMAGE.empty() && std::filesystem::exists(IMAGE) && command[0].contains("/.mount_"))
        return {IMAGE};
    std::erase(command, "--gapplication-service");

    // Browsers bring back their own tabs, so links they were started with are
    // dropped.
    static const std::regex BROWSER{"firefox|librewolf|zen|chrom|brave|vivaldi", std::regex::icase}, CHROMIUM{"chrom|brave|vivaldi", std::regex::icase};
    if (command.size() > 1 && std::regex_search(window.type, BROWSER)) {
        static const Command LINKS = {"--new-window", "--new-tab", "-new-window", "-new-tab", "-url", "--url", "-osint"};
        command.erase(std::remove_if(command.begin() + 1, command.end(),
                                     [](const auto& word) { return !word.starts_with("--app=") && (word.contains("://") || std::ranges::contains(LINKS, word)); }),
                      command.end());
    }
    if (!command.empty() && std::regex_search(window.type, CHROMIUM) && !std::ranges::contains(command, "--restore-last-session"))
        command.push_back("--restore-last-session");
    return !command.empty() && !command[0].starts_with('.') && isProgram(command[0]) ? command : Command{};
}

Apps::Start Apps::startOf(const Hyprland::Window& window) {
    return isTerminal(window.type) ? startOfTerminal(window) : Start{"", commandOfApp(window)};
}

bool Apps::isTerminal(const std::string& type) {
    return type == "kitty";
}

std::string Apps::tagOf(int pid) {
    return variableOf(pid, TAG);
}

bool Apps::anyWithTag(const std::string& tag) {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator{"/proc", error}) {
        const auto NAME = entry.path().filename().string();
        if (NAME.find_first_not_of("0123456789") == std::string::npos && tagOf(std::atoi(NAME.c_str())) == tag)
            return true;
    }
    return false;
}

bool Apps::runsProgram(int pid, const std::string& name) {
    return std::ranges::any_of(childrenOf(pid), [&name](int shell) { return std::ranges::any_of(childrenOf(shell), [&name](int program) { return nameOf(program) == name; }); });
}
