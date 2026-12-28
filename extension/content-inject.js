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

  const hasWebkitGetGamepads =
    typeof Navigator !== "undefined" &&
    Navigator.prototype &&
    typeof Navigator.prototype.webkitGetGamepads === "function";

  const origAddEventListener =
    typeof EventTarget !== "undefined" &&
    EventTarget.prototype &&
    typeof EventTarget.prototype.addEventListener === "function"
      ? EventTarget.prototype.addEventListener
      : null;

  const origRemoveEventListener =
    typeof EventTarget !== "undefined" &&
    EventTarget.prototype &&
    typeof EventTarget.prototype.removeEventListener === "function"
      ? EventTarget.prototype.removeEventListener
      : null;

  let isConnected = false;
  let virtualIndex = 0;
  let currentAxes = [0, 0, 0, 0];
  let currentButtons = new Array(BUTTON_COUNT).fill(0);
  let lastTimestamp = performance.now();

  const connectedListeners = new Set();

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

  const vibrationActuator =
    typeof GamepadHapticActuator !== "undefined" && GamepadHapticActuator.prototype
      ? Object.create(GamepadHapticActuator.prototype)
      : {};

  Object.defineProperties(vibrationActuator, {
    type: { value: "dual-rumble", enumerable: true },
    effects: { value: Object.freeze(["dual-rumble"]), enumerable: true },
    playEffect: {
      enumerable: true,
      value: function playEffect(type, params = {}) {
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
    },
    reset: {
      enumerable: true,
      value: function reset() {
        dispatchRumble(0, 0, 0);
        return Promise.resolve("complete");
      },
    },
  });

  function buildButton(value, index) {
    const v = clamp(value, 0, 1);
    const pressed = TRIGGER_INDICES.has(index) ? v > 0.05 : v > 0.5;
    const touched = v > 0.01;
    const btn =
      typeof GamepadButton !== "undefined" && GamepadButton.prototype
        ? Object.create(GamepadButton.prototype)
        : {};
    Object.defineProperties(btn, {
      pressed: { value: pressed, enumerable: true },
      touched: { value: touched, enumerable: true },
      value: { value: v, enumerable: true },
    });
    return Object.freeze(btn);
  }

  function buildVirtualGamepad(index, connected) {
    const axes = connected
      ? [currentAxes[0], currentAxes[1], currentAxes[2], currentAxes[3]]
      : [0, 0, 0, 0];

    const buttons = new Array(BUTTON_COUNT);
    for (let i = 0; i < BUTTON_COUNT; i += 1) {
      buttons[i] = buildButton(connected ? currentButtons[i] : 0, i);
    }

    const pad =
      typeof Gamepad !== "undefined" && Gamepad.prototype
        ? Object.create(Gamepad.prototype)
        : {};
    Object.defineProperties(pad, {
      id: { value: VIRTUAL_ID, enumerable: true },
      index: { value: index, enumerable: true },
      connected: { value: Boolean(connected), enumerable: true },
      timestamp: { value: lastTimestamp, enumerable: true },
      mapping: { value: "standard", enumerable: true },
      axes: { value: Object.freeze(axes), enumerable: true },
      buttons: { value: Object.freeze(buttons), enumerable: true },
      vibrationActuator: { value: vibrationActuator, enumerable: true },
      hapticActuators: { value: Object.freeze([]), enumerable: true },
    });
    return pad;
  }

  function createGamepadEvent(type, pad, withWindowTarget) {
    const ev = new Event(type);
    Object.defineProperty(ev, "gamepad", {
      value: pad,
      enumerable: true,
    });
    if (withWindowTarget) {
      Object.defineProperties(ev, {
        target: { value: window, enumerable: true, configurable: true },
        currentTarget: { value: window, enumerable: true, configurable: true },
        srcElement: { value: window, enumerable: true, configurable: true },
      });
    }
    try {
      if (typeof GamepadEvent !== "undefined" && GamepadEvent.prototype) {
        Object.setPrototypeOf(ev, GamepadEvent.prototype);
      }
    } catch {
      // Ignore prototype assignment errors in restricted environments
    }
    return ev;
  }

  function dispatchGamepadEvent(type, pad) {
    try {
      const ev = createGamepadEvent(type, pad, false);
      window.dispatchEvent(ev);
    } catch {
      const fallback = new Event(type);
      Object.defineProperty(fallback, "gamepad", {
        value: pad,
        enumerable: true,
      });
      window.dispatchEvent(fallback);
    }
  }

  function normalizeListenerOptions(options) {
    if (typeof options === "boolean") {
      return { capture: options, once: false, signal: null };
    }
    if (options && typeof options === "object") {
      return {
        capture: Boolean(options.capture),
        once: Boolean(options.once),
        signal: options.signal || null,
      };
    }
    return { capture: false, once: false, signal: null };
  }

  function findListenerEntry(listener, capture) {
    for (const entry of connectedListeners) {
      if (entry.listener === listener && entry.capture === capture) {
        return entry;
      }
    }
    return null;
  }

  function isValidListener(listener) {
    return (
      typeof listener === "function" ||
      (listener !== null &&
        typeof listener === "object" &&
        typeof listener.handleEvent === "function")
    );
  }

  function invokeListener(listener, ev) {
    try {
      if (typeof listener === "function") {
        listener.call(window, ev);
      } else if (listener && typeof listener.handleEvent === "function") {
        listener.handleEvent(ev);
      }
    } catch {
      // Isolate page listener errors
    }
  }

  if (origAddEventListener && origRemoveEventListener) {
    Object.defineProperty(EventTarget.prototype, "addEventListener", {
      configurable: true,
      writable: true,
      value: function addEventListener(type, listener, options) {
        origAddEventListener.call(this, type, listener, options);

        if (this !== window || type !== "gamepadconnected" || !isValidListener(listener)) {
          return;
        }

        const { capture, once, signal } = normalizeListenerOptions(options);
        if (signal && signal.aborted) {
          return;
        }

        if (findListenerEntry(listener, capture)) {
          return;
        }

        const entry = { listener, capture, once, signal, removed: false };
        connectedListeners.add(entry);

        if (isConnected) {
          setTimeout(() => {
            if (!isConnected || entry.removed || (entry.signal && entry.signal.aborted)) {
              return;
            }
            if (entry.once) {
              entry.removed = true;
              connectedListeners.delete(entry);
              origRemoveEventListener.call(window, "gamepadconnected", listener, capture);
            }
            const ev = createGamepadEvent(
              "gamepadconnected",
              buildVirtualGamepad(virtualIndex, true),
              true
            );
            invokeListener(listener, ev);
          }, 0);
        }
      },
    });

    Object.defineProperty(EventTarget.prototype, "removeEventListener", {
      configurable: true,
      writable: true,
      value: function removeEventListener(type, listener, options) {
        origRemoveEventListener.call(this, type, listener, options);

        if (this !== window || type !== "gamepadconnected") {
          return;
        }

        const { capture } = normalizeListenerOptions(options);
        const entry = findListenerEntry(listener, capture);
        if (entry) {
          entry.removed = true;
          connectedListeners.delete(entry);
        }
      },
    });
  }

  try {
    const winDesc = Object.getOwnPropertyDescriptor(window, "ongamepadconnected");
    const protoDesc =
      !winDesc && typeof Window !== "undefined" && Window.prototype
        ? Object.getOwnPropertyDescriptor(Window.prototype, "ongamepadconnected")
        : null;
    const origDesc = winDesc || protoDesc;

    if (!origDesc || origDesc.configurable) {
      let localHandler = null;
      const getCurrent = () =>
        origDesc && typeof origDesc.get === "function" ? origDesc.get.call(window) : localHandler;
      const setCurrent = (fn) => {
        if (origDesc && typeof origDesc.set === "function") {
          origDesc.set.call(window, fn);
        } else {
          localHandler = typeof fn === "function" ? fn : null;
        }
      };

      Object.defineProperty(window, "ongamepadconnected", {
        configurable: true,
        enumerable: origDesc ? Boolean(origDesc.enumerable) : true,
        get() {
          return getCurrent();
        },
        set(fn) {
          setCurrent(fn);
          if (typeof fn === "function" && isConnected) {
            setTimeout(() => {
              if (isConnected && getCurrent() === fn) {
                const ev = createGamepadEvent(
                  "gamepadconnected",
                  buildVirtualGamepad(virtualIndex, true),
                  true
                );
                invokeListener(fn, ev);
              }
            }, 0);
          }
        },
      });
    }
  } catch {
    // Ignore if ongamepadconnected is non-configurable in this browser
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

  function wrappedGetGamepads() {
    const pads = readNativeGamepads(this);
    if (!isConnected) {
      return pads;
    }
    const slot = findSlotIndex(pads, virtualIndex);
    virtualIndex = slot;
    pads[slot] = buildVirtualGamepad(slot, true);
    return pads;
  }

  if (origGetGamepads) {
    Object.defineProperty(Navigator.prototype, "getGamepads", {
      configurable: true,
      writable: true,
      value: wrappedGetGamepads,
    });
  }

  if (hasWebkitGetGamepads) {
    Object.defineProperty(Navigator.prototype, "webkitGetGamepads", {
      configurable: true,
      writable: true,
      value: wrappedGetGamepads,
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
