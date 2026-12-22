(() => {
  "use strict";

  const HOST_NAME = "kdown";
  const MAX_MEDIA = 32;
  const MENU_DOWNLOAD_ID = "kdown-download";
  const MENU_INTERCEPT_ID = "kdown-toggle-intercept";
  const STORAGE_KEY_INTERCEPT = "interceptDownloads";

  const IMAGE_EXTS = new Set([
    "png", "jpg", "jpeg", "jpe", "jfif", "webp", "gif", "avif",
    "bmp", "tif", "tiff", "svg", "svgz", "ico", "cur", "heic", "heif", "jxl"
  ]);
  const MIME_EXT_MAP = {
    "image/png": "png",
    "image/jpeg": "jpg",
    "image/jpg": "jpg",
    "image/webp": "webp",
    "image/gif": "gif",
    "image/avif": "avif",
    "image/bmp": "bmp",
    "image/svg+xml": "svg",
    "image/tiff": "tiff",
    "image/x-icon": "ico"
  };

  const badgeTimers = new Map();
  const selfDownloadUrls = new Set();
  let interceptCache = null;
  let menuSetupPromise = null;

  function isHttpUrl(raw) {
    if (!raw || typeof raw !== "string") return false;
    return raw.startsWith("http://") || raw.startsWith("https://");
  }

  function isFallbackImageUrl(raw) {
    if (!raw || typeof raw !== "string") return false;
    return raw.startsWith("data:image/") || raw.startsWith("blob:");
  }

  function extOfName(name) {
    if (!name || typeof name !== "string") return "";
    const trimmed = name.trim().toLowerCase();
    const slash = Math.max(trimmed.lastIndexOf("/"), trimmed.lastIndexOf("\\"));
    const base = slash >= 0 ? trimmed.slice(slash + 1) : trimmed;
    const dot = base.lastIndexOf(".");
    if (dot <= 0 || dot === base.length - 1) return "";
    return base.slice(dot + 1);
  }

  function isImageName(name) {
    const ext = extOfName(name);
    return ext !== "" && IMAGE_EXTS.has(ext);
  }

  function isImageMime(mime) {
    if (!mime || typeof mime !== "string") return false;
    const lower = mime.split(";")[0].trim().toLowerCase();
    return lower.startsWith("image/");
  }

  function isImageUrl(raw) {
    if (!raw || typeof raw !== "string") return false;
    try {
      const u = new URL(raw);
      const ext = extOfName(u.pathname);
      if (ext !== "") return IMAGE_EXTS.has(ext);
      const fmt = (u.searchParams.get("format") || u.searchParams.get("fm") || "")
        .trim()
        .toLowerCase();
      return fmt !== "" && IMAGE_EXTS.has(fmt);
    } catch (_) {
      return false;
    }
  }

  const GIF_HOSTS = [
    "tenor.com",
    "giphy.com",
    "gfycat.com",
    "gifbin.com",
    "makeagif.com",
    "gifer.com",
    "klipy.com"
  ];

  function isGifHost(host) {
    if (!host) return false;
    const h = host.toLowerCase();
    for (let i = 0; i < GIF_HOSTS.length; i++) {
      const g = GIF_HOSTS[i];
      if (h === g || h.endsWith(`.${g}`)) return true;
    }
    return false;
  }

  function isGifUrl(raw) {
    if (!raw || typeof raw !== "string") return false;
    try {
      const u = new URL(raw);
      const host = u.hostname.toLowerCase();
      const path = u.pathname.toLowerCase();
      if (isGifHost(host)) return true;
      if (host === "video.twimg.com" && path.includes("/tweet_video/")) return true;
      const ext = extOfName(path);
      if (ext !== "") return ext === "gif" || ext === "gifv" || ext === "apng";
      const fmt = (u.searchParams.get("format") || u.searchParams.get("fm") || "")
        .trim()
        .toLowerCase();
      return fmt === "gif" || fmt === "gifv" || fmt === "apng";
    } catch (_) {
      return false;
    }
  }

  function isNonVideoMediaUrl(raw) {
    return isGifUrl(raw) || isImageUrl(raw);
  }

  function isTorrentName(name) {
    if (!name || typeof name !== "string") return false;
    return name.trim().toLowerCase().endsWith(".torrent");
  }

  function isHtmlName(name) {
    if (!name || typeof name !== "string") return false;
    const lower = name.trim().toLowerCase();
    return lower.endsWith(".html") || lower.endsWith(".htm") || lower.endsWith(".xhtml");
  }

  function isHtmlMime(mime) {
    if (!mime || typeof mime !== "string") return false;
    const lower = mime.split(";")[0].trim().toLowerCase();
    return lower === "text/html" || lower === "application/xhtml+xml";
  }

  function isTorrentUrl(raw) {
    if (!raw || typeof raw !== "string") return false;
    const lower = raw.trim().toLowerCase();
    if (lower.startsWith("magnet:")) return true;
    try {
      const u = new URL(raw);
      return u.pathname.toLowerCase().endsWith(".torrent");
    } catch (_) {
      return false;
    }
  }

  function isSupportedUrl(raw) {
    return isHttpUrl(raw) && !isTorrentUrl(raw);
  }

  function sanitizeText(raw, maxLen) {
    if (!raw || typeof raw !== "string") return "";
    return raw.replace(/[\x00-\x1f\x7f]/g, " ").trim().slice(0, maxLen);
  }

  function basenameOf(pathStr) {
    if (!pathStr || typeof pathStr !== "string") return "";
    const cleaned = pathStr.replace(/[\x00-\x1f\x7f]/g, "").trim();
    if (!cleaned) return "";
    const slash = Math.max(cleaned.lastIndexOf("/"), cleaned.lastIndexOf("\\"));
    const base = slash >= 0 ? cleaned.slice(slash + 1) : cleaned;
    if (!base || base === "." || base === "..") return "";
    return base.slice(0, 255);
  }

  function extractFilenameFromUrl(raw) {
    try {
      const u = new URL(raw);
      const segs = u.pathname.split("/").filter(Boolean);
      if (segs.length === 0) return "";
      let last = segs[segs.length - 1];
      try {
        last = decodeURIComponent(last);
      } catch (_) {
      }
      const base = basenameOf(last);
      if (!base) return "";
      if (!extOfName(base)) {
        const fmt = (u.searchParams.get("format") || u.searchParams.get("fm") || "")
          .trim()
          .toLowerCase();
        if (fmt && IMAGE_EXTS.has(fmt)) {
          return basenameOf(`${base}.${fmt}`);
        }
      }
      return base;
    } catch (_) {
      return "";
    }
  }

  function sanitizeFallbackFilename(name, fallbackUrl) {
    let base = basenameOf(name || "");
    if (!base) base = "image";
    base = base.replace(/^\.+/, "") || "image";
    if (!extOfName(base)) {
      let ext = "png";
      if (typeof fallbackUrl === "string" && fallbackUrl.startsWith("data:")) {
        const semi = fallbackUrl.indexOf(";");
        const comma = fallbackUrl.indexOf(",");
        const end = semi >= 0 ? Math.min(semi, comma >= 0 ? comma : semi) : comma;
        if (end > 5) {
          const mime = fallbackUrl.slice(5, end).trim().toLowerCase();
          if (MIME_EXT_MAP[mime]) ext = MIME_EXT_MAP[mime];
        }
      }
      base = basenameOf(`${base}.${ext}`) || `image.${ext}`;
    }
    return base;
  }

  function getSelfExtensionId() {
    try {
      return (browser.runtime && browser.runtime.id) || "";
    } catch (_) {
      return "";
    }
  }

  async function broadcastStopPicker(tabId) {
    if (typeof tabId !== "number") return;
    try {
      await browser.tabs.sendMessage(tabId, { type: "stopImagePick" });
    } catch (_) {
    }
  }

  function flashBadge(tabId, text, color) {
    const key = typeof tabId === "number" ? tabId : -1;
    const prev = badgeTimers.get(key);
    if (prev !== undefined) {
      clearTimeout(prev);
      badgeTimers.delete(key);
    }
    const target = typeof tabId === "number" ? { tabId } : {};
    browser.browserAction.setBadgeBackgroundColor({ ...target, color }).catch(() => {});
    browser.browserAction.setBadgeText({ ...target, text }).catch(() => {});
    const timer = setTimeout(() => {
      browser.browserAction.setBadgeText({ ...target, text: "" }).catch(() => {});
      badgeTimers.delete(key);
    }, 1000);
    badgeTimers.set(key, timer);
  }

  function dedupMedia(pageUrl, rawList, kind) {
    const out = [];
    const seen = new Set();
    const filterNonVideo = kind === "media";
    if (pageUrl) seen.add(pageUrl);
    if (!Array.isArray(rawList)) return out;
    for (let i = 0; i < rawList.length && out.length < MAX_MEDIA; i++) {
      const item = rawList[i];
      if (!isSupportedUrl(item) || seen.has(item)) continue;
      if (filterNonVideo && isNonVideoMediaUrl(item)) continue;
      seen.add(item);
      out.push(item);
    }
    return out;
  }

  async function isInterceptEnabled() {
    if (typeof interceptCache === "boolean") return interceptCache;
    try {
      const stored = await browser.storage.local.get({
        [STORAGE_KEY_INTERCEPT]: true
      });
      interceptCache = stored[STORAGE_KEY_INTERCEPT] !== false;
    } catch (_) {
      interceptCache = true;
    }
    return interceptCache;
  }

  async function setInterceptEnabled(enabled) {
    const next = Boolean(enabled);
    interceptCache = next;
    try {
      await browser.storage.local.set({ [STORAGE_KEY_INTERCEPT]: next });
    } catch (_) {
      // Ignore storage quota/permission errors.
    }
    try {
      await browser.contextMenus.update(MENU_INTERCEPT_ID, { checked: next });
    } catch (_) {
      // Menu may not be initialized yet.
    }
    return next;
  }

  function createMenuItem(props) {
    return new Promise((resolve) => {
      try {
        browser.contextMenus.create(props, () => {
          void browser.runtime.lastError;
          resolve();
        });
      } catch (_) {
        resolve();
      }
    });
  }

  async function rebuildMenus() {
    if (menuSetupPromise) return menuSetupPromise;
    menuSetupPromise = (async () => {
      const enabled = await isInterceptEnabled();
      try {
        await browser.contextMenus.removeAll();
      } catch (_) {
        // Ignore removeAll failures.
      }
      await createMenuItem({
        id: MENU_DOWNLOAD_ID,
        title: "Download with kdown",
        contexts: ["link", "video", "audio", "image"]
      });
      await createMenuItem({
        id: MENU_INTERCEPT_ID,
        title: "Intercept Firefox downloads",
        type: "checkbox",
        checked: enabled,
        contexts: ["browser_action"]
      });
    })().finally(() => {
      menuSetupPromise = null;
    });
    return menuSetupPromise;
  }

  async function ensureMenus() {
    const enabled = await isInterceptEnabled();
    try {
      await browser.contextMenus.update(MENU_INTERCEPT_ID, { checked: enabled });
    } catch (_) {
      await rebuildMenus();
    }
  }

  /* Privacy: send ONLY url, title, filename, kind, and media[].
     NEVER send cookies, auth tokens, or Referer headers. */
  async function sendToNative(tabId, opts) {
    const url = opts && opts.url;
    if (!isSupportedUrl(url)) {
      flashBadge(tabId, "!", "#b91c1c");
      return false;
    }

    const kind =
      opts.kind === "file" || opts.kind === "media" || opts.kind === "auto"
        ? opts.kind
        : "auto";
    const title = sanitizeText(opts.title || "", 512);
    const filename = basenameOf(opts.filename || "");
    const media = dedupMedia(url, opts.media, kind);

    const payload = {
      url,
      title,
      kind,
      media
    };
    if (filename) {
      payload.filename = filename;
    }

    try {
      const resp = await browser.runtime.sendNativeMessage(HOST_NAME, payload);
      const ok = Boolean(resp && resp.ok === true);
      if (ok) {
        flashBadge(tabId, "OK", "#15803d");
      } else {
        flashBadge(tabId, "!", "#b91c1c");
      }
      return ok;
    } catch (_) {
      flashBadge(tabId, "!", "#b91c1c");
      return false;
    }
  }

  async function scanTopFrame(tabId) {
    try {
      return await browser.tabs.sendMessage(tabId, { type: "scan" }, { frameId: 0 });
    } catch (_) {
      return null;
    }
  }

  async function grabTab(tab) {
    if (!tab || typeof tab.id !== "number") {
      return { ok: false, error: "No active tab" };
    }
    let url = tab.url || "";
    let title = tab.title || "";
    let media = [];

    if (!url || isHttpUrl(url)) {
      const scan = await scanTopFrame(tab.id);
      if (scan) {
        if (isHttpUrl(scan.url)) url = scan.url;
        if (scan.title) title = scan.title;
        if (Array.isArray(scan.media)) media = scan.media;
      }
    }

    if (!isSupportedUrl(url)) {
      flashBadge(tab.id, "!", "#b91c1c");
      return { ok: false, error: "Only http/https tabs supported" };
    }

    const ok = await sendToNative(tab.id, {
      url,
      title,
      kind: "media",
      media
    });
    return ok ? { ok: true } : { ok: false, error: "kdown host unavailable" };
  }

  async function handleContentGrab(msg, sender) {
    const tab = sender && sender.tab;
    const tabId = tab ? tab.id : undefined;
    let url =
      (tab && isHttpUrl(tab.url) ? tab.url : "") ||
      (msg.isTop && isHttpUrl(msg.frameUrl) ? msg.frameUrl : "");
    let title = (tab && tab.title) || (msg.isTop ? msg.title : "") || "";
    const media = [];

    if (!msg.isTop && typeof tabId === "number") {
      const topScan = await scanTopFrame(tabId);
      if (topScan) {
        if (isHttpUrl(topScan.url)) url = topScan.url;
        if (topScan.title) title = topScan.title;
        if (Array.isArray(topScan.media)) {
          for (let i = 0; i < topScan.media.length; i++) {
            media.push(topScan.media[i]);
          }
        }
      }
      if (isHttpUrl(msg.frameUrl) && msg.frameUrl !== url && !isNonVideoMediaUrl(msg.frameUrl)) {
        media.unshift(msg.frameUrl);
      }
    }

    if (!url && isHttpUrl(msg.frameUrl)) {
      url = msg.frameUrl;
    }
    if (!title && msg.title) {
      title = msg.title;
    }
    if (Array.isArray(msg.media)) {
      for (let i = 0; i < msg.media.length; i++) {
        media.push(msg.media[i]);
      }
    }

    await sendToNative(tabId, {
      url,
      title,
      kind: "media",
      media
    });
  }

  async function handleContextMenuClick(info, tab) {
    if (!info) return;

    if (info.menuItemId === MENU_INTERCEPT_ID) {
      const enabled = await setInterceptEnabled(Boolean(info.checked));
      flashBadge(undefined, enabled ? "ON" : "OFF", enabled ? "#15803d" : "#525252");
      return;
    }

    if (info.menuItemId !== MENU_DOWNLOAD_ID) return;

    const tabId = tab && typeof tab.id === "number" ? tab.id : undefined;
    const isMediaElem = info.mediaType === "video" || info.mediaType === "audio";
    const isImageElem = info.mediaType === "image";

    let url = "";
    if (isMediaElem || isImageElem) {
      if (isSupportedUrl(info.srcUrl)) url = info.srcUrl;
      else if (isSupportedUrl(info.linkUrl)) url = info.linkUrl;
    } else {
      if (isSupportedUrl(info.linkUrl)) url = info.linkUrl;
      else if (isSupportedUrl(info.srcUrl)) url = info.srcUrl;
    }

    if (!url) {
      flashBadge(tabId, "!", "#b91c1c");
      return;
    }

    const filename = extractFilenameFromUrl(url);
    const title = info.linkText || filename || (tab && tab.title) || "";
    const kind = isMediaElem && !isGifUrl(url) ? "media" : "file";

    await sendToNative(tabId, {
      url,
      title,
      filename,
      kind,
      media: []
    });
  }

  async function startImagePickOnActiveTab() {
    const tabs = await browser.tabs.query({ active: true, currentWindow: true });
    if (!tabs || tabs.length === 0 || typeof tabs[0].id !== "number") {
      return { ok: false, error: "No active tab" };
    }
    const tab = tabs[0];
    if (tab.url && !isHttpUrl(tab.url)) {
      return { ok: false, error: "Only http/https tabs supported" };
    }

    let ok = false;
    try {
      const resp = await browser.tabs.sendMessage(
        tab.id,
        { type: "startImagePick" },
        { frameId: 0 }
      );
      ok = Boolean(!resp || resp.ok !== false);
    } catch (_) {
      ok = false;
    }

    try {
      await browser.tabs.sendMessage(tab.id, { type: "startImagePick" });
      ok = true;
    } catch (_) {
    }

    if (!ok) {
      flashBadge(tab.id, "!", "#b91c1c");
      return { ok: false, error: "Reload tab to enable picker" };
    }
    return { ok: true };
  }

  async function handlePickedImage(msg, sender) {
    const tab = sender && sender.tab;
    const tabId = tab && typeof tab.id === "number" ? tab.id : undefined;
    await broadcastStopPicker(tabId);

    if (msg.error) {
      flashBadge(tabId, "!", "#b91c1c");
      return { ok: false, error: sanitizeText(msg.error, 128) };
    }

    if (isSupportedUrl(msg.url)) {
      const filename = basenameOf(msg.filename || "") || extractFilenameFromUrl(msg.url);
      const title = msg.title || filename || (tab && tab.title) || "";
      const ok = await sendToNative(tabId, {
        url: msg.url,
        title,
        filename,
        kind: "file",
        media: []
      });
      return ok ? { ok: true } : { ok: false, error: "kdown host unavailable" };
    }

    if (isFallbackImageUrl(msg.fallbackUrl)) {
      const filename = sanitizeFallbackFilename(msg.filename, msg.fallbackUrl);
      selfDownloadUrls.add(msg.fallbackUrl);
      try {
        await browser.downloads.download({
          url: msg.fallbackUrl,
          filename,
          saveAs: false
        });
        flashBadge(tabId, "OK", "#15803d");
        return { ok: true };
      } catch (_) {
        flashBadge(tabId, "!", "#b91c1c");
        return { ok: false, error: "Image download failed" };
      } finally {
        setTimeout(() => {
          selfDownloadUrls.delete(msg.fallbackUrl);
        }, 5000);
      }
    }

    flashBadge(tabId, "!", "#b91c1c");
    return { ok: false, error: "No supported image URL" };
  }

  async function handleDownloadCreated(downloadItem) {
    if (!downloadItem || typeof downloadItem.id !== "number") return;
    if (downloadItem.state === "complete" || downloadItem.state === "interrupted") return;

    const selfId = getSelfExtensionId();
    if (selfId && downloadItem.byExtensionId === selfId) return;

    const rawUrl = downloadItem.url || "";
    const finalUrl = downloadItem.finalUrl || "";
    if (selfDownloadUrls.has(rawUrl) || selfDownloadUrls.has(finalUrl)) return;

    const url = finalUrl || rawUrl;
    if (!isSupportedUrl(url)) return;

    if (
      typeof downloadItem.mime === "string" &&
      downloadItem.mime.trim().toLowerCase() === "application/x-bittorrent"
    ) {
      return;
    }

    if (isHtmlMime(downloadItem.mime) || isImageMime(downloadItem.mime)) return;

    const baseName = basenameOf(downloadItem.filename || "");
    if (isTorrentName(baseName) || isHtmlName(baseName) || isImageName(baseName)) return;

    const filename = baseName || extractFilenameFromUrl(url);
    if (isTorrentName(filename) || isHtmlName(filename) || isImageName(filename)) return;
    if (isImageUrl(url) || isImageUrl(rawUrl)) return;

    if (!(await isInterceptEnabled())) return;

    let pausedByUs = false;
    if (typeof browser.downloads.pause === "function") {
      try {
        await browser.downloads.pause(downloadItem.id);
        pausedByUs = true;
      } catch (_) {
      }
    }

    if (typeof browser.downloads.search === "function") {
      try {
        const items = await browser.downloads.search({ id: downloadItem.id });
        if (Array.isArray(items) && items.length > 0) {
          const cur = items[0];
          if (cur.state === "complete" || cur.state === "interrupted") {
            return;
          }
        }
      } catch (_) {
      }
    }

    const ok = await sendToNative(undefined, {
      url,
      title: filename || "",
      filename,
      kind: "file",
      media: []
    });

    if (ok) {
      try {
        await browser.downloads.cancel(downloadItem.id);
      } catch (_) {
      }
      try {
        await browser.downloads.erase({ id: downloadItem.id });
      } catch (_) {
      }
    } else if (pausedByUs && typeof browser.downloads.resume === "function") {
      try {
        await browser.downloads.resume(downloadItem.id);
      } catch (_) {
      }
    }
  }

  browser.runtime.onInstalled.addListener(() => rebuildMenus());

  browser.runtime.onStartup.addListener(() => rebuildMenus());

  browser.commands.onCommand.addListener(async (command) => {
    if (command !== "grab-video") return;
    const tabs = await browser.tabs.query({ active: true, currentWindow: true });
    if (tabs && tabs.length > 0) {
      await grabTab(tabs[0]);
    }
  });

  browser.runtime.onMessage.addListener((msg, sender) => {
    if (!msg || typeof msg.type !== "string") return undefined;
    if (msg.type === "grab") {
      return handleContentGrab(msg, sender);
    }
    if (msg.type === "getState") {
      return isInterceptEnabled().then((enabled) => ({ interceptDownloads: enabled }));
    }
    if (msg.type === "setIntercept") {
      return setInterceptEnabled(Boolean(msg.enabled)).then((enabled) => {
        flashBadge(undefined, enabled ? "ON" : "OFF", enabled ? "#15803d" : "#525252");
        return { interceptDownloads: enabled };
      });
    }
    if (msg.type === "grabActiveTab") {
      return browser.tabs.query({ active: true, currentWindow: true }).then((tabs) => {
        if (!tabs || tabs.length === 0) {
          return { ok: false, error: "No active tab" };
        }
        return grabTab(tabs[0]);
      });
    }
    if (msg.type === "startImagePick") {
      return startImagePickOnActiveTab();
    }
    if (msg.type === "stopImagePick") {
      const tabId = sender && sender.tab && typeof sender.tab.id === "number"
        ? sender.tab.id
        : undefined;
      return broadcastStopPicker(tabId);
    }
    if (msg.type === "pickImage") {
      return handlePickedImage(msg, sender);
    }
    return undefined;
  });

  browser.contextMenus.onClicked.addListener((info, tab) => handleContextMenuClick(info, tab));

  browser.downloads.onCreated.addListener((downloadItem) => handleDownloadCreated(downloadItem));

  ensureMenus();
})();
