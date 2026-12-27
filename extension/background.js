"use strict";

const DEFAULT_PORT = 19876;
const RECONNECT_DELAY_MS = 1500;
const AXIS_COUNT = 4;
const BUTTON_COUNT = 18;

const config = {
  enabled: true,
  port: DEFAULT_PORT,
};

let ws = null;
let reconnectTimer = null;
let bridgeConnected = false;
let initialized = false;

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

function buildSnapshot() {
  const active = Boolean(config.enabled && bridgeConnected && lastControllerState.connected);
  return {
    t: "state",
    enabled: config.enabled,
    bridgeConnected,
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

  if (config.enabled && bridgeConnected) {
    if (lastControllerState.connected) {
      text = "ON";
      color = "#16a34a";
    } else {
      text = "WAIT";
      color = "#d97706";
    }
  }

  chrome.action.setBadgeText({ text }).catch(() => {});
  chrome.action.setBadgeBackgroundColor({ color }).catch(() => {});
  if (typeof chrome.action.setBadgeTextColor === "function") {
    chrome.action.setBadgeTextColor({ color: "#ffffff" }).catch(() => {});
  }
}

function clearReconnectTimer() {
  if (reconnectTimer !== null) {
    clearTimeout(reconnectTimer);
    reconnectTimer = null;
  }
}

function scheduleReconnect() {
  clearReconnectTimer();
  if (!config.enabled) return;
  reconnectTimer = setTimeout(() => {
    reconnectTimer = null;
    connectWebSocket();
  }, RECONNECT_DELAY_MS);
}

function disconnectWebSocket() {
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
  const changed = bridgeConnected || lastControllerState.connected;
  bridgeConnected = false;
  lastControllerState = createEmptyState();
  updateBadge();
  if (changed) {
    broadcastState();
  }
}

function sendRumbleToBridge(payload) {
  if (!config.enabled || !ws || ws.readyState !== WebSocket.OPEN) {
    return false;
  }
  const msg = {
    t: "rumble",
    strong: clamp(payload.strong, 0, 1),
    weak: clamp(payload.weak, 0, 1),
    duration: Math.round(clamp(payload.duration, 0, 10000)),
  };
  try {
    ws.send(JSON.stringify(msg));
    return true;
  } catch {
    return false;
  }
}

function connectWebSocket() {
  if (!config.enabled) return;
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
    if (socket !== ws) return;
    bridgeConnected = true;
    updateBadge();
    broadcastState();
  });

  socket.addEventListener("message", (event) => {
    if (socket !== ws) return;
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

async function applyConfig(nextConfig) {
  const nextEnabled = typeof nextConfig.enabled === "boolean" ? nextConfig.enabled : config.enabled;
  const nextPort = nextConfig.port !== undefined ? sanitizePort(nextConfig.port) : config.port;

  const portChanged = nextPort !== config.port;
  const enabledChanged = nextEnabled !== config.enabled;

  config.enabled = nextEnabled;
  config.port = nextPort;

  await chrome.storage.local.set({
    enabled: config.enabled,
    port: config.port,
  });

  if (!config.enabled) {
    disconnectWebSocket();
    broadcastState();
    return;
  }

  if (portChanged || enabledChanged || !ws || ws.readyState === WebSocket.CLOSED) {
    disconnectWebSocket();
    connectWebSocket();
  }
  updateBadge();
  broadcastState();
}

async function loadConfigAndStart() {
  if (initialized) {
    if (config.enabled && (!ws || ws.readyState === WebSocket.CLOSED)) {
      connectWebSocket();
    }
    return;
  }
  initialized = true;

  try {
    const stored = await chrome.storage.local.get({
      enabled: true,
      port: DEFAULT_PORT,
    });
    config.enabled = Boolean(stored.enabled);
    config.port = sanitizePort(stored.port);
  } catch {
    config.enabled = true;
    config.port = DEFAULT_PORT;
  }

  updateBadge();
  if (config.enabled) {
    connectWebSocket();
  }
}

chrome.runtime.onConnect.addListener((port) => {
  if (port.name === "powera-gamepad") {
    tabPorts.add(port);
    loadConfigAndStart().then(() => {
      safePost(port, tabPorts, buildSnapshot());
    });

    port.onMessage.addListener((msg) => {
      if (!msg || typeof msg !== "object") return;
      if (msg.t === "rumble") {
        sendRumbleToBridge(msg);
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
        const sent = sendRumbleToBridge(msg);
        safePost(port, popupPorts, { t: "rumbleResult", ok: sent });
      } else if (msg.t === "setConfig") {
        applyConfig(msg).catch(() => {});
      } else if (msg.t === "getState") {
        safePost(port, popupPorts, buildSnapshot());
      } else if (msg.t === "reconnect") {
        if (config.enabled) {
          disconnectWebSocket();
          connectWebSocket();
        }
      }
    });

    port.onDisconnect.addListener(() => {
      popupPorts.delete(port);
    });
  }
});

chrome.storage.onChanged.addListener((changes, areaName) => {
  if (areaName !== "local") return;
  let shouldReconnect = false;

  if (changes.enabled && typeof changes.enabled.newValue === "boolean") {
    if (changes.enabled.newValue !== config.enabled) {
      config.enabled = changes.enabled.newValue;
      shouldReconnect = true;
    }
  }
  if (changes.port && changes.port.newValue !== undefined) {
    const nextPort = sanitizePort(changes.port.newValue);
    if (nextPort !== config.port) {
      config.port = nextPort;
      shouldReconnect = true;
    }
  }

  if (shouldReconnect) {
    if (!config.enabled) {
      disconnectWebSocket();
      broadcastState();
    } else {
      disconnectWebSocket();
      connectWebSocket();
      broadcastState();
    }
  }
});

chrome.runtime.onInstalled.addListener(() => {
  chrome.storage.local.get(["enabled", "port"]).then((stored) => {
    const defaults = {};
    if (typeof stored.enabled !== "boolean") defaults.enabled = true;
    if (stored.port === undefined) defaults.port = DEFAULT_PORT;
    if (Object.keys(defaults).length > 0) {
      return chrome.storage.local.set(defaults);
    }
    return undefined;
  }).finally(() => {
    loadConfigAndStart();
  });
});

chrome.runtime.onStartup.addListener(() => {
  loadConfigAndStart();
});

loadConfigAndStart();
