"use strict";

if (typeof importScripts === "function") {
  if (!globalThis.PowerAI18n) importScripts("i18n.js");
  if (!globalThis.PowerAWebUSB) importScripts("webusb-gip.js");
}

const extApi = typeof browser !== "undefined" ? browser : chrome;
const isFirefoxRuntime = typeof browser !== "undefined";

const DEFAULT_PORT = 19876;
const DEFAULT_DEADZONE = 0.1;
const DEFAULT_MODE = "auto";
const DEFAULT_SHARE_AS_GUIDE = true;
const RECONNECT_DELAY_MS = 1500;
const AUTO_WS_PROBE_TIMEOUT_MS = 800;
const AUTO_WS_RECHECK_MS = 2500;
const AXIS_COUNT = 4;
const BUTTON_COUNT = 18;

const { WebUSBGipDriver } = globalThis.PowerAWebUSB;

const config = {
  enabled: true,
  mode: DEFAULT_MODE,
  port: DEFAULT_PORT,
  deadzone: DEFAULT_DEADZONE,
  shareAsGuide: DEFAULT_SHARE_AS_GUIDE,
};

let ws = null;
let reconnectTimer = null;
let probeWs = null;
let probeTimeoutTimer = null;
let autoRecheckTimer = null;
let transportGeneration = 0;
let activeTransport = "none"; // "websocket" | "webusb" | "none"

let bridgeConnected = false;
let initialized = false;

let usbAuthorizedCount = 0;
let usbReady = false;
let usbLastError = "";

const tabPorts = new Set();
const popupPorts = new Set();

function createEmptyState() {
  return {
    connected: false,
    device: "",
    vid: "",
    pid: "",
    axes: new Array(AXIS_COUNT).fill(0),
    buttons: new Array(BUTTON_COUNT).fill(0),
    ts: 0,
  };
}

let lastControllerState = createEmptyState();

function clamp(value, min, max) {
  const n = Number(value);
  if (!Number.isFinite(n)) return min;
  if (n < min) return min;
  if (n > max) return max;
  return n;
}

function sanitizePort(port) {
  const n = Number.parseInt(String(port), 10);
  if (Number.isInteger(n) && n >= 1024 && n <= 65535) {
    return n;
  }
  return DEFAULT_PORT;
}

function sanitizeMode(mode) {
  if (mode === "webusb" || mode === "websocket" || mode === "auto") {
    return mode;
  }
  return DEFAULT_MODE;
}

function sanitizeDeadzone(dz) {
  const n = Number(dz);
  if (!Number.isFinite(n)) return DEFAULT_DEADZONE;
  return Math.round(clamp(n, 0, 0.4) * 100) / 100;
}

function normalizeAxes(axes) {
  const out = new Array(AXIS_COUNT).fill(0);
  if (Array.isArray(axes)) {
    for (let i = 0; i < AXIS_COUNT && i < axes.length; i += 1) {
      out[i] = clamp(axes[i], -1, 1);
    }
  }
  return out;
}

function normalizeButtons(buttons) {
  const out = new Array(BUTTON_COUNT).fill(0);
  if (Array.isArray(buttons)) {
    for (let i = 0; i < BUTTON_COUNT && i < buttons.length; i += 1) {
      out[i] = clamp(buttons[i], 0, 1);
    }
  }
  return out;
}

