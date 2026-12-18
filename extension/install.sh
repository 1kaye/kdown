#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
TEMPLATE="$SCRIPT_DIR/kdown-host.json.in"

MODE=""
KDOWN_BIN=""
FIREFOX_DIR="/usr/lib/firefox"
SYS_EXT_DIR="/usr/local/share/kdown/extension"
USER_EXT_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/kdown/extension"

usage() {
  cat <<'EOF'
Usage: ./extension/install.sh [OPTIONS]

Install the kdown Firefox WebExtension and Native Messaging host.

Options:
  --user                 Install per-user native messaging host (~/.mozilla and
                         ~/.config/mozilla) and unpacked extension copy.
  --system               Install system-wide unpacked extension to
                         /usr/local/share/kdown/extension and Firefox AutoConfig
                         loader so standard Release Firefox loads it on every
                         startup (run with sudo).
  --kdown-bin PATH       Explicit path to the kdown binary.
  --firefox-dir DIR      Firefox install directory (default: /usr/lib/firefox).
  -h, --help             Show this help.

Examples:
  ./extension/install.sh --user
  sudo ./extension/install.sh --system

Fallback without AutoConfig:
  Open about:debugging#/runtime/this-firefox -> "Load Temporary Add-on..." ->
  select ~/.local/share/kdown/extension/manifest.json
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --user)
      MODE="user"
      shift
      ;;
    --system)
      MODE="system"
      shift
      ;;
    --kdown-bin)
      KDOWN_BIN="$2"
      shift 2
      ;;
    --firefox-dir)
      FIREFOX_DIR="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      usage >&2
      exit 1
      ;;
  esac
done

if [[ -z "$MODE" ]]; then
  if [[ $EUID -eq 0 ]]; then
    MODE="system"
  else
    MODE="user"
  fi
fi

resolve_kdown_bin() {
  if [[ -n "$KDOWN_BIN" ]]; then
    printf '%s\n' "$KDOWN_BIN"
    return
  fi
  if [[ -x "/usr/local/bin/kdown" ]]; then
    printf '%s\n' "/usr/local/bin/kdown"
    return
  fi
  if command -v kdown >/dev/null 2>&1; then
    command -v kdown
    return
  fi
  if [[ -x "$SCRIPT_DIR/../kdown" ]]; then
    printf '%s\n' "$(cd -- "$SCRIPT_DIR/.." && pwd)/kdown"
    return
  fi
  printf '%s\n' "/usr/local/bin/kdown"
}

copy_extension_files() {
  local dest="$1"
  install -d -m 0755 "$dest" "$dest/icons"
  install -m 0644 "$SCRIPT_DIR/manifest.json" "$dest/manifest.json"
  install -m 0644 "$SCRIPT_DIR/background.js" "$dest/background.js"
  install -m 0644 "$SCRIPT_DIR/content.js" "$dest/content.js"
  install -m 0644 "$SCRIPT_DIR/popup.html" "$dest/popup.html"
  install -m 0644 "$SCRIPT_DIR/popup.js" "$dest/popup.js"
  install -m 0644 "$SCRIPT_DIR/icons/kdown.svg" "$dest/icons/kdown.svg"
}

write_host_manifest() {
  local host_bin="$1"
  local dest_json="$2"
  install -d -m 0755 "$(dirname -- "$dest_json")"
  local escaped="${host_bin//&/\\&}"
  escaped="${escaped//|/\\|}"
  sed "s|@HOST_BIN@|$escaped|g" "$TEMPLATE" > "$dest_json"
  chmod 0644 "$dest_json"
}

install_user() {
  local bin_path
  bin_path="$(resolve_kdown_bin)"
  local host_link="$HOME/.local/bin/kdown-native-host"

  install -d -m 0755 "$HOME/.local/bin"
  ln -sfn "$bin_path" "$host_link"

  write_host_manifest "$host_link" "$HOME/.mozilla/native-messaging-hosts/kdown.json"
  write_host_manifest "$host_link" "$HOME/.config/mozilla/native-messaging-hosts/kdown.json"
  copy_extension_files "$USER_EXT_DIR"

  echo "Installed user native messaging host:"
  echo "  $host_link -> $bin_path"
  echo "  $HOME/.mozilla/native-messaging-hosts/kdown.json"
  echo "  $HOME/.config/mozilla/native-messaging-hosts/kdown.json"
  echo "  $USER_EXT_DIR/"
}

