#include "canvas/Internal.hpp"

// Tidy up: sorts the windows into groups of related apps, or spreads them out.

static std::string canvasLowercase(std::string value) {
    std::ranges::transform(value, value.begin(), [](unsigned char c) { return sc<char>(std::tolower(c)); });
    return value;
}

static std::string canvasCategoryKey(ECanvasWindowCategory category) {
    switch (category) {
        case ECanvasWindowCategory::TERMINAL: return "10-terminals";
        case ECanvasWindowCategory::BROWSER: return "20-browsers";
        case ECanvasWindowCategory::COMMUNICATION: return "30-communication";
        case ECanvasWindowCategory::DEVELOPMENT: return "40-development";
        case ECanvasWindowCategory::FILES_NOTES: return "50-files-notes";
        case ECanvasWindowCategory::MEDIA: return "60-media";
        default: return "90-other";
    }
}

static std::set<std::string> canvasContextTokens(const PHLWINDOW& window) {
    // Words that say nothing about what a window is for, including the user
    // and host names every terminal title carries ("user@host: ~").
    static const std::unordered_set<std::string> STOPWORDS = [] {
        std::unordered_set<std::string> words{
            "about",  "agent", "application", "browser", "chrome",  "chromium", "claude", "codex", "default", "desktop", "file",     "files",    "firefox", "foot",
            "google", "home",  "https",       "inbox",   "manager", "mozilla",  "new",    "notes", "omarchy", "project", "terminal", "untitled", "window",  "with",
        };
        if (const char* user = std::getenv("USER"); user && *user)
            words.emplace(canvasLowercase(user));
        if (char host[256] = {}; gethostname(host, sizeof(host) - 1) == 0 && *host)
            words.emplace(canvasLowercase(host));
        return words;
    }();

    std::set<std::string> result;
    const auto            TEXT = canvasLowercase(window ? window->metadata().title() + " " + window->metadata().appID() : std::string{});
    std::string           token;
    const auto            commit = [&] {
        if (token.size() >= 4 && !STOPWORDS.contains(token))
            result.emplace(token);
        token.clear();
    };

    for (const auto c : TEXT) {
        if (std::isalnum(sc<unsigned char>(c)))
            token += c;
        else
            commit();
    }
    commit();
    return result;
}

