#define WLR_USE_UNSTABLE

#include "settings/Memory.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/helpers/time/Time.hpp>
#include <hyprland/src/layout/target/Target.hpp>

#include "search/Navigator.hpp"

namespace Hyprhome::Memory {
    namespace {
        struct SEntry {
            std::string klass;
            std::string title;
            CBox        box;
            int64_t     seen = 0;
            std::string monitor;         // empty: saved by an older version
            uint64_t    window  = 0;     // stable id of the open window this entry describes
            bool        claimed = false; // that window came home to it
            bool        recent  = false; // it was open since this login
        };
        struct SAppSize {
            std::string klass;
            Vector2D    size;
            int64_t     seen = 0;
        };

        constexpr size_t MAX_ENTRIES = 96;
        // A window that closes sooner was a startup window.
        constexpr auto BRIEF = std::chrono::seconds(10);

        bool                                          g_loaded = false;
        std::vector<SEntry>                           g_entries;
        std::vector<SAppSize>                         g_sizes;
        Cameras                                       g_cameras;
        std::unordered_map<uint64_t, Time::steady_tp> g_since; // when each open window was first seen

        // Hand-edited or damaged files must never feed NaN, infinity or
        // absurd sizes into window geometry or the camera.
        bool sane(double value, double limit) {
            return std::isfinite(value) && std::abs(value) <= limit;
        }

        bool saneBox(const CBox& box) {
            return sane(box.x, 1e6) && sane(box.y, 1e6) && sane(box.width, 16384) && sane(box.height, 16384) && box.width >= 1 && box.height >= 1;
        }

        bool saneSize(const Vector2D& size) {
            return saneBox(CBox{{}, size});
        }

        std::string clean(std::string value) {
            std::ranges::replace(value, '\t', ' ');
            std::ranges::replace(value, '\n', ' ');
            std::ranges::replace(value, '\r', ' ');
            return value;
        }

        std::string classOf(const PHLWINDOW& window) {
            return clean(window->metadata().appID().empty() ? window->metadata().initialAppID() : window->metadata().appID());
        }

        bool isOpen(uint64_t id) {
            return id && std::ranges::any_of(Desktop::windowState()->windows(), [id](const PHLWINDOW& w) { return w && w->mapped() && w->metadata().stableID() == id; });
        }

        bool isBrief(uint64_t id) {
            const auto IT = g_since.find(id);
            return IT == g_since.end() || Time::steadyNow() - IT->second < BRIEF;
        }

        void storeSize(const std::string& klass, const Vector2D& size) {
            std::erase_if(g_sizes, [&klass](const SAppSize& entry) { return entry.klass == klass; });
            g_sizes.insert(g_sizes.begin(), {.klass = klass, .size = size, .seen = std::time(nullptr)});
            if (g_sizes.size() > MAX_ENTRIES)
                g_sizes.resize(MAX_ENTRIES);
        }

        void load() {
            if (g_loaded)
                return;
            g_loaded = true;

            std::ifstream in{path()};
            std::string   line;
            while (in && std::getline(in, line)) {
                std::vector<std::string> fields;
                std::string              field;
                std::istringstream       stream{line};
                while (std::getline(stream, field, '\t'))
                    fields.push_back(field);
                try {
                    if ((fields.size() == 4 || fields.size() == 5) && fields[0] == "camera") {
                        const Vector2D CAMERA{std::stod(fields[2]), std::stod(fields[3])};
                        const double   ZOOM = fields.size() == 5 ? std::stod(fields[4]) : 0;
                        if (sane(CAMERA.x, 1e6) && sane(CAMERA.y, 1e6))
                            g_cameras[fields[1]] = {.offset = CAMERA, .zoom = sane(ZOOM, 10) && ZOOM > 0 ? ZOOM : 0};
                    } else if (fields.size() == 5 && fields[0] == "app") {
                        const Vector2D SIZE{std::stod(fields[2]), std::stod(fields[3])};
                        if (saneSize(SIZE))
                            g_sizes.push_back({.klass = fields[1], .size = SIZE, .seen = std::stoll(fields[4])});
                    } else if ((fields.size() == 8 || fields.size() == 9) && fields[0] == "window") {
                        const CBox BOX{std::stod(fields[3]), std::stod(fields[4]), std::stod(fields[5]), std::stod(fields[6])};
                        if (saneBox(BOX))
                            g_entries.push_back(
                                {.klass = fields[1], .title = fields[2], .box = BOX, .seen = std::stoll(fields[7]), .monitor = fields.size() == 9 ? fields[8] : ""});
                    }
                } catch (...) {
                    // A damaged line only costs that one window its memory.
                }
            }
        }
    }

