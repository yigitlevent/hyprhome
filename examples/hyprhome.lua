-- hyprhome: settings and keys.
--
--   SUPER + CTRL + G          the canvas on this monitor, and back
--   SUPER + CTRL + SHIFT + G  the canvas on every monitor
--   SUPER + CTRL + F          find a window: type, Enter goes there, Escape goes back
--   SUPER + CTRL + A / Z      tidy the canvas up / undo
--   CTRL + ,                  (while finding) change the look live; F1 lists the keys
--
-- Save this file and Hyprland uses it at once. What you change live is saved to
-- hyprhome-tuning.lua next to this file, and is applied last.

local loaded = false
for _, plugin in ipairs(hl.get_loaded_plugins()) do
  if plugin.name == "hyprhome" then
    loaded = true
    break
  end
end
-- Hyprland reads this file again once the plugin is in. Without the plugin
-- (right after a Hyprland update, say) nothing here applies.
if not loaded then
  return
end

-- Omarchy's o.bind shows bindings in its key guide; elsewhere, plain binds.
local bind = (o and o.bind) or function(keys, _description, action, opts)
  hl.bind(keys, action, opts)
end

hl.config({
  plugin = {
    hyprhome = {
      input = {
        pan_sensitivity = 1.0,
        drag_threshold = 10,
        touchpad_scroll_factor = 1.0,
      },

      -- How the canvas moves; `hyprhomeEase` is set below.
      animation = {
        enabled = true,
        speed = 8.0,
        bezier = "hyprhomeEase",
      },

      -- A curved lens over the canvas. A negative strength curves it the other
      -- way.
      distortion = {
        enabled = false,
        strength = 0.14,
        edge_scale = 1.08,
        feather = 0.025,
        transition_power = 1.0,
        edge_blur = 0.0,        -- lens blur toward the edges, 0..1
        edge_blur_start = 0.45, -- where it begins: 0 center .. 1 corners
        vignette = 0.0,
        chromatic = 0.0,        -- red/blue fringe toward the edges
      },

      canvas = {
        initial_zoom = 0.72, -- the first time; then it remembers
        min_zoom = 0.05,
        max_zoom = 1.0, -- 1.0: never larger than the real size
        zoom_step = 0.12,
        auto_float = true,
        auto_place = true,
        placement_gap = 40,
        space_pan = false,
        direct_input = true,
        hover_focus = true,
        follow_on_close = true, -- false: closing a window leaves the view where it is
        minimap_enabled = true,
        minimap_width = 240,
        minimap_height = 150,
        minimap_margin = 24,
        minimap_opacity = 0.2,
        arrange_context_grouping = true,
        arrange_size_similarity = 0.12,
        arrange_resize_limit = 0.15,
        grid_enabled = true,
        grid_size = 30, -- windows are always on it
        grid_width = 1,
        grid_opacity = 0.05,
        grid_style = 1, -- 0 lines, 1 dots
        grid_dot_size = 2,
        background_dim = 0.35,
        viewport_enabled = false,
        viewport_width = 3,
        viewport_rounding = 18,
        viewport_border_opacity = 0.90,
        viewport_outside_opacity = 0.26,
        float_on_drag = true,
        allow_window_overflow = true,
        snap_enabled = true, -- to the grid
        remember_layout = true, -- the view, and the spots and sizes of windows
      },

      -- Finding a window.
      navigator = {
        enabled = true,
        labels = true,          -- window titles on the map
        dim_unmatched = 0.7,    -- how far non-matching windows recede (0..1)
        -- false: over a window, clicks and the wheel go to its app; over empty
        -- space, dragging moves the canvas and the wheel zooms. true: a click
        -- goes to a window, dragging moves it, the wheel always zooms.
        pointer = false,
        accent = "#ff6b1a",     -- selected row, caret, key names; #rrggbb, a preset (cyan, violet, ...) or "auto" for the theme
        mono_font = "JetBrainsMono Nerd Font", -- the whole HUD is set in this

        -- The look. All of these can be changed live too.
        hud_scale = 1.0,
        width = 720,
        top = 0.075,
        rows = 6,
        row_height = 58,
        rounding = 11,
        panel_opacity = 0.94,
        panel_color = "auto",   -- #rrggbb; the minimap has it too
        row_color = "auto",     -- the results and the search field
        text_color = "auto",
        uppercase = true,
        letter_spacing = 1.0,
        query_size = 17,
        title_size = 14,
        detail_size = 10.5,
        corner_size = 12,
        label_size = 10.5,
        corner_labels = true,
        search_height = 60,
        search_border = 1.5,
        search_border_opacity = 0.85,
        search_border_color = "accent",
        search_glow = 0.1,
      },

      -- The wallpaper as a far layer: it follows the camera at a fraction of
      -- the windows' speed and shrinks a little as you zoom out.
      parallax = {
        enabled = true,
        strength = 0.06,
        depth = 0.12,
        desktop = false,
      },

      chrome_animation = {
        enabled = true,
        top_namespace = "omarchy-bar",
        bottom_namespace = "omarchy-dock",
        top_travel = 1.35,
        bottom_travel = 1.08,
        top_scale = 0.82,
        bottom_scale = 0.92,
        opacity = 0.0,
      },

      wallpaper = 0,
      blur = false,
      blur_strength = 0.7,
    },
  },
})

hl.curve("hyprhomeEase", {
  type = "bezier",
  points = { { 0.22, 1.0 }, { 0.36, 1.0 } },
})

