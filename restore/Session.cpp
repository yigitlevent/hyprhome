#include "Session.hpp"
#include "Files.hpp"

#include <algorithm>
#include <ctime>
#include <map>

static std::optional<Hyprland::Box> boxIn(const Json& at, const Json& size) {
    if (at.items().size() != 2 || size.items().size() != 2)
        return {};
    return Hyprland::Box{at.items()[0].number(), at.items()[1].number(), size.items()[0].number(), size.items()[1].number()};
}

static Json jsonOf(const Entry& e) {
    Json::Array command;
    for (const auto& word : e.start.command)
        command.emplace_back(word);
    Json::Object out{
        {"address", e.address.empty() ? Json{} : Json{e.address}},
        {"id", e.id.empty() ? Json{} : Json{e.id}},
        {"process", e.process},
        {"class", e.type},
        {"title", e.title},
        {"workspace", e.workspace},
        {"at", e.box ? Json{Json::Array{e.box->x, e.box->y}} : Json{}},
        {"size", e.box ? Json{Json::Array{e.box->w, e.box->h}} : Json{}},
        {"floating", e.floating},
        {"pinned", e.pinned},
        {"fullscreen", e.fullscreen},
        {"run", e.start.program.empty() ? Json{} : Json{e.start.program}},
        {"command", command.empty() ? Json{} : Json{command}},
    };
    if (e.until > 0)
        out.emplace_back("until", e.until);
    return out;
}

Session::Saved Session::load() {
    Saved out;
    Json  saved;
    try {
        saved = Json::parse(Files::read(Files::session()));
    } catch (const std::runtime_error&) { return out; }
    out.instance = saved["instance"].text();
    out.when     = saved["saved"].text("never");
    for (const auto& w : saved["windows"].items()) {
        Entry e{
            .address    = w["address"].text(),
            .id         = w["id"].text(),
            .process    = int(w["process"].number()),
            .type       = w["class"].text(),
            .title      = w["title"].text(),
            .workspace  = w["workspace"].text(),
            .box        = boxIn(w["at"], w["size"]),
            .floating   = w["floating"].truth(),
            .pinned     = w["pinned"].truth(),
            .fullscreen = int(w["fullscreen"].number()),
            .start      = {w["run"].text(), {}},
            .until      = w["until"].number(),
            .tag        = "",
        };
        for (const auto& word : w["command"].items())
            e.start.command.push_back(word.text());
        if (!e.type.empty() && !e.workspace.empty())
            out.windows.push_back(std::move(e));
    }
    return out;
}

void Session::write(const std::vector<Entry>& entries) {
    Json::Array windows;
    for (const auto& e : entries)
        windows.push_back(jsonOf(e));
    const auto TIME = std::time(nullptr);
    char       when[32];
    std::strftime(when, sizeof(when), "%F %T", std::localtime(&TIME));
    Files::write(Files::session(), Json{Json::Object{{"instance", instance()}, {"saved", when}, {"windows", windows}}}.dump() + "\n");
}

std::vector<Entry> Session::current(const std::vector<Entry>* pending) {
    std::vector<Entry>                  out;
    std::map<std::string, const Entry*> known;
    const auto                          LAST = load();
    if (LAST.instance == instance()) {
        for (const auto& e : LAST.windows) {
            if (!e.address.empty())
                known[e.address] = &e;
        }
    }
    const auto CANVASES = Hyprland::canvasWorkspaces();
    for (const auto& w : Hyprland::windows()) {
        const auto   IT     = known.find(w.address);
        const Entry* before = IT != known.end() && (IT->second->id.empty() || IT->second->id == w.id) ? IT->second : nullptr; // else a reused address
        Entry        e{
            .address    = w.address,
            .id         = w.id,
            .process    = w.pid,
            .type       = w.type,
            .title      = w.title,
            .workspace  = w.workspace,
            .box        = w.box,
            .floating   = w.floating,
            .pinned     = w.pinned,
            .fullscreen = w.fullscreen,
            .start      = {},
            .tag        = "",
        };
        if (CANVASES.contains(e.workspace)) {
            // Keep the layout from before the canvas. Windows that are new there
            // have none yet.
            const bool KEEP = before && before->workspace == e.workspace;
            e.box           = KEEP ? before->box : std::nullopt;
            e.floating      = KEEP && before->floating;
            e.pinned        = KEEP && before->pinned;
            e.fullscreen    = KEEP ? before->fullscreen : 0;
        }
        // Same conversation as last time: no need to look it up again.
        const auto* SAME = before && before->title == e.title && before->start.program == "opencode" && std::ranges::contains(before->start.command, "-ic") &&
                joinCommand(before->start.command).contains("opencode --session") && Apps::runsProgram(w.pid, "opencode") ?
            before :
            nullptr;
        e.start          = SAME ? SAME->start : Apps::startOf(w);
        out.push_back(std::move(e));
    }
    if (pending)
        out.insert(out.end(), pending->begin(), pending->end());
    else if (LAST.instance == instance()) {
        // Remembered even if you log out before they are here.
        for (const auto& e : LAST.windows) {
            if (e.until > now())
                out.push_back(e);
        }
    }
    return out;
}
