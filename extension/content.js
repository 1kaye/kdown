(() => {
  "use strict";

  const MAX_MEDIA = 32;
  const PICK_STYLE_ID = "kdown-img-pick-style";
  const PICK_BOX_ID = "kdown-img-pick-box";
  const PICK_HUD_ID = "kdown-img-pick-hud";
  const EMBED_RE = /(?:youtube(?:-nocookie)?\.com\/embed\/|youtu\.be\/|player\.vimeo\.com\/|dailymotion\.com\/embed\/|player\.twitch\.tv\/|clips\.twitch\.tv\/embed|streamable\.com\/e\/|tiktok\.com\/embed\/|player\.bilibili\.com\/|rumble\.com\/embed\/|odysee\.com\/\$\/embed\/|\/videos\/embed\/|\/embed\/video|\/player\/|\.(?:m3u8|mpd|mp4|webm|mkv)(?:$|[?#]))/i;
  const HIGH_RES_ATTRS = [
    "data-original",
    "data-full-src",
    "data-hi-res-src",
    "data-zoom-image"
  ];
  const LAZY_SRC_ATTRS = [
    "data-src",
    "data-lazy-src",
    "data-src-retina"
  ];
  const IMAGE_EXTS = new Set([
    "png", "jpg", "jpeg", "jpe", "jfif", "webp", "gif", "gifv", "apng", "avif",
    "bmp", "tif", "tiff", "svg", "svgz", "ico", "cur", "heic", "heif", "jxl"
  ]);
  const GIF_HOSTS = [
    "tenor.com",
    "giphy.com",
    "gfycat.com",
    "gifbin.com",
    "makeagif.com",
    "gifer.com",
    "klipy.com"
  ];
  const GIF_LABEL_RE = /\b(?:gif|sticker|emoji|avatar)\b/i;

  let pickerActive = false;
  let pickerStyle = null;
  let pickerBox = null;
  let pickerHud = null;
  let currentCandidate = null;
  let rafPending = false;
  let lastPointerX = 0;
  let lastPointerY = 0;

  function toHttpUrl(raw) {
    if (!raw || typeof raw !== "string") return "";
    const trimmed = raw.trim();
    if (!trimmed) return "";
    try {
      const u = new URL(trimmed, location.href);
      if (u.protocol === "http:" || u.protocol === "https:") {
        return u.href;
      }
    } catch (_) {
    }
    return "";
  }

  function toFallbackImageUrl(raw) {
    if (!raw || typeof raw !== "string") return "";
    const trimmed = raw.trim();
    if (trimmed.startsWith("data:image/") || trimmed.startsWith("blob:")) {
      return trimmed;
    }
    return "";
  }

  function sanitizeFilename(raw) {
    if (!raw || typeof raw !== "string") return "";
    const cleaned = raw.replace(/[\x00-\x1f\x7f]/g, "").trim();
    const slash = Math.max(cleaned.lastIndexOf("/"), cleaned.lastIndexOf("\\"));
    const base = slash >= 0 ? cleaned.slice(slash + 1) : cleaned;
    if (!base || base === "." || base === "..") return "";
    return base.slice(0, 255);
  }

  function filenameFromUrl(raw) {
    try {
      const u = new URL(raw);
      const segs = u.pathname.split("/").filter(Boolean);
      if (segs.length === 0) return "";
      let last = segs[segs.length - 1];
      try {
        last = decodeURIComponent(last);
      } catch (_) {
      }
      const base = sanitizeFilename(last);
      if (!base) return "";
      const dot = base.lastIndexOf(".");
      if (dot <= 0 || dot === base.length - 1) {
        const fmt = (u.searchParams.get("format") || u.searchParams.get("fm") || "")
          .trim()
          .toLowerCase();
        if (fmt && IMAGE_EXTS.has(fmt)) {
          return sanitizeFilename(`${base}.${fmt}`);
        }
      }
      return base;
    } catch (_) {
      return "";
    }
  }

  function pickBestSrcset(srcset) {
    if (!srcset || typeof srcset !== "string") return "";
    const entries = srcset.split(/,(?=\s|$)|(?<=\d[wx]),/);
    let bestUrl = "";
    let bestScore = -1;
    for (let i = 0; i < entries.length; i++) {
      const part = entries[i].trim();
      if (!part) continue;
      const m = part.match(/^(\S+)(?:\s+(\d+(?:\.\d+)?)([wx]))?$/i);
      if (!m) continue;
      const url = toHttpUrl(m[1]);
      if (!url) continue;
      let score = 1;
      if (m[2] && m[3]) {
        const num = parseFloat(m[2]);
        score = m[3].toLowerCase() === "w" ? num : num * 1000;
      }
      if (score >= bestScore) {
        bestScore = score;
        bestUrl = url;
      }
    }
    return bestUrl;
  }

  function extractFromPicture(pic) {
    if (!pic || typeof pic.querySelectorAll !== "function") return null;
    const sources = pic.querySelectorAll("source[srcset]");
    let bestSourceUrl = "";
    for (let i = 0; i < sources.length; i++) {
      const s = pickBestSrcset(sources[i].getAttribute("srcset"));
      if (s) {
        bestSourceUrl = s;
        break;
      }
    }
    const img = typeof pic.querySelector === "function" ? pic.querySelector("img") : null;
    if (bestSourceUrl) {
      return {
        el: img || pic,
        url: bestSourceUrl,
        title: (img && (img.getAttribute("alt") || img.getAttribute("title"))) || document.title || "",
        filename: filenameFromUrl(bestSourceUrl),
        priority: 2
      };
    }
    if (img) return extractFromImg(img);
    return null;
  }

  function extractFromImg(img) {
    let url = "";
    let fallbackUrl = "";

    for (let i = 0; i < HIGH_RES_ATTRS.length && !url; i++) {
      url = toHttpUrl(img.getAttribute(HIGH_RES_ATTRS[i]));
    }
    if (!url) {
      url = pickBestSrcset(img.getAttribute("srcset"));
    }
    if (!url && img.parentElement && tagOf(img.parentElement) === "picture") {
      const sources = img.parentElement.querySelectorAll("source[srcset]");
      for (let i = 0; i < sources.length && !url; i++) {
        url = pickBestSrcset(sources[i].getAttribute("srcset"));
      }
    }
    if (!url) {
      url = toHttpUrl(img.currentSrc);
    }
    for (let i = 0; i < LAZY_SRC_ATTRS.length && !url; i++) {
      url = toHttpUrl(img.getAttribute(LAZY_SRC_ATTRS[i]));
    }
    if (!url) {
      url = toHttpUrl(img.getAttribute("src"));
    }

    if (url) {
      return {
        el: img,
        url,
        title: img.getAttribute("alt") || img.getAttribute("title") || document.title || "",
        filename: filenameFromUrl(url),
        priority: 1
      };
    }

    fallbackUrl =
      toFallbackImageUrl(img.currentSrc) || toFallbackImageUrl(img.getAttribute("src"));
    if (fallbackUrl) {
      const alt = sanitizeFilename(img.getAttribute("alt") || "");
      return {
        el: img,
        fallbackUrl,
        title: img.getAttribute("alt") || img.getAttribute("title") || document.title || "",
        filename: alt || "image",
        priority: 6
      };
    }
    return null;
  }

  function extractFromSvgImage(el) {
    const raw =
      el.getAttribute("href") ||
      el.getAttribute("xlink:href") ||
      (typeof el.getAttributeNS === "function"
        ? el.getAttributeNS("http://www.w3.org/1999/xlink", "href")
        : "") ||
      "";
    const url = toHttpUrl(raw);
    if (url) {
      return {
        el,
        url,
        title: document.title || "",
        filename: filenameFromUrl(url),
        priority: 3
      };
    }
    const fallbackUrl = toFallbackImageUrl(raw);
    if (fallbackUrl) {
      return {
        el,
        fallbackUrl,
        title: document.title || "",
        filename: "image",
        priority: 6
      };
    }
    return null;
  }

  function extractBgImageUrl(rawBg) {
    if (!rawBg || rawBg === "none" || typeof rawBg !== "string") return { url: "", fallbackUrl: "" };
    const re = /url\(\s*(?:"([^"]+)"|'([^']+)'|([^)\s]+))\s*\)/gi;
    let fallbackUrl = "";
    let m;
    while ((m = re.exec(rawBg)) !== null) {
      const raw = (m[1] || m[2] || m[3] || "").trim();
      if (!raw) continue;
      const http = toHttpUrl(raw);
      if (http) return { url: http, fallbackUrl: "" };
      if (!fallbackUrl) fallbackUrl = toFallbackImageUrl(raw);
    }
    return { url: "", fallbackUrl };
  }

  function extractFromBackground(el) {
    if (typeof window.getComputedStyle !== "function") return null;
    const pseudos = [null, "::before", "::after"];
    for (let i = 0; i < pseudos.length; i++) {
      let cs;
      try {
        cs = window.getComputedStyle(el, pseudos[i]);
      } catch (_) {
        continue;
      }
      if (!cs) continue;
      const extracted = extractBgImageUrl(cs.backgroundImage);
      if (extracted.url) {
        return {
          el,
          url: extracted.url,
          title: el.getAttribute("aria-label") || el.getAttribute("title") || document.title || "",
          filename: filenameFromUrl(extracted.url),
          priority: 4
        };
      }
      if (extracted.fallbackUrl) {
        return {
          el,
          fallbackUrl: extracted.fallbackUrl,
          title: el.getAttribute("aria-label") || el.getAttribute("title") || document.title || "",
          filename: "image",
          priority: 6
        };
      }
    }
    return null;
  }

  function extractFromCanvas(canvas) {
    try {
      const dataUrl = canvas.toDataURL("image/png");
      if (dataUrl && dataUrl.startsWith("data:image/")) {
        return {
          el: canvas,
          fallbackUrl: dataUrl,
          title: document.title || "",
          filename: "canvas.png",
          priority: 5
        };
      }
    } catch (_) {
      return {
        el: canvas,
        tainted: true,
        priority: 5
      };
    }
    return null;
  }

  function tagOf(el) {
    return el && typeof el.tagName === "string" ? el.tagName.toLowerCase() : "";
  }

  function isOwnOverlay(el) {
    return el && (el.id === PICK_BOX_ID || el.id === PICK_HUD_ID || el.id === PICK_STYLE_ID);
  }

  function rectContains(rect, x, y) {
    if (!rect || rect.width < 4 || rect.height < 4) return false;
    return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
  }

  function extractFromElement(el) {
    if (!el || isOwnOverlay(el)) return null;
    const tag = tagOf(el);
    if (tag === "img") return extractFromImg(el);
    if (tag === "picture") return extractFromPicture(el);
    if (tag === "image") return extractFromSvgImage(el);
    if (tag === "svg" && typeof el.querySelector === "function") {
      const imgEl = el.querySelector("image");
      if (imgEl) return extractFromSvgImage(imgEl);
    }
    if (tag === "canvas") return extractFromCanvas(el);
    return extractFromBackground(el);
  }

  function pickBetter(best, cand) {
    if (!cand) return best;
    if (!best || cand.priority < best.priority) return cand;
    return best;
  }

  function findImageAtPoint(x, y) {
    const stack =
      typeof document.elementsFromPoint === "function"
        ? document.elementsFromPoint(x, y)
        : typeof document.elementFromPoint === "function"
          ? [document.elementFromPoint(x, y)].filter(Boolean)
          : [];

    let best = null;
    for (let i = 0; i < stack.length; i++) {
      const el = stack[i];
      if (!el || isOwnOverlay(el)) continue;
      best = pickBetter(best, extractFromElement(el));
      if (best && best.priority === 1) return best;
    }

    for (let i = 0; i < stack.length; i++) {
      const el = stack[i];
      if (!el || isOwnOverlay(el)) continue;
      const tag = tagOf(el);
      if (tag === "html" || tag === "body") continue;
      if (typeof el.querySelectorAll !== "function") continue;
      const nested = el.querySelectorAll("img, picture, svg image, canvas");
      for (let j = 0; j < nested.length; j++) {
        const child = nested[j];
        if (!child || typeof child.getBoundingClientRect !== "function") continue;
        if (!rectContains(child.getBoundingClientRect(), x, y)) continue;
        best = pickBetter(best, extractFromElement(child));
        if (best && best.priority === 1) return best;
      }
      if (best && best.priority <= 3) return best;
    }

    return best;
  }

  function updateHighlightBox(cand) {
    currentCandidate = cand;
    if (!pickerBox) return;
    if (!cand || !cand.el || typeof cand.el.getBoundingClientRect !== "function") {
      pickerBox.style.display = "none";
      return;
    }
    const rect = cand.el.getBoundingClientRect();
    if (rect.width < 1 || rect.height < 1) {
      pickerBox.style.display = "none";
      return;
    }
    pickerBox.style.display = "block";
    pickerBox.style.left = `${Math.round(rect.left)}px`;
    pickerBox.style.top = `${Math.round(rect.top)}px`;
    pickerBox.style.width = `${Math.round(rect.width)}px`;
    pickerBox.style.height = `${Math.round(rect.height)}px`;
  }

  function refreshAtPointer() {
    rafPending = false;
    if (!pickerActive) return;
    updateHighlightBox(findImageAtPoint(lastPointerX, lastPointerY));
  }

  function swallowEvent(e) {
    if (!pickerActive) return;
    e.preventDefault();
    e.stopPropagation();
    if (typeof e.stopImmediatePropagation === "function") {
      e.stopImmediatePropagation();
    }
  }

  function onPickerMouseMove(e) {
    if (!pickerActive) return;
    lastPointerX = e.clientX;
    lastPointerY = e.clientY;
    if (typeof window.requestAnimationFrame === "function") {
      if (!rafPending) {
        rafPending = true;
        window.requestAnimationFrame(refreshAtPointer);
      }
    } else {
      refreshAtPointer();
    }
  }

  function onPickerClick(e) {
    if (!pickerActive) return;
    swallowEvent(e);
    const cand = findImageAtPoint(e.clientX, e.clientY) || currentCandidate;
    stopPicker();

    if (!cand) {
      browser.runtime.sendMessage({ type: "pickImage", error: "No image found" }).catch(() => {});
      return;
    }
    if (cand.tainted) {
      browser.runtime
        .sendMessage({ type: "pickImage", error: "Canvas is cross-origin tainted" })
        .catch(() => {});
      return;
    }
    if (cand.url) {
      browser.runtime
        .sendMessage({
          type: "pickImage",
          url: cand.url,
          filename: cand.filename || "",
          title: cand.title || ""
        })
        .catch(() => {});
      return;
    }
    if (cand.fallbackUrl) {
      browser.runtime
        .sendMessage({
          type: "pickImage",
          fallbackUrl: cand.fallbackUrl,
          filename: cand.filename || "",
          title: cand.title || ""
        })
        .catch(() => {});
      return;
    }
    browser.runtime.sendMessage({ type: "pickImage", error: "No image URL" }).catch(() => {});
  }

  function onPickerKeyDown(e) {
    if (!pickerActive) return;
    if (e.key === "Escape" || e.code === "Escape") {
      swallowEvent(e);
      stopPicker();
      browser.runtime.sendMessage({ type: "stopImagePick" }).catch(() => {});
    }
  }

  function onPickerContextMenu(e) {
    if (!pickerActive) return;
    swallowEvent(e);
    stopPicker();
    browser.runtime.sendMessage({ type: "stopImagePick" }).catch(() => {});
  }

  function onPickerScrollOrResize() {
    if (!pickerActive || !currentCandidate) return;
    updateHighlightBox(currentCandidate);
  }

  function onPickerVisibilityChange() {
    if (pickerActive && document.hidden) {
      stopPicker();
    }
  }

  function onPickerPageHide() {
    if (pickerActive) {
      stopPicker();
    }
  }

  function stopPicker() {
    if (!pickerActive) return;
    pickerActive = false;
    rafPending = false;
    currentCandidate = null;

    window.removeEventListener("mousemove", onPickerMouseMove, true);
    window.removeEventListener("click", onPickerClick, true);
    window.removeEventListener("mousedown", swallowEvent, true);
    window.removeEventListener("pointerdown", swallowEvent, true);
    window.removeEventListener("mouseup", swallowEvent, true);
    window.removeEventListener("pointerup", swallowEvent, true);
    window.removeEventListener("keydown", onPickerKeyDown, true);
    window.removeEventListener("contextmenu", onPickerContextMenu, true);
    window.removeEventListener("scroll", onPickerScrollOrResize, true);
    window.removeEventListener("resize", onPickerScrollOrResize, true);
    window.removeEventListener("pagehide", onPickerPageHide, true);
    document.removeEventListener("visibilitychange", onPickerVisibilityChange, true);

    if (pickerStyle && pickerStyle.parentNode) pickerStyle.parentNode.removeChild(pickerStyle);
    if (pickerBox && pickerBox.parentNode) pickerBox.parentNode.removeChild(pickerBox);
    if (pickerHud && pickerHud.parentNode) pickerHud.parentNode.removeChild(pickerHud);
    pickerStyle = null;
    pickerBox = null;
    pickerHud = null;
  }

  function startPicker() {
    if (pickerActive) return;
    const root = document.documentElement || document.body;
    if (!root) return;
    pickerActive = true;

    pickerStyle = document.createElement("style");
    pickerStyle.id = PICK_STYLE_ID;
    pickerStyle.textContent = "html, body, *, *::before, *::after { cursor: crosshair !important; }";
    (document.head || root).appendChild(pickerStyle);

    pickerBox = document.createElement("div");
    pickerBox.id = PICK_BOX_ID;
    pickerBox.style.cssText =
      "position:fixed;pointer-events:none;z-index:2147483646;border:2px solid #ffffff;" +
      "outline:1px solid #000000;box-shadow:inset 0 0 0 1px #000000;border-radius:0;" +
      "background:rgba(255,255,255,0.06);display:none;box-sizing:border-box;";
    root.appendChild(pickerBox);

    if (window === window.top) {
      pickerHud = document.createElement("div");
      pickerHud.id = PICK_HUD_ID;
      pickerHud.textContent = "Click an image to download · Esc to cancel";
      pickerHud.style.cssText =
        "position:fixed;top:12px;left:50%;transform:translateX(-50%);pointer-events:none;" +
        "z-index:2147483647;background:#000000;color:#ffffff;border:1px solid #ffffff;" +
        "border-radius:0;padding:6px 12px;font-family:monospace;font-size:12px;" +
        "line-height:1.3;letter-spacing:0.2px;white-space:nowrap;";
      root.appendChild(pickerHud);
    }

    window.addEventListener("mousemove", onPickerMouseMove, { capture: true, passive: true });
    window.addEventListener("click", onPickerClick, true);
    window.addEventListener("mousedown", swallowEvent, true);
    window.addEventListener("pointerdown", swallowEvent, true);
    window.addEventListener("mouseup", swallowEvent, true);
    window.addEventListener("pointerup", swallowEvent, true);
    window.addEventListener("keydown", onPickerKeyDown, true);
    window.addEventListener("contextmenu", onPickerContextMenu, true);
    window.addEventListener("scroll", onPickerScrollOrResize, true);
    window.addEventListener("resize", onPickerScrollOrResize, true);
    window.addEventListener("pagehide", onPickerPageHide, true);
    document.addEventListener("visibilitychange", onPickerVisibilityChange, true);
  }

  function isGifHost(host) {
    if (!host) return false;
    const h = host.toLowerCase();
    for (let i = 0; i < GIF_HOSTS.length; i++) {
      const g = GIF_HOSTS[i];
      if (h === g || h.endsWith(`.${g}`)) return true;
    }
    return false;
  }

  function isNonVideoMediaUrl(raw) {
    if (!raw || typeof raw !== "string") return false;
    try {
      const u = new URL(raw, location.href);
      const host = u.hostname.toLowerCase();
      const path = u.pathname.toLowerCase();
      if (isGifHost(host)) return true;
      if (host === "video.twimg.com" && path.includes("/tweet_video/")) return true;
      const segs = path.split("/");
      const last = segs[segs.length - 1] || "";
      const dot = last.lastIndexOf(".");
      if (dot > 0 && dot < last.length - 1) {
        const ext = last.slice(dot + 1);
        return IMAGE_EXTS.has(ext);
      }
      const fmt = (u.searchParams.get("format") || u.searchParams.get("fm") || "")
        .trim()
        .toLowerCase();
      if (fmt && IMAGE_EXTS.has(fmt)) return true;
    } catch (_) {
    }
    return false;
  }

  function isNonVideoMime(mime) {
    if (!mime || typeof mime !== "string") return false;
    const lower = mime.split(";")[0].trim().toLowerCase();
    return lower.startsWith("image/") || lower === "video/gif" || lower === "video/apng";
  }

  function hasSmallDimensions(el) {
    let w = 0;
    let h = 0;
    if (typeof el.getBoundingClientRect === "function") {
      const r = el.getBoundingClientRect();
      if (r && r.width > 0 && r.height > 0) {
        w = r.width;
        h = r.height;
      }
    }
    if ((w === 0 || h === 0) && typeof el.getAttribute === "function") {
      const aw = parseFloat(el.getAttribute("width") || "0");
      const ah = parseFloat(el.getAttribute("height") || "0");
      if (aw > 0 && ah > 0) {
        w = aw;
        h = ah;
      }
    }
    return w > 0 && h > 0 && (w < 120 || h < 120);
  }

  function isGifLikeVideo(v) {
    if (!v) return true;
    const hasControls =
      v.controls === true ||
      (typeof v.hasAttribute === "function" && v.hasAttribute("controls"));
    const isLoop =
      v.loop === true ||
      (typeof v.hasAttribute === "function" && v.hasAttribute("loop"));
    const isMuted =
      v.muted === true ||
      v.defaultMuted === true ||
      (typeof v.hasAttribute === "function" && v.hasAttribute("muted"));
    const isAutoplay =
      v.autoplay === true ||
      (typeof v.hasAttribute === "function" && v.hasAttribute("autoplay"));

    const label =
      typeof v.getAttribute === "function"
        ? (v.getAttribute("aria-label") || "")
        : "";
    if (label && GIF_LABEL_RE.test(label) && !hasControls) return true;

    const cls = typeof v.className === "string" ? v.className : "";
    if (cls && /\b(?:gif|sticker|emoji|avatar|tenor|giphy)\b/i.test(cls) && !hasControls) {
      return true;
    }

    const dur = typeof v.duration === "number" ? v.duration : NaN;
    if (!hasControls) {
      if (hasSmallDimensions(v) && (isLoop || isMuted || isAutoplay)) return true;
      if (isLoop && isMuted && isAutoplay && (!Number.isFinite(dur) || dur <= 20)) return true;
      if (isLoop && isMuted && Number.isFinite(dur) && dur > 0 && dur <= 10) return true;
    }
    return false;
  }

  function collectMedia() {
    const out = [];
    const seen = new Set();
    const pageUrl = location.href;

    const add = (raw) => {
      if (out.length >= MAX_MEDIA) return;
      const u = toHttpUrl(raw);
      if (!u || u === pageUrl || seen.has(u) || isNonVideoMediaUrl(u)) return;
      seen.add(u);
      out.push(u);
    };

    const videos = document.querySelectorAll("video");
    for (let i = 0; i < videos.length && out.length < MAX_MEDIA; i++) {
      const v = videos[i];
      if (isGifLikeVideo(v)) continue;
      add(v.currentSrc);
      add(v.getAttribute("src"));
      const sources = v.querySelectorAll("source[src]");
      for (let j = 0; j < sources.length && out.length < MAX_MEDIA; j++) {
        const s = sources[j];
        if (isNonVideoMime(s.getAttribute("type"))) continue;
        add(s.getAttribute("src"));
      }
    }

    const iframes = document.querySelectorAll("iframe[src]");
    for (let i = 0; i < iframes.length && out.length < MAX_MEDIA; i++) {
      const src = toHttpUrl(iframes[i].getAttribute("src"));
      if (src && !isNonVideoMediaUrl(src) && EMBED_RE.test(src)) {
        add(src);
      }
    }

    const ogMetas = document.querySelectorAll(
      'meta[property="og:video"], meta[property="og:video:url"], meta[property="og:video:secure_url"], meta[property="og:video:type"]'
    );
    const ogGroups = [];
    let curGroup = null;
    for (let i = 0; i < ogMetas.length; i++) {
      const meta = ogMetas[i];
      const prop = (meta.getAttribute("property") || "").toLowerCase();
      const val = meta.getAttribute("content") || "";
      if (prop === "og:video:type") {
        if (curGroup) {
          curGroup.hasType = true;
          if (isNonVideoMime(val)) curGroup.skip = true;
        }
      } else {
        const u = toHttpUrl(val);
        if (!u) continue;
        if (!curGroup || prop === "og:video" || curGroup.hasType) {
          curGroup = { urls: [u], skip: false, hasType: false };
          ogGroups.push(curGroup);
        } else if (!curGroup.urls.includes(u)) {
          curGroup.urls.push(u);
        }
      }
    }
    for (let i = 0; i < ogGroups.length && out.length < MAX_MEDIA; i++) {
      if (ogGroups[i].skip) continue;
      for (let j = 0; j < ogGroups[i].urls.length && out.length < MAX_MEDIA; j++) {
        add(ogGroups[i].urls[j]);
      }
    }

    return out;
  }

  window.addEventListener(
    "keydown",
    (e) => {
      if (!e.altKey || e.ctrlKey || e.shiftKey) return;
      if (!e.metaKey && !e.getModifierState("OS") && !e.getModifierState("Meta")) return;
      if (e.code !== "KeyD" && e.key !== "d" && e.key !== "D") return;
      if (e.repeat) return;

      e.preventDefault();
      e.stopPropagation();

      browser.runtime
        .sendMessage({
          type: "grab",
          frameUrl: location.href,
          isTop: window === window.top,
          title: document.title || "",
          media: collectMedia()
        })
        .catch(() => {});
    },
    true
  );

  browser.runtime.onMessage.addListener((msg) => {
    if (!msg || typeof msg.type !== "string") return undefined;
    if (msg.type === "scan" && window === window.top) {
      return Promise.resolve({
        url: location.href,
        title: document.title || "",
        media: collectMedia()
      });
    }
    if (msg.type === "startImagePick") {
      startPicker();
      return Promise.resolve({ ok: true });
    }
    if (msg.type === "stopImagePick") {
      stopPicker();
      return Promise.resolve({ ok: true });
    }
    return undefined;
  });
})();