-- What you changed live wins over the values above. Delete a line in
-- hyprhome-tuning.lua to hand that setting back to this file.
do
  local ok, tuned = pcall(dofile, hl.plugin.hyprhome.tuning_file())
  if ok and type(tuned) == "table" then
    local tree = {}
    for key, value in pairs(tuned) do
      local node, parts = tree, {}
      for part in string.gmatch(key, "[^:]+") do
        parts[#parts + 1] = part
      end
      for i = 1, #parts - 1 do
        node[parts[i]] = node[parts[i]] or {}
        node = node[parts[i]]
      end
      node[parts[#parts]] = value
    end
    hl.config({ plugin = { hyprhome = tree } })
  end
end

-- Login restore: opens the windows of your last session again after login, each
-- in its place. The session is saved every 15 seconds; to save it right before
-- logging out too, run `hyprhome-restore save` (it is next to the plugin).
hl.plugin.hyprhome.restore({
  enabled = false,
  -- Seconds the place of a slow app stays empty. After that the other windows
  -- use the room until it comes.
  wait = 60,
  -- Apps that need another command than the one they run as: class = command.
  commands = {
    steam = "steam",
    spotify = "spotify-launcher",
  },
  -- Windows an app does not open again by itself, and what opens them.
  windows = {
    { class = "steam", title = "Friends List", command = "steam steam://open/friends" },
  },
  -- What to start again inside kitty: true repeats the command it was started
  -- with, false leaves it out. btop, htop, nvtop, nvim, vim, yazi, lazygit,
  -- opencode and claude are repeated already.
  terminal_programs = {},
  -- Window classes that are never saved.
  skip = {},
})

---- KEYS ----

local canvas = hl.plugin.hyprhome.canvas

bind("SUPER + CTRL + G", "Canvas on this monitor", function() canvas("toggle") end)
bind("SUPER + CTRL + SHIFT + G", "Canvas on every monitor", function() canvas("toggle all") end)
bind("SUPER + CTRL + F", "Find a window on the canvas", function()
  if not pcall(canvas, "search") then
    canvas("open")
    canvas("search")
  end
end)
bind("SUPER + CTRL + A", "Tidy the canvas up", function() pcall(canvas, "arrange") end)
bind("SUPER + CTRL + Z", "Undo on the canvas", function() pcall(canvas, "undo") end)

-- A key that does `action` on the canvas, and what it always did without one.
local function canvas_or(action, dispatcher)
  return function()
    if not pcall(canvas, action) then
      hl.dispatch(dispatcher)
    end
  end
end
local function rebind(keys, description, action, dispatcher, opts)
  hl.unbind(keys)
  bind(keys, description, canvas_or(action, dispatcher), opts)
end

-- Alt+Tab: a tap goes back to the window before, holding Alt shows the list.
rebind("ALT + TAB", "Recent windows", "switch next", hl.dsp.window.cycle_next(), { repeating = true })
rebind("ALT + SHIFT + TAB", "Recent windows, backwards", "switch prev", hl.dsp.window.cycle_next({ next = false }), { repeating = true })

for _, move in ipairs({ { "LEFT", "left", "l" }, { "RIGHT", "right", "r" }, { "UP", "up", "u" }, { "DOWN", "down", "d" } }) do
  local key, direction, short = move[1], move[2], move[3]
  -- SUPER + arrows go to the nearest window that way, also on the next monitor.
  hl.unbind("SUPER + " .. key)
  bind("SUPER + " .. key, "Focus window " .. direction, function()
    if not pcall(hl.plugin.hyprhome.navigate, direction) then
      hl.dispatch(hl.dsp.focus({ direction = short }))
    end
  end)
  -- SUPER + SHIFT + arrows move the window: a step on the canvas, else swap.
  rebind("SUPER + SHIFT + " .. key, "Move window " .. direction, "nudge " .. direction, hl.dsp.window.swap({ direction = short }), { repeating = true })
end

-- The window fills the screen, and goes back when pressed again.
rebind("SUPER + T", "Fill the screen (canvas) / float", "fill", hl.dsp.window.float({ action = "toggle" }))
-- The window stays put on the screen while the canvas moves.
rebind("SUPER + O", "Pin to the screen", "pin", hl.dsp.window.pin())

-- Tiling keys do nothing on the canvas. Neither do groups: a group made there
-- crashes Hyprland when it quits.
rebind("SUPER + J", "Toggle split", "noop", hl.dsp.layout("togglesplit"))
rebind("SUPER + P", "Pseudo-tile", "noop", hl.dsp.window.pseudo())
rebind("SUPER + G", "Toggle group", "noop", hl.dsp.group.toggle())

-- Nor do the workspace keys: every monitor has one canvas.
for i = 1, 10 do
  local key, workspace = "code:" .. (i + 9), tostring(i)
  rebind("SUPER + " .. key, "Workspace " .. i, "noop", hl.dsp.focus({ workspace = workspace }))
  rebind("SUPER + SHIFT + " .. key, "Move window to workspace " .. i, "noop", hl.dsp.window.move({ workspace = workspace }))
end
rebind("SUPER + mouse_down", "Next workspace", "noop", hl.dsp.focus({ workspace = "e+1" }))
rebind("SUPER + mouse_up", "Previous workspace", "noop", hl.dsp.focus({ workspace = "e-1" }))
