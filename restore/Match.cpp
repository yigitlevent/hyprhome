#include "Match.hpp"

#include <algorithm>
#include <functional>
#include <numeric>

// An app's window titles can still change what is what for this long.
static constexpr double SETTLE = 30;

// The title without "(3) " in front and " - App name" at the end.
static std::string essence(std::string title) {
    const auto space  = [&title](size_t i) { return i < title.size() && title[i] == ' '; };
    const auto HYPHEN = title.rfind('-'), LONG = title.rfind("—");
    const auto DASH = HYPHEN == std::string::npos ? LONG : LONG == std::string::npos ? HYPHEN : std::max(HYPHEN, LONG);
    if (DASH != std::string::npos && DASH > 0 && space(DASH - 1) && space(DASH + (DASH == LONG ? 3 : 1)))
        title.resize(title.find_last_not_of(' ', DASH - 1) + 1);
    if (title.starts_with('(')) {
        const auto END = title.find_first_not_of("0123456789", 1);
        if (END != std::string::npos && END > 1 && title[END] == ')')
            title.erase(0, std::min(title.find_first_not_of(' ', END + 1), title.size()));
    }
    std::ranges::transform(title, title.begin(), [](unsigned char c) { return c < 0x80 ? std::tolower(c) : c; });
    return title;
}

// How many characters both have in common, longest piece first.
static size_t common(std::string_view a, std::string_view b) {
    size_t              length = 0, endA = 0, endB = 0;
    std::vector<size_t> row(b.size() + 1);
    for (size_t i = 1; i <= a.size(); ++i) {
        for (size_t j = b.size(); j > 0; --j) {
            row[j] = a[i - 1] == b[j - 1] ? row[j - 1] + 1 : 0;
            if (row[j] > length)
                length = row[j], endA = i, endB = j;
        }
    }
    if (length == 0)
        return 0;
    return length + common(a.substr(0, endA - length), b.substr(0, endB - length)) + common(a.substr(endA), b.substr(endB));
}

// 0 (nothing alike) to 1 (the same).
static double similar(const Entry& entry, const Hyprland::Window& window) {
    const auto A = essence(entry.title).substr(0, 300), B = essence(window.title).substr(0, 300);
    return A.empty() && B.empty() ? 1 : 2.0 * common(A, B) / (A.size() + B.size());
}

bool Claims::taken(const std::string& address) const {
    return std::ranges::any_of(window, [&address](const auto& claim) { return claim.second == address; });
}

std::vector<int> Claims::update(const std::vector<Entry>& entries, const std::vector<Hyprland::Window>& open, const std::set<std::string>& canvases) {
    std::map<std::string, const Hyprland::Window*> live;
    for (const auto& w : open)
        live[w.address] = &w;
    std::erase_if(window, [&live](const auto& claim) { return !live.contains(claim.second); });

    std::vector<int> fresh;
    for (const auto& w : open) {
        if (taken(w.address))
            continue;
        const auto TAG  = Apps::tagOf(w.pid);
        const auto best = [&](bool sameLaunch) {
            int    found = -1;
            double score = -1;
            for (int i = 0; i < int(entries.size()); ++i) {
                const auto& E = entries[i];
                if (window.contains(i) || E.type != w.type || (sameLaunch && E.tag != TAG))
                    continue;
                // A dialog that floats is not the tiled window we wait for. (On a
                // canvas everything floats.)
                if (w.floating && E.tiled() && !canvases.contains(w.workspace))
                    continue;
                if (const double SCORE = similar(E, w); SCORE > score)
                    score = SCORE, found = i;
            }
            return found;
        };
        int found = best(true);
        if (found < 0 && !Apps::isTerminal(w.type))
            found = best(false); // handed over to another process, so the tag is lost
        if (found < 0)
            continue;
        window[found] = w.address;
        since.try_emplace(w.address, now());
        fresh.push_back(found);
    }

    // Several windows of one app: titles often only settle after a while, and
    // the place of one that is still missing may be the better fit.
    std::map<std::pair<std::string, std::string>, std::vector<int>> groups;
    for (int i = 0; i < int(entries.size()); ++i)
        groups[{entries[i].tag, entries[i].type}].push_back(i);
    for (const auto& [_, group] : groups) {
        std::vector<int> moving, places;
        for (const int i : group) {
            if (window.contains(i) && now() - since[window[i]] < SETTLE)
                moving.push_back(i);
        }
        places = moving;
        std::ranges::copy_if(group, std::back_inserter(places), [this](int i) { return !window.contains(i); });
        if (moving.empty() || places.size() < 2 || places.size() > 6)
            continue;
        std::vector<std::string> held;
        for (const int i : moving)
            held.push_back(window[i]);

        // Every way to give these windows a place each.
        std::vector<int>                  order, best = moving;
        double                            most    = 0;
        const std::function<void(double)> attempt = [&](double score) {
            if (order.size() == held.size()) {
                if (score > most)
                    most = score, best = order;
                return;
            }
            for (const int i : places) {
                if (std::ranges::contains(order, i))
                    continue;
                const auto& W = *live[held[order.size()]];
                order.push_back(i);
                attempt(score + similar(entries[i], W));
                order.pop_back();
            }
        };
        double today = 0;
        for (size_t i = 0; i < moving.size(); ++i)
            today += similar(entries[moving[i]], *live[held[i]]);
        attempt(0);
        if (most <= today + 0.3)
            continue;
        for (const int i : moving)
            window.erase(i);
        std::erase_if(fresh, [&moving](int i) { return std::ranges::contains(moving, i); });
        for (size_t i = 0; i < held.size(); ++i) {
            window[best[i]] = held[i];
            fresh.push_back(best[i]);
        }
    }
    return fresh;
}
