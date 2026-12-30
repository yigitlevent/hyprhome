#include "Restore.hpp"
#include "Layout.hpp"
#include "Settings.hpp"

#include <algorithm>
#include <cmath>
#include <format>

static constexpr double RESTORE_LIMIT = 150; // seconds until slow apps no longer hold up the rest
static constexpr double QUIET         = 10;  // restored once nothing has changed for this long
static constexpr double LATE          = 600; // place windows that turn up late for this long,
static constexpr double LATE_QUIET    = 180; // or until all are here and nothing changed for this long
static constexpr double SPLASH        = 60;  // a window that closes this soon was only a startup window
static constexpr double STARTED       = 10;  // an app is up once all its windows have been open for this long
static constexpr double CLOSED        = 6;   // a gap left by a window that was open for a while stays this long
static constexpr double EXTRA_WAIT    = 4;   // an app gets this long to reopen its other windows itself

static const std::string PARKING = "special:hyprhome-restore";

// Spots are never seen, focused or animated, and start out parked.
static const std::string SPOT_RULE = R"(hl.window_rule({ name = "hyprhome-spot", match = { class = "^hyprhome-spot$" }, )"
                                     R"(workspace = ")" +
    PARKING + R"( silent", no_focus = true, no_initial_focus = true, no_anim = true, no_shadow = true, no_blur = true, border_size = 0, rounding = 0 }))";

// A made-up place to the right of everything tiled on a workspace.
static Hyprland::Box beside(const std::vector<Entry>& entries, const Entry& entry) {
    double left = INFINITY, top = INFINITY, right = -INFINITY, bottom = -INFINITY;
    for (const auto& e : entries) {
        if (&e == &entry || e.workspace != entry.workspace || !e.tiled() || !e.box)
            continue;
        left   = std::min(left, e.box->x);
        top    = std::min(top, e.box->y);
        right  = std::max(right, e.box->x + e.box->w);
        bottom = std::max(bottom, e.box->y + e.box->h);
    }
    return left < right ? Hyprland::Box{right + 10, top, right - left, bottom - top} : Hyprland::Box{0, 0, 1000, 1000};
}

Restore::Restore(int events) : m_events(events) {
    auto entries = Session::load().windows;
    for (auto& e : entries) {
        e.until = 0;
        if (!e.box) // opened on the canvas, so it never had a place
            e.box = beside(entries, e);
        // One launch per process; apps with a fixed command are one app.
        e.tag = Settings::get().commands.contains(e.type) ? e.type : std::to_string(e.process);
    }
    std::set<std::string> impossible;
    for (const auto& e : entries) {
        if (e.start.command.empty() && impossible.insert(e.tag).second)
            say(std::format("no way to reopen {} ({})", e.type, e.title));
    }
    for (auto& e : entries) {
        if (impossible.contains(e.tag))
            continue;
        m_launches.try_emplace(e.tag, int(m_entries.size()));
        m_entries.push_back(std::move(e));
    }
    for (const auto& w : Hyprland::windows())
        m_ignore.insert(w.address);
    m_began = m_lastChange = now();
}

// ---- the places