const usbDriver = new WebUSBGipDriver({
  deadzone: config.deadzone,
  shareAsGuide: config.shareAsGuide,
  onState: (state) => {
    if (activeTransport !== "webusb") return;
    const prevConnected = lastControllerState.connected;
    const isConnected = Boolean(state && state.connected);

    lastControllerState = {
      connected: isConnected,
      device: isConnected && typeof state.device === "string" ? state.device : "",
      vid: isConnected && typeof state.vid === "string" ? state.vid : "",
      pid: isConnected && typeof state.pid === "string" ? state.pid : "",
      axes: isConnected ? normalizeAxes(state.axes) : new Array(AXIS_COUNT).fill(0),
      buttons: isConnected ? normalizeButtons(state.buttons) : new Array(BUTTON_COUNT).fill(0),
      ts: isConnected && Number.isFinite(Number(state.ts)) ? Number(state.ts) : Date.now(),
    };

    if (prevConnected !== isConnected) {
      updateBadge();
    }
    broadcastState();
  },
  onStatus: (status) => {
    usbAuthorizedCount = Number(status.authorizedCount) || 0;
    usbReady = Boolean(status.ready);
    usbLastError = typeof status.lastError === "string" ? status.lastError : "";
    if (activeTransport !== "webusb") return;

    bridgeConnected = WebUSBGipDriver.isSupported() && (usbReady || usbAuthorizedCount > 0);
    updateBadge();
    broadcastState();

    if (config.enabled && config.mode === "auto" && status.lastErrorIsBusy) {
      probeBridgeInAutoMode(transportGeneration);
    }
  },
});

function buildSnapshot() {
  const usbSupported = WebUSBGipDriver.isSupported();
  const isUsbActive = activeTransport === "webusb";
  const isWsActive = activeTransport === "websocket";

  const effectiveBridgeConnected = !config.enabled
    ? false
    : isUsbActive
      ? Boolean(usbSupported && (usbReady || usbAuthorizedCount > 0))
      : isWsActive
        ? Boolean(bridgeConnected)
        : false;

  const active = Boolean(
    config.enabled &&
      lastControllerState.connected &&
      (isUsbActive ? usbReady : isWsActive ? bridgeConnected : false)
  );

  return {
    t: "state",
    enabled: config.enabled,
    mode: config.mode,
    activeTransport,
    deadzone: config.deadzone,
    shareAsGuide: config.shareAsGuide,
    usbSupported,
    usbAuthorizedCount,
    lastError: isUsbActive ? usbLastError : "",
    bridgeConnected: effectiveBridgeConnected,
    port: config.port,
    connected: active,
    device: active ? lastControllerState.device : "",
    vid: active ? lastControllerState.vid : "",
    pid: active ? lastControllerState.pid : "",
    axes: active ? lastControllerState.axes : new Array(AXIS_COUNT).fill(0),
    buttons: active ? lastControllerState.buttons : new Array(BUTTON_COUNT).fill(0),
    ts: active ? lastControllerState.ts : 0,
  };
}

function safePost(port, set, message) {
  try {
    port.postMessage(message);
  } catch {
    set.delete(port);
  }
}

function broadcastState() {
  const snapshot = buildSnapshot();
  for (const port of tabPorts) {
    safePost(port, tabPorts, snapshot);
  }
  for (const port of popupPorts) {
    safePost(port, popupPorts, snapshot);
  }
}

function updateBadge() {
  let text = "OFF";
  let color = "#64748b";

  if (config.enabled) {
    if (activeTransport === "webusb") {
      if (usbReady && lastControllerState.connected) {
        text = "ON";
        color = "#16a34a";
      } else {
        text = "WAIT";
        color = "#d97706";
      }
    } else if (activeTransport === "websocket" && bridgeConnected) {
      if (lastControllerState.connected) {
        text = "ON";
        color = "#16a34a";
      } else {
        text = "WAIT";
        color = "#d97706";
      }
    }
  }

  const p1 = extApi.action.setBadgeText({ text });
  if (p1 && typeof p1.catch === "function") p1.catch(() => {});
  const p2 = extApi.action.setBadgeBackgroundColor({ color });
  if (p2 && typeof p2.catch === "function") p2.catch(() => {});
  if (typeof extApi.action.setBadgeTextColor === "function") {
    const p3 = extApi.action.setBadgeTextColor({ color: "#ffffff" });
    if (p3 && typeof p3.catch === "function") p3.catch(() => {});
  }
}

function clearReconnectTimer() {
  if (reconnectTimer !== null) {
    clearTimeout(reconnectTimer);
    reconnectTimer = null;
  }
}

