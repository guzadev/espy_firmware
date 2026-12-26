// ═══════════════════════════════════════════════════════
// ESPY — Smart Display para ESP32-2432S028R (CYD)
// Sprint 6: WiFi + NTP + Reloj + Clima + Precios + NASA
//
// Core 0 — taskBackground: fetches HTTP uno cada 8s
// Core 1 — taskClock (pri 10): reloj cada 1s
// Core 1 — loop (pri 1): touch + redibujo
// ═══════════════════════════════════════════════════════

#include <FS.h>            // antes de WebServer.h (core 3.x lo necesita)
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <SPI.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <time.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <TJpg_Decoder.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include "wifi_redes.h"
#include "secrets.h"

// Backlight PWM: la API de LEDC cambió en el core 3.x; esto compila en 2.x y 3.x.
#define BL_PIN 21
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  #define BL_ATTACH()  ledcAttach(BL_PIN, 5000, 8)
  #define BL_WRITE(v)  ledcWrite(BL_PIN, (v))
#else
  #define BL_ATTACH()  do { ledcSetup(0, 5000, 8); ledcAttachPin(BL_PIN, 0); } while (0)
  #define BL_WRITE(v)  ledcWrite(0, (v))
#endif

// ── FONT ENGINE ───────────────────────────────────────────────────────────────
// Cambiá solo esta línea para cambiar la fuente de todo el proyecto:
//
//   ENGINE_GLCD       → LOAD_GLCD   built-in 8px con zoom (la original)
//   ENGINE_FONT2      → LOAD_FONT2  built-in 16px, 96 caracteres
//   ENGINE_FONT4      → LOAD_FONT4  built-in 26px, 96 caracteres
//   ENGINE_FONT6      → LOAD_FONT6  built-in 48px, solo números 1234567890:-.apm
//   ENGINE_FONT7      → LOAD_FONT7  built-in 7 segmentos 48px, solo números
//   ENGINE_FONT8      → LOAD_FONT8  built-in 75px, solo números
//   ENGINE_FONT8N     → LOAD_FONT8N built-in 75px más angosta (3 dígitos en 160px)
//   ENGINE_SILKSCREEN → fuente Silkscreen embebida en flash, texto completo
//
#define ENGINE_GLCD       1
#define ENGINE_FONT2      2
#define ENGINE_FONT4      3
#define ENGINE_FONT6      4
#define ENGINE_FONT7      5
#define ENGINE_FONT8      6
#define ENGINE_FONT8N     7
#define ENGINE_SILKSCREEN 8

#define FONT_ENGINE ENGINE_GLCD  // ← cambiá solo esto

#if FONT_ENGINE == ENGINE_SILKSCREEN
  #include "fonts/Silkscreen8.h"
  #include "fonts/Silkscreen10.h"
  #include "fonts/Silkscreen12.h"
  #include "fonts/Silkscreen14.h"
  #include "fonts/Silkscreen16.h"
  #include "fonts/Silkscreen18.h"
  #include "fonts/Silkscreen20.h"
  #include "fonts/Silkscreen22.h"
  #include "fonts/Silkscreen24.h"
  #include "fonts/Silkscreen26.h"
  #include "fonts/Silkscreen28.h"
  #include "fonts/Silkscreen30.h"
  #include "fonts/Silkscreen32.h"
  #include "fonts/Silkscreen34.h"
  #include "fonts/Silkscreen36.h"
#endif


// ── Pantalla y Touch ─────────────────────
TFT_eSPI tft = TFT_eSPI();
TFT_eSprite clockSprite = TFT_eSprite(&tft);
#define TOUCH_CS_PIN 33
#define TOUCH_IRQ    36
SPIClass touchSPI = SPIClass(VSPI);
XPT2046_Touchscreen touch(TOUCH_CS_PIN, TOUCH_IRQ);

// ── Colores ──────────────────────────────
#define COLOR_BG       0x0000
#define COLOR_NAV_BG   0x2104
#define COLOR_NAV_ICON 0x8410
#define COLOR_CYAN     0x07FF
#define COLOR_YELLOW   0xFFE0
#define COLOR_WHITE    0xFFFF
#define COLOR_MUTED    0x8410
#define COLOR_BLUE     0x001F
#define COLOR_NAVY     0x000F

// ── Colores del reloj (ciclo por toque) ─
struct ClockColor { uint16_t color; const char* nombre; };
const ClockColor coloresReloj[] = {
  { 0x001F, "Azul"        },
  { 0x000F, "Navy"        },
  { 0x07FF, "Cyan"        },
  { 0xFFFF, "Blanco"      },
  { 0x07E0, "Verde"       },
  { 0xFFE0, "Amarillo"    },
  { 0xFDA0, "Naranja"     },
  { 0xF800, "Rojo"        },
  { 0xF81F, "Magenta"     },
  { 0xFC9F, "Rosa"        },
  { 0xB7E0, "Verde-Lima"  },
  { 0x03EF, "Teal"        },
  { 0x780F, "Morado"      },
  { 0x7800, "Bordo"       },
  { 0xC618, "Gris claro"  },
  { 0x7BEF, "Gris oscuro" },
};
#define NUM_CLOCK_COLORS (sizeof(coloresReloj) / sizeof(coloresReloj[0]))
int clockColorIdx = 0;

// ── Dimensiones ──────────────────────────
#define SCREEN_W  320
#define SCREEN_H  240
#define NAV_H      40
#define CONTENT_H 200

// ── FONT SYSTEM ───────────────────────────────────────────────────────────────
#define FONT_TINY    8    // Mínimo disponible
#define FONT_SMALL   10   // Nav, datos pequeños, texto de estado
#define FONT_NORMAL  14   // Texto estándar
#define FONT_MEDIUM  18   // Subtítulos, fechas, ciudad+temp
#define FONT_LARGE   28   // Reloj digital (HH:MM:SS)
#define FONT_XLARGE  36   // Reserva


// ── Navegación y Touch ───────────────────
volatile int pantallaActiva = 0;
unsigned long lastTouch = 0;
#define TOUCH_DEBOUNCE 300

// ── NTP ──────────────────────────────────
#define GMT_OFFSET -10800
#define NTP_SERVER "pool.ntp.org"
bool ntpSincronizado = false;

// ── Clima ────────────────────────────────
String climaTemp    = "--";
String climaDesc    = "--";
String climaHumedad = "--";
String climaViento  = "--";
// OPENWEATHER_KEY → secrets.h

// ── GeoIP (Google Geolocation API) ────
String ciudadActual  = "--";    // Inicia vacío, se carga de preferences o Google Geolocation
float latActual      = 0.0f;
float lonActual      = 0.0f;
// GOOGLE_GEOLOCATION_KEY → secrets.h

// ── Pronostico ───────────────────────────
struct DiaPron {
  String nombre, fecha, desc;
  float tempMax = -999, tempMin = 999, viento = 0;
  int lluvia = 0, humedad = 0;
  bool valido = false;
};
DiaPron pronostico[3];

// ── Cotizaciones ─────────────────────────
struct Activo {
  String nombre, precio, cambio;
  bool positivo = true;
};
Activo criptos[3];
Activo acciones[9];
Activo forex[2];
String dolarBlue    = "--";
String btcDom       = "--";
String btcDomCambio = "--";
bool   btcDomPos    = true;
// CMC_KEY, FINNHUB_KEY → secrets.h

// ── Reloj ────────────────────────────────
const char* diasSemana[] = {"Dom.","Lun.","Mar.","Mie.","Jue.","Vie.","Sab."};
const char* meses[]      = {"Ene.","Feb.","Mar.","Abr.","May.","Jun.","Jul.","Ago.","Sep.","Oct.","Nov.","Dic."};

// ── Brillo Adaptativo (LDR + offset usuario, estilo iOS) ─
// Para volver al brillo fijo: comentar la siguiente línea.
#define USE_ADAPTIVE_BRIGHTNESS
#ifdef USE_ADAPTIVE_BRIGHTNESS
  #define LDR_PIN           34
  int   userBrightOffset  =  0;      // offset del usuario: −95..+95 (paso 5)
  float ldrBrightPct      = 50.0f;   // % sugerido por el LDR
  float currentBrightPct  = 50.0f;   // % actual (interpolado suavemente)
  float ldrBaseAtAdjust    = 50.0f;   // LDR% al momento del último ajuste manual
  unsigned long lastBrightMs    = 0;
  unsigned long lastBrightTouch = 0;  // debounce propio para botones de brillo
#endif

// ── NASA ─────────────────────────────────
String   nasaTitulo    = "--";
String   nasaFecha     = "--";
String   nasaVideoUrl  = "";
String   nasaLastImgUrl = "";   // persiste entre llamadas; se limpia si la fecha cambia
uint8_t* nasaJpeg      = nullptr;
size_t   nasaJpegLen   = 0;
// NASA_KEY → secrets.h

// ── Espy Face ────────────────────────────
enum EspyState { ESPY_STARTUP, ESPY_IDLE, ESPY_FOCUS, ESPY_BREAK, ESPY_LOVE, ESPY_ANGRY };
EspyState estadoEspy  = ESPY_STARTUP;
String    tareaActual = "";
unsigned long tiempoInicioMs = 0;  // millis() cuando se recibio duration
uint32_t      tiempoDuracion = 0;  // duracion total en segundos (0 = sin barra)
bool          espyOneShot    = false; // true = reproducir una vez y volver a idle

#include "screen_espy.h"
#include "comandos.h"
#include <DNSServer.h>
DNSServer dnsPortal;
#include "http_server.h"
#include "wifi_portal.h"
#include "udp_discovery.h"
#include "mqtt_cloud.h"