bool CCanvas::arrangeCanvasWindows() {
    checkpointCanvas();
    canvasPlacementFailure.clear();
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing) {
        canvasPlacementFailure = "continuous canvas mode is not active";
        return false;
    }

    struct SArrangeItem {
        PHLWINDOW             window;
        SP<Layout::ITarget>   target;
        CBox                  originalBox;
        Vector2D              arrangedSize;
        ECanvasWindowCategory category = ECanvasWindowCategory::OTHER;
        std::set<std::string> tokens;
        std::string           groupKey;
    };

    std::vector<SArrangeItem>       items;
    std::unordered_set<const void*> visited;
    const std::vector<PHLWINDOW>    windows{Desktop::windowState()->windows().begin(), Desktop::windowState()->windows().end()};
    items.reserve(windows.size());

    for (const auto& windowRef : windows) {
        auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || isScreensaverWindow(WINDOW) || canvasEmbedHost(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;

        manageCanvasWindow(WINDOW, false);
        const auto TARGET = WINDOW->layoutTarget();
        if (!TARGET)
            continue;

        auto BOX = WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        if (BOX.width <= 1.F || BOX.height <= 1.F)
            BOX = CBox{BOX.pos(), TARGET->lastFloatingSize()};
        if (BOX.width <= 1.F || BOX.height <= 1.F)
            continue;

        items.emplace_back(SArrangeItem{
            .window       = WINDOW,
            .target       = TARGET,
            .originalBox  = BOX,
            .arrangedSize = BOX.size(),
            .category     = canvasWindowCategory(WINDOW),
            .tokens       = canvasContextTokens(WINDOW),
        });
    }

    if (items.empty()) {
        canvasPlacementFailure = "there are no canvas windows to arrange";
        return false;
    }

    if (Hyprhome::Config::getCanvasArrangeContextGrouping()) {
        std::map<std::string, std::vector<size_t>> tokenWindows;
        for (size_t i = 0; i < items.size(); ++i) {
            for (const auto& token : items[i].tokens)
                tokenWindows[token].emplace_back(i);
        }

        for (size_t i = 0; i < items.size(); ++i) {
            std::string bestToken;
            int         bestScore = -1;
            for (const auto& token : items[i].tokens) {
                const auto IT = tokenWindows.find(token);
                if (IT == tokenWindows.end() || IT->second.size() < 2)
                    continue;

                std::set<ECanvasWindowCategory> categories;
                for (const auto index : IT->second)
                    categories.emplace(items[index].category);
                if (categories.size() < 2)
                    continue;

                // Longer shared words tend to be project/product names; a
                // small rarity bonus prevents generic title fragments from
                // swallowing a more precise local context.
                const int SCORE = sc<int>(token.size() * 100) - sc<int>(IT->second.size());
                if (SCORE > bestScore) {
                    bestScore = SCORE;
                    bestToken = token;
                }
            }

            if (!bestToken.empty())
                items[i].groupKey = "00-context-" + bestToken;
        }
    }

    for (auto& item : items) {
        if (item.groupKey.empty())
            item.groupKey = canvasCategoryKey(item.category);
    }

    const float GRID           = sc<float>(Hyprhome::Config::getCanvasGridSize());
    const float SIMILARITY     = Hyprhome::Config::getCanvasArrangeSizeSimilarity();
    const float RESIZELIMIT    = Hyprhome::Config::getCanvasArrangeResizeLimit();
    const auto  relativeChange = [](const Vector2D& from, const Vector2D& to) {
        return std::max(std::abs(to.x - from.x) / std::max(1.0, from.x), std::abs(to.y - from.y) / std::max(1.0, from.y));
    };
    const auto snappedSize = [&](const Vector2D& size) {
        return Vector2D{
            std::max(sc<double>(GRID * 2.F), std::round(size.x / GRID) * GRID),
            std::max(sc<double>(GRID * 2.F), std::round(size.y / GRID) * GRID),
        };
    };

    // Every window first receives the nearest grid-sized geometry when that is
    // within the resize safety limit. Similar windows in the same semantic
    // group are then normalized to one shared size only when every member can
    // reach it without exceeding that same limit.
    for (auto& item : items) {
        const auto CANDIDATE = snappedSize(item.originalBox.size());
        if (relativeChange(item.originalBox.size(), CANDIDATE) <= RESIZELIMIT)
            item.arrangedSize = CANDIDATE;
    }

    std::map<std::string, std::vector<size_t>> groupedIndices;
    for (size_t i = 0; i < items.size(); ++i)
        groupedIndices[items[i].groupKey].emplace_back(i);

    for (const auto& [key, indices] : groupedIndices) {
        std::unordered_set<size_t> matched;
        for (const auto seed : indices) {
            if (matched.contains(seed))
                continue;

            std::vector<size_t> cluster{seed};
            matched.emplace(seed);
            const auto SEEDSIZE = items[seed].originalBox.size();
            for (const auto candidate : indices) {
                if (matched.contains(candidate))
                    continue;
                const auto  SIZE = items[candidate].originalBox.size();
                const float DW   = std::abs(SIZE.x - SEEDSIZE.x) / std::max({1.0, SIZE.x, SEEDSIZE.x});
                const float DH   = std::abs(SIZE.y - SEEDSIZE.y) / std::max({1.0, SIZE.y, SEEDSIZE.y});
                if (DW <= SIMILARITY && DH <= SIMILARITY) {
                    cluster.emplace_back(candidate);
                    matched.emplace(candidate);
                }
            }

            if (cluster.size() < 2)
                continue;

            Vector2D average;
            for (const auto index : cluster)
                average += items[index].originalBox.size();
            average /= sc<float>(cluster.size());
            const auto COMMONSIZE = snappedSize(average);
            if (!std::all_of(cluster.begin(), cluster.end(), [&](size_t index) { return relativeChange(items[index].originalBox.size(), COMMONSIZE) <= RESIZELIMIT; }))
                continue;

            for (const auto index : cluster)
                items[index].arrangedSize = COMMONSIZE;
        }
    }

    struct SGroupLayout {
        std::string           key;
        std::vector<size_t>   items;
        std::vector<Vector2D> localPositions;
        Vector2D              size;
        Vector2D              packedPosition;
    };

    std::vector<SGroupLayout> groups;
    groups.reserve(groupedIndices.size());
    const float WINDOWGAP = GRID;
    for (const auto& [key, indices] : groupedIndices) {
        SGroupLayout group{.key = key, .items = indices};
        const size_t COUNT         = indices.size();
        double       averageAspect = 0.0;
        for (const auto index : indices)
            averageAspect += items[index].arrangedSize.x / std::max(1.0, items[index].arrangedSize.y);
        averageAspect /= std::max<size_t>(1, COUNT);

        size_t columns = COUNT <= 1 ? 1 : sc<size_t>(std::ceil(std::sqrt(sc<double>(COUNT))));
        if (COUNT <= 3 && averageAspect >= 1.35)
            columns = 1; // compact landscape sets read better as a column
        const size_t rows = (COUNT + columns - 1) / columns;

        std::vector<float> columnWidths(columns, 0.F);
        std::vector<float> rowHeights(rows, 0.F);
        for (size_t i = 0; i < COUNT; ++i) {
            const auto SIZE           = items[indices[i]].arrangedSize;
            columnWidths[i % columns] = std::max(columnWidths[i % columns], sc<float>(SIZE.x));
            rowHeights[i / columns]   = std::max(rowHeights[i / columns], sc<float>(SIZE.y));
        }

        std::vector<float> columnX(columns, 0.F);
        std::vector<float> rowY(rows, 0.F);
        for (size_t i = 1; i < columns; ++i)
            columnX[i] = columnX[i - 1] + columnWidths[i - 1] + WINDOWGAP;
        for (size_t i = 1; i < rows; ++i)
            rowY[i] = rowY[i - 1] + rowHeights[i - 1] + WINDOWGAP;

        group.localPositions.reserve(COUNT);
        for (size_t i = 0; i < COUNT; ++i)
            group.localPositions.emplace_back(columnX[i % columns], rowY[i / columns]);
        group.size = Vector2D{
            columnX.back() + columnWidths.back(),
            rowY.back() + rowHeights.back(),
        };
        groups.emplace_back(std::move(group));
    }

    const float GROUPGAP    = GRID * 2.F;
    float       maxRowWidth = MONITOR->m_size.x * 1.9F;
    for (const auto& group : groups)
        maxRowWidth = std::max(maxRowWidth, sc<float>(group.size.x));

    float cursorX     = 0.F;
    float cursorY     = 0.F;
    float rowHeight   = 0.F;
    float packedWidth = 0.F;
    for (auto& group : groups) {
        if (cursorX > 0.F && cursorX + group.size.x > maxRowWidth) {
            cursorX = 0.F;
            cursorY += rowHeight + GROUPGAP;
            rowHeight = 0.F;
        }
        group.packedPosition = Vector2D{cursorX, cursorY};
        cursorX += group.size.x + GROUPGAP;
        rowHeight   = std::max(rowHeight, sc<float>(group.size.y));
        packedWidth = std::max(packedWidth, cursorX - GROUPGAP);
    }
    const float packedHeight = cursorY + rowHeight;

    const auto CAMERA_CENTER = MONITOR->m_position + viewOffset->value() + MONITOR->m_size * 0.5F;
    Vector2D   worldOrigin   = CAMERA_CENTER - Vector2D{packedWidth, packedHeight} * 0.5F;
    worldOrigin.x            = std::round(worldOrigin.x / GRID) * GRID;
    worldOrigin.y            = std::round(worldOrigin.y / GRID) * GRID;

    for (const auto& group : groups) {
        for (size_t i = 0; i < group.items.size(); ++i) {
            auto&      item = items[group.items[i]];
            const CBox BOX{worldOrigin + group.packedPosition + group.localPositions[i], item.arrangedSize};
            item.target->rememberFloatingSize(BOX.size());
            item.target->setPositionGlobal(BOX);
            item.target->warpPositionSize();
            item.target->damageEntire();
        }
    }

    redrawAll();
    markBlurDirty();
    for (const auto& overview : canvases()) {
        if (overview)
            overview->damage();
    }
    ensureCanvasKeyboardFocus();
    noteCanvasLayoutChanged();
    return true;
}