    std::string path() {
        std::filesystem::path base;
        if (const char* state = std::getenv("XDG_STATE_HOME"); state && *state)
            base = state;
        else
            base = std::filesystem::path{std::getenv("HOME") ? std::getenv("HOME") : "/tmp"} / ".local" / "state";
        return (base / "hyprhome" / "canvas-memory.tsv").string();
    }

    bool isDialog(const PHLWINDOW& window) {
        const auto TRAITS = window->backend().traits();
        return TRAITS.modal || TRAITS.transient || window->backend().parent();
    }

    bool isFixedSize(const PHLWINDOW& window) {
        const auto TARGET = window->layoutTarget();
        const auto MIN = TARGET ? TARGET->minSize() : std::nullopt, MAX = TARGET ? TARGET->maxSize() : std::nullopt;
        return MIN && MAX && MAX->x > 0 && MAX->y > 0 && MAX->x - MIN->x < 1 && MAX->y - MIN->y < 1;
    }

    std::optional<CBox> claim(const PHLWINDOW& window, const std::string& monitor, bool restoring) {
        if (!window || isDialog(window))
            return std::nullopt;
        load();

        const auto KLASS = classOf(window);
        const auto TITLE = clean(Navigator::displayTitle(window));
        if (KLASS.empty())
            return std::nullopt;

        // A second terminal belongs next to you, not in the old place of
        // another one.
        const bool SECOND = std::ranges::any_of(Desktop::windowState()->windows(), [&](const PHLWINDOW& other) {
            return other && other != window && other->mapped() && classOf(other) == KLASS && !isDialog(other) && !isFixedSize(other);
        });
        if (!restoring && SECOND)
            return std::nullopt;

        SEntry* best = nullptr;
        for (auto& entry : g_entries) {
            // Each screen has a canvas of its own, and so its own places.
            if (entry.klass != KLASS || (!entry.monitor.empty() && entry.monitor != monitor) || isOpen(entry.window))
                continue;
            if ((entry.title != TITLE && isFixedSize(window)) || (SECOND && entry.recent))
                continue;
            const bool EXACT = entry.title == TITLE;
            if (!best || (EXACT && best->title != TITLE) || (EXACT == (best->title == TITLE) && entry.seen > best->seen))
                best = &entry;
        }
        if (!best)
            return std::nullopt;

        best->window  = window->metadata().stableID();
        best->claimed = true;
        g_since.try_emplace(best->window, Time::steadyNow());
        auto box = best->box;
        if (const auto SIZE = restoring && !best->recent ? std::nullopt : appSize(window))
            box = CBox{box.pos(), *SIZE};
        return box;
    }

    void closed(const PHLWINDOW& window) {
        const auto ID = window ? window->metadata().stableID() : 0;
        if (!g_since.contains(ID))
            return;
        if (isBrief(ID))
            std::erase_if(g_entries, [ID](const SEntry& entry) { return entry.window == ID && !entry.claimed; });
        g_since.erase(ID);
    }

    std::optional<Vector2D> appSize(const PHLWINDOW& window) {
        if (!window || isDialog(window) || isFixedSize(window))
            return std::nullopt;
        load();
        const auto KLASS = classOf(window);
        if (const auto IT = std::ranges::find(g_sizes, KLASS, &SAppSize::klass); IT != g_sizes.end())
            return IT->size;
        // Never resized: as big as the one that is open.
        const auto ID = window->metadata().stableID();
        const auto IT =
            std::ranges::find_if(g_entries, [&](const SEntry& entry) { return entry.klass == KLASS && entry.window != ID && isOpen(entry.window) && !isBrief(entry.window); });
        return IT != g_entries.end() ? std::optional{IT->box.size()} : std::nullopt;
    }