function stopAutoProbing() {
  if (probeTimeoutTimer !== null) {
    clearTimeout(probeTimeoutTimer);
    probeTimeoutTimer = null;
  }
  if (autoRecheckTimer !== null) {
    clearTimeout(autoRecheckTimer);
    autoRecheckTimer = null;
  }
  if (probeWs) {
    const oldProbe = probeWs;
    probeWs = null;
    try {
      oldProbe.close();
    } catch {
      // Ignore close error on canceled probe
    }
  }
}

function scheduleAutoBridgeRecheck(gen) {
  if (autoRecheckTimer !== null) {
    clearTimeout(autoRecheckTimer);
    autoRecheckTimer = null;
  }
  if (
    !config.enabled ||
    config.mode !== "auto" ||
    activeTransport !== "webusb" ||
    gen !== transportGeneration
  ) {
    return;
  }
  autoRecheckTimer = setTimeout(() => {
    autoRecheckTimer = null;
    probeBridgeInAutoMode(gen);
  }, AUTO_WS_RECHECK_MS);
}

function scheduleReconnect() {
  clearReconnectTimer();
  if (!config.enabled) return;
  if (config.mode !== "websocket" && !(config.mode === "auto" && !WebUSBGipDriver.isSupported())) {
    return;
  }
  reconnectTimer = setTimeout(() => {
    reconnectTimer = null;
    connectWebSocket();
  }, RECONNECT_DELAY_MS);
}

function disconnectWebSocket(clearState = true) {
  clearReconnectTimer();
  const prevSocket = ws;
  ws = null;
  if (prevSocket) {
    try {
      prevSocket.close();
    } catch {
      // Ignore close errors on stale socket
    }
  }
  const changed = bridgeConnected || (clearState && lastControllerState.connected);
  if (activeTransport === "websocket") {
    bridgeConnected = false;
  }
  if (clearState && activeTransport === "websocket") {
    lastControllerState = createEmptyState();
  }
  updateBadge();
  if (changed && activeTransport === "websocket") {
    broadcastState();
  }
}

function attachActiveWebSocket(socket) {
  ws = socket;
  activeTransport = "websocket";
  bridgeConnected = true;
  usbLastError = "";

  socket.addEventListener("message", (event) => {
    if (socket !== ws || activeTransport !== "websocket") return;
    if (typeof event.data !== "string") return;

    let data;
    try {
      data = JSON.parse(event.data);
    } catch {
      return;
    }

    if (!data || data.t !== "state") return;

    const prevConnected = lastControllerState.connected;
    const isConnected = Boolean(data.connected);

    lastControllerState = {
      connected: isConnected,
      device: typeof data.device === "string" ? data.device : "",
      vid: typeof data.vid === "string" ? data.vid : "",
      pid: typeof data.pid === "string" ? data.pid : "",
      axes: isConnected ? normalizeAxes(data.axes) : new Array(AXIS_COUNT).fill(0),
      buttons: isConnected ? normalizeButtons(data.buttons) : new Array(BUTTON_COUNT).fill(0),
      ts: Number.isFinite(Number(data.ts)) ? Number(data.ts) : Date.now(),
    };

    if (prevConnected !== isConnected) {
      updateBadge();
    }
    broadcastState();
  });

  socket.addEventListener("close", () => {
    if (socket !== ws) return;
    ws = null;
    if (activeTransport !== "websocket") return;

    bridgeConnected = false;
    lastControllerState = createEmptyState();
    updateBadge();
    broadcastState();

    if (config.enabled && config.mode === "auto" && WebUSBGipDriver.isSupported()) {
      const gen = transportGeneration;
      activeTransport = "webusb";
      usbDriver.start().catch(() => {});
      scheduleAutoBridgeRecheck(gen);
      updateBadge();
      broadcastState();
    } else {
      scheduleReconnect();
    }
  });

  socket.addEventListener("error", () => {
    if (socket !== ws) return;
    try {
      socket.close();
    } catch {
      // Ignore close error
    }
  });
}

