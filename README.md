# hyprhome

A zoomable canvas for every monitor in [Hyprland](https://hypr.land), and your
windows back in their places after login.

![The canvas on one monitor, with windows spread out on it](docs/images/canvas.png)

## What it does

**The canvas.** Press a key and the monitor you are on zooms out to an endless
canvas. Its windows float there at any size; pan, zoom and put them where you
like. Press the key again and they are back in their normal tiled places.

- Every monitor has its own canvas. Use it on one and keep tiling on the others.
- Windows can be dragged from one canvas to another, and to monitors without one.
- Apps stay usable while zoomed out: click, scroll and type as always.
- Find a window by typing part of its title or app name.
- Tidy everything up with one key, and undo it.

**The login restore** (optional). After login your windows open again, each on
its monitor and in its exact place in the layout. A slow app's place stays empty
until it is there, so nothing gets moved around.

![Finding a window by typing](docs/images/search.png)

## Install

You need Hyprland 0.57 with its Lua config (`~/.config/hypr/hyprland.lua`), and
GCC 15 or newer. On Arch:

```sh
sudo pacman -S --needed base-devel git hyprland hyprgraphics pango lua python wayland-protocols
git clone https://github.com/yigitlevent/hyprhome.git
cd hyprhome
./install.sh
```

It asks whether you want the login restore, builds everything, and starts it.
Your own settings are never overwritten, and everything it changes is copied to
`~/.local/share/hyprhome-backups` first.

| Command | What it does |
| --- | --- |
| `git pull && ./install.sh` | Update. **Also needed after every Hyprland update.** |
| `./install.sh --go-back` | Undo the last install or update |
| `./install.sh --uninstall` | Remove hyprhome, keep your settings |
| `./install.sh --purge` | Remove everything, settings and backups too |

An update starts with your next login; until then the version you have keeps
running. Going back works from a text console as well (`Ctrl + Alt + F3`), should
Hyprland not start: `~/.local/share/hyprhome/install.sh --go-back`.

**Coming from Phantomat?** The installer takes it out, brings your settings along
and keeps a backup. Keys you changed yourself have to be set again.

## Keys

`SUPER` is the Windows key. All keys are in `~/.config/hypr/hyprhome.lua`; change
them there.

| Keys | What they do |
| --- | --- |
| `SUPER + CTRL + G` | Canvas on this monitor, and back |
| `SUPER + CTRL + SHIFT + G` | Canvas on every monitor |
| `SUPER + CTRL + F` | Find a window |
| `SUPER + CTRL + A` | Tidy the canvas up |
| `SUPER + CTRL + Z` | Undo |
| `SUPER` + arrows | Go to the nearest window that way, also on the next monitor |
| `SUPER + SHIFT` + arrows | Move the window (on the canvas) or swap it |
| `ALT + TAB` | Back to the window before; hold `ALT` for the list |
| not set | Send the window to the next monitor: `hl.plugin.hyprhome.canvas("send left")`, or `right`, `up`, `down` |
| `SUPER + T` | Fill the screen with the window, and back |
| `SUPER + O` | Keep the window in place while the canvas moves |

**These replace what the same keys did before.** The tiling, group and workspace
keys (`SUPER + J`, `P`, `G`, `1` to `0`) work as usual without a canvas and do
nothing on one.

**Mouse:** drag empty space to move the canvas, and use the wheel there to zoom. With
`CTRL` held both work over windows too. Move a window by its title bar, or anywhere in
it with `SUPER` held (`SUPER` + right button resizes).

**What it remembers**, also after a restart (`remember_layout`):

- Where each monitor was looking, and how far it was zoomed.
- The place of an app: open it again and it is back there, and you look at it.
- The size of an app: what you last resized one of its windows to is what the
  next one gets, opened or moved in. The ones already there stay as they are.

Windows are always on the grid, position and size (`snap_enabled`). A window that
can't be resized, or that fills the screen (`SUPER + T`), keeps its size.

**While finding:** `Enter` goes to the window, `SHIFT + Enter` brings it to you,
`Esc` goes back, and `F1` lists every key.

## Settings

Everything is in `~/.config/hypr/hyprhome.lua`, with comments. Hyprland uses it as
soon as you save it.

You can also change the look while you watch, with the `tune` action on a key you
like:

```lua
hl.bind("SUPER + CTRL + T", function() hl.plugin.hyprhome.canvas("tune")() end)
```

Pick a setting with `↑` `↓` and change it with `←` `→`. Those changes are kept in
`hyprhome-tuning.lua` next to it. A bar can offer the same settings, see
[docs/scripting.md](docs/scripting.md#settings).

### Login restore

Set `enabled = true` in the `restore` part of the settings. The open windows are
saved every 15 seconds. To save right before you log out as well, let your
logout key run this first:

```sh
~/.local/share/hyprhome/hyprhome-restore save
```

- **Apps** are started again with the command they were running with. Where that
  doesn't work, give the right one under `commands`.
- **Browsers** bring back their own tabs; turn that on in the browser.
- **Terminals:** kitty opens in the same folder and starts known programs again
  (btop, nvim, yazi and others; add yours under `terminal_programs`). Other
  terminals only open again.
- **The place of a slow app** is kept for 60 seconds (`wait`). After that the
  other windows use the room, and it gets its place back when it does open.

`hyprhome-restore show` lists what would be opened. The saved session is in
`~/.local/state/hyprhome`. It holds window titles and commands, and never leaves
your computer.

## Good to know

- hyprhome reaches deep into Hyprland, so a new Hyprland version can break it
  until it is updated. It then doesn't load, and everything else works as usual.
- It is used every day on one computer (Arch, Hyprland 0.57.2, four monitors);
  other setups are less tested.
- Tiling groups can't be made on a canvas.
- If you close a window in the first seconds after login, its place can stay
  empty for up to a minute: it might have been the app's startup window.

## If something is wrong

- **"this build is for a different Hyprland version":** Hyprland was updated. Run
  `./install.sh` again.
- **Nothing happens on `SUPER + CTRL + G`:** look at `hyprctl plugin list` and
  `hyprctl configerrors`.
- **A window didn't come back after login:** `~/.local/state/hyprhome/log` says why.

When you open an issue, please add the output of `hyprctl version`.

## More

- [How windows behave on the canvas](docs/canvas.md)
- [For scripts and your own keys](docs/scripting.md)
- [Working on hyprhome](CONTRIBUTING.md)

## Where it comes from

hyprhome is a modification of [Phantomat](https://github.com/kaolti/phantomat) by
Zsolt Kacso, which grew out of
[hyprland-scroll-overview](https://github.com/yayuuu/hyprland-scroll-overview) by
Daniel Skorupa (yayuuu) and the plugins of Vaxry and Hypr Development. The move to
Hyprland 0.57 builds on work by
[phamnv and stierrrrr-boop](https://github.com/stierrrrr-boop/phantomat/tree/hyprland-0.57).
Most of the canvas code is theirs, and the whole history is in this repository.
None of them endorse this project.

What is different from Phantomat:

- Every monitor has its own canvas, instead of one shared by all.
- The canvas is something you open and close. Closing it brings the tiled layout
  back exactly.
- Windows can be dragged between canvases and normal monitors.
- The login restore is new.
- Finding has a key of its own, and clicks on a canvas go to the apps.
- Workspaces as places on the canvas, and the canvas that is always on, are gone.
- One install script installs, updates, goes back and uninstalls.
- Many fixes, among them for X11 menus, the focus between monitors and closing
  the canvas.
- The tests run in hidden desktops.

## License

BSD 3-Clause, see [LICENSE](LICENSE).
