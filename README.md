# kdown

<p align="center">
  <img src="assets/kdown.svg" width="96" height="96" alt="kdown icon"/>
</p>

Ultra-lightweight, single-threaded (`Threads=1`), pure-black native Wayland download manager for both **general files (`curl`)** and **web video/audio (`yt-dlp`)**, with smart folder routing, zero-garbage cancellation, ISP privacy protection, and a lightweight Firefox extension.

No OpenGL/EGL, no GTK/Qt, no Cairo/Pango, no Electron, no `libcurl`/`libssl`/`libpthread` linkage — just pure C11, `wayland-client`, `xkbcommon`, `curl`, and `yt-dlp`.

## Features

- **Hybrid file + media downloader**:
  - Direct file downloads via non-blocking `curl` subprocesses (`.pdf`, `.iso`, `.zip`, `.tar.gz`, `.docx`, `.epub`, `.png`, `.AppImage`, `.deb`, `.7z`, `.rar`, `.mp3`, `.flac`, etc., or any link sent with `kind: "file"` / `--file`).
  - Video & audio downloads via non-blocking `yt-dlp` subprocesses with a two-pane `kbit`-native picker (interactive candidate list with search filter, separate checkbox toggle & row focus, source/resolution/subtitle badges, and draggable split divider paired with an Options Inspector featuring live filename editing with locked extension, separate **Video** / **Audio only** mode switch, dynamic `[Best] [4K] [1440p] [1080p] [720p] [480p]` quality presets, container/audio format pills `Auto`/`MP4`/`MKV`/`WebM` and `Orig`/`MP3`/`M4A`/`Opus`/`FLAC`, context-sensitive subtitles `Off`/`Save`/`Embed` + detected language cycler excluding `live_chat`/`danmaku`, Metadata/Thumbnail toggle switches with compatibility hints, and live destination preview). GIFs and GIF-loop pseudo-videos are filtered out of mixed video probes and routed to `Images` (`~/Pictures`).
  - Safe fallback: if a `yt-dlp` probe finds no media on a direct downloadable file URL, `kdown` offers it as a direct file download (plain HTML webpages are never downloaded as `.html`).
- **Smart category + custom extension folder routing**:
  - Built-in category folders (`Documents`, `Video`, `Audio`, `Images`, `Archives`, `Programs`, and fallback `Default`), all editable from the in-app **Rules & Privacy** view (`s`) or `~/.config/kdown/config.toml`.
  - Custom per-extension overrides (e.g. `.pdf -> ~/Documents/PDF`, `.iso -> ~/Downloads/ISO`, `.tar.gz -> ~/Downloads/Archives/Tarballs`). Longest suffix wins (`.tar.gz` beats `.gz`), and custom `[extensions]` rules always take precedence over `[categories]`.
  - Destination directories are created automatically (`mkdir -p`) before starting a download, and can be overridden per-download (`d` in the picker/confirm view).
- **Zero-garbage cleanup on cancel, error, or shutdown**:
  - Direct file downloads write to `<dest>/<file>.kdown.part` and atomically rename on completion (auto-suffixing `(1)`, `(2)`, ... on filename collision). On cancel, error, or shutdown, the subprocess group is terminated, reaped, and the `.kdown.part` file is deleted.
  - `yt-dlp` downloads isolate temporary fragments in `<dest>/.kdown-tmp-<id>/` (`-P temp:` + `-P home:`). On completion, cancel, error, or shutdown, the `.kdown-tmp-<id>/` directory is removed completely.
- **ISP privacy protection (fail-closed)**:
  - **Tor mode** (default): automatically starts a private on-demand Tor client when `kdown` opens, routes downloads and DNS remotely through `socks5h://127.0.0.1:9050` (zero DNS leaks to your ISP), and terminates Tor cleanly when `kdown` closes or switches away from Tor mode (no background daemon left running).
  - **Custom SOCKS5h/HTTP proxy mode**: routes traffic & DNS through your own proxy (automatically upgrading `socks5://` to `socks5h://`).
  - **DoH + HTTPS-only mode**: direct HTTPS downloads using DNS-over-HTTPS (`--doh-url`, default Quad9).
  - **Fail-closed (`strict_privacy = true`)**: never silently falls back to a direct ISP connection when Tor/proxy is unreachable.
  - **HTTPS-only (`https_only = true`)**: blocks plaintext `http://` URLs and HTTP redirects, strips `Referer`, and never reads browser cookies.
  - Live top-bar privacy badge (`[TOR]` / `[TOR:OFF]` / `[PROXY]` / `[DOH]`).
- **Minimalist pure-black Wayland UI**: Distraction-free monochrome interface inspired by `kimv`, HiDPI/fractional-scale crisp bitmap rendering, 0.0% idle CPU.
- **Lightweight Firefox extension**: Event-driven (`persistent: false`), zero idle CPU/RAM, zero cookies/referer sent. Clicking the toolbar icon opens a pure-black minimalist popup with a **Download Watcher (Links)** toggle (skips manual image downloads so Save Image As stays purely in Firefox), **"Grab videos on tab"** (filters out GIFs/stickers/looping pseudo-videos), and a **"Pick image on page" (`Cursor +`)** crosshair picker for downloading protected or overlayed images (`<img>`, `srcset`, `<picture>`, `<svg><image>`, CSS `background-image`, and untainted `<canvas>`). Right-click **"Download with kdown"** and `Super+Alt+D` / `Alt+Shift+D` always remain enabled.

