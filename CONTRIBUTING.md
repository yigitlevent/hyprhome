# Working on hyprhome

Issues and pull requests are welcome.

For a bug, please add the output of `hyprctl version`, your monitors, and what you did
right before. After a crash, `coredumpctl info Hyprland` shows where it happened. Look
through what you post: window titles can be private.

## Building

```sh
make -j"$(nproc)" OUT=.build/dev/hyprhome.so all restore
```

This leaves the installed version alone. `./install.sh` installs what you have, and it
starts with your next login.

## Testing

```sh
tests/suite/run              # everything, about 5 minutes
tests/suite/run drag x11     # only tests with these words in their name
```

The tests start Hyprland in a hidden desktop with four virtual monitors, so they don't
touch your windows or settings. They need KWin, kitty, grim, Python with GTK 3
(`python-gobject`), Xwayland, libx11 and libxrandr. Full output is in `.build/test`.

Please run them all before sending a change, and add a check for what you fixed.

## Where things are

| Folder | What is in it |
| --- | --- |
| `src/canvas` | The canvas: windows, camera, arranging, undo, focus, fullscreen |
| `src/input` | Mouse, keyboard, touch and gestures |
| `src/render` | Drawing: windows, wallpaper, grid, minimap, lens |
| `src/search` | Finding windows, Alt+Tab, the live settings and their looks |
| `src/settings` | Options, live changes, remembered positions |
| `src/hyprland` | Where it hooks into Hyprland; a new version mostly breaks this |
| `src/restore` | The plugin's side of the login restore |
| `restore` | The login restore, a program of its own |
| `examples/hyprhome.lua` | The settings and keys people get |
| `tests/suite` | The tests |

Format C++ with `clang-format -i`.
