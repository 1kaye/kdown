(() => {
  "use strict";

  const MAX_MEDIA = 32;
  const EMBED_RE = /(?:youtube(?:-nocookie)?\.com\/embed\/|youtu\.be\/|player\.vimeo\.com\/|dailymotion\.com\/embed\/|player\.twitch\.tv\/|clips\.twitch\.tv\/embed|streamable\.com\/e\/|tiktok\.com\/embed\/|player\.bilibili\.com\/|rumble\.com\/embed\/|odysee\.com\/\$\/embed\/|\/videos\/embed\/|\/embed\/video|\/player\/|\.(?:m3u8|mpd|mp4|webm|mkv)(?:$|[?#]))/i;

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
      // Ignore malformed URLs.
    }
    return "";
  }

  function collectMedia() {
    const out = [];
    const seen = new Set();
    const pageUrl = location.href;

    const add = (raw) => {
      if (out.length >= MAX_MEDIA) return;
      const u = toHttpUrl(raw);
      if (!u || u === pageUrl || seen.has(u)) return;
      seen.add(u);
      out.push(u);
    };

    const videos = document.querySelectorAll("video");
    for (let i = 0; i < videos.length && out.length < MAX_MEDIA; i++) {
      const v = videos[i];
      add(v.currentSrc);
      add(v.getAttribute("src"));
      const sources = v.querySelectorAll("source[src]");
      for (let j = 0; j < sources.length && out.length < MAX_MEDIA; j++) {
        add(sources[j].getAttribute("src"));
      }
    }

    const iframes = document.querySelectorAll("iframe[src]");
    for (let i = 0; i < iframes.length && out.length < MAX_MEDIA; i++) {
      const src = toHttpUrl(iframes[i].getAttribute("src"));
      if (src && EMBED_RE.test(src)) {
        add(src);
      }
    }

    const ogVideos = document.querySelectorAll(
      'meta[property="og:video"], meta[property="og:video:url"], meta[property="og:video:secure_url"]'
    );
    for (let i = 0; i < ogVideos.length && out.length < MAX_MEDIA; i++) {
      add(ogVideos[i].getAttribute("content"));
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

  if (window === window.top) {
    browser.runtime.onMessage.addListener((msg) => {
      if (msg && msg.type === "scan") {
        return Promise.resolve({
          url: location.href,
          title: document.title || "",
          media: collectMedia()
        });
      }
      return undefined;
    });
  }
})();