// ── Flags de redibujo ─────────────────────
volatile bool climaNeedsRedraw   = false;
volatile bool preciosNeedsRedraw = false;
volatile bool nasaNeedsRedraw    = false;

// ── Cola de fetches ───────────────────────
#define FETCH_STEPS     8
#define FETCH_INTERVAL  8000
#define PRONOSTICO_EACH 28   // cada ~30 min
#define NASA_EACH       56   // cada ~60 min
#define FOREX_EACH       5   // cada 5 ciclos (~5.3 minutos)
#define DOMINANCIA_EACH  3   // cada 3 ciclos (~3.2 min) → ~500 calls/día → ~13,500/mes (dentro de 15k CMC free)
int fetchStep  = 0;
int fetchCiclo = 0;



// ═══════════════════════════════════════════════════════
// HELPERS
// ═══════════════════════════════════════════════════════
String formatearNumero(float num) {
  if (num >= 1000) {
    int miles = (int)num / 1000;
    int resto = (int)num % 1000;
    return String(miles) + "," + (resto < 100 ? "0" : "") + (resto < 10 ? "0" : "") + String(resto);
  }
  return String(num, 2);
}

// atof seguro: nunca crashea si el campo JSON es null o no existe
float safeAtof(const char* s) {
  return s ? atof(s) : 0.0f;
}

bool tftOutput(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t* bitmap) {
  if (y >= CONTENT_H) return 0;
  tft.pushImage(x, y, w, h, bitmap);
  return 1;
}

// ── FONT WRAPPER ─────────────────────────────────────────────────────────────
// setFont(display, size): abstrae todos los motores de fuente en una sola llamada.
// Para cambiar la fuente de todo el proyecto: modificar FONT_ENGINE (línea 44).
void setFont(TFT_eSPI& display, int fontSize) {
#if FONT_ENGINE == ENGINE_SILKSCREEN
  if      (fontSize <= 8)  display.loadFont(Silkscreen8);
  else if (fontSize <= 10) display.loadFont(Silkscreen10);
  else if (fontSize <= 12) display.loadFont(Silkscreen12);
  else if (fontSize <= 14) display.loadFont(Silkscreen14);
  else if (fontSize <= 16) display.loadFont(Silkscreen16);
  else if (fontSize <= 18) display.loadFont(Silkscreen18);
  else if (fontSize <= 20) display.loadFont(Silkscreen20);
  else if (fontSize <= 22) display.loadFont(Silkscreen22);
  else if (fontSize <= 24) display.loadFont(Silkscreen24);
  else if (fontSize <= 26) display.loadFont(Silkscreen26);
  else if (fontSize <= 28) display.loadFont(Silkscreen28);
  else if (fontSize <= 30) display.loadFont(Silkscreen30);
  else if (fontSize <= 32) display.loadFont(Silkscreen32);
  else if (fontSize <= 34) display.loadFont(Silkscreen34);
  else                     display.loadFont(Silkscreen36);
// ── Fuentes de tamaño único: fontSize se ignora, todo queda al mismo tamaño ──
#elif FONT_ENGINE == ENGINE_FONT2
  display.setTextFont(2); display.setTextSize(1);  // 16px fijo
#elif FONT_ENGINE == ENGINE_FONT4
  display.setTextFont(4); display.setTextSize(1);  // 26px fijo
#elif FONT_ENGINE == ENGINE_FONT6
  display.setTextFont(6); display.setTextSize(1);  // 48px fijo, solo números
#elif FONT_ENGINE == ENGINE_FONT7
  display.setTextFont(7); display.setTextSize(1);  // 48px fijo, solo números
#elif FONT_ENGINE == ENGINE_FONT8
  display.setTextFont(8); display.setTextSize(1);  // 75px fijo, solo números
#elif FONT_ENGINE == ENGINE_FONT8N
  display.setTextFont(8); display.setTextSize(1);  // mismo número que FONT8, la diferencia está en User_Setup.h
#else  // ENGINE_GLCD
  display.setTextFont(1);
  if      (fontSize <= 10) display.setTextSize(1);
  else if (fontSize <= 20) display.setTextSize(2);
  else if (fontSize <= 30) display.setTextSize(3);
  else if (fontSize <= 36) display.setTextSize(4);
  else if (fontSize <= 44) display.setTextSize(5);
  else                     display.setTextSize(6);
#endif
}

// Sobrecarga conveniente para tft (el display principal)
void setFont(int fontSize) { setFont(tft, fontSize); }


// ═══════════════════════════════════════════════════════
// WIFI + NTP
// ═══════════════════════════════════════════════════════
bool serviciosIniciados = false;     // HTTP + UDP + mDNS arrancados
volatile bool fetchInicialPendiente = false;  // la task de fondo hace un barrido completo al conectar
unsigned long ultimoReintentoWiFi = 0;
bool          redRegistrada       = false; // la red actual ya está en la lista
unsigned long desconectadoDesde = 0; // tiempo desde la última desconexión WiFi

// Punto de acceso propio, SIEMPRE encendido: ahí se abre http://192.168.4.1 para elegir
// otra red Wi-Fi aunque la placa ya esté conectada a internet. Sin clave (abierta).
#ifndef ESPY_AP_PASS
  #define ESPY_AP_PASS ""             // vacío = red abierta, sin clave
#endif
#define ESPY_AP_SSID "espy-setup"

// Mantener BOOT 3 s: borra todas las redes guardadas y reinicia.
#define BOOT_PIN 0
void tickBotonWiFi() {
  static uint32_t desde = 0;
  if (digitalRead(BOOT_PIN) == HIGH) { desde = 0; return; }
  if (!desde) { desde = millis(); return; }
  if (millis() - desde < 3000) return;
  tft.fillScreen(COLOR_BG);
  tft.setTextColor(COLOR_YELLOW, COLOR_BG); setFont(FONT_NORMAL);
  tft.setCursor(10, 80);  tft.print("Wi-Fi borrado");
  tft.setCursor(10, 110); tft.print("Solta el boton BOOT");
  borrarRedes();
  WiFi.disconnect(true, true);                       // también borra lo guardado por el core
  while (digitalRead(BOOT_PIN) == LOW) delay(50);   // si reinicia apretado, entra en modo descarga
  delay(300);
  ESP.restart();
}

// Ejecuta (desde loop) la prueba de red pedida por la página de configuración.
void procesarWiFiPendiente() {
  if (!wifiPend) return;
  String ssid = wifiPendSsid, pass = wifiPendPass;
  wifiPend = false;
  Serial.println("Probando red nueva: " + ssid);
  WiFi.begin(ssid.c_str(), pass.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(200);
  if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == ssid) {
    guardarRed(ssid, pass);
    redRegistrada = true;
    wifiUltimoResultado = "conectado a " + ssid;
  } else {
    wifiUltimoResultado = "no se pudo conectar a " + ssid + " (clave incorrecta o fuera de alcance)";
    if (!conectarGuardadas(8000)) WiFi.disconnect(false);   // volver a una red conocida
  }
}

void conectarWiFi() {
  // Y=18: Título "ESPY"
  tft.setTextColor(COLOR_CYAN, COLOR_BG); setFont(FONT_MEDIUM);
  int titleW = 4 * 12;
  tft.setCursor((SCREEN_W - titleW) / 2, 18); tft.print("ESPY");

  // Y=42: línea separadora
  tft.drawLine(0, 42, SCREEN_W, 42, COLOR_CYAN);

  // Y=55: [WiFi] conectando...
  tft.setTextColor(COLOR_CYAN, COLOR_BG); setFont(FONT_SMALL);
  tft.setCursor(10, 55); tft.print("Conectando Wi-Fi...");

  // Y=67: cómo cambiar de red
  tft.setTextColor(COLOR_MUTED, COLOR_BG); setFont(FONT_SMALL);
  tft.setCursor(10, 67); tft.print("Cambiar red: Wi-Fi '" ESPY_AP_SSID "' -> 192.168.4.1");

  // Punto de acceso propio + estación: el portal nunca se apaga.
  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);   // con ahorro de energía el panel responde lento o a veces no abre
  WiFi.softAPdisconnect(true);   // borra cualquier clave que haya quedado guardada de una versión anterior
  delay(100);
  if (strlen(ESPY_AP_PASS) == 0) WiFi.softAP(ESPY_AP_SSID);   // red ABIERTA, sin clave
  else                           WiFi.softAP(ESPY_AP_SSID, ESPY_AP_PASS);
  dnsPortal.start(53, "*", WiFi.softAPIP());   // portal cautivo: el celu abre el panel solo
  // El WebServer necesita la pila de red ya iniciada (WiFi.mode arriba): si no, el ESP32 se reinicia en bucle.
  iniciarHttpServer();        // API + página de Wi-Fi: disponible por el AP aunque no haya internet
  iniciarPortalWifiRutas();
  WiFi.setAutoReconnect(false);   // si reintenta solo, salta de canal y el AP espy-setup se cae; reintentamos nosotros
  WiFi.persistent(false);   // la lista de redes la manejamos nosotros (wifi_redes.h)

  // Solo las redes de la lista: una red borrada desde el panel no vuelve sola.
  bool wifiOk = conectarGuardadas(8000);

  if (!wifiOk) {
    tft.setTextColor(COLOR_YELLOW, COLOR_BG); setFont(FONT_SMALL);
    tft.setCursor(10, 88);  tft.print("-> sin red conocida a la vista");
    tft.setCursor(10, 100); tft.print("   Wi-Fi: " ESPY_AP_SSID " (sin clave)");
    tft.setCursor(10, 112); tft.print("   abri 192.168.4.1 en el navegador");
    delay(2500); return;
  }

  // Y=88: wi-fi conectado
  tft.setTextColor(COLOR_CYAN, COLOR_BG); setFont(FONT_SMALL);
  tft.setCursor(10, 88); tft.print("Wi-Fi conectado!");

  // Y=98: IP
  String ip = WiFi.localIP().toString();
  tft.setTextColor(COLOR_MUTED, COLOR_BG); setFont(FONT_SMALL);
  tft.setCursor(10, 100); tft.print(ip);

  // Y=120: línea
  tft.drawLine(0, 120, SCREEN_W, 120, COLOR_CYAN);
}

