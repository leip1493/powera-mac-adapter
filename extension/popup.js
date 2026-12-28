(() => {
  "use strict";

  const extApi = typeof browser !== "undefined" ? browser : chrome;
  const i18n = globalThis.PowerAI18n;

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
    langToggle: document.getElementById("lang-toggle"),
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
    modeSegmented: document.getElementById("mode-segmented"),
    modeWebusbOption: document.getElementById("mode-webusb-option"),
    modeRadios: Array.from(document.querySelectorAll('input[name="mode"]')),
    autoHint: document.getElementById("auto-hint"),
    webusbPanel: document.getElementById("webusb-panel"),
    authorizeBtn: document.getElementById("authorize-btn"),
    reconnectBtn: document.getElementById("reconnect-btn"),
    deadzoneInput: document.getElementById("deadzone-input"),
    deadzoneVal: document.getElementById("deadzone-val"),
    shareGuideSwitch: document.getElementById("share-guide-switch"),
    portForm: document.getElementById("port-form"),
    portInput: document.getElementById("port-input"),
    bridgeReconnectBtn: document.getElementById("bridge-reconnect-btn"),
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
  let currentLangPref = "auto";
  let currentLang = i18n.resolveLang("auto");
  let lastRenderedState = null;

  function tr(key, vars) {
    return i18n.t(currentLang, key, vars);
  }

  function applyLanguage(pref) {
    currentLangPref = pref === "en" || pref === "es" ? pref : "auto";
    currentLang = i18n.resolveLang(currentLangPref);
    i18n.applyDomTranslations(document, currentLang);
    els.langToggle.textContent = currentLang.toUpperCase();
    if (lastRenderedState) {
      renderState(lastRenderedState);
    }
  }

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

  function updateTransportLabel(mode, activeTransport, currentPort, usbSupported) {
    els.transportLabel.replaceChildren();
    const isWs =
      mode === "websocket" ||
      (mode === "auto" && (activeTransport === "websocket" || !usbSupported));

    if (isWs) {
      els.transportLabel.append(tr("bridgeLabelPrefix"));
      const code = document.createElement("code");
      code.textContent = `ws://127.0.0.1:${currentPort}`;
      els.transportLabel.append(code, ")");
    } else {
      els.transportLabel.append(tr("transportLabelPrefix"));
      const code = document.createElement("code");
      code.textContent = "WebUSB";
      els.transportLabel.append(code, ")");
    }

    if (mode === "auto") {
      if (!usbSupported) {
        els.headerSubtitle.textContent = tr("subtitleAutoFirefox");
      } else if (activeTransport === "websocket") {
        els.headerSubtitle.textContent = tr("subtitleAutoWs");
      } else {
        els.headerSubtitle.textContent = tr("subtitleAutoUsb");
      }
    } else if (mode === "webusb") {
      els.headerSubtitle.textContent = tr("subtitleWebUsb");
    } else {
      els.headerSubtitle.textContent = tr("subtitleWebSocket");
    }
  }

  function syncModePanels(mode, activeTransport, usbSupported) {
    const normalizedMode = mode === "webusb" || mode === "websocket" ? mode : "auto";
    els.modeWebusbOption.hidden = !usbSupported;
    els.modeSegmented.classList.toggle("two-col", !usbSupported);

    if (normalizedMode === "auto") {
      els.autoHint.hidden = false;
      els.autoHint.textContent = usbSupported ? tr("autoHintChromium") : tr("autoHintFirefox");
    } else {
      els.autoHint.hidden = true;
      els.autoHint.textContent = "";
    }

    const showWebUsbPanel =
      usbSupported &&
      (normalizedMode === "webusb" ||
        (normalizedMode === "auto" && activeTransport !== "websocket"));
    const showPortForm =
      normalizedMode === "websocket" ||
      (normalizedMode === "auto" && (activeTransport === "websocket" || !usbSupported));

    els.webusbPanel.hidden = !showWebUsbPanel;
    els.portForm.hidden = !showPortForm;

    for (const radio of els.modeRadios) {
      radio.checked = radio.value === normalizedMode;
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
    lastRenderedState = state;

    const enabled = Boolean(state.enabled);
    const mode = state.mode === "webusb" || state.mode === "websocket" ? state.mode : "auto";
    const usbSupported = state.usbSupported !== undefined ? Boolean(state.usbSupported) : true;
    const activeTransport =
      state.activeTransport === "websocket" || state.activeTransport === "webusb"
        ? state.activeTransport
        : mode === "websocket" || !usbSupported
          ? "websocket"
          : "webusb";
    const bridgeConnected = Boolean(state.bridgeConnected);
    const controllerConnected = Boolean(state.connected);
    const currentPort = Number(state.port) || 19876;
    const deadzonePct = Math.round(Math.max(0, Math.min(0.4, Number(state.deadzone) || 0)) * 100);
    const shareAsGuide = state.shareAsGuide !== undefined ? Boolean(state.shareAsGuide) : true;
    const usbAuthorizedCount = Number(state.usbAuthorizedCount) || 0;
    const lastError = typeof state.lastError === "string" ? state.lastError : "";

    els.enabledSwitch.checked = enabled;
    els.shareGuideSwitch.checked = shareAsGuide;
    syncModePanels(mode, activeTransport, usbSupported);
    updateTransportLabel(mode, activeTransport, currentPort, usbSupported);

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
      setPillState(els.bridgeStatus, els.bridgeStatusText, "off", tr("statusPaused"));
      setPillState(els.controllerStatus, els.controllerStatusText, "off", tr("statusDisabled"));
    } else if (activeTransport === "webusb") {
      if (!usbSupported) {
        setBadgeState("off", "OFF");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "off", tr("statusUnsupported"));
        setPillState(els.controllerStatus, els.controllerStatusText, "off", tr("statusUseChromium"));
      } else if (controllerConnected) {
        setBadgeState("on", "ON");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "on", tr("statusReady"));
        setPillState(els.controllerStatus, els.controllerStatusText, "on", tr("statusConnected"));
      } else if (lastError) {
        setBadgeState("wait", "WAIT");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "off", tr("statusError"));
        setPillState(els.controllerStatus, els.controllerStatusText, "wait", tr("statusRetry"));
      } else if (usbAuthorizedCount === 0) {
        setBadgeState("wait", "WAIT");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "wait", tr("statusUnauthorized"));
        setPillState(els.controllerStatus, els.controllerStatusText, "off", tr("statusPending"));
      } else {
        setBadgeState("wait", "WAIT");
        setPillState(els.bridgeStatus, els.bridgeStatusText, "on", tr("statusReady"));
        setPillState(els.controllerStatus, els.controllerStatusText, "wait", tr("statusUnplugged"));
      }
    } else if (!bridgeConnected) {
      setBadgeState("off", "OFF");
      setPillState(els.bridgeStatus, els.bridgeStatusText, "off", tr("statusDisconnected"));
      setPillState(els.controllerStatus, els.controllerStatusText, "off", tr("statusNoBridge"));
    } else if (!controllerConnected) {
      setBadgeState("wait", "WAIT");
      setPillState(els.bridgeStatus, els.bridgeStatusText, "on", tr("statusConnected"));
      setPillState(els.controllerStatus, els.controllerStatusText, "wait", tr("statusWaitingController"));
    } else {
      setBadgeState("on", "ON");
      setPillState(els.bridgeStatus, els.bridgeStatusText, "on", tr("statusConnected"));
      setPillState(els.controllerStatus, els.controllerStatusText, "on", tr("statusConnected"));
    }

    if (enabled && activeTransport === "webusb" && lastError) {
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
      empty.textContent = tr("none");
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
    port = extApi.runtime.connect({ name: "powera-popup" });

    port.onMessage.addListener((msg) => {
      if (!msg || typeof msg !== "object") return;
      if (msg.t === "state") {
        renderState(msg);
      } else if (msg.t === "rumbleResult") {
        showFeedback(msg.ok ? tr("rumbleSent") : tr("rumbleFailed"));
      }
    });

    port.onDisconnect.addListener(() => {
      port = null;
    });

    postToBackground({ t: "getState" });
  }

  els.langToggle.addEventListener("click", () => {
    const next = currentLang === "es" ? "en" : "es";
    applyLanguage(next);
    extApi.storage.local.set({ lang: next }).catch(() => {});
  });

  els.enabledSwitch.addEventListener("change", () => {
    const enabled = els.enabledSwitch.checked;
    postToBackground({ t: "setConfig", enabled });
    showFeedback(enabled ? tr("feedbackEnabled") : tr("feedbackDisabled"));
  });

  for (const radio of els.modeRadios) {
    radio.addEventListener("change", () => {
      if (!radio.checked) return;
      const mode =
        radio.value === "webusb" || radio.value === "websocket" ? radio.value : "auto";
      const usbSupported = lastRenderedState
        ? Boolean(lastRenderedState.usbSupported)
        : Boolean(typeof navigator !== "undefined" && navigator.usb);
      syncModePanels(mode, mode === "websocket" ? "websocket" : "webusb", usbSupported);
      postToBackground({ t: "setConfig", mode });
      showFeedback(
        mode === "auto"
          ? tr("feedbackModeAuto")
          : mode === "webusb"
            ? tr("feedbackModeWebUsb")
            : tr("feedbackModeBridge")
      );
    });
  }

  els.authorizeBtn.addEventListener("click", () => {
    const url = extApi.runtime.getURL("pair.html");
    extApi.tabs.create({ url });
  });

  els.reconnectBtn.addEventListener("click", () => {
    postToBackground({ t: "reconnect" });
    showFeedback(tr("feedbackReconnecting"));
  });

  els.bridgeReconnectBtn.addEventListener("click", () => {
    postToBackground({ t: "reconnect" });
    showFeedback(tr("feedbackReconnecting"));
  });

  els.deadzoneInput.addEventListener("input", () => {
    const pct = Number.parseInt(els.deadzoneInput.value, 10) || 0;
    els.deadzoneVal.textContent = `${pct}%`;
    postToBackground({ t: "setConfig", deadzone: pct / 100 });
  });

  els.shareGuideSwitch.addEventListener("change", () => {
    const shareAsGuide = els.shareGuideSwitch.checked;
    postToBackground({ t: "setConfig", shareAsGuide });
    showFeedback(shareAsGuide ? tr("feedbackShareOn") : tr("feedbackShareOff"));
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
    showFeedback(tr("feedbackPortSaved", { port: validPort }));
  });

  els.rumbleBtn.addEventListener("click", () => {
    postToBackground({
      t: "rumble",
      strong: 0.6,
      weak: 0.4,
      duration: 250,
    });
  });

  extApi.storage.local
    .get({
      enabled: true,
      mode: "auto",
      port: 19876,
      deadzone: 0.1,
      shareAsGuide: true,
      lang: "auto",
    })
    .then((stored) => {
      applyLanguage(stored.lang || "auto");
      const initialPort = Number(stored.port) || 19876;
      const mode =
        stored.mode === "webusb" || stored.mode === "websocket" ? stored.mode : "auto";
      const dzPct = Math.round(Math.max(0, Math.min(0.4, Number(stored.deadzone) || 0)) * 100);
      const usbSupported = Boolean(typeof navigator !== "undefined" && navigator.usb);
      lastSyncedPort = initialPort;
      els.portInput.value = String(initialPort);
      els.enabledSwitch.checked = Boolean(stored.enabled);
      els.deadzoneInput.value = String(Math.min(30, dzPct));
      els.deadzoneVal.textContent = `${dzPct}%`;
      els.shareGuideSwitch.checked = Boolean(stored.shareAsGuide);
      syncModePanels(mode, usbSupported ? "webusb" : "websocket", usbSupported);
      updateTransportLabel(mode, usbSupported ? "webusb" : "websocket", initialPort, usbSupported);
    })
    .catch(() => {
      applyLanguage("auto");
    });

  connectBackground();
})();
