// ── wifi_portal.h ─────────────────────────────────────
// Página de configuración Wi-Fi SIEMPRE disponible, esté la placa conectada o no:
//   • por el punto de acceso propio "espy-setup"  →  http://192.168.4.1
//   • desde la red local                           →  http://espy.local  (o la IP)
// Se sirve desde el mismo WebServer del API (puerto 80); no usa WiFiManager.
//   GET  /            página: red actual, redes cercanas, formulario
//   POST /wifi        ssid + pass → prueba la red (en segundo plano) y la guarda si conecta
//   POST /wifi/olvidar borra una red guardada
//   POST /wifi/borrar borra todas las redes guardadas
// Depende de: espyServer (http_server.h), guardarRed()/cargarRedes()/borrarRedes() (espy.ino)
// ──────────────────────────────────────────────────────
#ifndef WIFI_PORTAL_H
#define WIFI_PORTAL_H

// Prueba pendiente: la crea el handler, la ejecuta loop() (procesarWiFiPendiente en espy.ino).
String        wifiPendSsid, wifiPendPass;
volatile bool wifiPend = false;
String        wifiUltimoResultado = "";

static String htmlEsc(const String& s) {
  String o; o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if      (c == '&') o += "&amp;";
    else if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '"') o += "&quot;";
    else if (c == '\'') o += "&#39;";
    else o += c;
  }
  return o;
}

// Busca redes. Si falla estando conectada, suelta la red actual y busca de nuevo.
static int buscarRedes() {
  WiFi.scanDelete();
  int n = WiFi.scanNetworks();
  if (n <= 0) {
    Serial.printf("Escaneo fallo (%d), heap %u. Reintento sin red\n", n, ESP.getFreeHeap());
    WiFi.scanDelete();
    WiFi.disconnect(false);
    delay(300);
    n = WiFi.scanNetworks();
    Serial.printf("Reintento: %d redes\n", n);
  }
  return n;
}

// La lista se guarda: buscar tarda varios segundos y el panel tiene que abrir rápido.
static String wifiOpciones;

static void actualizarOpciones() {
  int n = buscarRedes();
  String o;
  for (int i = 0; i < n && i < 25; i++) {
    String s = WiFi.SSID(i);
    if (!s.length()) continue;
    String v = "value=\"" + htmlEsc(s) + "\"";
    if (o.indexOf(v) >= 0) continue;                 // misma red repetida (varios routers)
    int r = WiFi.RSSI(i);
    o += "<button class=red name=s " + v + "><span>" + htmlEsc(s) + "</span><small>" +
         (r > -55 ? "excelente" : r > -70 ? "buena" : "d&eacute;bil") + (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? " &middot; abierta" : "") + "</small></button>";
  }
  WiFi.scanDelete();
  wifiOpciones = o;
}

static const char WIFI_CABEZA[] PROGMEM =
  "<!doctype html><html lang=es><head><meta charset=utf-8>"
  "<meta name=viewport content='width=device-width,initial-scale=1'><title>Espy Wi-Fi</title><style>"
  "*{box-sizing:border-box}body{margin:0 auto;max-width:440px;padding:20px 16px 32px;background:#0b0f14;color:#eef4fa;font:16px/1.4 -apple-system,system-ui,sans-serif}"
  "h1{margin:0;font-size:28px;color:#3ee6d6}h2{margin:0 0 10px;font-size:13px;letter-spacing:.08em;text-transform:uppercase;color:#7f8ea0}"
  "p{margin:4px 0 0;color:#7f8ea0;font-size:14px}section{margin-top:16px;padding:16px;background:#141b24;border:1px solid #222d3a;border-radius:16px}"
  ".red{display:flex;justify-content:space-between;align-items:center;gap:10px;text-align:left;background:#0f151d;border:1px solid #2c3949;color:#eef4fa;font-weight:500}"
  ".red span{overflow-wrap:anywhere}.red small{color:#7f8ea0;white-space:nowrap}"
  "input,button{width:100%;min-height:48px;margin-top:10px;padding:0 14px;border-radius:12px;border:1px solid #2c3949;background:#0f151d;color:#eef4fa;font:inherit}"
  "button{border:0;background:#3ee6d6;color:#04201d;font-weight:700}"
  "summary{margin-top:12px;color:#3ee6d6;font-size:14px}a{display:inline-block;margin-top:12px;color:#3ee6d6;font-size:14px;text-decoration:none}"
  ".fila{display:flex;align-items:center;gap:10px;padding:10px 0;border-top:1px solid #222d3a}.fila span{flex:1;overflow-wrap:anywhere}"
  ".fila form{margin:0}.fila button{width:auto;min-height:36px;margin:0;background:#2a1c22;color:#ff8f9b;font-size:14px}"
  ".on{display:block;color:#5ddc8b;font-size:12px}.punto{display:inline-block;width:10px;height:10px;margin-right:8px;border-radius:50%}"
  ".rojo summary{color:#ff8f9b}.rojo button{background:#c2414f;color:#fff}</style></head><body>";

