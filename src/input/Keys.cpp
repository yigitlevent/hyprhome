#include "canvas/Internal.hpp"

// Keys pressed while searching, tuning or zoomed out.

xkb_keysym_t getOverviewKeysym(const IKeyboard::SKeyEvent& event) {
    const auto PKEYBOARD = g_pSeatManager->m_keyboard.lock();

    if (!PKEYBOARD)
        return XKB_KEY_NoSymbol;

    xkb_state* const STATE = PKEYBOARD->m_resolveBindsBySym && PKEYBOARD->m_xkbSymState ? PKEYBOARD->m_xkbSymState : PKEYBOARD->m_xkbState;

    if (!STATE)
        return XKB_KEY_NoSymbol;

    return xkb_state_key_get_one_sym(STATE, event.keycode + 8);
}

// A panel such as a launcher that takes every key, on any monitor.
bool panelHoldsKeyboard() {
    return g_pInputManager && !g_pInputManager->m_exclusiveKeyboardLSes.empty();
}

// Without a monitor: on any of them.
bool isTopLayerFocused(PHLMONITOR monitor) {
    const auto FOCUSEDSURFACE = g_pSeatManager->m_state.keyboardFocus.lock();

    if (!FOCUSEDSURFACE)
        return false;

    const auto HLSURFACE = Desktop::View::CWLSurface::fromResource(FOCUSEDSURFACE);
    if (!HLSURFACE)
        return false;

    const auto VIEW = HLSURFACE->view();
    if (!VIEW)
        return false;

    auto layerOwner = Desktop::View::CLayerSurface::fromView(VIEW);

    if (!layerOwner) {
        const auto POPUP = Desktop::View::CPopup::fromView(VIEW);
        if (POPUP) {
            const auto T1OWNER = POPUP->getT1Owner();
            if (T1OWNER)
                layerOwner = Desktop::View::CLayerSurface::fromView(T1OWNER->view());
        }
    }

    return layerOwner && Desktop::View::validMapped(layerOwner) && (!monitor || layerOwner->m_monitor == monitor) && layerOwner->m_layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP;
}

bool altHeld() {
    return g_pInputManager && (g_pInputManager->getModsFromAllKBs() & Input::HL_MODIFIER_ALT);
}

static bool keyStillHeld(uint32_t keycode) {
    return g_pInputManager && std::ranges::any_of(g_pInputManager->m_keyboards, [keycode](const auto& keyboard) { return keyboard && keyboard->getPressed(keycode); });
}

// Keys the palette has no use for still stay away from the window it has
// selected (Delete or Ctrl+D would act on whatever the search landed on).
// Media and function keys, and Alt+Tab, keep working.
static bool navigatorPassesThrough(uint32_t keysym, Input::ModifierMask mods) {
    if (keysym >= 0x1008FF00 && keysym <= 0x1008FFFF)
        return true;
    if (keysym == XKB_KEY_Print || keysym == XKB_KEY_Sys_Req || (keysym >= XKB_KEY_F2 && keysym <= XKB_KEY_F35))
        return true;
    if ((mods & Input::HL_MODIFIER_ALT) && (keysym == XKB_KEY_Tab || keysym == XKB_KEY_ISO_Left_Tab))
        return true;
    return (mods & Input::HL_MODIFIER_CTRL) && (mods & Input::HL_MODIFIER_ALT);
}

static bool isModifierKeysym(uint32_t keysym) {
    return (keysym >= XKB_KEY_Shift_L && keysym <= XKB_KEY_Hyper_R) || keysym == XKB_KEY_ISO_Level3_Shift || keysym == XKB_KEY_ISO_Level5_Shift || keysym == XKB_KEY_Mode_switch ||
        keysym == XKB_KEY_Num_Lock || keysym == XKB_KEY_ISO_Next_Group || keysym == XKB_KEY_ISO_Prev_Group || (keysym >= XKB_KEY_dead_grave && keysym <= XKB_KEY_dead_greek);
}