// Loose, slightly random layout of every window from every workspace: each
// window gets its own cell of a grid sized to the largest window, then drifts
// randomly inside that cell, so nothing overlaps but nothing lines up either.
bool CCanvas::scatterCanvasWindows() {
    checkpointCanvas();
    canvasPlacementFailure.clear();
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing) {
        canvasPlacementFailure = "continuous canvas mode is not active";
        return false;
    }

    struct SScatterItem {
        SP<Layout::ITarget> target;
        Vector2D            size;
    };

    std::vector<SScatterItem>       items;
    std::unordered_set<const void*> visited;
    const std::vector<PHLWINDOW>    windows{Desktop::windowState()->windows().begin(), Desktop::windowState()->windows().end()};
    for (const auto& windowRef : windows) {
        auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || isScreensaverWindow(WINDOW) || canvasEmbedHost(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;
        if (workspaceIsSpecial(WINDOW->m_workspace))
            continue;

        manageCanvasWindow(WINDOW, false);
        const auto TARGET = WINDOW->layoutTarget();
        if (!TARGET)
            continue;

        auto BOX = WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        if (BOX.width <= 1.F || BOX.height <= 1.F)
            BOX = CBox{BOX.pos(), TARGET->lastFloatingSize()};
        if (BOX.width <= 1.F || BOX.height <= 1.F)
            continue;
        items.emplace_back(SScatterItem{.target = TARGET, .size = BOX.size()});
    }

    if (items.empty()) {
        canvasPlacementFailure = "there are no canvas windows to scatter";
        return false;
    }

    static std::mt19937 rng{std::random_device{}()};
    std::shuffle(items.begin(), items.end(), rng);

    Vector2D largest;
    for (const auto& item : items)
        largest = Vector2D{std::max(largest.x, item.size.x), std::max(largest.y, item.size.y)};

    const float  GAP   = sc<float>(Hyprhome::Config::getCanvasPlacementGap());
    const size_t COUNT = items.size();
    // A little wider than tall, like the screen it is viewed on.
    const size_t COLUMNS = std::max<size_t>(1, sc<size_t>(std::ceil(std::sqrt(sc<double>(COUNT) * 1.3))));
    const size_t ROWS    = (COUNT + COLUMNS - 1) / COLUMNS;
    // Cells leave room for the drift: about a third of a window of slack.
    const Vector2D CELL{largest.x * 1.32 + GAP, largest.y * 1.38 + GAP};

    const auto CAMERA_CENTER = MONITOR->m_position + viewOffset->value() + MONITOR->m_size * 0.5F;
    const auto ORIGIN        = CAMERA_CENTER - Vector2D{CELL.x * COLUMNS, CELL.y * ROWS} * 0.5;

    std::uniform_real_distribution<double> unit(0.0, 1.0);
    for (size_t i = 0; i < COUNT; ++i) {
        auto&      item = items[i];
        const auto COL  = i % COLUMNS;
        const auto ROW  = i / COLUMNS;
        // The last row is centred rather than hanging off the left.
        const auto     INROW    = ROW + 1 == ROWS ? COUNT - ROW * COLUMNS : COLUMNS;
        const double   ROWSHIFT = (COLUMNS - INROW) * CELL.x * 0.5;
        const Vector2D SLACK{std::max(0.0, CELL.x - GAP - item.size.x), std::max(0.0, CELL.y - GAP - item.size.y)};
        const Vector2D POS = ORIGIN + Vector2D{COL * CELL.x + ROWSHIFT, ROW * CELL.y} + Vector2D{GAP * 0.5, GAP * 0.5} + Vector2D{SLACK.x * unit(rng), SLACK.y * unit(rng)};
        const auto     BOX = snapCanvasWindowBox(CBox{Vector2D{std::round(POS.x), std::round(POS.y)}, item.size}, MONITOR, item.target);
        item.target->rememberFloatingSize(BOX.size());
        item.target->setPositionGlobal(BOX);
        item.target->warpPositionSize();
        item.target->damageEntire();
    }

    redrawAll();
    markBlurDirty();
    for (const auto& overview : canvases()) {
        if (overview)
            overview->damage();
    }
    ensureCanvasKeyboardFocus();
    noteCanvasLayoutChanged();
    return true;
}
