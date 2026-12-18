(() => {
  "use strict";

  const HOST_NAME = "kdown";
  const MAX_MEDIA = 32;
  const badgeTimers = new Map();

  function isHttpUrl(raw) {
    if (!raw || typeof raw !== "string") return false;
    return raw.startsWith("http://") || raw.startsWith("https://");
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

  function dedupMedia(pageUrl, rawList) {
    const out = [];
    const seen = new Set();
    if (pageUrl) seen.add(pageUrl);
    if (!Array.isArray(rawList)) return out;
    for (let i = 0; i < rawList.length && out.length < MAX_MEDIA; i++) {
      const item = rawList[i];
      if (isHttpUrl(item) && !seen.has(item)) {
        seen.add(item);
        out.push(item);
      }
    }
    return out;
  }

  async function sendToNative(tabId, url, title, media) {
    if (!isHttpUrl(url)) {
      flashBadge(tabId, "!", "#b91c1c");
      return;
    }

    const payload = {
      url,
      title: typeof title === "string" ? title.slice(0, 512) : "",
      media: dedupMedia(url, media)
    };

    try {
      const resp = await browser.runtime.sendNativeMessage(HOST_NAME, payload);
      if (resp && resp.ok === false) {
        flashBadge(tabId, "!", "#b91c1c");
      } else {
        flashBadge(tabId, "OK", "#15803d");
      }
    } catch (_) {
      flashBadge(tabId, "!", "#b91c1c");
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
    if (!tab || typeof tab.id !== "number") return;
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

    await sendToNative(tab.id, url, title, media);
  }

  async function handleContentGrab(msg, sender) {
    const tab = sender && sender.tab;
    const tabId = tab ? tab.id : undefined;
    let url = (tab && isHttpUrl(tab.url) ? tab.url : "") || (msg.isTop && isHttpUrl(msg.frameUrl) ? msg.frameUrl : "");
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
      if (isHttpUrl(msg.frameUrl) && msg.frameUrl !== url) {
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

    await sendToNative(tabId, url, title, media);
  }

  browser.browserAction.onClicked.addListener((tab) => {
    grabTab(tab);
  });

  browser.commands.onCommand.addListener(async (command) => {
    if (command !== "grab-video") return;
    const tabs = await browser.tabs.query({ active: true, currentWindow: true });
    if (tabs && tabs.length > 0) {
      await grabTab(tabs[0]);
    }
  });

  browser.runtime.onMessage.addListener((msg, sender) => {
    if (!msg || msg.type !== "grab") return;
    handleContentGrab(msg, sender);
  });
})();
