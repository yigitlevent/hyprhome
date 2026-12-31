# How windows behave on the canvas

On a canvas windows don't tile: they float on an endless plane. This is what that
means for the things you normally do. The names in *italics* are the tests in
`tests/suite` that check it.

## Opening and closing

- **Every monitor has its own canvas**, with its own position and zoom. A monitor
  without one keeps tiling as usual. *beside*
- **Closing a canvas puts everything back.** Windows go to the tiled places and
  sizes they had, in whatever order you close the canvases. Windows you opened
  meanwhile are tiled with the rest. *layout, close*
- **The canvas remembers.** Open it again and windows are where you left them, also
  after a restart (`canvas.remember_layout`).
- **An empty monitor can have a canvas too.** Apps and launchers open on it when the
  pointer is there. *empty*

## Mouse

- **Over a window** clicks, dragging and scrolling go to its app, at any zoom.
  *input, x11*
- **Over empty space** dragging moves the canvas and the wheel zooms. *input*
- **Anywhere:** `CTRL` + drag moves the canvas and `CTRL` + wheel zooms. A `CTRL` +
  click still goes to the app. *input*
- `SUPER` + drag moves a window, `SUPER` + right-drag resizes it. Both snap to the grid
  when you let go (`canvas.snap_enabled`). *input*
- **A game that captures the mouse** to look around has all of it, `CTRL` + wheel
  included. Searching, `SUPER` + drag and going to another window free the mouse.
  *capture*
- **A game running inside another app**, as in Godot's editor, is part of that app's
  window: it stays in its place there and they move together. *embedded*
- A click on the minimap goes there. *keys*

With `navigator.pointer = true` the mouse is for the canvas instead: a click goes to
a window, dragging moves it, and the wheel always zooms.

## Between monitors

- **Drag a window to another canvas** and it belongs there from then on: that is
  where it is tiled after closing. *drag*
- **Drag it to a monitor without a canvas** and it is tiled there. The other way
  round it joins the canvas where you drop it. *beside*

## Focus

- **It follows the pointer**, also between monitors and over a fullscreen window.
  *beside, empty*
- **Arrows go to the nearest window that way**, from where the windows are now. One in
  the same row or column comes first. With nothing further that way they go on to the
  next monitor. *arrows*
- **A window focused from elsewhere**, by a dock for example, is brought into view on
  its own monitor. *focus*
- **Closing a window** moves the view to the next one if that is out of sight. With
  `canvas.follow_on_close = false` the view stays: the window under the pointer gets the
  focus, else the last used one in view, else none. *after_close*

## Finding a window

- Type part of a title or app name. Matches stay bright, and the view goes to the best
  one. Only windows of this monitor's canvas are found. *search*
- `Enter` goes to it, `SHIFT + Enter` brings it to where you were, and `Escape` goes
  back. *search*

## Fill and fullscreen

- **Fill** (`SUPER + T`) makes a window as big as the screen, minus bars and the usual
  gap. Again puts it back. *fullscreen*
- **Fullscreen**, with your own key or by the app, covers the monitor. The other
  monitors keep their canvas. Leaving it brings the canvas back as it was.
  *fullscreen*

## Pin

`SUPER + O` keeps a window in place on the screen while the canvas moves under it.
Again puts it back on the canvas, where it then is.

## What does nothing on a canvas

Splits, pseudo-tiling, groups and workspace keys have no meaning there, so the keys in
`hyprhome.lua` do nothing while a canvas is open. Leave the group key like that: a group
made on a canvas can crash Hyprland when it quits.
