# i3tileview

Window overview and mouse layout manager for **i3wm**, written in C++20 with GTK3, Cairo, and XComposite.

It shows all workspaces, tabbed/stacked containers, floating windows, and the scratchpad in a single overlay so you can inspect, filter, and rearrange windows directly.

## Screenshots

**Topology mode** (preserves i3 split/tabbed/stacked geometry per workspace):

![Topology mode](assets/topology.png)

**Grid mode** (uniform window grid across workspaces):

![Grid mode](assets/grid.png)

## How it works

- **Topology & Grid views**: Topology renders each workspace according to its i3 tree, expanding hidden tabs and stacked containers side-by-side/top-to-bottom so occluded windows remain visible. Grid flattens all open windows into uniform cards. Switch with `Tab` or the top-right toggle.
- **Background thumbnail cache (`--daemon`)**: Subscribes to i3 IPC window/workspace events and captures `XComposite` offscreen pixmaps in the background (with i3 reparenting frame fallback) so the overlay opens immediately. Without a compositor (e.g. `picom`), tiles fall back to app icons and titles.
- **Positional drag & drop**:
  - Drag a window onto the **left / right / top / bottom** edge of a target window card (across workspaces or within the same workspace) to move and place it on that side.
  - Drag onto an empty workspace card to move it there.
  - Drag onto **Scratchpad** to hide it, or **`+ WS N`** to move it to the next free workspace number.
- **Mouse actions**:
  - **Left-click window**: focus and close overlay.
  - **Left-click workspace header / empty card / `+ WS N`**: switch workspace and close overlay.
  - **Middle-click** or hover **`×`**: close (`kill`) the window while staying in the overview.
  - **Right-click window**: context menu (`Focus`, `Float` / `Tile`, `Pin Sticky`, `Fullscreen`, `Scratchpad`, quick workspace pills `1..9 +`, `Close Window`).
  - **Scroll wheel**: scroll vertically when workspaces overflow.
- **Keyboard controls**:
  - Type anywhere to filter by window title, `WM_CLASS`, instance, or workspace name.
  - `Arrow` keys or `Ctrl+h/j/k/l`: move selection.
  - `Enter`: focus selected window.
  - `Delete` or `Ctrl+w`: kill selected window.
  - `Tab`: toggle `Topology` / `Grid`.
  - `Esc`: clear filter, close menu, or dismiss overlay.

## Dependencies

Build-time dependencies (`pkg-config`):

- `g++` (C++20) and `make`
- `gtk+-3.0`, `cairo`, `pangocairo`, `gdk-pixbuf-2.0`
- `x11`, `xcomposite`, `xrender`, `xfixes`
- `nlohmann_json`

On Arch Linux:

```bash
sudo pacman -S base-devel pkgconf gtk3 cairo pango gdk-pixbuf2 libx11 libxcomposite libxrender libxfixes nlohmann-json
```

For live window thumbnails, run an X11 compositor such as `picom`.

## Build & Install

```bash
make
make test
make install
```

`make install` copies the binary to `~/.local/bin/i3tileview` and creates `~/.config/i3tileview/config.ini` from `config.ini.example` if one does not already exist.

## i3 Configuration

Add to `~/.config/i3/config`:

```i3config
exec --no-startup-id ~/.local/bin/i3tileview --daemon
bindsym --release $mod+o exec --no-startup-id ~/.local/bin/i3tileview --toggle
```

If you also want a mouse side/thumb button to toggle it (for example via OpenLogi / `logid`), bind that button to run `i3tileview --toggle`.

## Configuration

Optional configuration file at `~/.config/i3tileview/config.ini` (see [`config.ini.example`](config.ini.example)):

- `[appearance]`: hex colors (`#RRGGBB` or `#RRGGBBAA`), `font_family`, `mono_font_family`, `corner_radius` (`0`–`24`).
- `[layout]`: `default_mode` (`topology` or `grid`).
- `[capture]`: `thumb_max_size` (`128`–`1024`), `refresh_interval_sec` (`1`–`60`), `enable_thumbnails` (`true` / `false`).

## CLI Options

```text
-d, --daemon          Run background daemon (i3 event listener + thumbnail cache)
-t, --toggle          Toggle overlay on running daemon, or run once standalone (default)
    --show            Show overlay on running daemon
    --hide            Hide overlay on running daemon
    --status          Print running daemon status
    --quit            Stop running daemon
    --config <path>   Use custom INI configuration file
    --self-test       Verify live i3 IPC, monitor geometry, and X11 capture
    --dump-png <path> Render current overview to PNG and exit
-h, --help            Show help
-v, --version         Show version
```
