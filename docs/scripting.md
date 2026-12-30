# For scripts and your own keys

## Actions

`hl.plugin.hyprhome.canvas("…")` runs an action. In your config:

```lua
hl.bind("SUPER + C", hl.plugin.hyprhome.canvas("toggle"))
```

From a shell:

```sh
hyprctl eval 'hl.plugin.hyprhome.canvas("open all")()'
```

It works on the canvas you are on. Actions that need a canvas give an error when
there is none. `hyprhome.lua` uses that to let a key do something else then; see
`canvas_or` there.

| Action | What it does |
| --- | --- |
| `toggle`, `open` | The canvas on this monitor. Add a monitor name or `all`: `open DP-1` |
| `close` | Closes every canvas, or only the one on a monitor: `close DP-1` |
| `search`, `search firefox` | Find a window |
| `tune` | Change the look live |
| `fit` | Show all windows |
| `land` | Go to the focused window at 100% |
| `frame` | Zoom so that the focused window fills the view |
| `summon` | Bring the focused window to the middle of the view |
| `back` | While finding: go back to where you were |
| `zoom in`, `zoom out` | Zoom |
| `pan left` (`right`, `up`, `down`) | Move the canvas |
| `nudge left` (`right`, `up`, `down`) | Move the focused window a step |
| `arrange` | Tidy up |
| `scatter` | Spread the windows out |
| `undo`, `redo` | Undo moving, resizing and tidying up |
| `fill` | The window fills the screen, and back |
| `pin` | The window stays put while the canvas moves, and back |
| `switch next`, `switch prev` | Alt+Tab |
| `noop` | Nothing. For keys that should do nothing on a canvas |

`hl.plugin.hyprhome.navigate("left")` (`right`, `up`, `down`) goes to the nearest
window that way, also on the next monitor.

## Touchpad gestures

```lua
hl.plugin.hyprhome.gesture({ fingers = 3, direction = "up" })
```

Three fingers up then open the canvas. `mods = "SUPER"` makes it need a key as well.

## State

`hyprctl hyprhome` prints the open canvases as JSON:

```json
{"screens": [{"monitor": "DP-1", "zoom": 0.592, "closing": false, "view": [65, -6, 4322, 2431]}],
 "fullscreen": [], "filled": [], "selected": ""}
```

`view` is the part of the canvas you see: x, y, width and height.

## Login restore

`hyprhome-restore` is in `~/.local/share/hyprhome`.

| Command | What it does |
| --- | --- |
| `hyprhome-restore save` | Save the open windows now |
| `hyprhome-restore show` | List what would be opened |
| `hyprhome-restore start` | What the plugin runs at login |
