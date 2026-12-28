(() => {
  "use strict";

  const extApi = typeof browser !== "undefined" ? browser : typeof chrome !== "undefined" ? chrome : null;

  const MESSAGES = {
    en: {
      // Popup subtitles
      subtitleAutoWs: "Auto → Bridge WebSocket",
      subtitleAutoUsb: "Auto → Direct WebUSB",
      subtitleAutoFirefox: "Auto → Bridge WebSocket (Firefox)",
      subtitleWebUsb: "Direct WebUSB (no server)",
      subtitleWebSocket: "Local WebSocket Bridge",

      // Status section
      statusHeading: "Connection status",
      transportLabelPrefix: "Transport (",
      bridgeLabelPrefix: "Bridge (",
      controllerLabel: "PowerA Controller",
      statusPaused: "Paused",
      statusDisabled: "Disabled",
      statusUnsupported: "Not supported",
      statusUseChromium: "Use Bridge / Edge / Chrome",
      statusReady: "Ready",
      statusConnected: "Connected",
      statusError: "Error",
      statusRetry: "Retry",
      statusUnauthorized: "Not authorized",
      statusPending: "Pending",
      statusUnplugged: "Not connected",
      statusDisconnected: "Disconnected",
      statusNoBridge: "No bridge",
      statusWaitingController: "Waiting for controller",
      statusUndetected: "Not detected",

      // Controls section
      controlsHeading: "Settings",
      adapterEnabledTitle: "Adapter enabled",
      adapterEnabledDesc: "Inject standard Xbox controller into tabs",
      modeLegend: "Connection mode",
      modeAuto: "Auto",
      modeWebUsb: "WebUSB",
      modeBridge: "Bridge",
      autoHintChromium: "Auto uses the Menu Bar App / Bridge WebSocket when running, and falls back to direct WebUSB otherwise.",
      autoHintFirefox: "Firefox does not support WebUSB. Auto connects directly to the Menu Bar App / Bridge WebSocket.",
      authorizeBtn: "Authorize USB controller",
      reconnectBtn: "Reconnect",
      deadzoneLabel: "Deadzone (sticks)",
      shareGuideTitle: "Share as Guide button",
      shareGuideDesc: "Also maps Share to the center Xbox button",
      webusbHintPrefix: "No local server needed. If you run ",
      webusbHintMid: " or the Menu Bar App, switch to ",
      webusbHintOr: "Auto",
      webusbHintEnd: " or Bridge mode.",
      portLabel: "WebSocket port",
      portHint: "Local port of PowerA MacAdapter / powera_bridge (1024–65535, default 19876).",
      saveBtn: "Save",
      portError: "Enter a valid port between 1024 and 65535.",

      // Monitor section
      monitorHeading: "Live monitor",
      leftStick: "Left stick (LS)",
      rightStick: "Right stick (RS)",
      triggerLT: "LT Trigger",
      triggerRT: "RT Trigger",
      activeButtons: "Active buttons",
      none: "None",

      // Footer
      rumbleBtn: "Test rumble",
      rumbleSent: "Rumble pulse sent.",
      rumbleFailed: "Could not send rumble to controller.",
      feedbackEnabled: "Adapter enabled.",
      feedbackDisabled: "Adapter disabled.",
      feedbackModeAuto: "Auto mode enabled.",
      feedbackModeWebUsb: "Direct WebUSB mode enabled.",
      feedbackModeBridge: "Bridge WebSocket mode enabled.",
      feedbackReconnecting: "Reconnecting...",
      feedbackShareOn: "Share mapped to Guide.",
      feedbackShareOff: "Share kept independent.",
      feedbackPortSaved: "Port saved: {port}.",
      langToggleTitle: "Switch language (EN / ES)",
      langToggleAria: "Switch interface language between English and Spanish",

      // USB errors
      usbBusyHint: " (If PowerA MacAdapter / powera_bridge / powera_keys is using the controller, switch the extension to Auto or Bridge WebSocket mode, or close that app and retry.)",
      usbUnavailable: "WebUSB is not available in this browser.",

      // Pair page
      pairPageTitle: "Authorize USB controller — PowerA MacAdapter",
      pairHeading: "Authorize PowerA USB controller",
      pairSubtitle: "Direct WebUSB mode in Microsoft Edge / Chrome — no local server",
      pairDevicesTitle: "Currently authorized devices",
      pairSearching: "Checking authorized devices...",
      pairSelectBtn: "Select PowerA USB controller",
      pairRetryBtn: "Retry connection",
      pairForgetBtn: "Forget authorized",
      pairHintPrefix: "You only need to authorize the controller once. If ",
      pairHintEnd: " or the Menu Bar App is running, use Auto or Bridge WebSocket mode instead.",
      pairUnsupportedItem: "This browser does not support WebUSB (navigator.usb).",
      pairUnsupportedErr: "WebUSB is not available. Use Firefox/Safari with the Menu Bar App (Bridge WebSocket), or use Edge/Chrome for direct WebUSB.",
      pairEmpty: "No controller has been authorized yet.",
      pairFallbackName: "Xbox / PowerA Controller",
      pairConnecting: "Connecting controller in the background...",
      pairNoSw: "No response from the extension background script. Reload the extension and try again.",
      pairAutoBridgeActive: "Menu Bar App / Bridge WebSocket is already active and handling the controller. You can close this tab.",
      pairWsModeWarn: "Controller authorized, but the extension is in Bridge WebSocket mode. Switch to Auto or WebUSB in the popup.",
      pairConnected: "Connected: {label}{ids}. You can close this tab and play in Edge/Chrome without a server.",
      pairErrorPrefix: "WebUSB error: {error}",
      pairNotResponding: "Controller is authorized, but not responding yet. Make sure it is plugged in via USB and no other app is holding it.",
      pairNotSelected: "No authorized controller selected yet.",
      pairCancelled: "Selection cancelled or no compatible controller found.",
      pairAuthFailed: "Could not authorize device ({name}: {message}).",
      pairRevoked: "Revoked {count} authorized device(s).",
      pairRevokeNone: "No device could be revoked.",
    },
    es: {
      // Popup subtitles
      subtitleAutoWs: "Auto → Bridge WebSocket",
      subtitleAutoUsb: "Auto → WebUSB directo",
      subtitleAutoFirefox: "Auto → Bridge WebSocket (Firefox)",
      subtitleWebUsb: "WebUSB directo sin servidor",
      subtitleWebSocket: "Puente WebSocket local",

      // Status section
      statusHeading: "Estado de conexión",
      transportLabelPrefix: "Transporte (",
      bridgeLabelPrefix: "Bridge (",
      controllerLabel: "Control PowerA",
      statusPaused: "Pausado",
      statusDisabled: "Desactivado",
      statusUnsupported: "No soportado",
      statusUseChromium: "Usa Bridge / Edge / Chrome",
      statusReady: "Listo",
      statusConnected: "Conectado",
      statusError: "Error",
      statusRetry: "Reintentar",
      statusUnauthorized: "Sin autorizar",
      statusPending: "Pendiente",
      statusUnplugged: "Sin conectar",
      statusDisconnected: "Desconectado",
      statusNoBridge: "Sin bridge",
      statusWaitingController: "Esperando control",
      statusUndetected: "Sin detectar",

      // Controls section
      controlsHeading: "Configuración",
      adapterEnabledTitle: "Adaptador activo",
      adapterEnabledDesc: "Inyectar mando Xbox estándar en las pestañas",
      modeLegend: "Modo de conexión",
      modeAuto: "Auto",
      modeWebUsb: "WebUSB",
      modeBridge: "Bridge",
      autoHintChromium: "Auto usa la App de barra de menú / Bridge WebSocket si está activa, y cae a WebUSB directo si no.",
      autoHintFirefox: "Firefox no soporta WebUSB. Auto se conecta directo a la App de barra de menú / Bridge WebSocket.",
      authorizeBtn: "Autorizar control USB",
      reconnectBtn: "Reconectar",
      deadzoneLabel: "Zona muerta (sticks)",
      shareGuideTitle: "Share como botón Guide",
      shareGuideDesc: "Mapea Share también al botón Xbox central",
      webusbHintPrefix: "Sin servidor local. Si usas ",
      webusbHintMid: " o la App de barra de menú, cambia a ",
      webusbHintOr: "Auto",
      webusbHintEnd: " o modo Bridge.",
      portLabel: "Puerto WebSocket",
      portHint: "Puerto local de PowerA MacAdapter / powera_bridge (1024–65535, por defecto 19876).",
      saveBtn: "Guardar",
      portError: "Ingresa un puerto válido entre 1024 y 65535.",

      // Monitor section
      monitorHeading: "Monitor en vivo",
      leftStick: "Stick izq. (LS)",
      rightStick: "Stick der. (RS)",
      triggerLT: "Gatillo LT",
      triggerRT: "Gatillo RT",
      activeButtons: "Botones activos",
      none: "Ninguno",

      // Footer
      rumbleBtn: "Probar vibración",
      rumbleSent: "Pulso de vibración enviado.",
      rumbleFailed: "No se pudo enviar vibración al control.",
      feedbackEnabled: "Adaptador activado.",
      feedbackDisabled: "Adaptador desactivado.",
      feedbackModeAuto: "Modo Auto activado.",
      feedbackModeWebUsb: "Modo WebUSB directo activado.",
      feedbackModeBridge: "Modo Bridge WebSocket activado.",
      feedbackReconnecting: "Reconectando...",
      feedbackShareOn: "Share mapeado a Guide.",
      feedbackShareOff: "Share independiente.",
      feedbackPortSaved: "Puerto guardado: {port}.",
      langToggleTitle: "Cambiar idioma (EN / ES)",
      langToggleAria: "Cambiar el idioma de la interfaz entre inglés y español",

      // USB errors
      usbBusyHint: " (Si PowerA MacAdapter / powera_bridge / powera_keys está usando el control, cambia la extensión a modo Auto o Bridge WebSocket, o cierra esa app y reintenta.)",
      usbUnavailable: "WebUSB no está disponible en este navegador.",

      // Pair page
      pairPageTitle: "Autorizar control USB — PowerA MacAdapter",
      pairHeading: "Autorizar control PowerA por USB",
      pairSubtitle: "Modo WebUSB directo en Microsoft Edge / Chrome — sin servidor local",
      pairDevicesTitle: "Dispositivos autorizados actualmente",
      pairSearching: "Buscando dispositivos autorizados...",
      pairSelectBtn: "Seleccionar control PowerA por USB",
      pairRetryBtn: "Reintentar conexión",
      pairForgetBtn: "Olvidar autorizados",
      pairHintPrefix: "Solo necesitas autorizar el control una vez. Si ",
      pairHintEnd: " o la App de barra de menú están abiertos, usa el modo Auto o Bridge WebSocket.",
      pairUnsupportedItem: "Este navegador no soporta WebUSB (navigator.usb).",
      pairUnsupportedErr: "WebUSB no está disponible. Usa Firefox con la App de barra de menú (Bridge WebSocket), o Edge/Chrome para WebUSB directo.",
      pairEmpty: "Todavía no hay ningún control autorizado.",
      pairFallbackName: "Control Xbox / PowerA",
      pairConnecting: "Conectando el control en segundo plano...",
      pairNoSw: "No se obtuvo respuesta del service worker de la extensión. Recarga la extensión e inténtalo de nuevo.",
      pairAutoBridgeActive: "La App de barra de menú / Bridge WebSocket ya está activa y gestionando el control. Puedes cerrar esta pestaña.",
      pairWsModeWarn: "El control quedó autorizado, pero la extensión está en modo Bridge WebSocket. Cambia a Auto o WebUSB en el popup.",
      pairConnected: "Conectado: {label}{ids}. Ya puedes cerrar esta pestaña y usar Edge/Chrome sin servidor.",
      pairErrorPrefix: "Error WebUSB: {error}",
      pairNotResponding: "El control está autorizado, pero no responde todavía. Verifica que esté conectado por USB y que ninguna otra app lo retenga.",
      pairNotSelected: "No hay ningún control autorizado seleccionado todavía.",
      pairCancelled: "Selección cancelada o no se encontró ningún control compatible conectado.",
      pairAuthFailed: "No se pudo autorizar el dispositivo ({name}: {message}).",
      pairRevoked: "Se revocaron {count} dispositivo(s) autorizado(s).",
      pairRevokeNone: "No se pudo revocar ningún dispositivo.",
    },
  };

  function detectLocale() {
    let raw = "";
    try {
      if (extApi && extApi.i18n && typeof extApi.i18n.getUILanguage === "function") {
        raw = extApi.i18n.getUILanguage() || "";
      }
    } catch {
      raw = "";
    }
    if (!raw && typeof navigator !== "undefined" && navigator.language) {
      raw = navigator.language;
    }
    return String(raw).toLowerCase().startsWith("es") ? "es" : "en";
  }

  function resolveLang(pref) {
    if (pref === "es") return "es";
    if (pref === "en") return "en";
    return detectLocale();
  }

  function t(lang, key, vars) {
    const dict = MESSAGES[lang] || MESSAGES.en;
    let template = Object.prototype.hasOwnProperty.call(dict, key)
      ? dict[key]
      : Object.prototype.hasOwnProperty.call(MESSAGES.en, key)
        ? MESSAGES.en[key]
        : key;
    if (vars && typeof vars === "object") {
      for (const [k, v] of Object.entries(vars)) {
        template = template.replaceAll(`{${k}}`, String(v));
      }
    }
    return template;
  }

  function applyDomTranslations(root, lang) {
    if (!root || typeof root.querySelectorAll !== "function") return;
    if (root.documentElement) {
      root.documentElement.lang = lang;
    }
    for (const el of root.querySelectorAll("[data-i18n]")) {
      const key = el.getAttribute("data-i18n");
      if (key) el.textContent = t(lang, key);
    }
    for (const el of root.querySelectorAll("[data-i18n-aria-label]")) {
      const key = el.getAttribute("data-i18n-aria-label");
      if (key) el.setAttribute("aria-label", t(lang, key));
    }
    for (const el of root.querySelectorAll("[data-i18n-title]")) {
      const key = el.getAttribute("data-i18n-title");
      if (key) el.setAttribute("title", t(lang, key));
    }
  }

  globalThis.PowerAI18n = {
    detectLocale,
    resolveLang,
    t,
    applyDomTranslations,
    MESSAGES,
  };
})();