function probeBridgeOnce(port, timeoutMs) {
  return new Promise((resolve) => {
    let settled = false;
    let socket = null;
    let timer = null;

    const finish = (openedSocket) => {
      if (settled) return;
      settled = true;
      if (timer !== null) {
        clearTimeout(timer);
        timer = null;
      }
      if (!openedSocket && socket) {
        try {
          socket.close();
        } catch {
          // Ignore close errors
        }
      }
      resolve(openedSocket);
    };

    try {
      socket = new WebSocket(`ws://127.0.0.1:${port}`);
    } catch {
      finish(null);
      return;
    }

    timer = setTimeout(() => {
      finish(null);
    }, timeoutMs);

    socket.addEventListener("open", () => {
      finish(socket);
    });
    socket.addEventListener("error", () => {
      finish(null);
    });
    socket.addEventListener("close", () => {
      finish(null);
    });
  });
}

function probeBridgeInAutoMode(gen) {
  if (
    !config.enabled ||
    config.mode !== "auto" ||
    activeTransport !== "webusb" ||
    gen !== transportGeneration
  ) {
    return;
  }
  if (probeWs) {
    return;
  }

  let socket;
  try {
    socket = new WebSocket(`ws://127.0.0.1:${config.port}`);
  } catch {
    scheduleAutoBridgeRecheck(gen);
    return;
  }

  probeWs = socket;
  let settled = false;

  const cleanupProbe = () => {
    if (probeTimeoutTimer !== null) {
      clearTimeout(probeTimeoutTimer);
      probeTimeoutTimer = null;
    }
    if (probeWs === socket) {
      probeWs = null;
    }
  };

  probeTimeoutTimer = setTimeout(() => {
    if (settled) return;
    settled = true;
    cleanupProbe();
    try {
      socket.close();
    } catch {
      // Ignore close error
    }
    scheduleAutoBridgeRecheck(gen);
  }, AUTO_WS_PROBE_TIMEOUT_MS);

  socket.addEventListener("open", () => {
    if (settled) {
      try {
        socket.close();
      } catch {
        // Ignore close error
      }
      return;
    }
    settled = true;
    cleanupProbe();

    if (
      !config.enabled ||
      config.mode !== "auto" ||
      gen !== transportGeneration
    ) {
      try {
        socket.close();
      } catch {
        // Ignore close error
      }
      return;
    }

    // Switch transport BEFORE stopping WebUSB so stale USB events cannot clobber Bridge state.
    activeTransport = "websocket";
    usbLastError = "";
    attachActiveWebSocket(socket);
    usbDriver.stop().catch(() => {});
    updateBadge();
    broadcastState();
  });

  const onFail = () => {
    if (settled) return;
    settled = true;
    cleanupProbe();
    scheduleAutoBridgeRecheck(gen);
  };

  socket.addEventListener("error", onFail);
  socket.addEventListener("close", onFail);
}

async function sendRumbleToActiveTransport(payload) {
  if (!config.enabled) return false;
  const msg = {
    t: "rumble",
    strong: clamp(payload.strong, 0, 1),
    weak: clamp(payload.weak, 0, 1),
    duration: Math.round(clamp(payload.duration, 0, 10000)),
  };

  if (activeTransport === "webusb") {
    return usbDriver.sendRumble(msg);
  }

  if (!ws || ws.readyState !== WebSocket.OPEN) {
    return false;
  }
  try {
    ws.send(JSON.stringify(msg));
    return true;
  } catch {
    return false;
  }
}