    void setAppSize(const PHLWINDOW& window, const Vector2D& size) {
        if (!window || isDialog(window) || isFixedSize(window) || !saneSize(size))
            return;
        load();
        if (const auto KLASS = classOf(window); !KLASS.empty())
            storeSize(KLASS, size);
    }

    std::optional<SCamera> camera(const std::string& monitor) {
        load();
        if (const auto IT = g_cameras.find(monitor); IT != g_cameras.end())
            return IT->second;
        return std::nullopt;
    }

    static void write() {
        std::error_code error;
        std::filesystem::create_directories(std::filesystem::path{path()}.parent_path(), error);
        const auto    TEMPORARY = path() + ".next";
        std::ofstream out{TEMPORARY, std::ios::trunc};
        if (!out)
            return;
        out << std::fixed << std::setprecision(1) << "# hyprhome canvas memory v1\n";
        for (const auto& [monitor, camera] : g_cameras)
            out << "camera\t" << clean(monitor) << '\t' << camera.offset.x << '\t' << camera.offset.y << '\t' << std::setprecision(3) << camera.zoom << std::setprecision(1)
                << '\n';
        for (const auto& entry : g_sizes)
            out << "app\t" << entry.klass << '\t' << entry.size.x << '\t' << entry.size.y << '\t' << entry.seen << '\n';
        for (const auto& entry : g_entries)
            out << "window\t" << entry.klass << '\t' << entry.title << '\t' << entry.box.x << '\t' << entry.box.y << '\t' << entry.box.width << '\t' << entry.box.height << '\t'
                << entry.seen << '\t' << clean(entry.monitor) << '\n';
        out.close();
        if (out)
            std::filesystem::rename(TEMPORARY, path(), error);
    }

    static void noteCameras(const Cameras& cameras) {
        for (const auto& [monitor, camera] : cameras) {
            if (sane(camera.offset.x, 1e6) && sane(camera.offset.y, 1e6))
                g_cameras[monitor] = camera;
        }
    }

    void saveCameras(const Cameras& cameras) {
        load();
        noteCameras(cameras);
        write();
    }

    void save(const std::vector<SWindowPlacement>& windows, const Cameras& cameras) {
        load();
        const int64_t NOW = std::time(nullptr);

        std::vector<SEntry> next;
        next.reserve(windows.size() + g_entries.size());
        for (const auto& placement : windows) {
            if (!placement.window || !saneBox(placement.box) || isDialog(placement.window))
                continue;
            const auto KLASS = classOf(placement.window);
            if (KLASS.empty())
                continue;
            const auto ID    = placement.window->metadata().stableID();
            const auto KNOWN = std::ranges::find(g_entries, ID, &SEntry::window);
            g_since.try_emplace(ID, Time::steadyNow());
            next.push_back({.klass   = KLASS,
                            .title   = clean(Navigator::displayTitle(placement.window)),
                            .box     = placement.box,
                            .seen    = NOW,
                            .monitor = placement.monitor,
                            .window  = ID,
                            .claimed = KNOWN != g_entries.end() && KNOWN->claimed,
                            .recent  = true});
            if (!isBrief(ID) && !isFixedSize(placement.window) && !std::ranges::contains(g_sizes, KLASS, &SAppSize::klass))
                storeSize(KLASS, placement.box.size());
        }

        // Entries describing a window that is still open are superseded by
        // the lines above; a window that has closed keeps its last home.
        for (auto entry : g_entries) {
            if (entry.window && std::ranges::contains(next, entry.window, &SEntry::window))
                continue;
            entry.window  = 0;
            entry.claimed = false;
            const bool DUPLICATE =
                std::ranges::any_of(next, [&entry](const SEntry& current) { return current.klass == entry.klass && current.title == entry.title && current.box == entry.box; });
            if (!DUPLICATE)
                next.push_back(entry);
        }

        std::ranges::stable_sort(next, [](const SEntry& a, const SEntry& b) { return a.seen > b.seen; });
        if (next.size() > MAX_ENTRIES)
            next.resize(MAX_ENTRIES);
        g_entries = std::move(next);
        noteCameras(cameras);
        write();
    }
}
