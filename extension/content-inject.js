(() => {
  "use strict";

  if (window.__poweraMacAdapterInstalled) return;
  window.__poweraMacAdapterInstalled = true;

  const STATE_EVENT = "__powera_macadapter_state__";
  const RUMBLE_EVENT = "__powera_macadapter_rumble__";
  const REQUEST_STATE_EVENT = "__powera_macadapter_request_state__";

  const VIRTUAL_ID = "Xbox Wireless Controller (STANDARD GAMEPAD Vendor: 045e Product: 0b12)";
  const AXIS_COUNT = 4;
  const BUTTON_COUNT = 18;
  const TRIGGER_INDICES = new Set([6, 7]);

  const origGetGamepads =
    typeof Navigator !== "undefined" &&
    Navigator.prototype &&
    typeof Navigator.prototype.getGamepads === "function"
      ? Navigator.prototype.getGamepads
      : null;

  let isConnected = false;
  let virtualIndex = 0;
  let currentAxes = [0, 0, 0, 0];
  let currentButtons = new Array(BUTTON_COUNT).fill(0);
  let lastTimestamp = performance.now();

  function clamp(value, min, max) {
    const n = Number(value);
    if (!Number.isFinite(n)) return min;
    if (n < min) return min;
    if (n > max) return max;
    return n;
  }

  function dispatchRumble(strong, weak, duration) {
    const detail = JSON.stringify({
      t: "rumble",
      strong: clamp(strong, 0, 1),
      weak: clamp(weak, 0, 1),
      duration: Math.round(clamp(duration, 0, 10000)),
    });
    window.dispatchEvent(new CustomEvent(RUMBLE_EVENT, { detail }));
  }

  const vibrationActuator = {
    type: "dual-rumble",
    effects: ["dual-rumble"],
    playEffect(type, params = {}) {
      if (type !== "dual-rumble") {
        return Promise.resolve("invalid-params");
      }
      const startDelay = Math.max(0, Number(params.startDelay) || 0);
      const duration = Math.max(0, Number(params.duration) || 0);
      const strong = clamp(params.strongMagnitude ?? 0, 0, 1);
      const weak = clamp(params.weakMagnitude ?? 0, 0, 1);

      const trigger = () => {
        dispatchRumble(strong, weak, duration);
      };

      if (startDelay > 0) {
        setTimeout(trigger, startDelay);
      } else {
        trigger();
      }
      return Promise.resolve("complete");
    },
    reset() {
      dispatchRumble(0, 0, 0);
      return Promise.resolve("complete");
    },
  };

  function buildButton(value, index) {
    const v = clamp(value, 0, 1);
    const pressed = TRIGGER_INDICES.has(index) ? v > 0.05 : v > 0.5;
    const touched = v > 0.01;
    return Object.freeze({
      pressed,
      touched,
      value: v,
    });
  }

  function buildVirtualGamepad(index, connected) {
    const axes = connected
      ? [currentAxes[0], currentAxes[1], currentAxes[2], currentAxes[3]]
      : [0, 0, 0, 0];

    const buttons = new Array(BUTTON_COUNT);
    for (let i = 0; i < BUTTON_COUNT; i += 1) {
      buttons[i] = buildButton(connected ? currentButtons[i] : 0, i);
    }

    return {
      id: VIRTUAL_ID,
      index,
      connected: Boolean(connected),
      timestamp: lastTimestamp,
      mapping: "standard",
      axes: Object.freeze(axes),
      buttons: Object.freeze(buttons),
      vibrationActuator,
      hapticActuators: Object.freeze([]),
    };
  }

  function readNativeGamepads(nav) {
    if (!origGetGamepads) {
      return [null, null, null, null];
    }
    try {
      const raw = origGetGamepads.call(nav);
      const list = raw ? Array.from(raw) : [];
      while (list.length < 4) {
        list.push(null);
      }
      return list;
    } catch {
      return [null, null, null, null];
    }
  }

  function findSlotIndex(nativePads, preferredIndex) {
    if (
      Number.isInteger(preferredIndex) &&
      preferredIndex >= 0 &&
      preferredIndex < nativePads.length &&
      !nativePads[preferredIndex]
    ) {
      return preferredIndex;
    }
    for (let i = 0; i < nativePads.length; i += 1) {
      if (!nativePads[i]) return i;
    }
    return nativePads.length;
  }

  function dispatchGamepadEvent(type, pad) {
    const ev = new Event(type);
    Object.defineProperty(ev, "gamepad", {
      value: pad,
      enumerable: true,
    });
    window.dispatchEvent(ev);
  }

  if (origGetGamepads) {
    Object.defineProperty(Navigator.prototype, "getGamepads", {
      configurable: true,
      writable: true,
      value: function getGamepads() {
        const pads = readNativeGamepads(this);
        if (!isConnected) {
          return pads;
        }
        const slot = findSlotIndex(pads, virtualIndex);
        virtualIndex = slot;
        pads[slot] = buildVirtualGamepad(slot, true);
        return pads;
      },
    });
  }

  window.addEventListener(STATE_EVENT, (event) => {
    let data = null;
    if (typeof event.detail === "string") {
      try {
        data = JSON.parse(event.detail);
      } catch {
        return;
      }
    } else if (event.detail && typeof event.detail === "object") {
      data = event.detail;
    }

    if (!data || data.t !== "state") return;

    const nextConnected = Boolean(data.connected && data.enabled !== false);
    lastTimestamp = performance.now();

    if (nextConnected) {
      const nextAxes = [0, 0, 0, 0];
      if (Array.isArray(data.axes)) {
        for (let i = 0; i < AXIS_COUNT && i < data.axes.length; i += 1) {
          nextAxes[i] = clamp(data.axes[i], -1, 1);
        }
      }
      const nextButtons = new Array(BUTTON_COUNT).fill(0);
      if (Array.isArray(data.buttons)) {
        for (let i = 0; i < BUTTON_COUNT && i < data.buttons.length; i += 1) {
          nextButtons[i] = clamp(data.buttons[i], 0, 1);
        }
      }
      currentAxes = nextAxes;
      currentButtons = nextButtons;

      if (!isConnected) {
        const nativePads = readNativeGamepads(navigator);
        virtualIndex = findSlotIndex(nativePads, 0);
        isConnected = true;
        dispatchGamepadEvent("gamepadconnected", buildVirtualGamepad(virtualIndex, true));
      }
    } else {
      currentAxes = [0, 0, 0, 0];
      currentButtons = new Array(BUTTON_COUNT).fill(0);

      if (isConnected) {
        const disconnectedPad = buildVirtualGamepad(virtualIndex, false);
        isConnected = false;
        dispatchGamepadEvent("gamepaddisconnected", disconnectedPad);
      }
    }
  });

  window.dispatchEvent(new Event(REQUEST_STATE_EVENT));
})();