// Splits every workspace the way it was, with a spot in place of each window.
void Restore::holdPlaces() {
    std::map<std::string, std::vector<Tile>> tiles;
    for (int i = 0; i < int(m_entries.size()); ++i) {
        if (m_entries[i].tiled())
            tiles[m_entries[i].workspace].push_back({*m_entries[i].box, i});
    }
    std::map<std::string, std::unique_ptr<Split>> splits;
    for (const auto& [workspace, windows] : tiles) {
        if (windows.size() < 2)
            continue;
        if (auto split = splitOf(windows))
            splits[workspace] = std::move(split);
        else
            say(std::format("workspace {}: can't work out how it was split", workspace));
    }
    if (splits.empty() || !m_spots.works() || Settings::get().wait <= 0 || !Hyprland::run(SPOT_RULE)) {
        for (const auto& [workspace, _] : splits)
            m_loose.insert(workspace);
        return;
    }
    m_settings = Files::read(Files::runtime() + "/hyprhome-restore.json");

    size_t count = 0;
    for (const auto& [workspace, _] : splits) {
        for (const auto& tile : tiles[workspace]) {
            m_spots.open(tile.window);
            m_spotFor[tile.window] = tile.window;
            ++count;
        }
    }
    for (const double END = now() + 3; now() < END && m_spotAddress.size() < count;) {
        m_spots.wait(50, m_events);
        for (const auto& w : Hyprland::spots(Hyprland::everyWindow())) {
            for (const auto& [i, number] : m_spotFor) {
                if (w.title == Spots::titleOf(number))
                    m_spotAddress[number] = w.address;
            }
        }
    }

    for (const auto& [workspace, split] : splits) {
        std::string code;
        bool        ready = true;
        for (const auto& tile : tiles[workspace]) {
            ready = ready && m_spotAddress.contains(tile.window);
            code += "hl.dispatch(" + Hyprland::moveCode(m_spotAddress[tile.window], workspace) + "); ";
        }
        code += Hyprland::canvasCode("tile " + splitText(*split, [this](int i) { return m_spotAddress[i]; }));
        if (ready && Hyprland::run(code)) {
            for (const auto& tile : tiles[workspace])
                m_place[tile.window] = m_spotAddress[tile.window];
            continue;
        }
        say(std::format("workspace {}: can't keep the places free, arranging it afterwards", workspace));
        for (const auto& tile : tiles[workspace])
            release(tile.window);
        m_loose.insert(workspace);
    }
}

bool Restore::holds(int i) const {
    const auto SPOT = m_spotFor.find(i);
    const auto HERE = m_place.find(i);
    return SPOT != m_spotFor.end() && HERE != m_place.end() && m_spots.isOpen(SPOT->second) && m_spotAddress.at(SPOT->second) == HERE->second;
}

// The spot is no longer needed: its place is filled, or nobody is coming.
void Restore::release(int i) {
    const auto IT = m_spotFor.find(i);
    if (IT == m_spotFor.end())
        return;
    if (holds(i)) {
        m_place.erase(i);
        m_shapes.erase(m_entries[i].workspace);
    }
    m_spots.close(IT->second);
    m_spotFor.erase(IT);
}

void Restore::giveUp(int i) {
    m_givenUp.insert(i);
    release(i);
}

// A window that closes again was a startup window, or the user closed it. The
// plugin has already put the spot back in its place.
void Restore::noteClosed(int i) {
    const auto&  E   = m_entries[i];
    const double AGE = now() - m_claims.since[m_claims.window[i]];
    m_sign[E.tag] = m_closed[i] = now();
    m_place.erase(i);
    if (const auto SPOT = m_spotFor.find(i); SPOT != m_spotFor.end())
        m_place[i] = m_spotAddress[SPOT->second];
    if (AGE > SPLASH || Apps::isTerminal(E.type) || m_changed.contains(E.workspace))
        giveUp(i);
    else if (AGE > STARTED)
        m_stayed.insert(i);
}

// All windows of an app that has several are there: none was a startup window.
bool Restore::isUp(const std::string& tag) {
    int count = 0;
    for (int i = 0; i < int(m_entries.size()); ++i) {
        if (m_entries[i].tag != tag || m_givenUp.contains(i))
            continue;
        const auto CLAIM = m_claims.window.find(i);
        if (CLAIM == m_claims.window.end() || now() - m_claims.since[CLAIM->second] < STARTED)
            return false;
        ++count;
    }
    return count > 1;
}

// Lets go of spots that have done their work.
void Restore::letGo() {
    const double WAIT = Settings::get().wait;
    const bool   LOOK = now() - m_lastLook > 1;
    if (LOOK)
        m_lastLook = now();
    for (int i = 0; i < int(m_entries.size()); ++i) {
        const auto& E = m_entries[i];
        if (const auto CLOSED_AT = m_closed.find(i); LOOK && CLOSED_AT != m_closed.end() && !m_claims.window.contains(i) && !m_givenUp.contains(i) &&
            ((m_stayed.contains(i) && now() - CLOSED_AT->second > CLOSED) || (now() - CLOSED_AT->second > 1 && !Apps::anyWithTag(E.tag)))) {
            giveUp(i); // most likely closed by the user, or the whole app is gone
            continue;
        }
        if (!m_spotFor.contains(i))
            continue;
        if (!holds(i)) {
            const auto CLAIM = m_claims.window.find(i);
            if (CLAIM != m_claims.window.end() && (Apps::isTerminal(E.type) || now() - m_claims.since[CLAIM->second] > SPLASH || m_changed.contains(E.workspace) || isUp(E.tag)))
                release(i);
        } else if (now() - std::max(m_began, m_sign[E.tag]) > WAIT || now() - m_began > 2 * WAIT) {
            say("no longer keeping the place of " + nameOf(i));
            release(i);
        }
    }
}