static std::string navigatorKeyText(const IKeyboard::SKeyEvent& event) {
    const auto KEYBOARD = g_pSeatManager->m_keyboard.lock();
    if (!KEYBOARD || !KEYBOARD->m_xkbState)
        return {};

    char      buffer[64];
    const int LENGTH = xkb_state_key_get_utf8(KEYBOARD->m_xkbState, event.keycode + 8, buffer, sizeof(buffer));
    if (LENGTH <= 0 || LENGTH >= sc<int>(sizeof(buffer)))
        return {};

    std::string text{buffer, sc<size_t>(LENGTH)};
    if (std::ranges::any_of(text, [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        return {};
    return text;
}

bool CCanvas::handleNavigatorKey(const IKeyboard::SKeyEvent& event, uint32_t keysym, Input::ModifierMask mods) {
    namespace Navigator = Hyprhome::Navigator;

    if (event.state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return false;
    if (Navigator::isOpen() && Navigator::state().waiting) {
        // The switcher has not surfaced yet; only Escape means anything.
        if (keysym != XKB_KEY_Escape)
            return false;
        finishSwitcher(true);
        Navigator::markConsumed(event.keycode);
        return true;
    }
    if (event.state != WL_KEYBOARD_KEY_STATE_PRESSED || !Navigator::isOpen() || !Hyprhome::Config::getNavigatorEnabled())
        return false;
    if (isModifierKeysym(keysym))
        return false;

    Navigator::stopRepeat();
    // Super chords stay with Hyprland, so the canvas toggle, window
    // management and launcher bindings keep working while searching.
    if (mods & Input::HL_MODIFIER_META)
        return false;

    const bool TEXTINPUT = !(mods & (Input::HL_MODIFIER_CTRL | Input::HL_MODIFIER_ALT));
    const auto TEXT      = TEXTINPUT ? navigatorKeyText(event) : std::string{};
    if (!navigatorKeyAction(keysym, mods, TEXT, false)) {
        if (navigatorPassesThrough(keysym, mods) || !Navigator::isOpen())
            return false;
        Navigator::markConsumed(event.keycode);
        return true;
    }

    Navigator::markConsumed(event.keycode);

    const bool REPEATS = keysym != XKB_KEY_Escape && keysym != XKB_KEY_Return && keysym != XKB_KEY_KP_Enter && keysym != XKB_KEY_F1 &&
        !((mods & Input::HL_MODIFIER_CTRL) &&
          (keysym == XKB_KEY_a || keysym == XKB_KEY_A || keysym == XKB_KEY_0 || keysym == XKB_KEY_f || keysym == XKB_KEY_F || keysym == XKB_KEY_z || keysym == XKB_KEY_Z ||
           keysym == XKB_KEY_y || keysym == XKB_KEY_Y || keysym == XKB_KEY_slash));
    if (REPEATS) {
        const auto KEYBOARD = g_pSeatManager->m_keyboard.lock();
        Navigator::startRepeat({.keycode = event.keycode, .keysym = keysym, .mods = mods, .text = TEXT}, KEYBOARD ? KEYBOARD->m_repeatDelay : 600,
                               KEYBOARD ? KEYBOARD->m_repeatRate : 25, [](const Navigator::SRepeatKey& key) {
                                   // A release can be lost to a panel grabbing focus; never
                                   // keep repeating a key nobody is holding.
                                   auto* canvas = activeCanvasOverview();
                                   if (!keyStillHeld(key.keycode) || sessionLocked() || !canvas || !canvas->navigatorKeyAction(key.keysym, key.mods, key.text, true))
                                       Navigator::stopRepeat();
                               });
    }
    return true;
}

bool CCanvas::tunerKeyAction(uint32_t keysym, Input::ModifierMask mods, const std::string& text) {
    namespace Navigator = Hyprhome::Navigator;
    auto&      STATE    = Navigator::state();
    const bool CTRL{mods & Input::HL_MODIFIER_CTRL};
    const bool SHIFT{mods & Input::HL_MODIFIER_SHIFT};

    const auto selected = [&]() -> const Hyprhome::Tuning::SParam* {
        if (STATE.tunerResults.empty())
            return nullptr;
        return &Hyprhome::Tuning::params()[STATE.tunerResults[std::clamp(STATE.tunerSelected, 0, sc<int>(STATE.tunerResults.size()) - 1)]];
    };
    // Settings reach every output (the lens, the grid, the wallpaper), so
    // every canvas redraws.
    const auto redraw = [&](bool changed) {
        if (changed) {
            for (const auto& overview : canvases())
                overview->damage();
            // The zoomed-out level is seen best by going there.
            if (const auto* PARAM = selected(); PARAM && std::string_view{PARAM->key} == "canvas:initial_zoom") {
                *scale = sc<float>(Hyprhome::Tuning::number("canvas:initial_zoom"));
                markBlurDirty();
            }
        }
        damage();
        return true;
    };
    const double STEPS = CTRL ? 10.0 : SHIFT ? 0.1 : 1.0;

    switch (keysym) {
        case XKB_KEY_Up:
        case XKB_KEY_KP_Up:
        case XKB_KEY_ISO_Left_Tab: return redraw(Navigator::tunerMove(-1)) || true;
        case XKB_KEY_Down:
        case XKB_KEY_KP_Down: return redraw(Navigator::tunerMove(1)) || true;
        case XKB_KEY_Tab: return redraw(Navigator::tunerMove(SHIFT ? -1 : 1)) || true;
        case XKB_KEY_Page_Up: return redraw(Navigator::tunerMove(-Navigator::TUNER_ROWS)) || true;
        case XKB_KEY_Page_Down: return redraw(Navigator::tunerMove(Navigator::TUNER_ROWS)) || true;
        case XKB_KEY_Home: return redraw(Navigator::tunerMove(-STATE.tunerSelected)) || true;
        case XKB_KEY_End: return redraw(Navigator::tunerMove(sc<int>(STATE.tunerResults.size()) - 1 - STATE.tunerSelected)) || true;
        case XKB_KEY_Left:
        case XKB_KEY_KP_Left: return redraw(Navigator::tunerAdjust(-STEPS));
        case XKB_KEY_Right:
        case XKB_KEY_KP_Right: return redraw(Navigator::tunerAdjust(STEPS));
        case XKB_KEY_Delete:
        case XKB_KEY_KP_Delete: return redraw(Navigator::tunerRevert());
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter: {
            // Switches flip and choices cycle; on anything else Enter is done.
            const auto* PARAM = selected();
            const bool  BOOL  = PARAM && PARAM->kind == Hyprhome::Tuning::EKind::BOOL;
            if (PARAM && (BOOL || !PARAM->choices.empty()))
                return redraw(Navigator::tunerAdjust(BOOL && Hyprhome::Tuning::get(*PARAM) >= 0.5 ? -1.0 : 1.0));
            Navigator::closeTuner();
            return redraw(false);
        }
        case XKB_KEY_Escape:
            if (Navigator::tunerClear())
                return redraw(false);
            Navigator::closeTuner();
            return redraw(false);
        case XKB_KEY_BackSpace:
            if (CTRL)
                return redraw(Navigator::tunerClear()) || true;
            return redraw(Navigator::tunerPop()) || true;
        default: break;
    }
    if (CTRL && (keysym == XKB_KEY_u || keysym == XKB_KEY_U || keysym == XKB_KEY_w || keysym == XKB_KEY_W))
        return redraw(Navigator::tunerClear()) || true;
    if (!CTRL && !text.empty() && std::ranges::none_of(text, [](unsigned char c) { return c < 0x20 || c == 0x7F; }))
        return redraw(Navigator::tunerAppend(text)) || true;
    return false;
}

bool CCanvas::navigatorKeyAction(uint32_t keysym, Input::ModifierMask mods, const std::string& text, bool repeat) {
    namespace Navigator = Hyprhome::Navigator;
    if (!Navigator::isOpen() || closing)
        return false;

    auto&      STATE = Navigator::state();
    const bool CTRL{mods & Input::HL_MODIFIER_CTRL};
    const bool SHIFT{mods & Input::HL_MODIFIER_SHIFT};
    const bool ALT{mods & Input::HL_MODIFIER_ALT};

    const auto queryEdited = [&](bool changed) {
        if (!changed)
            return;
        // Clearing the query keeps whatever is selected; a real query
        // always jumps to its best hit.
        if (Navigator::queryActive()) {
            Navigator::rebuildResults(true);
            followNavigatorSelection();
        } else
            Navigator::rebuildResults(false);
        damage();
    };
    const auto selectionMoved = [&](int delta) {
        if (Navigator::moveSelection(delta))
            followNavigatorSelection();
        damage();
        return true;
    };
    const auto direction = [](uint32_t key) -> std::optional<std::pair<std::string, Vector2D>> {
        switch (key) {
            case XKB_KEY_Left:
            case XKB_KEY_KP_Left: return std::pair<std::string, Vector2D>{"left", {-1, 0}};
            case XKB_KEY_Right:
            case XKB_KEY_KP_Right: return std::pair<std::string, Vector2D>{"right", {1, 0}};
            case XKB_KEY_Up:
            case XKB_KEY_KP_Up: return std::pair<std::string, Vector2D>{"up", {0, -1}};
            case XKB_KEY_Down:
            case XKB_KEY_KP_Down: return std::pair<std::string, Vector2D>{"down", {0, 1}};
            default: return std::nullopt;
        }
    };

    if (keysym == XKB_KEY_Escape && STATE.switcher && !CTRL) {
        finishSwitcher(true);
        return true;
    }

    // Ctrl+, opens the live tuner (the usual settings chord); in it the keys
    // pick and adjust settings instead of windows.
    if (CTRL && !ALT && !STATE.switcher && (keysym == XKB_KEY_comma || keysym == XKB_KEY_less)) {
        if (repeat)
            return true;
        if (STATE.tuner)
            Navigator::closeTuner();
        else
            Navigator::openTuner();
        damage();
        return true;
    }
    if (STATE.tuner)
        return tunerKeyAction(keysym, mods, text);

    if (ALT && !CTRL)
        return false;

    if (const auto DIRECTION = direction(keysym)) {
        const auto FOCUSED = getOverviewWindowToShow(Desktop::focusState()->window());
        if (SHIFT && !CTRL) {
            nudgeWindow(FOCUSED, DIRECTION->second, !repeat);
            return true;
        }
        if (CTRL && !SHIFT) {
            panCamera(DIRECTION->second);
            return true;
        }
        if (CTRL || SHIFT)
            return false;
        if (Navigator::listVisible() && (keysym == XKB_KEY_Up || keysym == XKB_KEY_KP_Up || keysym == XKB_KEY_Down || keysym == XKB_KEY_KP_Down))
            return selectionMoved(DIRECTION->second.y < 0 ? -1 : 1);
        if (moveSelection(DIRECTION->first))
            Navigator::selectWindow(Desktop::focusState()->window());
        damage();
        return true;
    }

    switch (keysym) {
        case XKB_KEY_Escape:
            if (CTRL)
                return false;
            if (STATE.helpOpen) {
                STATE.helpOpen = false;
                Navigator::touch();
                damage();
                return true;
            }
            if (Navigator::clearQuery()) {
                queryEdited(true);
                return true;
            }
            if (STATE.listRevealed) {
                STATE.listRevealed = false;
                Navigator::touch();
                damage();
                return true;
            }
            revertAllNavigation();
            return true;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter: {
            if (CTRL)
                return false;
            if (Navigator::queryActive() && STATE.results.empty())
                return true;
            auto WINDOW = Navigator::selectedWindow();
            if (!WINDOW || (!Navigator::queryActive() && !STATE.listRevealed))
                WINDOW = getOverviewWindowToShow(Desktop::focusState()->window());
            if (SHIFT)
                summonWindow(WINDOW);
            else
                landOnWindow(WINDOW);
            return true;
        }
        case XKB_KEY_Tab:
        case XKB_KEY_ISO_Left_Tab:
            if (CTRL)
                return false;
            return selectionMoved(SHIFT || keysym == XKB_KEY_ISO_Left_Tab ? -1 : 1);
        case XKB_KEY_F1:
            STATE.helpOpen = !STATE.helpOpen;
            Navigator::touch();
            damage();
            return true;
        case XKB_KEY_BackSpace: queryEdited(CTRL ? Navigator::popWord() : Navigator::popChar()); return true;
        default: break;
    }

    if (CTRL) {
        switch (keysym) {
            case XKB_KEY_u:
            case XKB_KEY_U: queryEdited(Navigator::clearQuery()); return true;
            case XKB_KEY_w:
            case XKB_KEY_W: queryEdited(Navigator::popWord()); return true;
            case XKB_KEY_n:
            case XKB_KEY_N:
            case XKB_KEY_j:
            case XKB_KEY_J: return selectionMoved(1);
            case XKB_KEY_p:
            case XKB_KEY_P:
            case XKB_KEY_k:
            case XKB_KEY_K: return selectionMoved(-1);
            case XKB_KEY_plus:
            case XKB_KEY_equal:
            case XKB_KEY_KP_Add: zoomCameraBy(1.25F); return true;
            case XKB_KEY_minus:
            case XKB_KEY_underscore:
            case XKB_KEY_KP_Subtract: zoomCameraBy(0.8F); return true;
            case XKB_KEY_0:
            case XKB_KEY_KP_0:
            case XKB_KEY_KP_Insert: fitAllWindows(); return true;
            case XKB_KEY_f:
            case XKB_KEY_F: flightDeckAction("frame"); return true;
            case XKB_KEY_a:
            case XKB_KEY_A:
                if (arrangeCanvasWindows())
                    Navigator::showNotice(std::format("Tidied {} windows  ·  ⌃Z undoes", Navigator::candidateCount()));
                damage();
                return true;
            case XKB_KEY_z:
            case XKB_KEY_Z:
                if (SHIFT ? canvasRedo() : flightDeckAction("undo"))
                    Navigator::showNotice(SHIFT ? "Redone" : "Undone  ·  ⌃⇧Z redoes");
                else
                    Navigator::showNotice(SHIFT ? "Nothing to redo" : "Nothing to undo");
                damage();
                return true;
            case XKB_KEY_y:
            case XKB_KEY_Y:
                Navigator::showNotice(canvasRedo() ? "Redone" : "Nothing to redo");
                damage();
                return true;
            case XKB_KEY_slash:
            case XKB_KEY_question:
                STATE.helpOpen = !STATE.helpOpen;
                Navigator::touch();
                damage();
                return true;
            default: break;
        }
        if (keysym >= XKB_KEY_1 && keysym <= XKB_KEY_9) {
            const size_t INDEX = sc<size_t>(STATE.listOffset) + (keysym - XKB_KEY_1);
            if (INDEX < STATE.results.size())
                landOnWindow(STATE.results[INDEX].window.lock());
            return true;
        }
        return false;
    }

    if (!text.empty()) {
        queryEdited(Navigator::appendText(text));
        return true;
    }
    return false;
}

void CCanvas::onKeyboardKey(const IKeyboard::SKeyEvent& event, Event::SCallbackInfo& info) {
    const auto KEYSYM = getOverviewKeysym(event);
    if (sessionLocked()) {
        Hyprhome::Navigator::stopRepeat();
        return;
    }

    // Release bookkeeping is global: it must happen even if the press was
    // handled by another output's canvas or a panel has taken focus since.
    if (event.state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        Hyprhome::Navigator::stopRepeat(event.keycode);
        if ((KEYSYM == XKB_KEY_Alt_L || KEYSYM == XKB_KEY_Alt_R || KEYSYM == XKB_KEY_Meta_L || KEYSYM == XKB_KEY_Meta_R) && Hyprhome::Navigator::isOpen() &&
            Hyprhome::Navigator::state().switcher) {
            if (auto* canvas = activeCanvasOverview())
                canvas->finishSwitcher();
        }
        if (Hyprhome::Navigator::takeConsumed(event.keycode)) {
            info.cancelled = true;
            return;
        }
    } else if (event.state == WL_KEYBOARD_KEY_STATE_PRESSED)
        Hyprhome::Navigator::takeConsumed(event.keycode); // a fresh press means its old release was lost

    if (closing || focusedCanvas().get() != this)
        return;

    // A panel you type in keeps its keys, also from another monitor. While
    // finding a window, only one that insists on them does.
    if (panelHoldsKeyboard() || isTopLayerFocused(Hyprhome::Navigator::isOpen() ? pMonitor.lock() : PHLMONITOR{}))
        return;

    // A panel can disappear while the seat still references its now-
    // unmapped layer surface. Reconcile that split before Hyprland forwards
    // this key, so the very first keystroke after returning to a terminal
    // reaches the active application instead of being dropped.
    ensureCanvasKeyboardFocus();

    const Input::ModifierMask MODS = g_pInputManager->getModsFromAllKBs() & ~(Input::HL_MODIFIER_CAPS | Input::HL_MODIFIER_MOD2);

    if (handleNavigatorKey(event, KEYSYM, MODS)) {
        info.cancelled = true;
        return;
    }

    if (Hyprhome::Config::getCanvasSpacePan() && KEYSYM == XKB_KEY_space) {
        spacePanHeld   = event.state == WL_KEYBOARD_KEY_STATE_PRESSED;
        info.cancelled = true;
        if (!spacePanHeld && scrollingPanPointerDown)
            endScrollingPan();
        return;
    }
}
