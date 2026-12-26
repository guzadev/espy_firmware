// ── http_server.h ─────────────────────────────────────
// WebServer en puerto 80 para recibir comandos de la app React
//   GET  /api/status        → estado actual
//   POST /api/animation     → { "animation": "idle|focus|break|love|angry", "task": "..." }
// Depende de: WiFi, enum EspyState, estadoEspy, tareaActual (en espy.ino)
// ──────────────────────────────────────────────────────
#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H

#include <WebServer.h>

WebServer espyServer(80);

static void corsHeaders() {
  espyServer.sendHeader("Access-Control-Allow-Origin",  "*");
  espyServer.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  espyServer.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

static const char* stateToStr(EspyState s) {
  switch (s) {
    case ESPY_STARTUP: return "startup";
    case ESPY_IDLE:    return "idle";
    case ESPY_FOCUS:   return "focus";
    case ESPY_BREAK:   return "break";
    case ESPY_LOVE:    return "love";
    case ESPY_ANGRY:   return "angry";
    default:           return "idle";
  }
}

static void handleEspyCORS() {
  corsHeaders();
  espyServer.send(200, "text/plain", "");
}

static void handleEspyStatus() {
  corsHeaders();
  String ip = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "0.0.0.0";
  String body = "{\"animation\":\"";
  body += stateToStr(estadoEspy);
  body += "\",\"task\":\"";
  body += tareaActual;
  body += "\",\"uptime\":";
  body += String(millis());
  body += ",\"ip\":\"";
  body += ip;
  body += "\"}";
  espyServer.send(200, "application/json", body);
}

static void handleEspyAnimation() {
  corsHeaders();
  if (!espyServer.hasArg("plain")) {
    espyServer.send(400, "application/json", "{\"error\":\"No body\"}");
    return;
  }
  StaticJsonDocument<256> doc;
  if (deserializeJson(doc, espyServer.arg("plain"))) {
    espyServer.send(400, "application/json", "{\"error\":\"JSON invalido\"}");
    return;
  }
  const char* anim = doc["animation"] | "";
  const char* task = doc["task"]      | "";
  uint32_t    dur  = doc["duration"]  | 0;
  bool        one  = doc["oneshot"]   | false;

  if (!aplicarAnimacion(anim, task, dur, one)) {
    espyServer.send(400, "application/json", "{\"error\":\"Animacion desconocida\"}");
    return;
  }

  espyServer.send(200, "application/json", "{\"success\":true}");
}

static void handleEspyReset() {
  corsHeaders();
  espyServer.send(200, "application/json", "{\"success\":true}");
  delay(200);
  borrarRedes();
  WiFi.disconnect(true, true);
  ESP.restart();
}

void iniciarHttpServer() {
  espyServer.on("/api/status",    HTTP_GET,     handleEspyStatus);
  espyServer.on("/api/status",    HTTP_OPTIONS, handleEspyCORS);
  espyServer.on("/api/animation", HTTP_POST,    handleEspyAnimation);
  espyServer.on("/api/animation", HTTP_OPTIONS, handleEspyCORS);
  espyServer.on("/api/reset",     HTTP_POST,    handleEspyReset);
  espyServer.on("/api/reset",     HTTP_OPTIONS, handleEspyCORS);
  // Portal cautivo: cualquier otra dirección (detección de internet del celu) va al panel de Wi-Fi
  espyServer.onNotFound([]() {
    espyServer.sendHeader("Location", "http://192.168.4.1/", true);
    espyServer.send(302, "text/plain", "");
  });
  espyServer.begin();
  Serial.println("HTTP Espy server iniciado :80");
}

void tickHttpServer() {
  espyServer.handleClient();
}

#endif  // HTTP_SERVER_H