// ---- windows that turn up

void Restore::put(int i, const Window& window) {
    const auto& E = m_entries[i];
    m_closed.erase(i);
    m_stayed.erase(i);
    m_sign[E.tag] = m_lastChange = now();
    m_shapes.erase(E.workspace);
    if (m_place.contains(i)) {
        if (m_place[i] == window.address || trade(i, window))
            return;
        release(i);
    }
    place(E, window);
    if (E.tiled())
        m_loose.insert(E.workspace);
}

// The window and whatever is in its place change places.
bool Restore::trade(int i, const Window& window) {
    const auto  HERE = m_place[i];
    const auto  FROM = std::ranges::find_if(m_place, [&window](const auto& p) { return p.second == window.address; });
    const int   J    = FROM == m_place.end() ? -1 : FROM->first;
    const auto  step = [&](const std::string& other) { return Hyprland::canvasCode("trade " + window.address + " " + other) + "; "; };
    std::string code;
    if (!holds(i)) {
        // Two windows: their spots, still waiting, go along.
        if (!Hyprland::run(step(HERE)))
            return false;
        if (J >= 0) {
            m_place[J]   = HERE;
            const auto A = m_spotFor.extract(i), B = m_spotFor.extract(J);
            if (A)
                m_spotFor[J] = A.mapped();
            if (B)
                m_spotFor[i] = B.mapped();
        }
    } else {
        // Its old place is free again, so that one's spot goes back first.
        const bool BACK = J >= 0 && m_spotFor.contains(J);
        if (BACK)
            code += step(m_spotAddress[m_spotFor[J]]);
        code += step(HERE) + "hl.dispatch(" + Hyprland::moveCode(HERE, PARKING) + ")";
        if (!Hyprland::run(code))
            return false;
        if (BACK)
            m_place[J] = m_spotAddress[m_spotFor[J]];
        else if (J >= 0)
            m_place.erase(J);
    }
    if (J >= 0)
        m_shapes.erase(m_entries[J].workspace);
    m_place[i] = window.address;
    return true;
}

// Without a spot: to its workspace, and a floating one to its position.
void Restore::place(const Entry& e, Window window) {
    if (!m_canvases.empty()) {
        // A plain move would be undone when the canvas closes.
        const bool NUMBERED = e.workspace.find_first_not_of("0123456789") == std::string::npos;
        if (!NUMBERED || !Hyprland::run(Hyprland::canvasCode("rehome " + window.address + " " + e.workspace)))
            Hyprland::dispatch(Hyprland::moveCode(window.address, e.workspace));
        for (const auto& w : Hyprland::windows()) {
            if (w.address == window.address)
                window = w;
        }
    } else if (window.workspace != e.workspace)
        Hyprland::dispatch(Hyprland::moveCode(window.address, e.workspace));
    if (e.tiled() || m_canvases.contains(e.workspace))
        return;
    const auto TARGET = Hyprland::lua("address:" + window.address);
    if (!window.floating)
        Hyprland::dispatch(std::format("hl.dsp.window.float({{ action = \"enable\", window = {} }})", TARGET));
    Hyprland::dispatch(std::format("hl.dsp.window.resize({{ x = {}, y = {}, window = {} }})", e.box->w, e.box->h, TARGET));
    Hyprland::dispatch(std::format("hl.dsp.window.move({{ x = {}, y = {}, window = {} }})", e.box->x, e.box->y, TARGET));
    if (e.pinned && !window.pinned)
        Hyprland::dispatch(std::format("hl.dsp.window.pin({{ action = \"enable\", window = {} }})", TARGET));
}

