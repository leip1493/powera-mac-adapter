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
    overallBadge: document.getElementById("overall-badge"),
    overallBadgeText: document.getElementById("overall-badge-text"),
    bridgeUrl: document.getElementById("bridge-url"),
    bridgeStatus: document.getElementById("bridge-status"),
    bridgeStatusText: document.getElementById("bridge-status-text"),
    controllerStatus: document.getElementById("controller-status"),
    controllerStatusText: document.getElementById("controller-status-text"),
    deviceMeta: document.getElementById("device-meta"),
    enabledSwitch: document.getElementById("enabled-switch"),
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
    const bridgeConnected = Boolean(state.bridgeConnected);
    const controllerConnected = Boolean(state.connected);
    const currentPort = Number(state.port) || 19876;

    els.enabledSwitch.checked = enabled;
    els.bridgeUrl.textContent = `ws://127.0.0.1:${currentPort}`;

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

    if (controllerConnected && state.device) {
      const ids = [state.vid, state.pid].filter(Boolean).join(" / ");
      els.deviceMeta.textContent = ids ? `${state.device} (${ids})` : state.device;
      els.deviceMeta.hidden = false;
    } else {
      els.deviceMeta.textContent = "";
      els.deviceMeta.hidden = true;
    }

    els.rumbleBtn.disabled = !(enabled && bridgeConnected && controllerConnected);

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
          msg.ok ? "Pulso de vibración enviado." : "No se pudo enviar vibración al bridge."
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

  chrome.storage.local.get({ enabled: true, port: 19876 }).then((stored) => {
    const initialPort = Number(stored.port) || 19876;
    lastSyncedPort = initialPort;
    els.portInput.value = String(initialPort);
    els.enabledSwitch.checked = Boolean(stored.enabled);
    els.bridgeUrl.textContent = `ws://127.0.0.1:${initialPort}`;
  }).catch(() => {});

  connectBackground();
})();
