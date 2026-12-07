# Winsnap

![Winsnap](docs/screenshot.png)

Snap floating windows into screen zones on Omarchy / Hyprland, and control Hyprland's built-in magnetic edge snapping when dragging windows.

## Features

- **15 screen snap zones**: halves, quarters, thirds, two-thirds, center, and maximize — respecting monitor scaling, rotation, reserved bar space, gaps, borders, and Omarchy floating titlebars (`hyprbars`).
- **Interactive monitor preview**: see open windows on the workspace, hover to preview target dimensions, and click to snap.
- **Undo & redo**: remembers each window's pre-snap geometry across both GUI and CLI runs.
- **Magnetic drag snap**: toggle Hyprland's live magnetic window/edge snapping (`general:snap`) and adjust snap distance right from the window or CLI.
- **Live Omarchy integration**: follows the Omarchy theme (light and dark), Hyprland corner rounding, language (including RTL), and Hyprland window events without polling.
- **Headless CLI**: drive snapping from Hyprland keybindings or scripts with `--json` output and no display required.

## Keyboard Shortcuts

| Key | Action |
| --- | --- |
| `Space` | Snap to the selected zone |
| `H` / `L` / `K` / `J` | Snap to left, right, top, or bottom half |
| `1` – `4` | Snap to top-left, top-right, bottom-left, or bottom-right quarter |
| `5` – `7` | Snap to left, center, or right third |
| `8` – `9` | Snap to left or right two-thirds |
| `C` / `M` | Center or maximize |
| `Up` / `Down` | Select previous or next window |
| `Ctrl+Z` / `Ctrl+Shift+Z` | Undo or redo last snap |
| `G` | Toggle Hyprland magnetic drag snap |
| `W` | Switch between current workspace and all workspaces |
| `R` | Refresh windows |
| `?` | Show or hide keyboard shortcuts |
| `Q` | Quit |

## CLI

```bash
winsnap snap left                     # Snap the active window to the left half
winsnap snap top-right --gap 12       # Snap to top-right quarter with a 12 px gap
winsnap snap restore                  # Restore the window's pre-snap geometry
winsnap windows --json                # List open windows as JSON
winsnap zones --json                  # List snap zones and computed coordinates
winsnap magnetic on --gap 10          # Enable Hyprland magnetic drag snapping
winsnap magnetic toggle --json        # Toggle magnetic drag snapping
```

Optional global keybindings in `~/.config/hypr/bindings.lua`:

```lua
o.bind("SUPER + CTRL + H", "Snap window left", "winsnap snap left")
o.bind("SUPER + CTRL + L", "Snap window right", "winsnap snap right")
o.bind("SUPER + CTRL + K", "Snap window top", "winsnap snap top")
o.bind("SUPER + CTRL + J", "Snap window bottom", "winsnap snap bottom")
o.bind("SUPER + CTRL + M", "Snap window maximize", "winsnap snap maximize")
o.bind("SUPER + CTRL + C", "Snap window center", "winsnap snap center")
o.bind("SUPER + CTRL + Z", "Restore snapped window", "winsnap snap restore")
```

## Build & Test

```bash
bin/build
bin/test
cmake --install build --prefix ~/.local
```
