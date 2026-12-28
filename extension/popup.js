(() => {
  "use strict";

  const BUTTON_NAMES = [
    "A",
    "B",
    "X",
    "Y",
    "LB",
    "RB",
    "LT",
    "RT",
    "View",
    "Menu",
    "LS",
    "RS",
    "Up",
    "Down",
    "Left",
    "Right",
    "Guide",
    "Share",
  ];

  const TRIGGER_INDICES = new Set([6, 7]);

  const els = {
    headerSubtitle: document.getElementById("header-subtitle"),
    overallBadge: document.getElementById("overall-badge"),
    overallBadgeText: document.getElementById("overall-badge-text"),
    transportLabel: document.getElementById("transport-label"),
    bridgeStatus: document.getElementById("bridge-status"),
    bridgeStatusText: document.getElementById("bridge-status-text"),
    controllerStatus: document.getElementById("controller-status"),
    controllerStatusText: document.getElementById("controller-status-text"),
    deviceMeta: document.getElementById("device-meta"),
    transportError: document.getElementById("transport-error"),
    enabledSwitch: document.getElementById("enabled-switch"),
    modeRadios: Array.from(document.querySelectorAll('input[name="mode"]')),
    webusbPanel: document.getElementById("webusb-panel"),
    authorizeBtn: document.getElementById("authorize-btn"),
    reconnectBtn: document.getElementById("reconnect-btn"),
    deadzoneInput: document.getElementById("deadzone-input"),
    deadzoneVal: document.getElementById("deadzone-val"),
    shareGuideSwitch: document.getElementById("share-guide-switch"),
    portForm: document.getElementById("port-form"),
    portInput: document.getElementById("port-input"),
    portError: document.getElementById("port-error"),
    lsDot: document.getElementById("ls-dot"),
    rsDot: document.getElementById("rs-dot"),
    lsCoords: document.getElementById("ls-coords"),
    rsCoords: document.getElementById("rs-coords"),
    ltBar: document.getElementById("lt-bar"),
    rtBar: document.getElementById("rt-bar"),
    ltVal: document.getElementById("lt-val"),
    rtVal: document.getElementById("rt-val"),
    activeButtons: document.getElementById("active-buttons"),
    rumbleBtn: document.getElementById("rumble-btn"),
    feedbackMsg: document.getElementById("feedback-msg"),
  };

  let port = null;
  let feedbackTimer = null;
  let portInputTouched = false;
  let lastSyncedPort = 19876;

  function formatAxis(v) {
    const n = Number.isFinite(v) ? v : 0;
    const sign = n >= 0 ? "+" : "";
    return `${sign}${n.toFixed(2)}`;
  }

  function showFeedback(text) {
    clearTimeout(feedbackTimer);
    els.feedbackMsg.textContent = text;
    if (text) {
      feedbackTimer = setTimeout(() => {
        els.feedbackMsg.textContent = "";
      }, 2400);
    }
  }

  function setPillState(el, textEl, variant, label) {
    el.classList.remove("status-on", "status-wait", "status-off");
    el.classList.add(`status-${variant}`);
    textEl.textContent = label;
  }

  function setBadgeState(variant, label) {
    els.overallBadge.classList.remove("badge-on", "badge-wait", "badge-off");
    els.overallBadge.classList.add(`badge-${variant}`);
    els.overallBadgeText.textContent = label;
  }

  function updateTransportLabel(mode, currentPort) {
    els.transportLabel.replaceChildren();
    if (mode === "webusb") {
      els.transportLabel.append("Transporte (");
      const code = document.createElement("code");
      code.textContent = "WebUSB";
      els.transportLabel.append(code, ")");
      els.headerSubtitle.textContent = "WebUSB directo sin servidor";
    } else {
      els.transportLabel.append("Bridge (");
      const code = document.createElement("code");
      code.textContent = `ws://127.0.0.1:${currentPort}`;
      els.transportLabel.append(code, ")");
      els.headerSubtitle.textContent = "Puente WebSocket local";
    }
  }

  function syncModePanels(mode) {
    const isWebUsb = mode !== "websocket";
    els.webusbPanel.hidden = !isWebUsb;
    els.portForm.hidden = isWebUsb;
    for (const radio of els.modeRadios) {
      radio.checked = radio.value === (isWebUsb ? "webusb" : "websocket");
    }
  }

  function syncPortValidation(forceShow = false) {
    const raw = els.portInput.value.trim();
    const num = Number.parseInt(raw, 10);
    const valid = /^\d+$/.test(raw) && Number.isInteger(num) && num >= 1024 && num <= 65535;
    const showError = !valid && (forceShow || portInputTouched);

    els.portInput.setAttribute("aria-invalid", showError ? "true" : "false");
    els.portError.hidden = !showError;
    els.portInput.setAttribute(
      "aria-describedby",
      showError ? "port-hint port-error" : "port-hint"
    );
    return valid ? num : null;
  }

  function renderState(state) {
    const enabled = Boolean(state.enabled);
    const mode = state.mode === "websocket" ? "websocket" : "webusb";
    const bridgeConnected = Boolean(state.bridgeConnected);
    const controllerConnected = Boolean(state.connected);
    const currentPort = Number(state.port) || 19876;
    const deadzonePct = Math.round(Math.max(0, Math.min(0.4, Number(state.deadzone) || 0)) * 100);
    const shareAsGuide = state.shareAsGuide !== undefined ? Boolean(state.shareAsGuide) : true;
    const usbSupported = state.usbSupported !== undefined ? Boolean(state.usbSupported) : true;
    const usbAuthorizedCount = Number(state.usbAuthorizedCount) || 0;
    const lastError = typeof state.lastError === "string" ? state.lastError : "";

    els.enabledSwitch.checked = enabled;
    els.shareGuideSwitch.checked = shareAsGuide;
    syncModePanels(mode);
    updateTransportLabel(mode, currentPort);

    if (document.activeElement !== els.deadzoneInput) {
      els.deadzoneInput.value = String(Math.min(30, deadzonePct));
    }
    els.deadzoneVal.textContent = `${deadzonePct}%`;

    if (document.activeElement !== els.portInput && lastSyncedPort !== currentPort) {
      els.portInput.value = String(currentPort);
      lastSyncedPort = currentPort;
    } else if (document.activeElement !== els.portInput && els.portInput.value === "") {
      els.portInput.value = String(currentPort);
    }

    if (!enabled) {
      setBadgeState("off", "OFF");
      setPillState(els.bridgeStatus, els.bridgeStatusText, "off", "Pausado");
      setPillState(els.controllerStatus, els.controllerStatusText, "off", "Desactivado");
    } else if (mode === "webusb") {
      if (!usbSupported) {
        setBadgeState("off", "OFF");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "off", "No soportado");
        setPillState(els.controllerStatus, els.controllerStatusText, "off", "Usa Edge/Chrome");
      } else if (controllerConnected) {
        setBadgeState("on", "ON");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "on", "Listo");
        setPillState(els.controllerStatus, els.controllerStatusText, "on", "Conectado");
      } else if (lastError) {
        setBadgeState("wait", "WAIT");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "off", "Error");
        setPillState(els.controllerStatus, els.controllerStatusText, "wait", "Reintentar");
      } else if (usbAuthorizedCount === 0) {
        setBadgeState("wait", "WAIT");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "wait", "Sin autorizar");
        setPillState(els.controllerStatus, els.controllerStatusText, "off", "Pendiente");
      } else {
        setBadgeState("wait", "WAIT");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "on", "Listo");
        setPillState(els.controllerStatus, els.controllerStatusText, "wait", "Sin conectar");
      }
    } else if (!bridgeConnected) {
      setBadgeState("off", "OFF");
      setPillState(els.bridgeStatus, els.bridgeStatusText, "off", "Desconectado");
      setPillState(els.controllerStatus, els.controllerStatusText, "off", "Sin bridge");
    } else if (!controllerConnected) {
      setBadgeState("wait", "WAIT");
      setPillState(els.bridgeStatus, els.bridgeStatusText, "on", "Conectado");
      setPillState(els.controllerStatus, els.controllerStatusText, "wait", "Esperando control");
    } else {
      setBadgeState("on", "ON");
      setPillState(els.bridgeStatus, els.bridgeStatusText, "on", "Conectado");
      setPillState(els.controllerStatus, els.controllerStatusText, "on", "Conectado");
    }

    if (enabled && mode === "webusb" && lastError) {
      els.transportError.textContent = lastError;
      els.transportError.hidden = false;
    } else {
      els.transportError.textContent = "";
      els.transportError.hidden = true;
    }

    if (controllerConnected && state.device) {
      const ids = [state.vid, state.pid].filter(Boolean).join(" / ");
      els.deviceMeta.textContent = ids ? `${state.device} (${ids})` : state.device;
      els.deviceMeta.hidden = false;
    } else {
      els.deviceMeta.textContent = "";
      els.deviceMeta.hidden = true;
    }

    els.rumbleBtn.disabled = !(enabled && controllerConnected);

    const axes = Array.isArray(state.axes) ? state.axes : [0, 0, 0, 0];
    const lx = Number(axes[0]) || 0;
    const ly = Number(axes[1]) || 0;
    const rx = Number(axes[2]) || 0;
    const ry = Number(axes[3]) || 0;

    els.lsDot.style.setProperty("--x", lx.toFixed(3));
    els.lsDot.style.setProperty("--y", ly.toFixed(3));
    els.rsDot.style.setProperty("--x", rx.toFixed(3));
    els.rsDot.style.setProperty("--y", ry.toFixed(3));
    els.lsCoords.textContent = `X ${formatAxis(lx)} · Y ${formatAxis(ly)}`;
    els.rsCoords.textContent = `X ${formatAxis(rx)} · Y ${formatAxis(ry)}`;

    const buttons = Array.isArray(state.buttons) ? state.buttons : [];
    const lt = Math.max(0, Math.min(1, Number(buttons[6]) || 0));
    const rt = Math.max(0, Math.min(1, Number(buttons[7]) || 0));

    els.ltBar.style.inlineSize = `${(lt * 100).toFixed(1)}%`;
    els.rtBar.style.inlineSize = `${(rt * 100).toFixed(1)}%`;
    els.ltVal.textContent = `${Math.round(lt * 100)}%`;
    els.rtVal.textContent = `${Math.round(rt * 100)}%`;

    const pressedNames = [];
    for (let i = 0; i < BUTTON_NAMES.length; i += 1) {
      const val = Number(buttons[i]) || 0;
      const isPressed = TRIGGER_INDICES.has(i) ? val > 0.05 : val > 0.5;
      if (isPressed) {
        pressedNames.push(BUTTON_NAMES[i]);
      }
    }

    els.activeButtons.replaceChildren();
    if (pressedNames.length === 0) {
      const empty = document.createElement("span");
      empty.className = "chip chip-muted";
      empty.textContent = "Ninguno";
      els.activeButtons.appendChild(empty);
    } else {
      for (const name of pressedNames) {
        const chip = document.createElement("span");
        chip.className = "chip";
        chip.textContent = name;
        els.activeButtons.appendChild(chip);
      }
    }
  }

  function postToBackground(msg) {
    if (!port) return;
    try {
      port.postMessage(msg);
    } catch {
      // Background port closed
    }
  }

  function connectBackground() {
    port = chrome.runtime.connect({ name: "powera-popup" });

    port.onMessage.addListener((msg) => {
      if (!msg || typeof msg !== "object") return;
      if (msg.t === "state") {
        renderState(msg);
      } else if (msg.t === "rumbleResult") {
        showFeedback(
          msg.ok ? "Pulso de vibración enviado." : "No se pudo enviar vibración al control."
        );
      }
    });

    port.onDisconnect.addListener(() => {
      port = null;
    });

    postToBackground({ t: "getState" });
  }

  els.enabledSwitch.addEventListener("change", () => {
    const enabled = els.enabledSwitch.checked;
    postToBackground({ t: "setConfig", enabled });
    showFeedback(enabled ? "Adaptador activado." : "Adaptador desactivado.");
  });

  for (const radio of els.modeRadios) {
    radio.addEventListener("change", () => {
      if (!radio.checked) return;
      const mode = radio.value === "websocket" ? "websocket" : "webusb";
      syncModePanels(mode);
      postToBackground({ t: "setConfig", mode });
      showFeedback(
        mode === "webusb" ? "Modo USB directo activado." : "Modo Bridge WebSocket activado."
      );
    });
  }

  els.authorizeBtn.addEventListener("click", () => {
    const url = chrome.runtime.getURL("pair.html");
    chrome.tabs.create({ url });
  });

  els.reconnectBtn.addEventListener("click", () => {
    postToBackground({ t: "reconnect" });
    showFeedback("Reintentando conexión USB...");
  });

  els.deadzoneInput.addEventListener("input", () => {
    const pct = Number.parseInt(els.deadzoneInput.value, 10) || 0;
    els.deadzoneVal.textContent = `${pct}%`;
    postToBackground({ t: "setConfig", deadzone: pct / 100 });
  });

  els.shareGuideSwitch.addEventListener("change", () => {
    const shareAsGuide = els.shareGuideSwitch.checked;
    postToBackground({ t: "setConfig", shareAsGuide });
    showFeedback(shareAsGuide ? "Share mapeado a Guide." : "Share independiente.");
  });

  els.portInput.addEventListener("blur", () => {
    portInputTouched = true;
    syncPortValidation();
  });

  els.portInput.addEventListener("input", () => {
    if (portInputTouched) {
      syncPortValidation();
    }
  });

  els.portForm.addEventListener("submit", (event) => {
    event.preventDefault();
    portInputTouched = true;
    const validPort = syncPortValidation(true);
    if (validPort === null) {
      els.portInput.focus();
      return;
    }
    lastSyncedPort = validPort;
    postToBackground({ t: "setConfig", port: validPort });
    showFeedback(`Puerto guardado: ${validPort}.`);
  });

  els.rumbleBtn.addEventListener("click", () => {
    postToBackground({
      t: "rumble",
      strong: 0.6,
      weak: 0.4,
      duration: 250,
    });
  });

  chrome.storage.local
    .get({ enabled: true, mode: "webusb", port: 19876, deadzone: 0.1, shareAsGuide: true })
    .then((stored) => {
      const initialPort = Number(stored.port) || 19876;
      const mode = stored.mode === "websocket" ? "websocket" : "webusb";
      const dzPct = Math.round(Math.max(0, Math.min(0.4, Number(stored.deadzone) || 0)) * 100);
      lastSyncedPort = initialPort;
      els.portInput.value = String(initialPort);
      els.enabledSwitch.checked = Boolean(stored.enabled);
      els.deadzoneInput.value = String(Math.min(30, dzPct));
      els.deadzoneVal.textContent = `${dzPct}%`;
      els.shareGuideSwitch.checked = Boolean(stored.shareAsGuide);
      syncModePanels(mode);
      updateTransportLabel(mode, initialPort);
    })
    .catch(() => {});

  connectBackground();
})();
