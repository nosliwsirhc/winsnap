# Winsnap

![Winsnap](docs/screenshot.png)

Windows Aero Snap / macOS Magnet-style window snapping for [Omarchy](https://omarchy.org) / Hyprland. Drag any floating or tiled window to a screen edge or corner to preview and snap it into place, or snap windows from the Winsnap app or CLI.

## Features

- **Drag-to-edge Aero Snap background service (`winsnap daemon` / `winsnap.service`)**: runs silently in the background even when the Winsnap window is closed.
  - Drag a floating window by its titlebar (or `Super + Left Drag` any floating or tiled window) to the left/right edge (halves), top edge (maximize), bottom edge (bottom half), or any corner (quarters).
  - A translucent, click-through Wayland layer-shell overlay previews the exact target zone and snaps on release. Dragging a tiled window to a snap zone converts it to a floating window cleanly on drop.
  - Includes an optional read-only Hyprland companion plugin (`winsnap-hypr.so`) for instant (<1 ms) mouse-release and compositor drag tracking with 0% idle CPU.
- **15 screen snap zones**: halves, quarters, thirds, two-thirds, center, and maximize — respecting monitor scaling, rotation, reserved bar space, gaps, borders, and Omarchy floating titlebars (`hyprbars`).
- **Interactive monitor preview & live window list**: inspect open windows on the workspace, hover to preview target dimensions, and click or press a key to snap.
- **Undo & redo**: remembers each window's pre-snap geometry across drag-snaps, GUI snaps, and CLI runs.
- **Magnetic drag snap**: toggle Hyprland's live magnetic window/edge snapping (`general.snap`) and adjust snap distance right from the window or CLI.
- **Live Omarchy integration**: follows the Omarchy theme (light and dark), Hyprland corner rounding, language (including RTL), and Hyprland events.
- **Headless CLI**: drive snapping from Hyprland keybindings or scripts with `--json` output and no display required.

## Install on Omarchy / Arch Linux

### Dependencies

```bash
sudo pacman -S --needed base-devel cmake pkgconf qt6-base qt6-declarative qt6-svg qt6-wayland layer-shell-qt hicolor-icon-theme
```

If Hyprland development headers are installed (standard on Omarchy), `winsnap-hypr.so` is built automatically alongside the app.

### Build, Test & Install

```bash
git clone https://github.com/nosliwsirhc/winsnap.git
cd winsnap
bin/test
cmake --install build --prefix ~/.local
systemctl --user daemon-reload
systemctl --user enable --now winsnap.service
```

After installing, **Winsnap** appears in the Omarchy app launcher (`Super + Space`), and drag-to-edge snapping runs automatically on login.

> **Tip for Hyprland `Super + Left Drag`:** If windows jump to center on the cursor when you start dragging with `Super + Left Drag`, add `hl.config({ binds = { drag_center_window = false } })` to `~/.config/hypr/input.lua` (or `binds { drag_center_window = false }` in `hyprland.conf`) and run `hyprctl reload`.

### Uninstall

```bash
systemctl --user disable --now winsnap.service
xargs rm -f < build/install_manifest.txt
```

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

## Contributing

Contributions, bug reports, and translations are welcome!

- Run the offscreen test suite before opening a PR: `bin/test -V`
- Lint QML changes with `/usr/lib/qt6/bin/qmllint --unqualified disable src/*.qml`
- To add a translation, copy `src/i18n/en.json` to `src/i18n/<code>.json`, add it to `src/resources.qrc`, and add localized entries to `share/winsnap.desktop` — `bin/test` validates all translation catalogs automatically.

## License

MIT — see [LICENSE](LICENSE).