void sincronizarNTP() {
  // Y=130: [Clock] Despertando a Espy...
  configTime(GMT_OFFSET, 0, NTP_SERVER);
  tft.setTextColor(COLOR_WHITE, COLOR_BG); setFont(FONT_SMALL);
  tft.setCursor(10, 130); tft.print("Despertando a Espy...");

  struct tm t;
  int intentos = 0;
  while (!getLocalTime(&t) && intentos < 20) { delay(500); intentos++; }

  if (intentos >= 20) return;

  ntpSincronizado = true;

  // Y=140: línea
  // tft.drawLine(0, 140, SCREEN_W, 140, COLOR_CYAN);

  // Y=155: Espy esta listo (centrado)
  tft.setTextColor(COLOR_CYAN, COLOR_BG); setFont(FONT_SMALL);
  String msg = "ESPY ESTA LISTO!";
  int msgW = msg.length() * 6;
  tft.setCursor((SCREEN_W - msgW) / 2, 155); tft.print(msg);

  delay(1000);
}


// ═══════════════════════════════════════════════════════
// FETCH FUNCTIONS — llamadas solo desde taskBackground (Core 0)
// FIX CRASH: todos los atof usan safeAtof() para evitar atof(nullptr)
// ═══════════════════════════════════════════════════════

// Fallback por IP pública (ip-api.com, sin key). Se usa si Google falla.
bool fetchGeoIPFallback() {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  http.setTimeout(6000);
  http.begin("http://ip-api.com/json/?fields=status,lat,lon,city,regionName,country");
  bool ok = false;
  int code = http.GET();
  if (code == 200) {
    StaticJsonDocument<512> doc;
    if (!deserializeJson(doc, http.getString()) && String((const char*)(doc["status"] | "")) == "success") {
      float lat = doc["lat"] | 0.0f;
      float lon = doc["lon"] | 0.0f;
      String ciudad = doc["city"] | "";
      if (ciudad.length() == 0) ciudad = doc["regionName"] | "";
      if (ciudad.length() == 0) ciudad = doc["country"] | "";
      if (lat != 0.0f || lon != 0.0f) {
        latActual = lat; lonActual = lon;
        if (ciudad.length() > 18) ciudad = ciudad.substring(0, 18);
        if (ciudad.length() > 0) ciudadActual = ciudad;
        Preferences prefs;
        prefs.begin("espy", false);
        prefs.putString("ciudad", ciudadActual);
        prefs.putDouble("lat", latActual);
        prefs.putDouble("lon", lonActual);
        prefs.end();
        Serial.println("GeoIP fallback OK: " + ciudadActual);
        climaNeedsRedraw = true;
        ok = true;
      }
    }
  } else {
    Serial.println("GeoIP fallback FAIL: HTTP " + String(code));
  }
  http.end();
  return ok;
}

void fetchGeoIPGoogle() {
  if (WiFi.status() != WL_CONNECTED) return;

  // Google ubica por Wi-Fi solo si recibe al menos 2 redes; con una sola usa la IP
  int redes = WiFi.scanNetworks();
  DynamicJsonDocument reqDoc(2048);
  JsonArray wifiArray = reqDoc.createNestedArray("wifiAccessPoints");
  for (int i = 0; i < redes && i < 10; i++) {
    JsonObject wifi = wifiArray.createNestedObject();
    wifi["macAddress"] = WiFi.BSSIDstr(i);
    wifi["signalStrength"] = WiFi.RSSI(i);
  }
  WiFi.scanDelete();
  Serial.println("GeoIP: " + String(wifiArray.size()) + " redes para Google");

  String requestBody;
  serializeJson(reqDoc, requestBody);

  // Enviar a Google Geolocation API
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(5000);
  http.begin(client, "https://www.googleapis.com/geolocation/v1/geolocate?key=" + String(GOOGLE_GEOLOCATION_KEY));
  http.addHeader("Content-Type", "application/json");

  int httpCode = http.POST(requestBody);

  if (httpCode == 200) {
    StaticJsonDocument<512> doc;
    deserializeJson(doc, http.getString());

    float lat = doc["location"]["lat"] | 0.0f;
    float lng = doc["location"]["lng"] | 0.0f;

    if (lat != 0.0f && lng != 0.0f) {
      latActual = lat;
      lonActual = lng;

      // Usar Nominatim para reverse geocoding (lat/lon -> ciudad)
      fetchCiudadNominatim(lat, lng);

      Serial.println("GeoIP Google OK: (" + String(latActual, 4) + "," + String(lonActual, 4) + ")");
      climaNeedsRedraw = true;
    } else {
      Serial.println("GeoIP Google: respuesta sin coordenadas");
      http.end();
      fetchGeoIPFallback();
      return;
    }
  } else {
    Serial.println("GeoIP Google FAIL: HTTP " + String(httpCode));
    http.end();
    fetchGeoIPFallback();
    return;
  }
  http.end();
}

void fetchCiudadNominatim(float lat, float lng) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(5000);
  String url = "https://nominatim.openstreetmap.org/reverse?format=json&lat="
             + String(lat, 6) + "&lon=" + String(lng, 6);
  http.begin(client, url);
  http.addHeader("User-Agent", "EspyDevice");

  int codeNom = http.GET();
  if (codeNom == 200) {
    StaticJsonDocument<1024> doc;
    deserializeJson(doc, http.getString());

    // Intentar obtener ciudad, si no, provincia, si no, país
    String ciudad = doc["address"]["city"] | "";
    if (ciudad.length() == 0) ciudad = doc["address"]["county"] | "";
    if (ciudad.length() == 0) ciudad = doc["address"]["state"]  | "";
    if (ciudad.length() == 0) ciudad = doc["address"]["country"] | "";

    if (ciudad.length() > 0) {
      if (ciudad.length() > 18) ciudad = ciudad.substring(0, 18);
      ciudadActual = ciudad;

      Preferences prefs;
      prefs.begin("espy", false);
      prefs.putString("ciudad", ciudadActual);
      prefs.putDouble("lat", latActual);
      prefs.putDouble("lon", lonActual);
      prefs.end();

      Serial.println("Ciudad Nominatim OK: " + ciudadActual);
    }
  } else {
    Serial.println("Nominatim FAIL: HTTP " + String(codeNom));
  }
  http.end();
}

void fetchClima() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (latActual == 0.0f && lonActual == 0.0f) return;  // Sin coordenadas válidas

  HTTPClient http; http.setTimeout(8000);
  // Usar lat/lon en lugar de nombre de ciudad (más preciso)
  String url = "http://api.openweathermap.org/data/2.5/weather?lat=" + String(latActual, 4)
             + "&lon=" + String(lonActual, 4) + "&appid=" + OPENWEATHER_KEY + "&units=metric&lang=es";
  http.begin(url);
  if (http.GET() == 200) {
    StaticJsonDocument<1024> doc;
    deserializeJson(doc, http.getString());

    float temp = doc["main"]["temp"] | 0.0f;
    float viento = doc["wind"]["speed"] | 0.0f;

    climaTemp    = String((int)round(temp)) + "C";  // Redondea: 23.3→23, 23.7→24
    climaDesc    = doc["weather"][0]["description"] | "--";
    climaHumedad = String((int)doc["main"]["humidity"]) + "%";
    climaViento  = String((int)round(viento * 3.6f)) + "km/h";  // También redondea viento
    if (climaDesc.length() > 0) climaDesc[0] = toupper(climaDesc[0]);
    Serial.println("Clima OK: " + ciudadActual + " " + climaTemp);
    climaNeedsRedraw = true;
  }
  http.end();
}

