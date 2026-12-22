(() => {
  "use strict";

  const toggleBtn = document.getElementById("watcher-toggle");
  const toggleLabel = document.getElementById("watcher-label");
  const toggleDesc = document.getElementById("watcher-desc");
  const badge = document.getElementById("watcher-badge");
  const btnGrab = document.getElementById("btn-grab");
  const btnPickImage = document.getElementById("btn-pick-image");
  const statusEl = document.getElementById("status");

  let watcherEnabled = false;
  let saving = false;

  function setStatus(text, kind) {
    statusEl.textContent = text;
    statusEl.className = kind ? `status ${kind}` : "status";
  }

  function applyState(enabled) {
    const on = Boolean(enabled);
    watcherEnabled = on;
    toggleBtn.setAttribute("aria-checked", on ? "true" : "false");
    toggleBtn.classList.toggle("on", on);
    toggleLabel.textContent = on ? "Active" : "Inactive";
    toggleDesc.textContent = on
      ? "Auto-send file downloads to kdown"
      : "Keep browser downloads in Firefox";
    badge.textContent = on ? "WATCHER ON" : "WATCHER OFF";
    badge.classList.toggle("on", on);
  }

  async function loadState() {
    try {
      const resp = await browser.runtime.sendMessage({ type: "getState" });
      applyState(resp && resp.interceptDownloads !== false);
    } catch (_) {
      applyState(true);
    }
  }

  async function updateWatcher(enabled) {
    if (saving) return;
    saving = true;
    const prev = watcherEnabled;
    applyState(enabled);
    try {
      const resp = await browser.runtime.sendMessage({
        type: "setIntercept",
        enabled: Boolean(enabled)
      });
      const active = Boolean(resp && resp.interceptDownloads);
      applyState(active);
      setStatus(
        active ? "Watcher active (links auto-sent)" : "Watcher inactive (right-click & yt-dlp active)",
        active ? "ok" : ""
      );
    } catch (_) {
      applyState(prev);
      setStatus("Failed to save setting", "err");
    } finally {
      saving = false;
    }
  }

  toggleBtn.addEventListener("click", () => {
    updateWatcher(!watcherEnabled);
  });

  btnGrab.addEventListener("click", async () => {
    btnGrab.disabled = true;
    setStatus("Scanning page for videos...", "");
    try {
      const resp = await browser.runtime.sendMessage({ type: "grabActiveTab" });
      if (resp && resp.ok) {
        setStatus("Sent page to kdown (yt-dlp)", "ok");
      } else {
        setStatus((resp && resp.error) || "Cannot grab this page", "err");
      }
    } catch (_) {
      setStatus("Failed to contact kdown", "err");
    } finally {
      btnGrab.disabled = false;
    }
  });

  btnPickImage.addEventListener("click", async () => {
    btnPickImage.disabled = true;
    setStatus("Activating image picker...", "");
    try {
      const resp = await browser.runtime.sendMessage({ type: "startImagePick" });
      if (resp && resp.ok) {
        window.close();
        return;
      }
      setStatus((resp && resp.error) || "Cannot pick images on this page", "err");
    } catch (_) {
      setStatus("Failed to activate image picker", "err");
    } finally {
      btnPickImage.disabled = false;
    }
  });

  loadState();
})();
