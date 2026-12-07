# Winsnap

![Winsnap](docs/screenshot.png)

Snap floating windows into screen zones on Omarchy / Hyprland — both by dragging any floating window to a screen edge or corner (via a background user service with a translucent Wayland layer-shell preview overlay) and from the Winsnap window or CLI.

## Features

- **Drag-to-edge Aero Snap background service (`winsnap daemon` / `winsnap.service`)**: runs in the background even when the Winsnap window is closed. Drag any floating window to the left or right edge (halves), top edge (maximize), bottom edge (bottom half), or any corner (quarters). A translucent click-through preview overlay shows the target zone and snaps the window the moment you release the mouse button.
- **15 screen snap zones**: halves, quarters, thirds, two-thirds, center, and maximize — respecting monitor scaling, rotation, reserved bar space, gaps, borders, and Omarchy floating titlebars (`hyprbars`).
- **Interactive monitor preview & live window list**: see open windows on the workspace, hover to preview target dimensions, and click or press a key to snap.
- **Undo & redo**: remembers each window's pre-snap geometry across drag-snaps, GUI snaps, and CLI runs.
- **Magnetic drag snap**: toggle Hyprland's live magnetic window/edge snapping (`general.snap`) and adjust snap distance right from the window or CLI.
- **Live Omarchy integration**: follows the Omarchy theme (light and dark), Hyprland corner rounding, language (including RTL), and Hyprland events.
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
| `D` | Toggle drag-to-edge background service |
| `G` | Toggle Hyprland magnetic drag snap |
| `W` | Switch between current workspace and all workspaces |
| `R` | Refresh windows |
| `?` | Show or hide keyboard shortcuts |
| `Q` | Quit |

## Background Service & CLI

```bash
systemctl --user enable --now winsnap.service  # Run drag-to-edge snapping automatically at login
winsnap service status                         # Check background service state
winsnap service start|stop|restart             # Manage background service

winsnap snap left                              # Snap the active window to the left half
winsnap snap top-right --gap 12                # Snap to top-right quarter with a 12 px gap
winsnap snap restore                           # Restore the window's pre-snap geometry
winsnap windows --json                         # List open windows as JSON
winsnap zones --json                           # List snap zones and computed coordinates
winsnap magnetic on --gap 10                   # Enable Hyprland magnetic drag snapping
```

## Build & Test

```bash
bin/build
bin/test
cmake --install build --prefix ~/.local
systemctl --user daemon-reload && systemctl --user enable --now winsnap.service
```