static void handleWifiPagina() {
  if (espyServer.hasArg("buscar") || !wifiOpciones.length()) actualizarOpciones();
  bool on = WiFi.status() == WL_CONNECTED;

  String h;
  h.reserve(6000);
  h += FPSTR(WIFI_CABEZA);
  h += F("<h1>Espy</h1><p>Configuraci&oacute;n de Wi-Fi</p><section><span class=punto style=background:");
  h += on ? "#5ddc8b" : "#ffb454";
  h += F("></span>");
  if (on) h += "<b>" + htmlEsc(WiFi.SSID()) + "</b><p>Conectada &middot; IP " + WiFi.localIP().toString() + "</p>";
  else    h += F("<b>Sin conexi&oacute;n</b><p>Eleg&iacute; una red abajo.</p>");
  if (wifiPend)                           h += F("<p>Probando la red nueva&hellip;</p>");
  else if (wifiUltimoResultado.length()) h += "<p>" + htmlEsc(wifiUltimoResultado) + "</p>";

  h += F("</section><section><h2>Toc&aacute; tu red</h2><form action=/red>");
  h += wifiOpciones;
  if (!wifiOpciones.length()) h += F("<p>No encontr&eacute; redes.</p>");
  h += F("</form><a href='/?buscar=1'>Buscar de nuevo</a> &nbsp; <a href=/otra>Red oculta</a></section>");

  RedWifi r[WIFI_MAX_REDES];
  int g = cargarRedes(r);
  h += F("<section><h2>Redes guardadas</h2>");
  for (int i = 0; i < g; i++) {
    h += "<div class=fila><span>" + htmlEsc(r[i].ssid);
    if (on && r[i].ssid == WiFi.SSID()) h += F("<b class=on>Conectada</b>");
    h += "</span><form method=POST action=/wifi/olvidar><input type=hidden name=ssid value=\"" + htmlEsc(r[i].ssid) + "\"><button>Borrar</button></form></div>";
  }
  if (!g) h += F("<p>No hay ninguna.</p>");
  // Confirmación sin JavaScript: la ventana cautiva del iPhone no muestra confirm().
  if (g) h += F("<details class=rojo><summary>Borrar todas</summary><form method=POST action=/wifi/borrar><button>S&iacute;, borrar todas</button></form></details>");
  h += F("</section></body></html>");
  espyServer.send(200, "text/html; charset=utf-8", h);
}

static void paginaClave(const String& ssid) {
  String h = FPSTR(WIFI_CABEZA);
  h += F("<h1>Espy</h1><section><form method=POST action=/wifi autocomplete=off>");
  if (ssid.length())                                  // red elegida: texto fijo, nada la puede pisar
    h += "<h2>Red elegida</h2><b>" + htmlEsc(ssid) + "</b><input type=hidden name=ssid value=\"" + htmlEsc(ssid) + "\">";
  else
    h += F("<h2>Red oculta</h2><input name=ssid placeholder='Nombre exacto de la red' required maxlength=32 autocomplete=off autocapitalize=none>");
  h += F("<input name=pass type=password placeholder='Clave (vac&iacute;a si es abierta)' maxlength=63 autocomplete=off>"
         "<button>Conectar</button></form><a href=/>&larr; Elegir otra</a></section></body></html>");
  espyServer.send(200, "text/html; charset=utf-8", h);
}

static void handleWifiGuardar() {
  String ssid = espyServer.arg("ssid");
  String pass = espyServer.arg("pass");
  if (ssid.length() == 0 || ssid.length() > 32 || pass.length() > 63) {
    wifiUltimoResultado = "Falta elegir la red";
    espyServer.sendHeader("Location", "/");
    espyServer.send(303, "text/plain", "");
    return;
  }
  wifiPendSsid = ssid;
  wifiPendPass = pass;
  wifiPend     = true;
  String h = FPSTR(WIFI_CABEZA);
  h += "<h1>Conectando&hellip;</h1><section><b>" + htmlEsc(ssid) + "</b><p>Esper&aacute; 20 segundos. Si el tel&eacute;fono se sali&oacute; de espy-setup, volv&eacute; a entrar.</p>"
       "<a href=/>Ver el resultado</a></section></body></html>";
  espyServer.send(200, "text/html; charset=utf-8", h);
}

static void volverAlPanel(const String& aviso) {
  wifiUltimoResultado = aviso;
  espyServer.sendHeader("Location", "/");
  espyServer.send(303, "text/plain", "");
}

// Suelta la red actual y borra la que guarda el propio chip, para que no vuelva sola.
static void soltarRedActual() {
  WiFi.persistent(true);
  WiFi.disconnect(false, true);
  WiFi.persistent(false);
}

static void handleWifiOlvidar() {
  String ssid = espyServer.arg("ssid");
  bool actual = WiFi.status() == WL_CONNECTED && WiFi.SSID() == ssid;
  olvidarRed(ssid);
  volverAlPanel("Borrada: " + ssid);
  if (actual) soltarRedActual();
}

static void handleWifiBorrar() {
  borrarRedes();
  volverAlPanel("Se borraron todas las redes");
  soltarRedActual();
}

void iniciarPortalWifiRutas() {
  espyServer.on("/",             HTTP_GET,  handleWifiPagina);
  espyServer.on("/red",          HTTP_GET,  []() { paginaClave(espyServer.arg("s")); });
  espyServer.on("/otra",         HTTP_GET,  []() { paginaClave(""); });
  espyServer.on("/wifi",         HTTP_POST, handleWifiGuardar);
  espyServer.on("/wifi/olvidar", HTTP_POST, handleWifiOlvidar);
  espyServer.on("/wifi/borrar",  HTTP_POST, handleWifiBorrar);
  actualizarOpciones();   // lista preparada antes de que entre el primer teléfono
}

#endif  // WIFI_PORTAL_H