function connectWebSocket() {
  if (!config.enabled || activeTransport !== "websocket") return;
  if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) {
    return;
  }

  clearReconnectTimer();
  const url = `ws://127.0.0.1:${config.port}`;
  let socket;

  try {
    socket = new WebSocket(url);
  } catch {
    bridgeConnected = false;
    lastControllerState = createEmptyState();
    updateBadge();
    broadcastState();
    scheduleReconnect();
    return;
  }

  ws = socket;

  socket.addEventListener("open", () => {
    if (socket !== ws || activeTransport !== "websocket") return;
    attachActiveWebSocket(socket);
    updateBadge();
    broadcastState();
  });

  socket.addEventListener("close", () => {
    if (socket !== ws) return;
    ws = null;
    if (activeTransport !== "websocket") return;
    bridgeConnected = false;
    lastControllerState = createEmptyState();
    updateBadge();
    broadcastState();
    scheduleReconnect();
  });

  socket.addEventListener("error", () => {
    if (socket !== ws) return;
    try {
      socket.close();
    } catch {
      // Ignore close error
    }
  });
}

async function syncTransport(options = {}) {
  const { forceRestart = false } = options;
  const gen = ++transportGeneration;
  stopAutoProbing();

  if (!config.enabled) {
    disconnectWebSocket(true);
    activeTransport = "none";
    await usbDriver.stop();
    lastControllerState = createEmptyState();
    updateBadge();
    broadcastState();
    return;
  }

  usbDriver.updateOptions({
    deadzone: config.deadzone,
    shareAsGuide: config.shareAsGuide,
  });

  if (config.mode === "webusb") {
    disconnectWebSocket(false);
    activeTransport = "webusb";
    if (forceRestart) {
      await usbDriver.stop();
      if (gen !== transportGeneration) return;
    }
    await usbDriver.start();
    if (gen !== transportGeneration) return;
    updateBadge();
    broadcastState();
    return;
  }

  if (config.mode === "websocket") {
    activeTransport = "websocket";
    await usbDriver.stop();
    if (gen !== transportGeneration) return;
    usbLastError = "";
    if (forceRestart || !ws || ws.readyState === WebSocket.CLOSED) {
      disconnectWebSocket(true);
      connectWebSocket();
    }
    updateBadge();
    broadcastState();
    return;
  }

  // config.mode === "auto"
  if (!forceRestart && activeTransport === "websocket" && ws && ws.readyState === WebSocket.OPEN) {
    updateBadge();
    broadcastState();
    return;
  }

  if (forceRestart) {
    disconnectWebSocket(true);
  }

  const probedSocket = await probeBridgeOnce(config.port, AUTO_WS_PROBE_TIMEOUT_MS);
  if (gen !== transportGeneration) {
    if (probedSocket) {
      try {
        probedSocket.close();
      } catch {
        // Ignore
      }
    }
    return;
  }

  if (probedSocket) {
    activeTransport = "websocket";
    usbLastError = "";
    attachActiveWebSocket(probedSocket);
    await usbDriver.stop();
    if (gen !== transportGeneration) return;
    updateBadge();
    broadcastState();
    return;
  }

  if (WebUSBGipDriver.isSupported()) {
    activeTransport = "webusb";
    await usbDriver.start();
    if (gen !== transportGeneration) return;
    scheduleAutoBridgeRecheck(gen);
    updateBadge();
    broadcastState();
  } else {
    activeTransport = "websocket";
    connectWebSocket();
    updateBadge();
    broadcastState();
  }
}

async function applyConfig(nextConfig) {
  const nextEnabled =
    typeof nextConfig.enabled === "boolean" ? nextConfig.enabled : config.enabled;
  const nextMode =
    nextConfig.mode !== undefined ? sanitizeMode(nextConfig.mode) : config.mode;
  const nextPort =
    nextConfig.port !== undefined ? sanitizePort(nextConfig.port) : config.port;
  const nextDeadzone =
    nextConfig.deadzone !== undefined ? sanitizeDeadzone(nextConfig.deadzone) : config.deadzone;
  const nextShareAsGuide =
    typeof nextConfig.shareAsGuide === "boolean"
      ? nextConfig.shareAsGuide
      : config.shareAsGuide;

  const portChanged = nextPort !== config.port;
  const modeChanged = nextMode !== config.mode;
  const enabledChanged = nextEnabled !== config.enabled;

  config.enabled = nextEnabled;
  config.mode = nextMode;
  config.port = nextPort;
  config.deadzone = nextDeadzone;
  config.shareAsGuide = nextShareAsGuide;

  await extApi.storage.local.set({
    enabled: config.enabled,
    mode: config.mode,
    port: config.port,
    deadzone: config.deadzone,
    shareAsGuide: config.shareAsGuide,
  });

  await syncTransport({ forceRestart: modeChanged || enabledChanged || portChanged });
}