// Opens windows their app does not bring back by itself, once it is up.
void Restore::askForMore() {
    for (const int i : missing()) {
        const auto& E     = m_entries[i];
        const auto* EXTRA = Settings::get().extra(E.type, E.title);
        if (!EXTRA || m_asked.contains(i))
            continue;
        double up = 0;
        for (const auto& [j, address] : m_claims.window) {
            if (m_entries[j].tag == E.tag)
                up = std::max(up, m_claims.since[address]);
        }
        if (up == 0 || now() - up <= EXTRA_WAIT)
            continue;
        m_asked.insert(i);
        m_sign[E.tag] = m_lastChange = now();
        start(i, EXTRA->command);
    }
}

// ---- workspaces where a place was not kept

// Has the user moved or resized anything there? Then it is theirs.
void Restore::noteChanges(const std::vector<Window>& all) {
    std::map<std::string, Shape> shapes;
    std::set<std::string>        covered;
    for (const auto& w : all) {
        if (w.fullscreen)
            covered.insert(w.workspace);
        if (!w.floating)
            shapes[w.workspace][w.address] = w.box;
    }
    for (auto& [workspace, shape] : shapes) {
        if (covered.contains(workspace) || m_canvases.contains(workspace))
            continue;
        // As parts of the whole, so a bar that appears changes nothing.
        double left = INFINITY, top = INFINITY, right = -INFINITY, bottom = -INFINITY;
        for (const auto& [_, b] : shape) {
            left   = std::min(left, b.x);
            top    = std::min(top, b.y);
            right  = std::max(right, b.x + b.w);
            bottom = std::max(bottom, b.y + b.h);
        }
        const double W = std::max(right - left, 1.0), H = std::max(bottom - top, 1.0);
        for (auto& [_, b] : shape)
            b = {(b.x - left) / W, (b.y - top) / H, b.w / W, b.h / H};

        // Compared with the last time the same windows were there: one that is
        // being dragged is not for a moment.
        std::set<std::string> who;
        for (const auto& [address, _] : shape)
            who.insert(address);
        auto&      known  = m_shapes[workspace];
        const auto BEFORE = known.find(who);
        if (BEFORE != known.end()) {
            const bool SAME = std::ranges::all_of(shape, [&](const auto& entry) {
                const auto &A = BEFORE->second.at(entry.first), &B = entry.second;
                return std::max({std::abs(A.x - B.x), std::abs(A.y - B.y), std::abs(A.w - B.w), std::abs(A.h - B.h)}) < 0.02;
            });
            if (!SAME && m_changed.insert(workspace).second)
                say(std::format("workspace {}: you changed the layout, leaving it alone from now on", workspace));
        }
        known[who] = shape;
    }
}

// Nothing has changed there for a moment, whatever slow apps on other
// workspaces are doing.
bool Restore::settled(const std::string& workspace, const std::vector<Window>& open) {
    std::set<std::string> here;
    for (const auto& w : open) {
        if (w.workspace == workspace)
            here.insert(w.address);
    }
    auto& [before, when] = m_busy[workspace];
    if (here != before || when == 0) {
        before = here;
        when   = now();
    }
    // Which of an app's windows is which only shows once they have titles.
    const bool UNSURE = std::ranges::any_of(tiledOn(workspace), [this](int i) { return std::ranges::count(m_entries, m_entries[i].tag, &Entry::tag) > 1; });
    return now() - when > (UNSURE ? 1.5 : 0.4);
}

void Restore::arrange(const std::string& workspace, const std::vector<Window>& all) {
    m_loose.erase(workspace);
    std::vector<Tile>          tiles;
    std::map<int, std::string> address;
    std::set<std::string>      ours, here;
    for (const int i : tiledOn(workspace)) {
        if (holds(i))
            address[i] = m_place[i];
        else if (m_claims.window.contains(i))
            address[i] = m_claims.window[i];
        else
            continue;
        tiles.push_back({*m_entries[i].box, i});
        ours.insert(address[i]);
    }
    if (tiles.size() < 2 || m_changed.contains(workspace))
        return;
    for (const auto& w : all) {
        if (w.workspace == workspace && !w.floating)
            here.insert(w.address);
    }
    if (here != ours && !m_canvases.contains(workspace))
        return say(std::format("workspace {}: other windows are open there, layout left alone", workspace));
    const auto SPLIT = splitOf(tiles);
    if (!SPLIT || !Hyprland::run(Hyprland::canvasCode("tile " + splitText(*SPLIT, [&address](int i) { return address[i]; }))))
        return say(std::format("workspace {}: can't rebuild this layout, left alone", workspace));
    for (const auto& [i, a] : address)
        m_place[i] = a;
    m_shapes.erase(workspace);
    say(std::format("workspace {}: arranged {} windows", workspace, tiles.size()));
}

