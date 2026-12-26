// ── wifi_redes.h ──────────────────────────────────────
// Lista de redes Wi-Fi guardadas (hasta 5: casa, viaje, etc.) en flash (NVS).
// La placa se une a cualquiera de la lista que esté a la vista. Toda red a la que
// se conecte con éxito se agrega sola (la más reciente primero).
// ──────────────────────────────────────────────────────
#ifndef WIFI_REDES_H
#define WIFI_REDES_H

#include <WiFi.h>
#include <Preferences.h>

#define WIFI_MAX_REDES 5
struct RedWifi { String ssid, pass; };

static int cargarRedes(RedWifi* r) {
  Preferences p; p.begin("wifis", true);
  int n = min((int)p.getUChar("n", 0), WIFI_MAX_REDES);
  for (int i = 0; i < n; i++) {
    r[i].ssid = p.getString(("s" + String(i)).c_str(), "");
    r[i].pass = p.getString(("p" + String(i)).c_str(), "");
  }
  p.end();
  return n;
}

static void guardarRed(const String& ssid, const String& pass) {
  RedWifi r[WIFI_MAX_REDES];
  int n = cargarRedes(r);
  RedWifi nueva[WIFI_MAX_REDES];
  int m = 0;
  nueva[m++] = { ssid, pass };                       // la más reciente va primero
  for (int i = 0; i < n && m < WIFI_MAX_REDES; i++)
    if (r[i].ssid != ssid) nueva[m++] = r[i];
  Preferences p; p.begin("wifis", false);
  p.clear();
  p.putUChar("n", m);
  for (int i = 0; i < m; i++) {
    p.putString(("s" + String(i)).c_str(), nueva[i].ssid);
    p.putString(("p" + String(i)).c_str(), nueva[i].pass);
  }
  p.end();
  Serial.println("Wi-Fi guardado en lista: " + ssid);
}

// Quita una sola red de la lista.
static void olvidarRed(const String& ssid) {
  RedWifi r[WIFI_MAX_REDES];
  int n = cargarRedes(r), m = 0;
  Preferences p; p.begin("wifis", false);
  p.clear();
  for (int i = 0; i < n; i++) {
    if (r[i].ssid == ssid) continue;
    p.putString(("s" + String(m)).c_str(), r[i].ssid);
    p.putString(("p" + String(m)).c_str(), r[i].pass);
    m++;
  }
  p.putUChar("n", m);
  p.end();
}

static void borrarRedes() {
  Preferences p; p.begin("wifis", false); p.clear(); p.end();
}

// Con un escaneo ya hecho, pide conexión a la primera guardada visible (no espera).
static void conectarVisible(int vistas) {
  RedWifi r[WIFI_MAX_REDES];
  int n = cargarRedes(r);
  for (int i = 0; i < n; i++)
    for (int j = 0; j < vistas; j++)
      if (WiFi.SSID(j) == r[i].ssid) {
        WiFi.begin(r[i].ssid.c_str(), r[i].pass.c_str());
        WiFi.scanDelete();
        return;
      }
  WiFi.scanDelete();
}

// Busca redes y se une a la primera guardada que esté a la vista.
static bool conectarGuardadas(uint32_t msPorRed) {
  RedWifi r[WIFI_MAX_REDES];
  int n = cargarRedes(r);
  if (n == 0) return false;
  int vistas = WiFi.scanNetworks();
  for (int i = 0; i < n; i++) {
    bool visible = false;
    for (int j = 0; j < vistas; j++) if (WiFi.SSID(j) == r[i].ssid) { visible = true; break; }
    if (!visible) continue;
    Serial.println("Probando Wi-Fi guardado: " + r[i].ssid);
    WiFi.begin(r[i].ssid.c_str(), r[i].pass.c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < msPorRed) delay(200);
    if (WiFi.status() == WL_CONNECTED) { WiFi.scanDelete(); return true; }
    WiFi.disconnect(false);   // cortar el reintento solo: salta de canal y tumba el AP espy-setup
  }
  WiFi.scanDelete();
  return false;
}

#endif  // WIFI_REDES_H
