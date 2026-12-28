(() => {
  "use strict";

  const SUPPORTED_VIDS = [0x20d6, 0x24c6, 0x0e6f, 0x045e];
  const GIP_CLASS = 0xff;
  const GIP_SUBCLASS = 0x47;
  const GIP_PROTOCOL = 0xd0;
  const GIP_POWER_ON = new Uint8Array([0x05, 0x20, 0x00, 0x01, 0x00]);
  const HEARTBEAT_INTERVAL_MS = 2000;
  const CHANGE_EPSILON = 0.0005;
  const AXIS_COUNT = 4;
  const BUTTON_COUNT = 18;

  function clamp(value, min, max) {
    const n = Number(value);
    if (!Number.isFinite(n)) return min;
    if (n < min) return min;
    if (n > max) return max;
    return n;
  }

  function cleanZero(v) {
    return Math.abs(v) < 0.00005 ? 0 : v;
  }

  function normalizeStick(raw, deadzone) {
    let v = raw < 0 ? raw / 32768 : raw / 32767;
    v = clamp(v, -1, 1);
    const dz = clamp(deadzone, 0, 0.4);
    if (dz > 0) {
      const av = Math.abs(v);
      if (av <= dz) return 0;
      const scaled = clamp((av - dz) / (1 - dz), 0, 1);
      v = v < 0 ? -scaled : scaled;
    }
    return cleanZero(v);
  }

  function formatHex16(value) {
    return `0x${Number(value || 0).toString(16).padStart(4, "0")}`;
  }

  function matchesSupportedDevice(device) {
    if (!device) return false;
    if (SUPPORTED_VIDS.includes(device.vendorId)) return true;
    const name = typeof device.productName === "string" ? device.productName : "";
    return /xbox|powera/i.test(name);
  }

  function findGipInterface(device) {
    const config = device.configuration;
    if (!config || !Array.isArray(config.interfaces)) {
      return null;
    }

    let best = null;
    let bestScore = -1;

    for (const iface of config.interfaces) {
      const alternates = Array.isArray(iface.alternates) ? iface.alternates : [];
      for (const alt of alternates) {
        const endpoints = Array.isArray(alt.endpoints) ? alt.endpoints : [];
        let inEp = null;
        let outEp = null;

        for (const ep of endpoints) {
          if (ep.type !== "interrupt") continue;
          if (ep.direction === "in" && !inEp) {
            inEp = ep;
          } else if (ep.direction === "out" && !outEp) {
            outEp = ep;
          }
        }

        if (!inEp || !outEp) continue;

        let score = -1;
        if (
          alt.interfaceClass === GIP_CLASS &&
          alt.interfaceSubclass === GIP_SUBCLASS &&
          alt.interfaceProtocol === GIP_PROTOCOL
        ) {
          score = 100;
        } else if (alt.interfaceClass === GIP_CLASS) {
          score = 50;
        }

        if (score > bestScore) {
          bestScore = score;
          best = {
            interfaceNumber: iface.interfaceNumber,
            alternateSetting: alt.alternateSetting || 0,
            inEndpointNumber: inEp.endpointNumber,
            inPacketSize: inEp.packetSize || 64,
            outEndpointNumber: outEp.endpointNumber,
          };
        }
      }
    }

    return best;
  }

  function isBusyError(err, stage) {
    const name = err && err.name ? String(err.name) : "";
    const message = err && err.message ? String(err.message) : String(err || "");
    return (
      stage === "open" ||
      stage === "selectConfiguration" ||
      stage === "claimInterface" ||
      /claim|open|busy|in use|access|configuration/i.test(`${name} ${message}`)
    );
  }

  function formatUsbError(err, stage) {
    const name = err && err.name ? String(err.name) : "Error";
    const message = err && err.message ? String(err.message) : String(err);
    let hint = "";
    if (isBusyError(err, stage)) {
      const i18n = globalThis.PowerAI18n;
      if (i18n && typeof i18n.t === "function") {
        hint = i18n.t(i18n.resolveLang("auto"), "usbBusyHint");
      } else {
        hint =
          ' (If PowerA MacAdapter / powera_bridge / powera_keys is using the controller, switch the extension to Auto or Bridge WebSocket mode, or close that app and retry.)';
      }
    }
    return `${name}: ${message}${hint}`;
  }

  function statesSignificantlyDifferent(a, b) {
    if (!a || !b) return true;
    if (a.connected !== b.connected) return true;
    if (!a.connected) return false;
    if (a.vid !== b.vid || a.pid !== b.pid || a.device !== b.device) return true;
    for (let i = 0; i < AXIS_COUNT; i += 1) {
      if (Math.abs((a.axes[i] || 0) - (b.axes[i] || 0)) >= CHANGE_EPSILON) {
        return true;
      }
    }
    for (let i = 0; i < BUTTON_COUNT; i += 1) {
      if (Math.abs((a.buttons[i] || 0) - (b.buttons[i] || 0)) >= CHANGE_EPSILON) {
        return true;
      }
    }
    return false;
  }

  function cloneState(state) {
    return {
      connected: Boolean(state.connected),
      device: state.device || "",
      vid: state.vid || "",
      pid: state.pid || "",
      axes: state.axes.slice(0, AXIS_COUNT),
      buttons: state.buttons.slice(0, BUTTON_COUNT),
      ts: state.ts || Date.now(),
    };
  }

  class WebUSBGipDriver {
    constructor(options = {}) {
      this.onState = typeof options.onState === "function" ? options.onState : () => {};
      this.onStatus = typeof options.onStatus === "function" ? options.onStatus : () => {};

      this.deadzone = clamp(options.deadzone !== undefined ? options.deadzone : 0.1, 0, 0.4);
      this.shareAsGuide = options.shareAsGuide !== undefined ? Boolean(options.shareAsGuide) : true;

      this.running = false;
      this.connecting = false;
      this.listenersAttached = false;
      this.device = null;
      this.endpoints = null;
      this.rumbleSeq = 0;
      this.heartbeatTimer = null;
      this.readLoopToken = 0;

      this.authorizedCount = 0;
      this.ready = false;
      this.lastError = "";

      this.guideRaw = false;
      this.shareRaw = false;
      this.lastRawInput = null;
      this.lastEmittedState = null;
      this.lastErrorIsBusy = false;
      this.currentState = this._emptyState();

      this._handleConnect = this._handleConnect.bind(this);
      this._handleDisconnect = this._handleDisconnect.bind(this);
    }

    static isSupported() {
      return typeof navigator !== "undefined" && Boolean(navigator.usb);
    }

    _emptyState() {
      return {
        connected: false,
        device: "",
        vid: "",
        pid: "",
        axes: new Array(AXIS_COUNT).fill(0),
        buttons: new Array(BUTTON_COUNT).fill(0),
        ts: Date.now(),
      };
    }

    _emitStatus() {
      this.onStatus({
        authorizedCount: this.authorizedCount,
        ready: this.ready,
        connected: Boolean(this.currentState.connected),
        lastError: this.lastError,
        lastErrorIsBusy: Boolean(this.lastErrorIsBusy),
      });
    }

    _emitState(nextState, force = false) {
      this.currentState = cloneState(nextState);
      if (force || statesSignificantlyDifferent(this.lastEmittedState, this.currentState)) {
        this.lastEmittedState = cloneState(this.currentState);
        this.onState(cloneState(this.currentState));
      }
    }

    _startHeartbeat() {
      this._stopHeartbeat();
      this.heartbeatTimer = setInterval(() => {
        if (!this.running || !this.currentState.connected) return;
        this.currentState.ts = Date.now();
        this.onState(cloneState(this.currentState));
      }, HEARTBEAT_INTERVAL_MS);
    }

    _stopHeartbeat() {
      if (this.heartbeatTimer !== null) {
        clearInterval(this.heartbeatTimer);
        this.heartbeatTimer = null;
      }
    }

    _attachListeners() {
      if (this.listenersAttached || !WebUSBGipDriver.isSupported()) return;
      navigator.usb.addEventListener("connect", this._handleConnect);
      navigator.usb.addEventListener("disconnect", this._handleDisconnect);
      this.listenersAttached = true;
    }

    _detachListeners() {
      if (!this.listenersAttached || !WebUSBGipDriver.isSupported()) return;
      navigator.usb.removeEventListener("connect", this._handleConnect);
      navigator.usb.removeEventListener("disconnect", this._handleDisconnect);
      this.listenersAttached = false;
    }

    _handleConnect(event) {
      if (!this.running) return;
      if (event && event.device && !matchesSupportedDevice(event.device)) return;
      this.refresh();
    }

    _handleDisconnect(event) {
      if (!event || !event.device) return;
      if (this.device && event.device === this.device) {
        this._teardownDevice(false).then(() => {
          this.refresh();
        });
      } else {
        this._updateAuthorizedCount().then(() => this._emitStatus());
      }
    }

    async _updateAuthorizedCount() {
      if (!WebUSBGipDriver.isSupported()) {
        this.authorizedCount = 0;
        return [];
      }
      try {
        const devices = await navigator.usb.getDevices();
        const matching = devices.filter(matchesSupportedDevice);
        this.authorizedCount = matching.length;
        return matching;
      } catch (err) {
        this.authorizedCount = 0;
        this.lastError = formatUsbError(err, "getDevices");
        this.lastErrorIsBusy = isBusyError(err, "getDevices");
        return [];
      }
    }

    async start() {
      if (!WebUSBGipDriver.isSupported()) {
        this.ready = false;
        this.authorizedCount = 0;
        this.lastError = globalThis.PowerAI18n
          ? globalThis.PowerAI18n.t(globalThis.PowerAI18n.resolveLang("auto"), "usbUnavailable")
          : "WebUSB is not available in this browser.";
        this.lastErrorIsBusy = false;
        this._emitStatus();
        return false;
      }

      this.running = true;
      this._attachListeners();
      return this.refresh();
    }

    async stop() {
      this.running = false;
      this._stopHeartbeat();
      this._detachListeners();
      this.readLoopToken += 1;
      await this._teardownDevice(true);
      this.ready = false;
      this.lastError = "";
      this.lastErrorIsBusy = false;
      this._emitState(this._emptyState(), true);
      this._emitStatus();
    }

    updateOptions(next = {}) {
      if (next.deadzone !== undefined) {
        this.deadzone = clamp(next.deadzone, 0, 0.4);
      }
      if (typeof next.shareAsGuide === "boolean") {
        this.shareAsGuide = next.shareAsGuide;
      }
      if (this.currentState.connected && this.lastRawInput) {
        const updated = this._decodeInputSnapshot(this.lastRawInput);
        this._emitState(updated, true);
      }
    }

    async refresh() {
      if (!this.running) return false;
      if (!WebUSBGipDriver.isSupported()) {
        this.ready = false;
        this.lastError = globalThis.PowerAI18n
          ? globalThis.PowerAI18n.t(globalThis.PowerAI18n.resolveLang("auto"), "usbUnavailable")
          : "WebUSB is not available in this browser.";
        this.lastErrorIsBusy = false;
        this._emitStatus();
        return false;
      }

      if (this.connecting) return Boolean(this.device);

      const matching = await this._updateAuthorizedCount();
      if (!this.running) return false;

      if (this.device && this.device.opened && this.endpoints) {
        this.ready = true;
        this._emitStatus();
        return true;
      }

      if (matching.length === 0) {
        this.ready = false;
        this.lastError = "";
        this.lastErrorIsBusy = false;
        this._emitState(this._emptyState(), false);
        this._emitStatus();
        return false;
      }

      return this._connectDevice(matching[0]);
    }

    async _connectDevice(device) {
      if (this.connecting || !this.running) return false;
      this.connecting = true;
      this.lastError = "";
      this.lastErrorIsBusy = false;

      let stage = "open";
      try {
        if (!device.opened) {
          await device.open();
        }

        stage = "selectConfiguration";
        if (!device.configuration || device.configuration.configurationValue !== 1) {
          await device.selectConfiguration(1);
        }

        stage = "findGipInterface";
        const endpoints = findGipInterface(device);
        if (!endpoints) {
          throw new Error("No se encontro interfaz GIP (0xff/0x47/0xd0) con endpoints interrupt IN/OUT.");
        }

        stage = "claimInterface";
        await device.claimInterface(endpoints.interfaceNumber);

        if (endpoints.alternateSetting !== 0) {
          stage = "selectAlternateInterface";
          await device.selectAlternateInterface(
            endpoints.interfaceNumber,
            endpoints.alternateSetting
          );
        }

        stage = "powerOn";
        await device.transferOut(endpoints.outEndpointNumber, GIP_POWER_ON);

        this.device = device;
        this.endpoints = endpoints;
        this.ready = true;
        this.lastError = "";
        this.lastErrorIsBusy = false;
        this.guideRaw = false;
        this.shareRaw = false;
        this.lastRawInput = null;
        this.lastEmittedState = null;

        const initial = {
          connected: true,
          device: device.productName || "PowerA Xbox Controller",
          vid: formatHex16(device.vendorId),
          pid: formatHex16(device.productId),
          axes: new Array(AXIS_COUNT).fill(0),
          buttons: new Array(BUTTON_COUNT).fill(0),
          ts: Date.now(),
        };

        this._emitState(initial, true);
        this._emitStatus();
        this._startHeartbeat();

        const token = ++this.readLoopToken;
        this._runReadLoop(token, device, endpoints);
        return true;
      } catch (err) {
        this.lastError = formatUsbError(err, stage);
        this.lastErrorIsBusy = isBusyError(err, stage);
        this.ready = false;
        try {
          if (device && device.opened) {
            await device.close();
          }
        } catch {
          // Ignore close error on failed open
        }
        this.device = null;
        this.endpoints = null;
        this._emitState(this._emptyState(), false);
        this._emitStatus();
        return false;
      } finally {
        this.connecting = false;
      }
    }

    async _teardownDevice(sendZeroRumble) {
      this._stopHeartbeat();
      this.readLoopToken += 1;

      const device = this.device;
      const endpoints = this.endpoints;
      this.device = null;
      this.endpoints = null;
      this.guideRaw = false;
      this.shareRaw = false;
      this.lastRawInput = null;

      if (device && endpoints) {
        if (sendZeroRumble) {
          try {
            const zeroPkt = new Uint8Array([
              0x09,
              0x00,
              this.rumbleSeq++ & 0xff,
              0x09,
              0x00,
              0x0f,
              0x00,
              0x00,
              0,
              0,
              0,
              0x00,
              0x00,
            ]);
            await device.transferOut(endpoints.outEndpointNumber, zeroPkt);
          } catch {
            // Ignore rumble reset failure during teardown
          }
        }

        try {
          await device.releaseInterface(endpoints.interfaceNumber);
        } catch {
          // Ignore release failure
        }

        try {
          if (device.opened) {
            await device.close();
          }
        } catch {
          // Ignore close failure
        }
      }

      if (this.currentState.connected) {
        this.lastEmittedState = null;
        this._emitState(this._emptyState(), true);
      }
    }

    async _runReadLoop(token, device, endpoints) {
      while (this.running && token === this.readLoopToken && this.device === device) {
        let res;
        try {
          res = await device.transferIn(endpoints.inEndpointNumber, endpoints.inPacketSize);
        } catch (err) {
          if (!this.running || token !== this.readLoopToken || this.device !== device) {
            break;
          }
          this.lastError = formatUsbError(err, "transferIn");
          this.ready = false;
          await this._teardownDevice(false);
          this._emitStatus();
          break;
        }

        if (!this.running || token !== this.readLoopToken || this.device !== device) {
          break;
        }

        if (!res) continue;

        if (res.status === "stall") {
          try {
            await device.clearHalt("in", endpoints.inEndpointNumber);
          } catch {
            // Ignore clearHalt error
          }
          continue;
        }

        if (res.status !== "ok" || !res.data || res.data.byteLength < 4) {
          continue;
        }

        this._handlePacket(res.data);
      }
    }

    _decodeInputSnapshot(raw) {
      const lx = normalizeStick(raw.lx, this.deadzone);
      const ly = cleanZero(-normalizeStick(raw.ly, this.deadzone));
      const rx = normalizeStick(raw.rx, this.deadzone);
      const ry = cleanZero(-normalizeStick(raw.ry, this.deadzone));

      const b1 = raw.b1;
      const b2 = raw.b2;
      const share = this.shareRaw ? 1 : 0;
      const guide = this.guideRaw || (this.shareAsGuide && this.shareRaw) ? 1 : 0;

      return {
        connected: true,
        device: this.currentState.device,
        vid: this.currentState.vid,
        pid: this.currentState.pid,
        axes: [lx, ly, rx, ry],
        buttons: [
          b1 & 0x10 ? 1 : 0, // 0: A
          b1 & 0x20 ? 1 : 0, // 1: B
          b1 & 0x40 ? 1 : 0, // 2: X
          b1 & 0x80 ? 1 : 0, // 3: Y
          b2 & 0x10 ? 1 : 0, // 4: LB
          b2 & 0x20 ? 1 : 0, // 5: RB
          cleanZero(clamp(raw.lt / 1023, 0, 1)), // 6: LT
          cleanZero(clamp(raw.rt / 1023, 0, 1)), // 7: RT
          b1 & 0x08 ? 1 : 0, // 8: View
          b1 & 0x04 ? 1 : 0, // 9: Menu
          b2 & 0x40 ? 1 : 0, // 10: LS
          b2 & 0x80 ? 1 : 0, // 11: RS
          b2 & 0x01 ? 1 : 0, // 12: D-Pad Up
          b2 & 0x02 ? 1 : 0, // 13: D-Pad Down
          b2 & 0x04 ? 1 : 0, // 14: D-Pad Left
          b2 & 0x08 ? 1 : 0, // 15: D-Pad Right
          guide, // 16: Guide
          share, // 17: Share
        ],
        ts: Date.now(),
      };
    }

    _handlePacket(data) {
      const cmd = data.getUint8(0);

      if (cmd === 0x20 && data.byteLength >= 18) {
        this.shareRaw = data.byteLength > 18 && (data.getUint8(18) & 0x01) !== 0;
        const raw = {
          b1: data.getUint8(4),
          b2: data.getUint8(5),
          lt: data.getUint16(6, true),
          rt: data.getUint16(8, true),
          lx: data.getInt16(10, true),
          ly: data.getInt16(12, true),
          rx: data.getInt16(14, true),
          ry: data.getInt16(16, true),
        };
        this.lastRawInput = raw;
        const next = this._decodeInputSnapshot(raw);
        this._emitState(next, false);
        return;
      }

      if (cmd === 0x07 && data.byteLength >= 5) {
        this.guideRaw = (data.getUint8(4) & 0x01) !== 0;
        const next = cloneState(this.currentState);
        next.buttons[16] = this.guideRaw || (this.shareAsGuide && this.shareRaw) ? 1 : 0;
        next.ts = Date.now();
        this._emitState(next, false);
      }
    }

    async sendRumble(payload = {}) {
      if (!this.device || !this.device.opened || !this.endpoints) {
        return false;
      }

      const left = Math.round(clamp(payload.strong, 0, 1) * 100);
      const right = Math.round(clamp(payload.weak, 0, 1) * 100);
      const durationMs = clamp(payload.duration, 0, 2550);
      const dur10ms = Math.round(durationMs / 10);

      const pkt = new Uint8Array([
        0x09,
        0x00,
        this.rumbleSeq++ & 0xff,
        0x09,
        0x00,
        0x0f,
        0x00,
        0x00,
        left,
        right,
        dur10ms,
        0x00,
        0x00,
      ]);

      try {
        await this.device.transferOut(this.endpoints.outEndpointNumber, pkt);
        return true;
      } catch (err) {
        this.lastError = formatUsbError(err, "rumble");
        this.lastErrorIsBusy = isBusyError(err, "rumble");
        this._emitStatus();
        return false;
      }
    }
  }

  globalThis.PowerAWebUSB = {
    SUPPORTED_VIDS,
    GIP_CLASS,
    GIP_SUBCLASS,
    GIP_PROTOCOL,
    GIP_POWER_ON,
    WebUSBGipDriver,
    matchesSupportedDevice,
    isBusyError,
    formatUsbError,
  };
})();