// ---- the whole

void Restore::launch() {
    for (const auto& [tag, i] : m_launches) {
        Command command{"env", Apps::TAG + "=" + tag};
        command.insert(command.end(), m_entries[i].start.command.begin(), m_entries[i].start.command.end());
        start(i, command);
    }
}

// Where places are kept, windows open out of sight first: next to its place, a
// window would push its neighbours aside for a moment. Should this program not
// be there to fetch it, the plugin does (see src/restore/Spots.cpp).
void Restore::start(int i, const Command& command) {
    const bool KEPT = std::ranges::any_of(m_spotFor, [&](const auto& spot) { return m_entries[spot.first].tag == m_entries[i].tag; });
    Hyprland::dispatch(
        std::format("hl.dsp.exec_cmd({}, {{ workspace = {} }})", Hyprland::lua(joinCommand(command)), Hyprland::lua((KEPT ? PARKING : m_entries[i].workspace) + " silent")));
}

// Windows nobody has a place for, such as dialogs, come to where their app is.
void Restore::unpark(const std::vector<Window>& all) {
    for (const auto& w : all) {
        if (w.workspace != PARKING || w.type == "hyprhome-spot" || m_claims.taken(w.address))
            continue;
        const auto LAUNCH = m_launches.find(Apps::tagOf(w.pid));
        Hyprland::dispatch(Hyprland::moveCode(w.address, LAUNCH == m_launches.end() ? "+0" : m_entries[LAUNCH->second].workspace));
    }
}

// Places windows that have turned up. True if there were any.
bool Restore::step() {
    // A config reload forgets the rule.
    if (const auto TEXT = Files::read(Files::runtime() + "/hyprhome-restore.json"); !m_spots.none() && TEXT != m_settings) {
        m_settings = TEXT;
        Hyprland::run(SPOT_RULE);
    }
    const auto ALL  = Hyprland::everyWindow();
    auto       open = Hyprland::worthSaving(ALL);
    std::erase_if(open, [this](const auto& w) { return m_ignore.contains(w.address); });
    std::map<std::string, const Window*> live;
    std::set<std::string>                seen;
    for (const auto& w : open) {
        live[w.address] = &w;
        seen.insert(w.address);
    }
    if (seen != m_seen) {
        m_seen       = seen;
        m_lastChange = now();
    }
    m_canvases = Hyprland::canvasWorkspaces();

    // A new window can get the address of one that has just closed.
    std::vector<int> gone;
    for (const auto& [i, address] : m_claims.window) {
        if (!live.contains(address) || live[address]->id != m_ids[address])
            gone.push_back(i);
    }
    for (const int i : gone) {
        noteClosed(i);
        m_claims.since.erase(m_claims.window[i]);
        m_claims.window.erase(i);
    }

    const auto FRESH = m_claims.update(m_entries, open, m_canvases);
    m_ids.clear();
    for (const auto& [i, address] : m_claims.window) {
        m_ids[address] = live[address]->id;
        m_givenUp.erase(i);
    }
    for (const int i : FRESH)
        put(i, *live[m_claims.window[i]]);
    unpark(ALL);
    askForMore();
    letGo();
    if (!FRESH.empty())
        return true;

    noteChanges(ALL);
    for (const auto& workspace : std::set{m_loose}) {
        const bool COMPLETE = std::ranges::all_of(tiledOn(workspace), [this](int i) { return holds(i) || m_claims.window.contains(i); });
        if (settled(workspace, open) && (COMPLETE || m_finished))
            arrange(workspace, ALL);
    }
    return false;
}

