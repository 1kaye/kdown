# kdown

<p align="center">
  <img src="assets/kdown.svg" width="96" height="96" alt="kdown icon"/>
</p>

Ultra-lightweight, single-threaded (`Threads=1`), pure-black native Wayland video download manager powered by `yt-dlp`, with a minimal event-driven Firefox extension.

No OpenGL/EGL, no GTK/Qt, no Cairo/Pango, no Electron — just pure C11, `wayland-client`, `xkbcommon`, and `yt-dlp`.

## Features

- **Minimalist pure-black UI**: Distraction-free monochrome interface inspired by `kimv`, HiDPI/fractional-scale crisp bitmap rendering, 0.0% idle CPU.
- **Video picker & quality presets**: Send any tab from Firefox (`Super+Alt+D`, `Alt+Shift+D`, or toolbar click), paste a URL (`Ctrl+V`), or drag-and-drop a link. Pick which video(s) to download and choose `[Best] [1080p] [720p] [480p] [Audio]`.
- **Live progress bars**: Non-blocking `yt-dlp` download queue with real-time percentage, speed, ETA, size, cancel, and retry.
- **Configurable download folder**: Click `Dir: ...` or press `d` to pick a folder via the native XDG Desktop Portal (`OpenFile` directory chooser, with `zenity`/`kdialog`/`yad` and inline path-edit fallback). Saved automatically to `~/.config/kdown/config.toml`.
- **Lightweight Firefox extension**: Zero idle CPU/RAM, event-driven background script + Native Messaging bridge (`kdown --native-msg` / `kdown-native-host`).

## Dependencies

**Runtime:**
- `wayland`, `libxkbcommon`, `yt-dlp`
- `ffmpeg` (optional, recommended for merging `bestvideo+bestaudio` streams)

**Build:**
- `gcc` (C11), `make`, `pkg-config`, `wayland-protocols`, `wayland-scanner`

On Arch Linux:

```sh
sudo pacman -S --needed wayland wayland-protocols libxkbcommon yt-dlp ffmpeg
```

## Build & Install

```sh
make
sudo make install
```

This installs:
- `/usr/local/bin/kdown`
- `/usr/local/bin/kdown-native-host` (symlink for Firefox Native Messaging)
- `/etc/kdown/config.toml` (auto-copied to `~/.config/kdown/config.toml` on first run)
- `/usr/local/share/applications/kdown.desktop`
- `/usr/local/share/icons/hicolor/scalable/apps/kdown.svg`

### Firefox Extension & Native Messaging Setup

Install the native messaging host manifest for your user:

```sh
./extension/install.sh --user
```

To auto-load the unpacked extension permanently on standard Firefox Release (via Firefox AutoConfig):

```sh
sudo ./extension/install.sh --system
```

Alternatively, load `extension/manifest.json` manually in Firefox via `about:debugging#/runtime/this-firefox` -> **Load Temporary Add-on...**.

## Keyboard Shortcuts

| Context | Key | Action |
|---|---|---|
| **Firefox** | `Super+Alt+D` | Send active tab & detected page videos to `kdown` |
| **Firefox** | `Alt+Shift+D` | Native WebExtension fallback shortcut |
| **Global** | `Ctrl+V` | Paste URL from clipboard & fetch videos |
| **Global** | `d` / `Ctrl+O` | Change download folder (native folder picker) |
| **Global** | `Shift+D` | Edit download folder path inline |
| **Global** | `q` / `Ctrl+Q` | Quit |
| **Video Picker** | `j` / `k` / `↑` / `↓` | Move selection |
| **Video Picker** | `Space` / Click | Toggle video selection |
| **Video Picker** | `a` | Toggle select all / none |
| **Video Picker** | `1`–`5` / `←` `→` / `Tab` | Choose quality (`Best`, `1080p`, `720p`, `480p`, `Audio`) |
| **Video Picker** | `Enter` | Start downloading selected video(s) |
| **Video Picker** | `Esc` | Cancel & return to downloads list |
| **Downloads** | `j` / `k` / `↑` / `↓` | Select download row |
| **Downloads** | `c` / `x` | Cancel active download (or remove finished item) |
| **Downloads** | `r` | Retry failed / cancelled download |
| **Downloads** | `Delete` | Remove download from list |
| **Downloads** | `Shift+C` | Clear finished / cancelled / failed downloads |

## Configuration

On first launch, `/etc/kdown/config.toml` is copied to `~/.config/kdown/config.toml`:

```toml
[options]
download_dir = "~/Downloads"
default_quality = "best"
max_concurrent = 2
file_dialog = true
```

## CLI Usage

```sh
kdown                           # Launch GUI
kdown "https://..."             # Launch or forward URL to running instance
kdown --add "https://..."       # Forward URL via IPC (auto-launches GUI if closed)
kdown -d ~/Videos               # Override download directory for this session
kdown --native-msg              # Firefox Native Messaging stdio bridge
```

## Testing

```sh
make test       # Unit tests + deterministic randomized property/fuzz tests
make test-asan  # Same suite under AddressSanitizer + UndefinedBehaviorSanitizer
```