## Dependencies

**Runtime:**
- `wayland`, `libxkbcommon`, `curl`, `yt-dlp`
- `tor` (recommended for ISP-private downloads via `socks5h://127.0.0.1:9050`)
- `ffmpeg` (optional, recommended for merging `yt-dlp` `bestvideo+bestaudio` streams)

**Build:**
- `gcc` (C11), `make`, `pkg-config`, [`kbit`](../kbit) (sibling `../kbit` or installed via `pkg-config kbit`)

On Arch Linux:

```sh
sudo pacman -S --needed wayland libxkbcommon curl yt-dlp ffmpeg tor
```

`kdown` starts and stops its own private Tor client automatically while open — you do **not** need to enable `tor.service` in the background.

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
| **Firefox** | Toolbar icon | Open popup to toggle Link Watcher, grab videos, or launch **`Cursor +`** image picker |
| **Firefox** | `Super+Alt+D` | Send active tab & detected real videos to `kdown` (`yt-dlp`, filters GIFs/loops) |
| **Firefox** | `Alt+Shift+D` | Native WebExtension fallback shortcut |
| **Firefox** | Right-click link / media | **"Download with kdown"** (always active even when Link Watcher is off) |
| **Global** | `Ctrl+V` | Paste URL from clipboard (auto-detects file vs video) |
| **Global** | `s` | Toggle **Rules & Privacy** settings view |
| **Global** | `q` / `Ctrl+Q` | Quit (cancels & cleans up active temporary files) |
| **Downloads** | `j` / `k` / `↑` / `↓` | Select download row |
| **Downloads** | `c` / `x` | Cancel active download & delete partials (or remove finished item) |
| **Downloads** | `r` | Retry failed / cancelled download |
| **Downloads** | `Delete` | Remove download from list |
| **Downloads** | `Shift+C` | Clear finished / cancelled / failed downloads |
| **Picker / Confirm** | `n` / `r` / `F2` | Rename file or video before downloading (keeps extension locked) |
| **Picker / Confirm** | `d` / `Shift+D` | Override destination folder for this download |
| **Picker (Video)** | `/` / `j` / `k` / `Space` / `a` | Filter list, move focus, toggle checkbox inclusion, and toggle `All` / `None` |
| **Picker (Video)** | `v` | Switch between **Video** and **Audio only** mode |
| **Picker (Video)** | `1`–`6` / `←` `→` / `Tab` | Choose available video quality (`Best`, `4K`, `1440p`, `1080p`, `720p`, `480p`) |
| **Picker (Video)** | `f` | Cycle container (`Auto`, `MP4`, `MKV`, `WebM`) or audio format (`Orig`, `MP3`, `M4A`, `Opus`, `FLAC`) |
| **Picker (Video)** | `c` / `g` | Cycle subtitles (`Off`/`Save`/`Embed`, video mode w/ real subs only) / cycle detected subtitle language (`All`) |
| **Picker (Video)** | `m` / `t` | Toggle metadata / toggle thumbnail (disabled when unsupported, e.g. WebM or missing thumbnail/`ffmpeg`) |
| **Picker / Confirm** | `Enter` / `Esc` | Start download(s) / Cancel |
| **Rules & Privacy** | `j` / `k` / `↑` / `↓` | Navigate privacy options, category folders, and extension rules |
| **Rules & Privacy** | `Enter` / `Space` | Toggle/cycle privacy option or pick folder |
| **Rules & Privacy** | `e` | Inline-edit URL or folder path |
| **Rules & Privacy** | `a` | Add a new custom extension rule (e.g. `.iso`) |
| **Rules & Privacy** | `x` / `Delete` | Delete selected custom extension rule |
| **Rules & Privacy** | `Esc` / `s` | Return to downloads list |

## Configuration

On first launch, `/etc/kdown/config.toml` is copied to `~/.config/kdown/config.toml`:

```toml
[options]
download_dir = "~/Downloads"
default_quality = "best"
max_concurrent = 2
file_dialog = true

[privacy]
mode = "tor"
tor_proxy = "socks5h://127.0.0.1:9050"
proxy_url = ""
doh_url = "https://dns.quad9.net/dns-query"
https_only = true
strict_privacy = true

[categories]
documents = "~/Documents"
video = "~/Videos"
audio = "~/Music"
images = "~/Pictures"
archives = "~/Downloads/Archives"
programs = "~/Downloads/Programs"

[extensions]
pdf = "~/Documents/PDF"
iso = "~/Downloads/ISO"
"tar.gz" = "~/Downloads/Archives/Tarballs"
```

## CLI Usage

```sh
kdown                                # Launch GUI
kdown "https://..."                  # Launch or forward URL (auto-detects file vs video)
kdown --file "https://..."           # Force direct file download (curl)
kdown --media "https://..."          # Force media page probe (yt-dlp)
kdown --add "https://..."            # Forward URL via IPC (auto-launches GUI if closed)
kdown -d ~/Downloads                 # Override default download directory for this session
kdown --native-msg                   # Firefox Native Messaging stdio bridge
```

## Testing

```sh
make test       # Unit tests + deterministic randomized property/fuzz tests
make test-asan  # Same suite under AddressSanitizer + UndefinedBehaviorSanitizer
```
