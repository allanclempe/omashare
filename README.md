# Omashare

![Omashare window picker](docs/screenshot.png)

A Hyprland screen, workspace, window, and region share picker for Omarchy.

Omashare speaks `xdg-desktop-portal-hyprland`'s `custom_picker_binary` protocol and enriches portal entries with live Hyprland compositor metadata so windows in tab groups (including hidden inactive tabs) and windows on other or special workspaces are always easy to find and pick.

## Features

- **Never gets lost on Hyprland:** runs as a `LayerOverlay` surface with exclusive keyboard interactivity pinned to the focused monitor, with an outside-click scrim to cancel cleanly.
- **Workspace-grouped & tab-group-aware window list:** joins `XDPH_WINDOW_SHARING_LIST` with Hyprland's IPC socket to group windows by workspace (active workspace first, special workspaces clearly marked), keep tabs of each Hyprland group contiguous in tab order, and label both active (`Tab 1/3`) and hidden (`Hidden tab 2/3`) group members.
- **Instant search & quick filters:** type immediately to filter across window title, app class, workspace, monitor, or `grouped` / `hidden` state, or click workspace/group chips.
- **Full `xdg-desktop-portal-hyprland` 1.5+ support:** Windows (`window:`), Screens (`screen:` with proportional spatial monitor map), Workspaces (`workspace-id:` with per-workspace window summaries), and Region (`region:` via `slurp -f "%o %X %Y %W %H"`).
- **Non-blocking Wayland live previews:** captures window, output, and workspace thumbnails off the GUI thread via `ext-image-copy-capture-v1`, `hyprland-toplevel-mapping-v1`, and `hyprland-workspace-image-capture-source-v1`, with per-frame timeouts and crisp desktop-entry app icon fallbacks.
- **Native Omarchy integration:** follows Omarchy's active theme (dark and light), Hyprland's `decoration:rounding`, and Omarchy's language live.

## Keyboard Shortcuts

| Shortcut | Action |
| --- | --- |
| `↑` `↓` `←` `→` | Move selection |
| `Enter` | Share selected item (or launch region picker) |
| `Tab` / `Shift+Tab` | Switch category tabs |
| `Ctrl+1` – `Ctrl+4` | Jump to Windows, Screens, Workspaces, or Region |
| `Ctrl+F` / `/` | Focus window search |
| `Ctrl+G` | Toggle grouped windows filter |
| `Ctrl+R` | Refresh windows and previews |
| `F1` / `Ctrl+?` | Show or hide shortcuts |
| `Esc` / `Ctrl+Q` | Clear search / filter, or cancel |

## Building and Testing

```bash
bin/build
bin/test
cmake --install build --prefix ~/.local
```

## Using with `xdg-desktop-portal-hyprland`

Point `~/.config/hypr/xdph.conf` at `omashare` (use the full path `~/.local/bin/omashare` before packaging into `/usr/bin/omashare`) and restart `xdg-desktop-portal-hyprland`:

```ini
screencopy {
    allow_token_by_default = true
    custom_picker_binary = /home/<user>/.local/bin/omashare
}
```

```bash
systemctl --user restart xdg-desktop-portal-hyprland
```
