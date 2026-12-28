(() => {
  "use strict";

  const extApi = typeof browser !== "undefined" ? browser : chrome;
  const i18n = globalThis.PowerAI18n;

  const FILTERS = [
    { vendorId: 0x20d6 },
    { vendorId: 0x24c6 },
    { vendorId: 0x0e6f },
    { vendorId: 0x045e },
  ];

  const els = {
    deviceList: document.getElementById("device-list"),
    selectBtn: document.getElementById("select-btn"),
    retryBtn: document.getElementById("retry-btn"),
    forgetBtn: document.getElementById("forget-btn"),
    statusBox: document.getElementById("status-box"),
  };

  let currentLang = i18n.resolveLang("auto");

  function tr(key, vars) {
    return i18n.t(currentLang, key, vars);
  }

  function hex16(val) {
    return `0x${Number(val || 0).toString(16).padStart(4, "0")}`;
  }

  function showStatus(kind, message) {
    els.statusBox.className = `status-box ${kind}`;
    els.statusBox.textContent = message;
    els.statusBox.hidden = false;
  }

  function isSupported() {
    return typeof navigator !== "undefined" && Boolean(navigator.usb);
  }

  async function renderAuthorizedDevices() {
    if (!isSupported()) {
      els.deviceList.replaceChildren();
      const li = document.createElement("li");
      li.className = "device-empty";
      li.textContent = tr("pairUnsupportedItem");
      els.deviceList.appendChild(li);
      els.selectBtn.disabled = true;
      els.retryBtn.disabled = true;
      els.forgetBtn.disabled = true;
      showStatus("err", tr("pairUnsupportedErr"));
      return [];
    }

    const devices = await navigator.usb.getDevices();
    els.deviceList.replaceChildren();

    if (devices.length === 0) {
      const li = document.createElement("li");
      li.className = "device-empty";
      li.textContent = tr("pairEmpty");
      els.deviceList.appendChild(li);
      els.forgetBtn.disabled = true;
      return devices;
    }

    let canForget = false;
    for (const dev of devices) {
      if (typeof dev.forget === "function") canForget = true;
      const li = document.createElement("li");
      li.className = "device-item";

      const name = document.createElement("span");
      name.textContent = dev.productName || tr("pairFallbackName");

      const ids = document.createElement("code");
      ids.textContent = `${hex16(dev.vendorId)}:${hex16(dev.productId)}`;

      li.append(name, ids);
      els.deviceList.appendChild(li);
    }

    els.forgetBtn.disabled = !canForget;
    return devices;
  }

  function sendBackgroundMessage(msg) {
    if (typeof browser !== "undefined" && browser.runtime && typeof browser.runtime.sendMessage === "function") {
      return browser.runtime.sendMessage(msg).catch(() => null);
    }
    return new Promise((resolve) => {
      try {
        extApi.runtime.sendMessage(msg, (response) => {
          if (extApi.runtime.lastError) {
            resolve(null);
            return;
          }
          resolve(response || null);
        });
      } catch {
        resolve(null);
      }
    });
  }

  async function refreshAndReport() {
    showStatus("warn", tr("pairConnecting"));
    const state = await sendBackgroundMessage({ t: "webusbRefresh" });
    await renderAuthorizedDevices();

    if (!state) {
      showStatus("err", tr("pairNoSw"));
      return;
    }

    if (state.mode === "auto" && state.activeTransport === "websocket") {
      showStatus("ok", tr("pairAutoBridgeActive"));
      return;
    }

    if (state.mode === "websocket") {
      showStatus("warn", tr("pairWsModeWarn"));
      return;
    }

    if (state.connected) {
      const label = state.device || "PowerA Controller";
      const idsRaw = [state.vid, state.pid].filter(Boolean).join(":");
      const ids = idsRaw ? ` (${idsRaw})` : "";
      showStatus("ok", tr("pairConnected", { label, ids }));
      return;
    }

    if (state.lastError) {
      showStatus("err", tr("pairErrorPrefix", { error: state.lastError }));
      return;
    }

    if (state.usbAuthorizedCount > 0) {
      showStatus("warn", tr("pairNotResponding"));
      return;
    }

    showStatus("warn", tr("pairNotSelected"));
  }

  els.selectBtn.addEventListener("click", async () => {
    if (!isSupported()) return;
    try {
      const device = await navigator.usb.requestDevice({ filters: FILTERS });
      await renderAuthorizedDevices();
      if (device) {
        await refreshAndReport();
      }
    } catch (err) {
      if (err && err.name === "NotFoundError") {
        showStatus("warn", tr("pairCancelled"));
        return;
      }
      const name = err && err.name ? err.name : "Error";
      const message = err && err.message ? err.message : String(err);
      showStatus("err", tr("pairAuthFailed", { name, message }));
    }
  });

  els.retryBtn.addEventListener("click", () => {
    refreshAndReport();
  });

  els.forgetBtn.addEventListener("click", async () => {
    if (!isSupported()) return;
    const devices = await navigator.usb.getDevices();
    let forgotten = 0;
    for (const dev of devices) {
      if (typeof dev.forget === "function") {
        try {
          await dev.forget();
          forgotten += 1;
        } catch {
          // Ignore individual forget error
        }
      }
    }
    await renderAuthorizedDevices();
    await sendBackgroundMessage({ t: "webusbRefresh" });
    showStatus(
      "warn",
      forgotten > 0 ? tr("pairRevoked", { count: forgotten }) : tr("pairRevokeNone")
    );
  });

  if (isSupported()) {
    navigator.usb.addEventListener("connect", () => {
      renderAuthorizedDevices();
    });
    navigator.usb.addEventListener("disconnect", () => {
      renderAuthorizedDevices();
    });
  }

  extApi.storage.local
    .get({ lang: "auto" })
    .then((stored) => {
      currentLang = i18n.resolveLang(stored.lang || "auto");
      i18n.applyDomTranslations(document, currentLang);
    })
    .catch(() => {
      currentLang = i18n.resolveLang("auto");
      i18n.applyDomTranslations(document, currentLang);
    })
    .finally(async () => {
      const devices = await renderAuthorizedDevices();
      if (!isSupported() || devices.length === 0) return;
      const state = await sendBackgroundMessage({ t: "getStatus" });
      if (state && state.mode === "auto" && state.activeTransport === "websocket") {
        showStatus("ok", tr("pairAutoBridgeActive"));
      } else if (state && state.connected && (state.mode === "webusb" || state.activeTransport === "webusb")) {
        const idsRaw = [state.vid, state.pid].filter(Boolean).join(":");
        const ids = idsRaw ? ` (${idsRaw})` : "";
        showStatus(
          "ok",
          tr("pairConnected", { label: state.device || "PowerA Controller", ids })
        );
      } else if (state && state.lastError) {
        showStatus("err", tr("pairErrorPrefix", { error: state.lastError }));
      }
    });
})();