install_autoconfig() {
  local pref_dir="$FIREFOX_DIR/defaults/pref"
  local autoconfig_js="$pref_dir/autoconfig.js"
  local firefox_cfg="$FIREFOX_DIR/firefox.cfg"

  if [[ ! -d "$FIREFOX_DIR" ]]; then
    echo "Warning: Firefox directory not found at $FIREFOX_DIR; skipping AutoConfig." >&2
    return
  fi

  install -d -m 0755 "$pref_dir"
  cat > "$autoconfig_js" <<'EOF'
// Enable Firefox AutoConfig for local extension loading (kdown)
pref("general.config.filename", "firefox.cfg");
pref("general.config.obscure_value", 0);
pref("general.config.sandbox_enabled", false);
EOF
  chmod 0644 "$autoconfig_js"

  local block
  block="$(cat <<EOF
// BEGIN kdown
try {
  const KDOWN_EXT_ID = "kdown@kdown.local";
  const KDOWN_EXT_DIR = "$SYS_EXT_DIR";
  const kdownObserver = {
    observe(subject, topic) {
      if (topic !== "final-ui-startup") return;
      Services.obs.removeObserver(kdownObserver, "final-ui-startup");
      try {
        const { AddonManager } = ChromeUtils.importESModule(
          "resource://gre/modules/AddonManager.sys.mjs"
        );
        AddonManager.readyPromise
          .then(async () => {
            const existing = await AddonManager.getAddonByID(KDOWN_EXT_ID);
            if (existing) return;
            const dir = Cc["@mozilla.org/file/local;1"].createInstance(Ci.nsIFile);
            dir.initWithPath(KDOWN_EXT_DIR);
            if (dir.exists() && dir.isDirectory()) {
              await AddonManager.installTemporaryAddon(dir);
            }
          })
          .catch((err) => {
            Cu.reportError(err);
          });
      } catch (err) {
        Cu.reportError(err);
      }
    }
  };
  Services.obs.addObserver(kdownObserver, "final-ui-startup");
} catch (err) {
  if (typeof Cu !== "undefined") Cu.reportError(err);
}
// END kdown
EOF
)"

  if [[ -f "$firefox_cfg" ]]; then
    python3 - "$firefox_cfg" "$block" <<'PY'
import re, sys
path, block = sys.argv[1], sys.argv[2]
with open(path, "r", encoding="utf-8") as f:
    text = f.read()
pattern = re.compile(r"// BEGIN kdown.*?// END kdown", re.DOTALL)
if pattern.search(text):
    text = pattern.sub(lambda _: block, text)
else:
    if not text.endswith("\n"):
        text += "\n"
    text += "\n" + block + "\n"
with open(path, "w", encoding="utf-8") as f:
    f.write(text)
PY
  else
    printf '// Firefox AutoConfig (line 1 is ignored by Firefox)\n%s\n' "$block" > "$firefox_cfg"
  fi
  chmod 0644 "$firefox_cfg"

  echo "Installed Firefox AutoConfig loader:"
  echo "  $autoconfig_js"
  echo "  $firefox_cfg"
}

install_system() {
  if [[ $EUID -ne 0 ]]; then
    echo "System install requires root. Run: sudo ./extension/install.sh --system" >&2
    exit 1
  fi

  local bin_path
  bin_path="$(resolve_kdown_bin)"
  local host_link="/usr/local/bin/kdown-native-host"

  install -d -m 0755 "/usr/local/bin"
  ln -sfn "$bin_path" "$host_link"
  copy_extension_files "$SYS_EXT_DIR"
  write_host_manifest "$host_link" "/usr/lib/mozilla/native-messaging-hosts/kdown.json"
  install_autoconfig

  echo "Installed system extension & native messaging host:"
  echo "  $host_link -> $bin_path"
  echo "  /usr/lib/mozilla/native-messaging-hosts/kdown.json"
  echo "  $SYS_EXT_DIR/"
}

case "$MODE" in
  user)
    install_user
    ;;
  system)
    install_system
    ;;
esac