void fetchPronostico() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (latActual == 0.0f && lonActual == 0.0f) return;  // Sin coordenadas válidas

  for (int i = 0; i < 3; i++) {
    pronostico[i] = DiaPron();
    pronostico[i].nombre = "--"; pronostico[i].fecha = "--"; pronostico[i].desc = "--";
  }
  HTTPClient http; http.setTimeout(10000);
  // Usar lat/lon en lugar de nombre de ciudad
  String url = "http://api.openweathermap.org/data/2.5/forecast?lat=" + String(latActual, 4)
             + "&lon=" + String(lonActual, 4) + "&appid=" + OPENWEATHER_KEY + "&units=metric&lang=es&cnt=32";
  http.begin(url);
  if (http.GET() == 200) {
    time_t now = time(nullptr);
    struct tm* t = localtime(&now);
    if (!t) { http.end(); return; }
    char todayStr[11];
    sprintf(todayStr, "%04d-%02d-%02d", t->tm_year+1900, t->tm_mon+1, t->tm_mday);

    StaticJsonDocument<200> filter;
    filter["list"][0]["dt_txt"] = true;
    filter["list"][0]["main"]["temp_min"] = true;
    filter["list"][0]["main"]["temp_max"] = true;
    filter["list"][0]["weather"][0]["description"] = true;
    filter["list"][0]["pop"] = true;
    filter["list"][0]["main"]["humidity"] = true;
    filter["list"][0]["wind"]["speed"] = true;
    DynamicJsonDocument doc(5000);
    deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));

    String dayKeys[3] = {"","",""};
    int buckets = 0;
    for (JsonObject entry : doc["list"].as<JsonArray>()) {
      String dtTxt   = entry["dt_txt"].as<String>();
      String dateStr = dtTxt.substring(0, 10);
      if (dateStr == String(todayStr)) continue;
      int bucket = -1;
      for (int i = 0; i < buckets; i++) if (dayKeys[i] == dateStr) { bucket = i; break; }
      if (bucket == -1) { if (buckets >= 3) continue; bucket = buckets; dayKeys[buckets++] = dateStr; }
      float tMin = entry["main"]["temp_min"], tMax = entry["main"]["temp_max"];
      float pop  = entry["pop"]; int hum = entry["main"]["humidity"]; float vnt = entry["wind"]["speed"];
      pronostico[bucket].valido = true;
      if (tMax > pronostico[bucket].tempMax) pronostico[bucket].tempMax = tMax;
      if (tMin < pronostico[bucket].tempMin) pronostico[bucket].tempMin = tMin;
      int popPct = (int)(pop * 100);
      if (popPct > pronostico[bucket].lluvia)  pronostico[bucket].lluvia  = popPct;
      if (hum    > pronostico[bucket].humedad) pronostico[bucket].humedad = hum;
      if (vnt    > pronostico[bucket].viento)  pronostico[bucket].viento  = vnt;
      if (dtTxt.indexOf("12:00:00") >= 0 || pronostico[bucket].desc == "--") {
        String d = entry["weather"][0]["description"].as<String>();
        if (d.length() > 0) d[0] = toupper(d[0]);
        pronostico[bucket].desc = d;
        int yr = dateStr.substring(0,4).toInt(), mo = dateStr.substring(5,7).toInt(), dy = dateStr.substring(8,10).toInt();
        struct tm dt = {0}; dt.tm_year = yr-1900; dt.tm_mon = mo-1; dt.tm_mday = dy; mktime(&dt);
        const char* diasC[] = {"Dom","Lun","Mar","Mie","Jue","Vie","Sab"};
        pronostico[bucket].nombre = diasC[dt.tm_wday];
        char fStr[6]; sprintf(fStr, "%02d/%02d", dy, mo);
        pronostico[bucket].fecha = String(fStr);
      }
    }
    Serial.println("Pronostico OK");
  }
  http.end();
}

void fetchCripto() {
  if (WiFi.status() != WL_CONNECTED) return;
  const char* symbols[] = {"BTCUSDT","ETHUSDT","SOLUSDT"};
  const char* nombres[]  = {"BTC","ETH","SOL"};
  int ok = 0;
  for (int i = 0; i < 3; i++) {
    WiFiClientSecure sslClient;  // nuevo cliente por request
    sslClient.setInsecure();
    HTTPClient http; http.setTimeout(8000);
    http.begin(sslClient, String("https://api.binance.com/api/v3/ticker/24hr?symbol=") + symbols[i]);
    int code = http.GET();
    if (code == 200) {
      StaticJsonDocument<512> doc;
      DeserializationError err = deserializeJson(doc, http.getString());
      if (!err) {
        float precio = safeAtof(doc["lastPrice"]          | "0");
        float cambio = safeAtof(doc["priceChangePercent"] | "0");
        if (precio > 0) {
          criptos[i].nombre   = nombres[i];
          criptos[i].precio   = "$" + formatearNumero(precio);
          criptos[i].cambio   = String(abs(cambio), 2) + "%";
          criptos[i].positivo = (cambio >= 0);
          ok++;
        }
      }
    } else {
      Serial.println("Cripto FAIL [" + String(symbols[i]) + "]: HTTP " + String(code));
    }
    http.end(); delay(200);
  }
  Serial.println("Cripto OK (" + String(ok) + "/3) BTC=" + criptos[0].precio);
}

void fetchDominancia() {
  if (WiFi.status() != WL_CONNECTED) return;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http; http.setTimeout(8000);
  http.begin(client, "https://pro-api.coinmarketcap.com/v1/global-metrics/quotes/latest");
  http.addHeader("X-CMC_PRO_API_KEY", CMC_KEY);
  int code = http.GET();
  if (code == 200) {
    StaticJsonDocument<2048> doc;
    deserializeJson(doc, http.getString());
    float dom    = doc["data"]["btc_dominance"]                       | 0.0f;
    float cambio = doc["data"]["btc_dominance_24h_percentage_change"] | 0.0f;
    btcDom       = String(dom, 2) + "%";
    btcDomCambio = String(abs(cambio), 2) + "%";
    btcDomPos    = cambio >= 0;
    Serial.println("BTC Dom OK: " + btcDom);
  } else {
    Serial.println("BTC Dom FAIL: HTTP " + String(code) + " " + http.getString().substring(0, 80));
  }
  http.end();
}

void fetchAcciones() {
  if (WiFi.status() != WL_CONNECTED) return;
  const char* symbols[] = {"TSLA","NVDA","MSFT","AAPL","GOOGL","SPY","QQQ","DIA","UUP"};
  int ok = 0;
  for (int i = 0; i < 9; i++) {
    WiFiClientSecure sslClient;
    sslClient.setInsecure();
    HTTPClient http; http.setTimeout(8000);
    http.begin(sslClient, String("https://finnhub.io/api/v1/quote?symbol=") + symbols[i] + "&token=" + FINNHUB_KEY);
    int code = http.GET();
    if (code == 200) {
      StaticJsonDocument<256> doc;
      DeserializationError err = deserializeJson(doc, http.getString());
      if (!err) {
        float precio = doc["c"]  | 0.0f;
        float cambio = doc["dp"] | 0.0f;
        acciones[i].nombre   = symbols[i];
        acciones[i].precio   = "$" + String(precio, 2);
        acciones[i].cambio   = String(abs(cambio), 2) + "%";
        acciones[i].positivo = (cambio >= 0);
        ok++;
      }
    } else {
      Serial.println("Acciones FAIL [" + String(symbols[i]) + "]: HTTP " + String(code));
    }
    http.end(); delay(200);
  }
  Serial.println("Acciones OK (" + String(ok) + "/9)");
}

void fetchForex() {
  if (WiFi.status() != WL_CONNECTED) return;
  WiFiClientSecure sslClient;
  sslClient.setInsecure();
  HTTPClient http;
  http.setTimeout(8000);
  http.begin(sslClient, "https://api.twelvedata.com/quote?symbol=EUR/USD,GBP/USD&apikey=" + String(TWELVEDATA_KEY));
  int code = http.GET();
  if (code == 200) {
    StaticJsonDocument<2048> doc;
    deserializeJson(doc, http.getString());

    const char* claves[]  = {"EUR/USD", "GBP/USD"};
    const char* nombres[] = {"EURUSD",  "GBPUSD"};

    for (int i = 0; i < 2; i++) {
      float precio = safeAtof(doc[claves[i]]["close"]          | "0");
      float cambio = safeAtof(doc[claves[i]]["percent_change"] | "0");
      forex[i].nombre   = nombres[i];
      forex[i].precio   = String(precio, 4);
      forex[i].cambio   = String(abs(cambio), 2) + "%";
      forex[i].positivo = (cambio >= 0);
    }
  }
  http.end();
  Serial.println(code == 200 ? String("Forex OK") : "Forex FAIL: HTTP " + String(code));
}

void fetchDolar() {
  if (WiFi.status() != WL_CONNECTED) return;
  WiFiClientSecure sslClient;
  sslClient.setInsecure();
  HTTPClient http; http.setTimeout(8000);
  http.begin(sslClient, "https://dolarapi.com/v1/dolares/blue");
  int code = http.GET();
  if (code == 200) {
    StaticJsonDocument<256> doc;
    deserializeJson(doc, http.getString());
    dolarBlue = "$" + String((float)(doc["venta"] | 0.0f), 0);
  }
  http.end();
  Serial.println(code == 200 ? "Dolar OK: " + dolarBlue : "Dolar FAIL: HTTP " + String(code));
}

