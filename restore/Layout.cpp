#include "Layout.hpp"

#include <algorithm>
#include <format>
#include <ranges>

std::unique_ptr<Split> splitOf(const std::vector<Tile>& tiles) {
    if (tiles.empty())
        return nullptr;
    auto out = std::make_unique<Split>();
    if (tiles.size() == 1) {
        out->window = tiles[0].window;
        return out;
    }
    for (const bool BELOW : {false, true}) {
        const auto START   = [BELOW](const Tile& t) { return BELOW ? t.box.y : t.box.x; };
        const auto END     = [BELOW](const Tile& t) { return BELOW ? t.box.y + t.box.h : t.box.x + t.box.w; };
        auto       ordered = tiles;
        std::ranges::stable_sort(ordered, {}, START);
        for (size_t k = 1; k < ordered.size(); ++k) {
            const std::vector<Tile> FIRST{ordered.begin(), ordered.begin() + k}, SECOND{ordered.begin() + k, ordered.end()};
            const double            CUT = std::ranges::max(FIRST | std::views::transform(END)), RESUME = START(SECOND[0]);
            if (CUT > RESUME)
                continue;
            auto first = splitOf(FIRST), second = splitOf(SECOND);
            if (!first || !second)
                continue;
            const double BEGIN = START(ordered[0]), FINISH = std::ranges::max(SECOND | std::views::transform(END));
            out->below  = BELOW;
            out->ratio  = std::clamp(2 * ((CUT + RESUME) / 2 - BEGIN) / std::max(FINISH - BEGIN, 1.0), 0.1, 1.9);
            out->first  = std::move(first);
            out->second = std::move(second);
            return out;
        }
    }
    return nullptr;
}

std::string splitText(const Split& split, const std::function<std::string(int)>& addressOf) {
    if (!split.first)
        return addressOf(split.window);
    return std::format("({} {:.4f} {} {} )", split.below ? "d" : "r", split.ratio, splitText(*split.first, addressOf), splitText(*split.second, addressOf));
}