async function loadConfigAndStart() {
  if (initialized) {
    if (config.enabled) {
      if (activeTransport === "webusb") {
        await usbDriver.refresh();
      } else if (activeTransport === "websocket" && (!ws || ws.readyState === WebSocket.CLOSED)) {
        connectWebSocket();
      } else if (activeTransport === "none") {
        await syncTransport({ forceRestart: false });
      }
    }
    return;
  }
  initialized = true;

  try {
    const stored = await extApi.storage.local.get({
      enabled: true,
      mode: DEFAULT_MODE,
      port: DEFAULT_PORT,
      deadzone: DEFAULT_DEADZONE,
      shareAsGuide: DEFAULT_SHARE_AS_GUIDE,
    });
    config.enabled = Boolean(stored.enabled);
    config.mode = sanitizeMode(stored.mode);
    config.port = sanitizePort(stored.port);
    config.deadzone = sanitizeDeadzone(stored.deadzone);
    config.shareAsGuide = Boolean(stored.shareAsGuide);
  } catch {
    config.enabled = true;
    config.mode = DEFAULT_MODE;
    config.port = DEFAULT_PORT;
    config.deadzone = DEFAULT_DEADZONE;
    config.shareAsGuide = DEFAULT_SHARE_AS_GUIDE;
  }

  usbDriver.updateOptions({
    deadzone: config.deadzone,
    shareAsGuide: config.shareAsGuide,
  });

  updateBadge();
  await syncTransport({ forceRestart: false });
}

extApi.runtime.onConnect.addListener((port) => {
  if (port.name === "powera-gamepad") {
    tabPorts.add(port);
    loadConfigAndStart().then(() => {
      safePost(port, tabPorts, buildSnapshot());
    });

    port.onMessage.addListener((msg) => {
      if (!msg || typeof msg !== "object") return;
      if (msg.t === "rumble") {
        sendRumbleToActiveTransport(msg).catch(() => {});
      } else if (msg.t === "getState") {
        safePost(port, tabPorts, buildSnapshot());
      }
    });

    port.onDisconnect.addListener(() => {
      tabPorts.delete(port);
    });
    return;
  }

  if (port.name === "powera-popup") {
    popupPorts.add(port);
    loadConfigAndStart().then(() => {
      safePost(port, popupPorts, buildSnapshot());
    });

    port.onMessage.addListener((msg) => {
      if (!msg || typeof msg !== "object") return;
      if (msg.t === "rumble") {
        sendRumbleToActiveTransport(msg).then((ok) => {
          safePost(port, popupPorts, { t: "rumbleResult", ok });
        });
      } else if (msg.t === "setConfig") {
        applyConfig(msg).catch(() => {});
      } else if (msg.t === "getState") {
        safePost(port, popupPorts, buildSnapshot());
      } else if (msg.t === "reconnect") {
        if (config.enabled) {
          if (config.mode === "auto") {
            syncTransport({ forceRestart: true }).catch(() => {});
          } else if (activeTransport === "webusb") {
            usbDriver.refresh().then(() => {
              updateBadge();
              broadcastState();
            });
          } else {
            disconnectWebSocket(true);
            connectWebSocket();
          }
        }
      }
    });

    port.onDisconnect.addListener(() => {
      popupPorts.delete(port);
    });
  }
});