void Restore::run() {
    say(std::format("restoring {} windows", m_entries.size()));
    holdPlaces();
    m_began = m_lastChange = now();
    launch();
    while (now() - m_began < RESTORE_LIMIT) {
        m_spots.wait(200, m_events);
        step();
        std::set<std::string> here;
        for (const auto& [i, _] : m_claims.window)
            here.insert(m_entries[i].tag);
        if (now() - m_lastChange > QUIET && here.size() >= m_launches.size())
            break;
    }
    m_finished = true;
    step();
    for (const auto& [i, address] : m_claims.window) {
        const auto& E = m_entries[i];
        if (E.fullscreen && !m_canvases.contains(E.workspace))
            Hyprland::dispatch(std::format("hl.dsp.window.fullscreen({{ mode = \"{}\", action = \"set\", window = {} }})", E.fullscreen & 2 ? "fullscreen" : "maximized",
                                           Hyprland::lua("address:" + address)));
    }
    save();
    for (const int i : missing())
        say("still waiting for " + nameOf(i));
    say(std::format("restored {} of {} in {:.0f}s", m_claims.window.size(), m_entries.size(), now() - m_began));
}

// Some apps take their time or open in steps (Steam updates itself, shows a
// small window, then its real one). Those are placed when they turn up.
bool Restore::watch(double until) {
    bool placed = false;
    while (active() && now() < until) {
        const auto BEFORE = m_claims.window;
        if (step()) {
            for (const auto& [i, address] : m_claims.window) {
                if (std::ranges::none_of(BEFORE, [&address](const auto& claim) { return claim.second == address; }))
                    say("placed late: " + nameOf(i));
            }
            save();
            placed = true;
        }
        m_spots.wait(400, m_events);
    }
    return placed;
}

bool Restore::active() {
    return now() - m_began < LATE && (!m_spotFor.empty() || !m_loose.empty() || !missing().empty() || now() - m_lastChange < LATE_QUIET);
}

std::vector<int> Restore::missing() const {
    std::vector<int> out;
    for (int i = 0; i < int(m_entries.size()); ++i) {
        if (!m_claims.window.contains(i) && !m_givenUp.contains(i))
            out.push_back(i);
    }
    return out;
}

std::vector<int> Restore::tiledOn(const std::string& workspace) const {
    std::vector<int> out;
    for (int i = 0; i < int(m_entries.size()); ++i) {
        if (m_entries[i].tiled() && m_entries[i].workspace == workspace && !m_givenUp.contains(i))
            out.push_back(i);
    }
    return out;
}

std::string Restore::nameOf(int i) const {
    return std::format("{} ({}) on {}", m_entries[i].type, m_entries[i].title, m_entries[i].workspace);
}

// ---- saving meanwhile

std::vector<Entry> Restore::pending() {
    std::vector<Entry> out;
    if (!active())
        return out;
    std::map<std::string, int> process;
    for (const auto& w : Hyprland::windows()) {
        for (const auto& [i, address] : m_claims.window) {
            if (address == w.address)
                process[m_entries[i].tag] = w.pid;
        }
    }
    for (const int i : missing()) {
        auto e    = m_entries[i];
        e.address = e.id = "";
        e.until          = m_began + LATE;
        if (process.contains(e.tag))
            e.process = process[e.tag];
        out.push_back(std::move(e));
    }
    return out;
}

void Restore::save() {
    std::vector<Entry> out;
    for (const auto& w : Hyprland::windows()) {
        for (const auto& [i, address] : m_claims.window) {
            if (address != w.address)
                continue;
            auto e    = m_entries[i];
            e.address = address;
            e.id      = w.id;
            e.process = w.pid;
            out.push_back(std::move(e));
        }
    }
    for (auto& e : pending())
        out.push_back(std::move(e));
    Session::write(out);
}

void Restore::correct(std::vector<Entry>& entries) {
    // Its neighbours have spread over the empty place, but should not keep it.
    for (const int i : missing()) {
        const auto& MISSING = m_entries[i];
        if (!MISSING.tiled() || holds(i) || m_changed.contains(MISSING.workspace))
            continue;
        for (const int j : tiledOn(MISSING.workspace)) {
            const auto CLAIM = m_claims.window.find(j);
            const auto IT    = CLAIM == m_claims.window.end() ? entries.end() : std::ranges::find(entries, CLAIM->second, &Entry::address);
            if (IT != entries.end() && IT->workspace == MISSING.workspace && IT->tiled())
                IT->box = m_entries[j].box;
        }
    }
}