void fetchNasa() {
  if (WiFi.status() != WL_CONNECTED) return;
  size_t heapLibre = ESP.getFreeHeap();
  Serial.println("NASA heap libre: " + String(heapLibre));
  // 35K mínimo para la conexión SSL de metadata (~2KB JSON); imagen necesita más
  if (heapLibre < 35000) {
    Serial.println("NASA SKIP: heap critico (" + String(heapLibre) + " bytes)");
    return;
  }

  String imgUrl = "";

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http; http.setTimeout(10000);
  // APOD se mudó a science.nasa.gov. _fields deja la respuesta en ~400 bytes.
  http.begin(client, "https://science.nasa.gov/wp-json/wp/v2/apod-basic?per_page=1&_fields=date,title,media_type,url,hdurl");
  int codeNasa = http.GET();
  Serial.println("NASA meta HTTP: " + String(codeNasa));
  if (codeNasa == 200) {
    DynamicJsonDocument doc(2048);
    DeserializationError err = deserializeJson(doc, http.getString());
    if (err || doc[0]["date"].isNull()) {
      Serial.println("NASA JSON err: " + String(err.c_str()));
      http.end();
      return;
    }
    String fechaAnterior = nasaFecha;
    nasaTitulo = doc[0]["title"].as<String>();
    nasaFecha  = doc[0]["date"].as<String>();
    // Si la fecha cambió, limpiar caché de URL para no reutilizar imagen vieja
    if (nasaFecha != fechaAnterior && fechaAnterior != "--") {
      nasaLastImgUrl = "";
      Serial.println("NASA: fecha cambio " + fechaAnterior + " -> " + nasaFecha + ", cache URL limpiado");
    }
    // hdurl es la imagen (en los videos, un cuadro del video); url es la página web
    String hd = doc[0]["hdurl"] | "";
    String baja = hd; baja.toLowerCase();
    if (baja.endsWith(".jpg") || baja.endsWith(".jpeg") || baja.endsWith(".png") || baja.endsWith(".gif")) {
      imgUrl       = hd;
      nasaVideoUrl = "";
    } else {
      nasaVideoUrl = doc[0]["url"] | "";
    }
    Serial.println("NASA meta OK: " + nasaTitulo);
  } else {
    Serial.println("NASA meta FAIL");
  }
  http.end();

  if (imgUrl != "") nasaLastImgUrl = imgUrl;
  else imgUrl = nasaLastImgUrl;
  if (imgUrl == "") return;

  // El JPEG necesita ~40-60KB de buffer + otra conexión SSL: verificar heap antes de intentar
  if (ESP.getFreeHeap() < 65000) {
    Serial.println("NASA img SKIP: heap insuf. para JPEG (" + String(ESP.getFreeHeap()) + " bytes) - fecha/titulo ya actualizados");
    return;
  }

  WiFiClientSecure client2;
  client2.setInsecure();
  HTTPClient http2; http2.setTimeout(15000);
  String proxy = "https://images.weserv.nl/?url=" + imgUrl + "&w=320&h=188&fit=cover&output=jpg&q=75";
  Serial.println("NASA img URL: " + proxy);
  http2.begin(client2, proxy);
  http2.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  int code2 = http2.GET();
  Serial.println("NASA img HTTP: " + String(code2));
  if (code2 == 200) {
    int contentLen = http2.getSize();
    size_t MAX_JPEG = (contentLen > 0 && contentLen < 60000) ? contentLen : 40000;
    uint8_t* buf = (uint8_t*)malloc(MAX_JPEG);
    if (!buf) {
      Serial.println("NASA img FAIL: malloc fallo");
    } else {
      WiFiClient* stream = http2.getStreamPtr();
      size_t total = 0;
      uint32_t lastByteMs = millis();
      while ((http2.connected() || stream->available()) && total < MAX_JPEG) {
        size_t avail = stream->available();
        if (avail > 0) {
          size_t toRead = min(avail, MAX_JPEG - total);
          int r = stream->readBytes(buf + total, toRead);
          if (r <= 0) break;
          total += r;
          lastByteMs = millis();
        } else {
          if (millis() - lastByteMs > 3000) break;  // 3s sin bytes => fin
          delay(5);
        }
      }
      Serial.println("NASA img bytes leidos: " + String(total));
      if (total > 1000) {
        if (nasaJpeg) free(nasaJpeg);
        nasaJpeg    = buf;
        nasaJpegLen = total;
        Serial.println("NASA img OK: " + String(total) + " bytes");
      } else {
        free(buf);
        Serial.println("NASA img FAIL: datos insuficientes " + String(total));
      }
    }
  } else {
    Serial.println("NASA img FAIL: HTTP " + String(code2));
  }
  http2.end();
}


// ═══════════════════════════════════════════════════════
// BRILLO ADAPTATIVO
// ═══════════════════════════════════════════════════════
#ifdef USE_ADAPTIVE_BRIGHTNESS

// Lee el LDR (8 muestras promediadas) y devuelve un % de brillo (8–95).
// El CYD tiene el LDR en un divisor resistivo: más luz → ADC más bajo.
// Si el brillo sube cuando debería bajar, invertir los extremos del map().
float ldrLeer() {
  int sum = 0;
  for (int i = 0; i < 8; i++) { sum += analogRead(LDR_PIN); delay(1); }
  int raw = sum / 8;
  return (float)constrain(map(raw, 300, 3700, 95, 8), 8, 95);
}

// Llamar desde loop() cada iteración; actúa solo cada 500 ms.
// Aplica: target = LDR% + offset_usuario → interpolación suave → PWM.
// Aplica el brillo sin interpolación — para respuesta inmediata al toque manual.
void aplicarBrilloInmediato() {
  float target = constrain(ldrBrightPct + (float)userBrightOffset, 5.0f, 100.0f);
  currentBrightPct = target;
  BL_WRITE((int)map((int)currentBrightPct, 0, 100, 10, 255));
}

void tickBrillo() {
  if (millis() - lastBrightMs < 500) return;
  lastBrightMs = millis();
  ldrBrightPct = ldrLeer();
  // Si el ambiente cambió >20% desde el último ajuste manual, fade offset → 0 (1 punto cada 500ms)
  if (userBrightOffset != 0 && abs(ldrBrightPct - ldrBaseAtAdjust) > 20.0f) {
    userBrightOffset += (userBrightOffset > 0) ? -1 : 1;
  }
  float target = constrain(ldrBrightPct + (float)userBrightOffset, 5.0f, 100.0f);
  currentBrightPct += (target - currentBrightPct) * 0.15f;
  BL_WRITE((int)map((int)currentBrightPct, 0, 100, 10, 255));
}

void dibujarBrilloUI() {
  // Sin fillRect global — cada elemento usa setTextColor(fg, bg) para su propio fondo.
  // Fila 1: - y + (estáticos, setTextColor con bg evita parpadeo)
  setFont(FONT_LARGE);
  tft.setTextColor(COLOR_WHITE, COLOR_BG);
  tft.setCursor(253, 135); tft.print("-");
  tft.setCursor(293, 135); tft.print("+");

  // Fila 2: AUTO (cambia color según modo)
  bool esAuto = (userBrightOffset == 0);
  setFont(FONT_TINY);
  tft.setTextColor(esAuto ? COLOR_WHITE : 0xC618, COLOR_BG);
  tft.setCursor(250, 170); tft.print("AUTO");

  // Porcentaje (variable: "8%" a "100%") — limpiar zona fija para evitar sobrantes
  char buf[6]; sprintf(buf, "%d%%", (int)currentBrightPct);
  tft.fillRect(290, 168, 28, 10, COLOR_BG);             // solo 28×10px, mínimo necesario
  tft.setTextColor(COLOR_WHITE, COLOR_BG);
  tft.setCursor(302 - (int)strlen(buf) * 3, 170);
  tft.print(buf);
}

// Detecta toques en el strip de brillo; llama solo cuando pantallaActiva==1.
// Devuelve true si consumió el evento (para no pasarlo a leerToqueNav).
bool manejarToqueBrillo() {
  if (!touch.tirqTouched() || !touch.touched()) return false;
  if (millis() - lastBrightTouch < 150) return false;   // debounce corto: respuesta rápida al mantener
  TS_Point p = touch.getPoint();
  int tx = map(p.x, 200, 3800, 0, SCREEN_W);
  int ty = map(p.y, 200, 3800, 0, SCREEN_H);
  // Zonas de toque amplias:
  //   MINUS : x=195-260 / y=128-163  →  65×35px  (arriba izquierda)
  //   PLUS  : x=260-320 / y=128-163  →  60×35px  (arriba derecha)
  //   AUTO  : x=195-320 / y=163-197  → 125×34px  (franja inferior completa)
  if (tx < 195 || ty < 128 || ty >= 197) return false;
  lastBrightTouch = millis();
  if (ty >= 163) {
    userBrightOffset = 0;
    ldrBaseAtAdjust  = ldrBrightPct;
  } else if (tx < 282) {
    userBrightOffset = constrain(userBrightOffset - 5, -95, 95);
    ldrBaseAtAdjust  = ldrBrightPct;
  } else {
    userBrightOffset = constrain(userBrightOffset + 5, -95, 95);
    ldrBaseAtAdjust  = ldrBrightPct;
  }
  aplicarBrilloInmediato();  // sin interpolación → respuesta instantánea, sin inercia
  dibujarBrilloUI();
  return true;
}

#endif  // USE_ADAPTIVE_BRIGHTNESS