function handleRuntimeMessage(msg) {
  if (!msg || typeof msg !== "object") return null;

  if (msg.t === "webusbRefresh") {
    return loadConfigAndStart()
      .then(async () => {
        if (
          config.enabled &&
          (config.mode === "webusb" ||
            (config.mode === "auto" && activeTransport !== "websocket"))
        ) {
          await usbDriver.start();
        }
        updateBadge();
        broadcastState();
        return buildSnapshot();
      })
      .catch(() => buildSnapshot());
  }

  if (msg.t === "getStatus") {
    return loadConfigAndStart()
      .then(() => buildSnapshot())
      .catch(() => buildSnapshot());
  }

  return null;
}

extApi.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
  const result = handleRuntimeMessage(msg);
  if (!result) return false;
  if (isFirefoxRuntime) {
    return result;
  }
  result.then((res) => sendResponse(res));
  return true;
});

extApi.storage.onChanged.addListener((changes, areaName) => {
  if (areaName !== "local") return;
  let shouldRestart = false;
  let optionsChanged = false;

  if (changes.enabled && typeof changes.enabled.newValue === "boolean") {
    if (changes.enabled.newValue !== config.enabled) {
      config.enabled = changes.enabled.newValue;
      shouldRestart = true;
    }
  }
  if (changes.mode && changes.mode.newValue !== undefined) {
    const nextMode = sanitizeMode(changes.mode.newValue);
    if (nextMode !== config.mode) {
      config.mode = nextMode;
      shouldRestart = true;
    }
  }
  if (changes.port && changes.port.newValue !== undefined) {
    const nextPort = sanitizePort(changes.port.newValue);
    if (nextPort !== config.port) {
      config.port = nextPort;
      if (config.mode === "websocket" || config.mode === "auto") shouldRestart = true;
    }
  }
  if (changes.deadzone && changes.deadzone.newValue !== undefined) {
    const nextDz = sanitizeDeadzone(changes.deadzone.newValue);
    if (nextDz !== config.deadzone) {
      config.deadzone = nextDz;
      optionsChanged = true;
    }
  }
  if (changes.shareAsGuide && typeof changes.shareAsGuide.newValue === "boolean") {
    if (changes.shareAsGuide.newValue !== config.shareAsGuide) {
      config.shareAsGuide = changes.shareAsGuide.newValue;
      optionsChanged = true;
    }
  }

  if (optionsChanged) {
    usbDriver.updateOptions({
      deadzone: config.deadzone,
      shareAsGuide: config.shareAsGuide,
    });
  }

  if (shouldRestart) {
    syncTransport({ forceRestart: true }).catch(() => {});
  } else if (optionsChanged) {
    broadcastState();
  }
});

extApi.runtime.onInstalled.addListener(() => {
  extApi.storage.local
    .get(["enabled", "mode", "port", "deadzone", "shareAsGuide", "lang"])
    .then((stored) => {
      const defaults = {};
      if (typeof stored.enabled !== "boolean") defaults.enabled = true;
      if (stored.mode !== "auto" && stored.mode !== "webusb" && stored.mode !== "websocket") {
        defaults.mode = DEFAULT_MODE;
      }
      if (stored.port === undefined) defaults.port = DEFAULT_PORT;
      if (stored.deadzone === undefined) defaults.deadzone = DEFAULT_DEADZONE;
      if (typeof stored.shareAsGuide !== "boolean") {
        defaults.shareAsGuide = DEFAULT_SHARE_AS_GUIDE;
      }
      if (stored.lang !== "auto" && stored.lang !== "en" && stored.lang !== "es") {
        defaults.lang = "auto";
      }
      if (Object.keys(defaults).length > 0) {
        return extApi.storage.local.set(defaults);
      }
      return undefined;
    })
    .finally(() => {
      loadConfigAndStart();
    });
});

extApi.runtime.onStartup.addListener(() => {
  loadConfigAndStart();
});

loadConfigAndStart();
