(() => {
  "use strict";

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
      li.textContent = "Este navegador no soporta WebUSB (navigator.usb).";
      els.deviceList.appendChild(li);
      els.selectBtn.disabled = true;
      els.retryBtn.disabled = true;
      els.forgetBtn.disabled = true;
      showStatus("err", "WebUSB no está disponible. Usa Microsoft Edge o Google Chrome.");
      return [];
    }

    const devices = await navigator.usb.getDevices();
    els.deviceList.replaceChildren();

    if (devices.length === 0) {
      const li = document.createElement("li");
      li.className = "device-empty";
      li.textContent = "Todavía no hay ningún control autorizado.";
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
      name.textContent = dev.productName || "Control Xbox / PowerA";

      const ids = document.createElement("code");
      ids.textContent = `${hex16(dev.vendorId)}:${hex16(dev.productId)}`;

      li.append(name, ids);
      els.deviceList.appendChild(li);
    }

    els.forgetBtn.disabled = !canForget;
    return devices;
  }

  function sendBackgroundMessage(msg) {
    return new Promise((resolve) => {
      try {
        chrome.runtime.sendMessage(msg, (response) => {
          if (chrome.runtime.lastError) {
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
    showStatus("warn", "Conectando el control en segundo plano...");
    const state = await sendBackgroundMessage({ t: "webusbRefresh" });
    await renderAuthorizedDevices();

    if (!state) {
      showStatus(
        "err",
        "No se obtuvo respuesta del service worker de la extensión. Recarga la extensión e inténtalo de nuevo."
      );
      return;
    }

    if (state.mode !== "webusb") {
      showStatus(
        "warn",
        "El control quedó autorizado, pero la extensión está en modo WebSocket. Cambia a \"USB directo\" en el popup."
      );
      return;
    }

    if (state.connected) {
      const label = state.device || "Control PowerA";
      const ids = [state.vid, state.pid].filter(Boolean).join(":");
      showStatus(
        "ok",
        `Conectado: ${label}${ids ? ` (${ids})` : ""}. Ya puedes cerrar esta pestaña y usar Edge/Chrome sin servidor.`
      );
      return;
    }

    if (state.lastError) {
      showStatus("err", `Error WebUSB: ${state.lastError}`);
      return;
    }

    if (state.usbAuthorizedCount > 0) {
      showStatus(
        "warn",
        "El control está autorizado, pero no responde todavía. Verifica que esté conectado por USB y que powera_bridge esté cerrado."
      );
      return;
    }

    showStatus("warn", "No hay ningún control autorizado seleccionado todavía.");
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
        showStatus("warn", "Selección cancelada o no se encontró ningún control compatible conectado.");
        return;
      }
      const name = err && err.name ? err.name : "Error";
      const message = err && err.message ? err.message : String(err);
      showStatus("err", `No se pudo autorizar el dispositivo (${name}: ${message}).`);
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
      forgotten > 0
        ? `Se revocaron ${forgotten} dispositivo(s) autorizado(s).`
        : "No se pudo revocar ningún dispositivo."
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

  renderAuthorizedDevices().then(async (devices) => {
    if (!isSupported() || devices.length === 0) return;
    const state = await sendBackgroundMessage({ t: "getStatus" });
    if (state && state.connected && state.mode === "webusb") {
      const ids = [state.vid, state.pid].filter(Boolean).join(":");
      showStatus(
        "ok",
        `Conectado: ${state.device || "Control PowerA"}${ids ? ` (${ids})` : ""}. Ya puedes cerrar esta pestaña y usar Edge/Chrome sin servidor.`
      );
    } else if (state && state.lastError) {
      showStatus("err", `Error WebUSB: ${state.lastError}`);
    }
  });
})();
