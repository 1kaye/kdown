(() => {
  "use strict";

  const radioOn = document.getElementById("watcher-on");
  const radioOff = document.getElementById("watcher-off");
  const rowOn = document.getElementById("row-on");
  const rowOff = document.getElementById("row-off");
  const badge = document.getElementById("watcher-badge");
  const btnGrab = document.getElementById("btn-grab");
  const statusEl = document.getElementById("status");

  function setStatus(text, kind) {
    statusEl.textContent = text;
    statusEl.className = kind ? `status ${kind}` : "status";
  }

  function applyState(enabled) {
    const on = Boolean(enabled);
    radioOn.checked = on;
    radioOff.checked = !on;
    rowOn.classList.toggle("selected", on);
    rowOff.classList.toggle("selected", !on);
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
      setStatus("Failed to save setting", "err");
    }
  }

  radioOn.addEventListener("change", () => {
    if (radioOn.checked) updateWatcher(true);
  });

  radioOff.addEventListener("change", () => {
    if (radioOff.checked) updateWatcher(false);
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

  loadState();
})();