// Detecta toque en el área del reloj: mitad izq → color anterior, mitad der → siguiente.
void manejarToqueReloj() {
  if (!touch.tirqTouched() || !touch.touched()) return;
  if (millis() - lastTouch < TOUCH_DEBOUNCE) return;
  TS_Point p = touch.getPoint();
  int tx = map(p.x, 200, 3800, 0, SCREEN_W);
  int ty = map(p.y, 200, 3800, 0, SCREEN_H);
  if (ty < 0 || ty >= 100) return;  // solo dentro del sprite del reloj
  lastTouch = millis();
  if (tx < SCREEN_W / 2)
    clockColorIdx = (clockColorIdx - 1 + NUM_CLOCK_COLORS) % NUM_CLOCK_COLORS;
  else
    clockColorIdx = (clockColorIdx + 1) % NUM_CLOCK_COLORS;
  // Redibujar sprite del reloj inmediatamente con el nuevo color
  struct tm t;
  if (getLocalTime(&t)) {
    clockSprite.setBitmapColor(coloresReloj[clockColorIdx].color, COLOR_BG);
    clockSprite.fillSprite(0);
    clockSprite.setTextColor(1, 0);
    char hora[9];
    sprintf(hora, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
    setFont(clockSprite, 48);
    clockSprite.setCursor(16, 26);
    clockSprite.print(hora);
    clockSprite.pushSprite(0, 0);
  }
  // Feedback: nombre del color durante ~1 segundo
  tft.fillRect(0, 100, SCREEN_W, 18, COLOR_BG);
  setFont(FONT_SMALL);
  tft.setTextColor(coloresReloj[clockColorIdx].color, COLOR_BG);
  tft.setCursor(10, 102);
  tft.print(coloresReloj[clockColorIdx].nombre);
  // Actualizar nav bar con el nuevo color de acento
  dibujarNav();
}


// ═══════════════════════════════════════════════════════
// DRAW FUNCTIONS
// ═══════════════════════════════════════════════════════

void dibujarReloj(const String& climaLocal, const struct tm& t) {
  clockSprite.setBitmapColor(coloresReloj[clockColorIdx].color, COLOR_BG);
  clockSprite.fillSprite(0);
  clockSprite.setTextColor(1, 0);
  char hora[9];
  sprintf(hora, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
  setFont(clockSprite, 48); // Tamaño de fuente seleccionada aca 40 px
  clockSprite.setCursor(16, 26);  // Posicion en sprite de 320x100
  clockSprite.print(hora);
  clockSprite.pushSprite(0, 0);

  tft.fillRect(0, 100, SCREEN_W, 18, COLOR_BG);  // limpia zona de feedback de color

  // Fecha — padding limitado a x=245 para no pisar el widget de brillo (x=248)
  tft.setTextColor(COLOR_WHITE, COLOR_BG); setFont(FONT_MEDIUM);
  char fecha[40];
  sprintf(fecha, "%s %d %s %d",
    diasSemana[t.tm_wday], t.tm_mday, meses[t.tm_mon], t.tm_year + 1900);
  tft.setTextPadding(235);
  tft.drawString(fecha, 10, 135);

  // Ciudad + Temperatura
  tft.setTextColor(COLOR_WHITE, COLOR_BG); setFont(FONT_MEDIUM);
  tft.setTextPadding(235);
  tft.drawString((ciudadActual + " " + climaLocal).c_str(), 10, 168);
  tft.setTextPadding(0);
  setFont(FONT_SMALL);

#ifdef USE_ADAPTIVE_BRIGHTNESS
  dibujarBrilloUI();  // siempre redibujar: sin fillRect grande, costo mínimo, signos siempre visibles
#endif
}

void dibujarClima() {
  tft.fillRect(0, 0, SCREEN_W, CONTENT_H, COLOR_BG);
  tft.setTextColor(COLOR_CYAN, COLOR_BG); setFont(FONT_SMALL);  // Silkscreen: encabezado clima
  tft.setCursor(5, 12); tft.print(ciudadActual + " ");
  tft.setTextColor(COLOR_WHITE, COLOR_BG); tft.print(climaTemp);
  tft.setTextColor(COLOR_MUTED, COLOR_BG);
  tft.print(" " + climaDesc + " H:" + climaHumedad + " V:" + climaViento);
  tft.drawLine(0, 23, SCREEN_W, 23, COLOR_CYAN);
  tft.setTextColor(COLOR_CYAN, COLOR_BG);
  tft.setCursor(75, 38); tft.print("-- PRONOSTICO EXTENDIDO --");
  tft.drawLine(0, 50, SCREEN_W, 50, COLOR_NAV_BG);

  int colW = 106;
  for (int i = 0; i < 3; i++) {
    int x = i * colW + 4;
    if (i > 0) tft.drawLine(i * colW, 52, i * colW, CONTENT_H, COLOR_NAV_BG);
    if (!pronostico[i].valido) continue;
    int y = 54, lh = 18;
    tft.setTextColor(COLOR_CYAN, COLOR_BG); tft.setCursor(x, y);
    tft.print(pronostico[i].nombre + " " + pronostico[i].fecha); y += lh;
    tft.setTextColor(0xFD20, COLOR_BG); tft.setCursor(x, y);
    tft.print("Max: " + String(pronostico[i].tempMax, 0) + "C"); y += lh;
    tft.setTextColor(0x07FF, COLOR_BG); tft.setCursor(x, y);
    tft.print("Min: " + String(pronostico[i].tempMin, 0) + "C"); y += lh;
    tft.setTextColor(COLOR_WHITE, COLOR_BG); tft.setCursor(x, y);
    String desc = pronostico[i].desc;
    if (desc.length() > 13) desc = desc.substring(0, 12) + ".";
    tft.print(desc); y += lh;
    tft.setTextColor(pronostico[i].lluvia > 30 ? COLOR_BLUE : COLOR_MUTED, COLOR_BG);
    tft.setCursor(x, y); tft.print("Lluv: " + String(pronostico[i].lluvia) + "%"); y += lh;
    tft.setTextColor(COLOR_MUTED, COLOR_BG);
    tft.setCursor(x, y); tft.print("Hum: " + String(pronostico[i].humedad) + "%"); y += lh;
    tft.setCursor(x, y); tft.print("Vnt: " + String(pronostico[i].viento * 3.6f, 0) + "km/h");
  }
}

void dibujarCotizaciones() {
  tft.fillRect(0, 0, SCREEN_W, CONTENT_H, COLOR_BG);
  tft.drawLine(160, 0, 160, CONTENT_H, COLOR_NAV_BG);
  tft.drawLine(0, 100, SCREEN_W, 100, COLOR_NAV_BG);
  int lh = 14;

  int y = 2;
  tft.setTextColor(COLOR_CYAN, COLOR_BG); setFont(FONT_SMALL);  // Silkscreen: datos cotizaciones
  tft.setCursor(2, y); tft.print("-- CRIPTO --"); y += lh;
  for (int i = 0; i < 3; i++) {
    tft.setTextColor(COLOR_WHITE, COLOR_BG);
    tft.setCursor(2, y);  tft.print(criptos[i].nombre);
    tft.setCursor(32, y); tft.print(criptos[i].precio);
    tft.setTextColor(criptos[i].positivo ? 0x07E0 : 0xF800, COLOR_BG);
    tft.setCursor(95, y); tft.print(criptos[i].positivo ? "+" : "-"); tft.print(criptos[i].cambio);
    y += lh;
  }
  tft.setTextColor(COLOR_WHITE, COLOR_BG); tft.setCursor(2, y);
  tft.print("BTC.D "); tft.print(btcDom);
  tft.setTextColor(btcDomPos ? 0x07E0 : 0xF800, COLOR_BG);
  tft.setCursor(95, y); tft.print(btcDomPos ? "+" : "-"); tft.print(btcDomCambio);

  y = 2;
  tft.setTextColor(COLOR_CYAN, COLOR_BG);
  tft.setCursor(163, y); tft.print("-- ACCIONES --"); y += lh;
  for (int i = 0; i < 5; i++) {
    tft.setTextColor(COLOR_WHITE, COLOR_BG);
    tft.setCursor(163, y); tft.print(acciones[i].nombre);
    tft.setCursor(205, y); tft.print(acciones[i].precio);
    tft.setTextColor(acciones[i].positivo ? 0x07E0 : 0xF800, COLOR_BG);
    tft.setCursor(260, y); tft.print(acciones[i].positivo ? "+" : "-"); tft.print(acciones[i].cambio);
    y += lh;
  }

  y = 104;
  tft.setTextColor(COLOR_CYAN, COLOR_BG);
  tft.setCursor(2, y); tft.print("-- INDICES (ETF) --"); y += lh;
  for (int i = 5; i < 9; i++) {
    tft.setTextColor(COLOR_WHITE, COLOR_BG);
    tft.setCursor(2, y);  tft.print(acciones[i].nombre);
    tft.setCursor(35, y); tft.print(acciones[i].precio);
    tft.setTextColor(acciones[i].positivo ? 0x07E0 : 0xF800, COLOR_BG);
    tft.setCursor(95, y); tft.print(acciones[i].positivo ? "+" : "-"); tft.print(acciones[i].cambio);
    y += lh;
  }

  y = 104;
  tft.setTextColor(COLOR_CYAN, COLOR_BG);
  tft.setCursor(163, y); tft.print("-- FOREX --"); y += lh;
  for (int i = 0; i < 2; i++) {
    tft.setTextColor(COLOR_WHITE, COLOR_BG);
    tft.setCursor(163, y); tft.print(forex[i].nombre);
    tft.setCursor(215, y); tft.print(forex[i].precio);
    tft.setTextColor(forex[i].positivo ? 0x07E0 : 0xF800, COLOR_BG);
    tft.setCursor(263, y); tft.print(forex[i].positivo ? "+" : "-"); tft.print(forex[i].cambio);
    y += lh;
  }
  y += 14;
  tft.setTextColor(COLOR_CYAN, COLOR_BG); tft.setCursor(163, y); tft.print("-- ARS --"); y += lh;
  tft.setTextColor(COLOR_WHITE, COLOR_BG); tft.setCursor(163, y);
  tft.print("Dolar Blue " + dolarBlue);
}

void dibujarNasa() {
  tft.fillRect(0, 0, SCREEN_W, CONTENT_H, COLOR_BG);

  if (nasaJpeg && nasaJpegLen > 0) {
    TJpgDec.setJpgScale(1);
    TJpgDec.setSwapBytes(true);
    TJpgDec.setCallback(tftOutput);
    TJpgDec.drawJpg(0, 0, nasaJpeg, nasaJpegLen);
  } else if (nasaVideoUrl != "") {
    tft.setTextColor(COLOR_MUTED, COLOR_BG); setFont(FONT_SMALL);  // Silkscreen: label video
    tft.setCursor(10, 90);  tft.print("Video del dia:");
    String url = nasaVideoUrl;
    if (url.length() > 46) url = url.substring(0, 43) + "...";
    tft.setTextColor(COLOR_CYAN, COLOR_BG);
    tft.setCursor(10, 106); tft.print(url);
  }

  tft.fillRect(0, 188, SCREEN_W, 12, COLOR_BG);
  tft.setTextColor(COLOR_WHITE, COLOR_BG); setFont(FONT_SMALL);  // Silkscreen: título NASA
  String fechaF = nasaFecha.substring(8,10) + "/" + nasaFecha.substring(5,7) + "/" + nasaFecha.substring(0,4);
  String titulo = nasaTitulo;
  if (titulo.length() > 29) titulo = titulo.substring(0, 26) + "...";
  tft.setCursor(5, 190);
  tft.print(titulo + " | NASA APOD " + fechaF);
}

void dibujarNav() {
  if (pantallaActiva == 0) return;  // ESPY es pantalla completa, sin barra
  tft.fillRect(0, CONTENT_H, SCREEN_W, NAV_H, COLOR_NAV_BG);
  const char* labels[] = {"ESPY","INICIO","CLIMA","MERCADO","APOD"};
  for (int i = 0; i < 5; i++) {
    int x = i * 64;
    uint16_t accent = coloresReloj[clockColorIdx].color;
    if (i == pantallaActiva) {
      tft.fillRect(x, CONTENT_H, 64, NAV_H, accent);
      tft.setTextColor(COLOR_BG, accent);
    } else {
      tft.setTextColor(COLOR_WHITE, COLOR_NAV_BG);
    }
    setFont(FONT_SMALL);  // Silkscreen: etiquetas de navegación
    tft.setCursor(x + (64 - strlen(labels[i]) * 6) / 2, CONTENT_H + 15);
    tft.print(labels[i]);
  }
  tft.drawLine(0, CONTENT_H, SCREEN_W, CONTENT_H, coloresReloj[clockColorIdx].color);
}

int leerToqueNav() {
  if (!touch.tirqTouched() || !touch.touched()) return -1;
  if (millis() - lastTouch < TOUCH_DEBOUNCE) return -1;
  TS_Point p = touch.getPoint();
  int x = map(p.x, 200, 3800, 0, SCREEN_W);
  int y = map(p.y, 200, 3800, 0, SCREEN_H);
  if (y >= CONTENT_H) { lastTouch = millis(); return x / 64; }
  return -1;
}

void dibujarPantallaActiva() {
  switch (pantallaActiva) {
    case 0: dibujarEspy();          break;
    case 1: break;  // INICIO: gestionado por taskClock
    case 2: dibujarClima();         break;
    case 3: dibujarCotizaciones();  break;
    case 4: dibujarNasa();          break;
  }
}


// ═══════════════════════════════════════════════════════
// TASK CLOCK — Core 1, prioridad 10
// ═══════════════════════════════════════════════════════
void taskClock(void* param) {
  while (true) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (pantallaActiva != 1) continue;
    struct tm t;
    if (!getLocalTime(&t)) continue;
    dibujarReloj(climaTemp, t);
  }
}


// ═══════════════════════════════════════════════════════
// TASK BACKGROUND — Core 0, prioridad 1
// Un fetch cada 8s en orden rotativo
// ═══════════════════════════════════════════════════════
#define GEOIP_EACH 225  // cada ~4hs (225 ciclos * 64s) — respeta límite gratuito de Google (50 req/día)

// Arranca HTTP + mDNS + UDP + geolocalización. Idempotente: se llama al conectar.
void iniciarServicios() {
  if (serviciosIniciados || WiFi.status() != WL_CONNECTED) return;
  serviciosIniciados = true;
  MDNS.begin("espy");
  MDNS.addService("http", "tcp", 80);
  iniciarUDP();
  Serial.println("Servicios iniciados. IP: " + WiFi.localIP().toString());
  fetchGeoIPGoogle();   // ubicación precisa de la red actual (con fallback por IP)
}

// Reintenta WiFi cuando se cae / no hay red guardada, y reinicia servicios al volver.
void mantenerWiFi() {
  if (WiFi.status() == WL_CONNECTED) {
    desconectadoDesde = 0;
    if (!redRegistrada) {
      redRegistrada = true;
      String s = WiFi.SSID();
      if (s.length()) guardarRed(s, WiFi.psk());
    }
    if (!serviciosIniciados) {
      configTime(GMT_OFFSET, 0, NTP_SERVER);
      iniciarServicios();
      fetchInicialPendiente = true;
    }
    if (!ntpSincronizado) {
      struct tm t;
      if (getLocalTime(&t, 0)) ntpSincronizado = true;
    }
    return;
  }
  // Sin conexión: reintentar redes guardadas. El AP "espy-setup" sigue encendido todo el tiempo.
  redRegistrada = false;
  static bool buscando = false;
  if (!buscando && millis() - ultimoReintentoWiFi > 30000) {
    ultimoReintentoWiFi = millis();
    // Si alguien está conectado al AP, no tocar el canal Wi-Fi (lo desconectaría).
    if (WiFi.softAPgetStationNum() == 0) {
      Serial.println("WiFi caido, buscando redes guardadas...");
      WiFi.scanNetworks(true);      // en segundo plano: el panel sigue respondiendo
      buscando = true;
    }
  }
  if (buscando && WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
    buscando = false;
    conectarVisible(WiFi.scanComplete());
  }
  // La conexión se perdió: si vuelve, mDNS/UDP deben rearmarse
  if (serviciosIniciados) {
    udpDiscovery.stop();
    MDNS.end();
    serviciosIniciados = false;
  }
}

void ejecutarBarridoInicial() {
  fetchClima();      vTaskDelay(pdMS_TO_TICKS(300));
  fetchPronostico(); vTaskDelay(pdMS_TO_TICKS(300));
  fetchCripto();     vTaskDelay(pdMS_TO_TICKS(300));
  fetchDominancia(); vTaskDelay(pdMS_TO_TICKS(300));
  fetchAcciones();   vTaskDelay(pdMS_TO_TICKS(300));
  fetchForex();      vTaskDelay(pdMS_TO_TICKS(300));
  fetchDolar();      vTaskDelay(pdMS_TO_TICKS(300));
  fetchNasa();
  climaNeedsRedraw = preciosNeedsRedraw = nasaNeedsRedraw = true;
}

#define RONDA_MS        (5UL * 60UL * 1000UL)   // entre rondas, MQTT queda conectado
#define RONDAS_PRONOSTICO 6     // cada ~30 min
#define RONDAS_NASA      12     // cada ~60 min
#define RONDAS_GEOIP     48     // cada ~4 h (límite gratuito de Google)

static void rondaDeDatos(uint32_t ronda) {
  if (ronda % RONDAS_GEOIP == 0) fetchGeoIPGoogle();
  fetchClima();      climaNeedsRedraw   = true;
  fetchCripto();     preciosNeedsRedraw = true;
  fetchDominancia();
  fetchAcciones();
  fetchForex();
  fetchDolar();      preciosNeedsRedraw = true;
  if (ronda % RONDAS_PRONOSTICO == 0) { fetchPronostico(); climaNeedsRedraw = true; }

  // NASA: cada hora, o antes si falta la imagen o la guardada no es de hoy
  bool nasaEsHoy = false;
  if (nasaFecha != "--") {
    time_t now = time(nullptr);
    struct tm* lt = localtime(&now);
    char todayStr[11];
    sprintf(todayStr, "%04d-%02d-%02d", lt->tm_year+1900, lt->tm_mon+1, lt->tm_mday);
    nasaEsHoy = (nasaFecha == String(todayStr));
  }
  if (ronda % RONDAS_NASA == 0 || nasaTitulo == "--" || nasaJpegLen == 0 || (!nasaEsHoy && ronda % 2 == 0)) {
    fetchNasa();
    nasaNeedsRedraw = true;
  }
}

void taskBackground(void* param) {
  uint32_t ronda = 0, ultimaRonda = 0;
  while (true) {
    vTaskDelay(pdMS_TO_TICKS(FETCH_INTERVAL));
    if (WiFi.status() != WL_CONNECTED) continue;
    if (WiFi.softAPgetStationNum() > 0) continue;   // alguien configurando: toda la radio y memoria para el panel
    if (!fetchInicialPendiente && millis() - ultimaRonda < RONDA_MS) continue;

    pedirRed();
    if (fetchInicialPendiente) {
      fetchInicialPendiente = false;
      ejecutarBarridoInicial();
    } else {
      rondaDeDatos(++ronda);
    }
    liberarRed();
    ultimaRonda = millis();
    Serial.printf("Ronda de datos lista. Heap %u, pila libre %u\n", ESP.getFreeHeap(), (unsigned)uxTaskGetStackHighWaterMark(NULL));
  }
}


// ═══════════════════════════════════════════════════════
// SETUP
// ═══════════════════════════════════════════════════════
void setup() {
  Serial.begin(115200);
  pinMode(BOOT_PIN, INPUT_PULLUP);

  tft.init();
  tft.invertDisplay(1);
  tft.setRotation(1);
  tft.fillScreen(COLOR_BG);


  // Control PWM del backlight
  BL_ATTACH();
#ifdef USE_ADAPTIVE_BRIGHTNESS
  currentBrightPct = ldrLeer();    // arrancar con lectura real del LDR
  BL_WRITE((int)map((int)currentBrightPct, 0, 100, 10, 255));
#else
  BL_WRITE(100);               // brillo fijo — activo solo si USE_ADAPTIVE_BRIGHTNESS está comentado
#endif

  #ifdef USE_SILKSCREEN_FONTS
    Serial.println("Silkscreen fonts cargadas desde PROGMEM");
  #endif

  touchSPI.begin(25, 39, 32, TOUCH_CS_PIN);
  touch.begin(touchSPI);
  touch.setRotation(1);

  clockSprite.setColorDepth(1);        // 1 bit = 4 KB (16 bits eran 64 KB y el TLS se quedaba sin memoria)
  clockSprite.createSprite(320, 100);
  TJpgDec.setJpgScale(1);
  TJpgDec.setSwapBytes(true);
  TJpgDec.setCallback(tftOutput);

  // Cargar última ubicación conocida de preferences
  Preferences prefs;
  prefs.begin("espy", true);  // read-only
  ciudadActual = prefs.getString("ciudad", "--");
  latActual    = prefs.getDouble("lat", 0.0);
  lonActual    = prefs.getDouble("lon", 0.0);
  prefs.end();
  Serial.println("Ubicación guardada: " + ciudadActual);

  conectarWiFi();
  if (WiFi.status() == WL_CONNECTED) {
    sincronizarNTP();
    iniciarServicios();   // HTTP + UDP + mDNS + geolocalización
    fetchInicialPendiente = true;   // barrido completo lo hace la task de fondo
  }
  // Si no hay WiFi: loop() sigue reintentando y arranca todo apenas conecte.

  tft.fillScreen(COLOR_BG);
  dibujarPantallaActiva();
  dibujarNav();

  xTaskCreatePinnedToCore(taskBackground, "bg", 20480, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(taskClock,      "clock",  6144, NULL, 10, NULL, 1);
  iniciarMqtt();   // conecta solo cuando haya Wi-Fi + hora NTP; reintenta con backoff
}


// ═══════════════════════════════════════════════════════
// ÓRDENES REMOTAS (MQTT) — se ejecutan siempre desde loop()
// ═══════════════════════════════════════════════════════
#define PANTALLA_MENSAJE 5          // pantalla temporal, no está en la barra de navegación
char     mensajeTexto[201] = "";
uint32_t mensajeHastaMs    = 0;     // 0 = hasta que se toque la pantalla
int      pantallaAntesMensaje = 1;

void cambiarPantalla(int nav) {
  if (nav < 0 || nav > 4) return;
  pantallaActiva = nav;
  tft.fillScreen(COLOR_BG);   // limpia todo incluyendo el área de nav anterior
  if (nav == 0) {
    // ESPY: el próximo loop dibuja la cara, sin nav
  } else if (nav == 1) {
    struct tm t;
    if (getLocalTime(&t)) dibujarReloj(climaTemp, t);
    dibujarNav();
  } else {
    dibujarPantallaActiva();
    dibujarNav();
  }
}

void dibujarMensaje() {
  tft.fillScreen(COLOR_BG);
  tft.setTextColor(COLOR_CYAN, COLOR_BG); setFont(FONT_MEDIUM);
  tft.setCursor(10, 10); tft.print("MENSAJE");
  tft.drawLine(0, 34, SCREEN_W, 34, COLOR_CYAN);

  // Texto con corte por palabras; medimos con la fuente activa.
  tft.setTextColor(COLOR_WHITE, COLOR_BG); setFont(FONT_NORMAL);
  const int margen = 10, anchoMax = SCREEN_W - 2 * margen;
  const int alto = tft.fontHeight() + 4;
  int y = 46;
  String linea = "", palabra = "";
  auto volcar = [&]() {
    if (y + alto <= 222 && linea.length()) { tft.setCursor(margen, y); tft.print(linea); }
    y += alto; linea = "";
  };
  for (size_t i = 0; ; i++) {
    char c = mensajeTexto[i];
    if (c == ' ' || c == 0) {
      if (palabra.length()) {
        String prueba = linea.length() ? linea + " " + palabra : palabra;
        if (tft.textWidth(prueba) <= anchoMax) linea = prueba;
        else { volcar(); linea = palabra; }
        palabra = "";
      }
      if (c == 0) break;
    } else {
      palabra += c;
      while (tft.textWidth(palabra) > anchoMax && palabra.length() > 1) {   // palabra más larga que la línea
        String resto = palabra.substring(palabra.length() - 1);
        palabra.remove(palabra.length() - 1);
        if (linea.length()) volcar();
        linea = palabra; volcar();
        palabra = resto;
      }
    }
  }
  if (linea.length()) volcar();

  tft.setTextColor(COLOR_MUTED, COLOR_BG); setFont(FONT_TINY);
  tft.setCursor(10, 228); tft.print("toca la pantalla para cerrar");
}

void mostrarMensaje(const char* utf8, uint32_t segundos) {
  plegarAscii(utf8, mensajeTexto, sizeof(mensajeTexto));
  if (!mensajeTexto[0]) return;
  mensajeHastaMs = segundos ? millis() + segundos * 1000UL : 0;
  if (pantallaActiva != PANTALLA_MENSAJE) pantallaAntesMensaje = pantallaActiva;
  pantallaActiva = PANTALLA_MENSAJE;
  dibujarMensaje();
}

void cerrarMensaje() {
  int vuelta = (pantallaAntesMensaje >= 0 && pantallaAntesMensaje <= 4) ? pantallaAntesMensaje : 1;
  cambiarPantalla(vuelta);
}

// Vacía la cola que llena la task MQTT y aplica cada orden.
void procesarComandosRemotos() {
  if (!colaCmdRemoto) return;
  CmdRemoto m;
  while (xQueueReceive(colaCmdRemoto, &m, 0) == pdTRUE) {
    StaticJsonDocument<512> doc;
    if (deserializeJson(doc, m.data)) { Serial.println("MQTT: JSON invalido"); continue; }

    if (doc.containsKey("animation")) {
      const char* anim = doc["animation"] | "";
      const char* task = doc["task"]      | "";
      if (!aplicarAnimacion(anim, task, doc["duration"] | 0, doc["oneshot"] | false))
        Serial.println("MQTT: animacion desconocida");
    }

    if (doc.containsKey("screen")) {
      int destino = -1;
      if (doc["screen"].is<int>()) destino = doc["screen"].as<int>();
      else {
        String n = doc["screen"].as<String>(); n.toLowerCase();
        if      (n == "espy")                    destino = 0;
        else if (n == "inicio" || n == "home")   destino = 1;
        else if (n == "clima")                   destino = 2;
        else if (n == "mercado")                 destino = 3;
        else if (n == "apod")                    destino = 4;
      }
      if (destino >= 0 && destino <= 4 && destino != pantallaActiva) cambiarPantalla(destino);
    }

    if (doc.containsKey("text")) {
      const char* txt = doc["text"] | "";
      mostrarMensaje(txt, doc["seconds"] | 15);
    }
    mqttPublicarYa = true;   // la task publica el estado nuevo como acuse
  }
}


// ═══════════════════════════════════════════════════════
// LOOP — touch + redibujo cuando llegan datos nuevos
// ═══════════════════════════════════════════════════════
void loop() {
  tickBotonWiFi();
  procesarWiFiPendiente();
  mantenerWiFi();
  tickHttpServer(); dnsPortal.processNextRequest();   // siempre: sirve el portal de Wi-Fi también por el AP propio
  if (serviciosIniciados) tickUDP();
  procesarComandosRemotos();
#ifdef USE_ADAPTIVE_BRIGHTNESS
  tickBrillo();
#endif

  // ── Reinicio diario a las 4:00 AM ─────────────────────────
  if (ntpSincronizado) {
    struct tm tNow;
    if (getLocalTime(&tNow)) {
      if (tNow.tm_hour == 4 && tNow.tm_min == 0 && tNow.tm_sec < 2) {
        Serial.println("Reinicio diario programado - 4:00 AM");
        delay(500);
        ESP.restart();
      }
    }
  }

  // ── Mensaje remoto: se cierra al tocar o al vencer el tiempo ──
  if (pantallaActiva == PANTALLA_MENSAJE) {
    bool toque = touch.tirqTouched() && touch.touched() && millis() - lastTouch > TOUCH_DEBOUNCE;
    if (toque) lastTouch = millis();
    if (toque || (mensajeHastaMs && (int32_t)(millis() - mensajeHastaMs) >= 0)) cerrarMensaje();
    vTaskDelay(pdMS_TO_TICKS(50));
    return;
  }

  // ── Tab ESPY: pantalla completa, toque izquierdo → INICIO ──
  if (pantallaActiva == 0) {
    dibujarEspy();
    if (touch.tirqTouched() && touch.touched() && millis() - lastTouch > TOUCH_DEBOUNCE) {
      TS_Point p = touch.getPoint();
      int x = map(p.x, 200, 3800, 0, SCREEN_W);
      lastTouch = millis();
      if (x > SCREEN_W * 2 / 3) {       // tercio derecho → INICIO con nav
        pantallaActiva = 1;
        tft.fillScreen(COLOR_BG);
        struct tm t;
        if (getLocalTime(&t)) dibujarReloj(climaTemp, t);
        dibujarNav();
      }
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    return;
  }

  // ── Otros tabs: redibujo por datos nuevos ──────────────────
  if (climaNeedsRedraw && pantallaActiva == 2) {
    climaNeedsRedraw = false;
    dibujarClima(); dibujarNav();
  }
  if (preciosNeedsRedraw && pantallaActiva == 3) {
    preciosNeedsRedraw = false;
    dibujarCotizaciones(); dibujarNav();
  }
  if (nasaNeedsRedraw && pantallaActiva == 4) {
    nasaNeedsRedraw = false;
    dibujarNasa(); dibujarNav();
  }

  // ── Brillo: toques en el strip inferior derecho del reloj ──
#ifdef USE_ADAPTIVE_BRIGHTNESS
  if (pantallaActiva == 1) manejarToqueBrillo();
#endif

  // ── Color del reloj: toque en el área del sprite ──────────
  if (pantallaActiva == 1) manejarToqueReloj();

  // ── Navegación por barra ───────────────────────────────────
  int nav = leerToqueNav();
  if (nav >= 0 && nav < 5 && nav != pantallaActiva) {
    cambiarPantalla(nav);
  }

  vTaskDelay(pdMS_TO_TICKS(50));
}
