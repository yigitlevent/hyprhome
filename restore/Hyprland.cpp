#include "Hyprland.hpp"
#include "Files.hpp"
#include "Settings.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <regex>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

static int connectTo(const std::string& name) {
    const auto  PATH = Files::runtime() + "/" + name;
    const int   FD   = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
    std::strncpy(address.sun_path, PATH.c_str(), sizeof(address.sun_path) - 1);
    const timeval LIMIT{.tv_sec = 3, .tv_usec = 0};
    setsockopt(FD, SOL_SOCKET, SO_RCVTIMEO, &LIMIT, sizeof(LIMIT));
    setsockopt(FD, SOL_SOCKET, SO_SNDTIMEO, &LIMIT, sizeof(LIMIT));
    if (connect(FD, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
        close(FD);
        throw Hyprland::Gone("Hyprland does not answer");
    }
    return FD;
}

std::string Hyprland::request(const std::string& command) {
    const int FD = connectTo(".socket.sock");
    for (size_t sent = 0; sent < command.size();) {
        const auto SIZE = send(FD, command.data() + sent, command.size() - sent, MSG_NOSIGNAL);
        if (SIZE <= 0) {
            close(FD);
            throw Gone("Hyprland does not answer");
        }
        sent += SIZE;
    }
    std::string out;
    char        part[65536];
    while (true) {
        const auto SIZE = recv(FD, part, sizeof(part), 0);
        if (SIZE == 0)
            break;
        if (SIZE < 0) {
            close(FD);
            throw Gone("Hyprland does not answer");
        }
        out.append(part, SIZE);
    }
    close(FD);
    return out;
}

Json Hyprland::query(const std::string& what) {
    return Json::parse(request("j/" + what));
}

static bool succeeded(const std::string& code, std::string reply) {
    while (!reply.empty() && std::isspace(uint8_t(reply.back())))
        reply.pop_back();
    if (reply != "ok")
        say("  ! " + code + " -> " + reply);
    return reply == "ok";
}

bool Hyprland::dispatch(const std::string& code) {
    return succeeded(code, request("dispatch " + code));
}

bool Hyprland::run(const std::string& code) {
    return succeeded(code, request("eval " + code));
}

std::string Hyprland::lua(const std::string& text) {
    std::string out = "\"";
    for (const char C : text) {
        if (C == '\n')
            out += "\\n";
        else if (C == '\r')
            out += "\\r";
        else {
            if (C == '"' || C == '\\')
                out += '\\';
            out += C;
        }
    }
    return out + "\"";
}

std::string Hyprland::moveCode(const std::string& address, const std::string& workspace) {
    return std::format("hl.dsp.window.move({{ workspace = {}, follow = false, window = {} }})", lua(workspace), lua("address:" + address));
}

std::string Hyprland::canvasCode(const std::string& action) {
    return std::format("hl.plugin.spatialoverview._dispatch(\"canvas\", {})", lua(action));
}

static std::string workspaceName(const Json& workspace) {
    const auto NAME = workspace["name"].text();
    return NAME.starts_with("special") || NAME == std::format("{}", workspace["id"].number()) ? NAME : "name:" + NAME;
}

std::vector<Hyprland::Window> Hyprland::everyWindow() {
    std::vector<Window> out;
    const auto          CLIENTS = query("clients");
    for (const auto& c : CLIENTS.items()) {
        if (!c["mapped"].truth() || c["pid"].number() <= 0 || c["class"].text().empty() || c["at"].items().size() != 2 || c["size"].items().size() != 2)
            continue;
        const auto& AT   = c["at"].items();
        const auto& SIZE = c["size"].items();
        out.push_back({.address    = c["address"].text(),
                       .id         = c["stableId"].isText() ? c["stableId"].text() : std::format("{}", c["stableId"].number()),
                       .type       = c["class"].text(),
                       .title      = c["title"].text(),
                       .workspace  = workspaceName(c["workspace"]),
                       .pid        = int(c["pid"].number()),
                       .fullscreen = int(c["fullscreen"].number()),
                       .box        = {AT[0].number(), AT[1].number(), SIZE[0].number(), SIZE[1].number()},
                       .floating   = c["floating"].truth(),
                       .pinned     = c["pinned"].truth()});
    }
    return out;
}

std::vector<Hyprland::Window> Hyprland::worthSaving(std::vector<Window> all) {
    // Games, pickers, password and portal dialogs, private browsing.
    static const std::regex TYPES{R"(^(steam_app_.*|gamescope|rofi|fuzzel|hyprhome-spot|hyprland-run|hyprpolkitagent|org\.hyprland\..*|xdg-desktop-portal.*|)"
                                  R"(org\.freedesktop\.impl\.portal.*|xwaylandvideobridge|pinentry.*|gcr-prompter)$)",
                                  std::regex::icase};
    static const std::regex TITLES{"private browsing|incognito|inprivate", std::regex::icase};
    std::erase_if(all, [](const auto& w) { return std::regex_match(w.type, TYPES) || std::regex_search(w.title, TITLES) || Settings::get().skips(w.type); });
    return all;
}

std::vector<Hyprland::Window> Hyprland::windows() {
    return worthSaving(everyWindow());
}

std::vector<Hyprland::Window> Hyprland::spots(const std::vector<Window>& all) {
    std::vector<Window> out;
    std::ranges::copy_if(all, std::back_inserter(out), [](const auto& w) { return w.type == "hyprhome-spot" && w.pid == getpid(); });
    return out;
}

std::set<std::string> Hyprland::canvasWorkspaces() {
    std::set<std::string> screens, out;
    try {
        const auto STATE = Json::parse(request("spatialoverview"));
        for (const auto& screen : STATE["screens"].items())
            screens.insert(screen["monitor"].text());
    } catch (const Gone&) { throw; } catch (const std::runtime_error&) {
        return {}; // no canvas plugin
    }
    if (screens.empty())
        return {};
    const auto WORKSPACES = query("workspaces");
    for (const auto& w : WORKSPACES.items()) {
        if (screens.contains(w["monitor"].text()))
            out.insert(workspaceName(w));
    }
    return out;
}

int Hyprland::listen() {
    return connectTo(".socket2.sock");
}
