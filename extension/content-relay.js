(() => {
  "use strict";

  const extApi = typeof browser !== "undefined" ? browser : chrome;

  if (window.__poweraMacAdapterRelayInstalled) return;
  window.__poweraMacAdapterRelayInstalled = true;

  const STATE_EVENT = "__powera_macadapter_state__";
  const RUMBLE_EVENT = "__powera_macadapter_rumble__";
  const REQUEST_STATE_EVENT = "__powera_macadapter_request_state__";

  let port = null;
  let reconnectTimer = null;
  let reconnectAttempt = 0;
  let lastStateJson = null;

  function emitStateToMain(jsonString) {
    lastStateJson = jsonString;
    window.dispatchEvent(new CustomEvent(STATE_EVENT, { detail: jsonString }));
  }

  function emitDisconnectedToMain() {
    const payload = JSON.stringify({
      t: "state",
      enabled: false,
      connected: false,
      axes: [0, 0, 0, 0],
      buttons: new Array(18).fill(0),
      ts: Date.now(),
    });
    emitStateToMain(payload);
  }

  function isContextValid() {
    try {
      return Boolean(extApi && extApi.runtime && extApi.runtime.id);
    } catch {
      return false;
    }
  }

  function scheduleReconnect() {
    if (reconnectTimer !== null) return;
    if (!isContextValid()) {
      emitDisconnectedToMain();
      return;
    }

    const delay = Math.min(500 * (reconnectAttempt + 1), 3000);
    reconnectAttempt += 1;

    reconnectTimer = setTimeout(() => {
      reconnectTimer = null;
      connect();
    }, delay);
  }

  function connect() {
    if (port || !isContextValid()) return;

    try {
      const nextPort = extApi.runtime.connect({ name: "powera-gamepad" });
      port = nextPort;
      reconnectAttempt = 0;

      nextPort.onMessage.addListener((msg) => {
        if (!msg || typeof msg !== "object") return;
        try {
          emitStateToMain(JSON.stringify(msg));
        } catch {
          // Ignore serialization errors
        }
      });

      nextPort.onDisconnect.addListener(() => {
        if (port === nextPort) {
          port = null;
        }
        if (!isContextValid()) {
          emitDisconnectedToMain();
          return;
        }
        if (reconnectAttempt >= 2) {
          emitDisconnectedToMain();
        }
        scheduleReconnect();
      });
    } catch {
      port = null;
      if (!isContextValid()) {
        emitDisconnectedToMain();
        return;
      }
      scheduleReconnect();
    }
  }

  window.addEventListener(RUMBLE_EVENT, (event) => {
    let payload = null;
    if (typeof event.detail === "string") {
      try {
        payload = JSON.parse(event.detail);
      } catch {
        return;
      }
    } else if (event.detail && typeof event.detail === "object") {
      payload = event.detail;
    }

    if (!payload) return;

    const msg = {
      t: "rumble",
      strong: Number(payload.strong) || 0,
      weak: Number(payload.weak) || 0,
      duration: Number(payload.duration) || 0,
    };

    if (!port) {
      connect();
    }
    if (port) {
      try {
        port.postMessage(msg);
      } catch {
        port = null;
        scheduleReconnect();
      }
    }
  });

  window.addEventListener(REQUEST_STATE_EVENT, () => {
    if (lastStateJson !== null) {
      window.dispatchEvent(new CustomEvent(STATE_EVENT, { detail: lastStateJson }));
      return;
    }
    if (port) {
      try {
        port.postMessage({ t: "getState" });
      } catch {
        port = null;
        scheduleReconnect();
      }
    } else {
      connect();
    }
  });

  connect();
})();
