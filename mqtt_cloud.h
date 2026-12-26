// ── mqtt_cloud.h ──────────────────────────────────────
// Cliente MQTT sobre TLS (EMQX Cloud Serverless). Funciona desde cualquier
// Wi-Fi: la placa sale a internet, no depende de la red de la PC.
//
//   Suscribe:  espy/<id>/cmd     (QoS 1)  órdenes en JSON
//   Publica:   espy/<id>/estado  (retenido) estado + "online" (LWT → offline)
//
// Órdenes (JSON, se pueden combinar en un mismo mensaje):
//   {"animation":"focus","task":"Estudiar","duration":1500,"oneshot":false}
//   {"screen":"espy|inicio|clima|mercado|apod"}      (o número 0-4)
//   {"text":"Hola!","seconds":15}                    (seconds 0 = hasta tocar)
//
// Todo el estado se modifica desde loop() (procesarComandosRemotos); la task MQTT
// solo mueve bytes: encola los mensajes entrantes y publica el estado.
// Depende de: secrets.h (MQTT_*), stateToStr() de http_server.h,
//             estadoEspy, pantallaActiva (en espy.ino)
// ──────────────────────────────────────────────────────
#ifndef MQTT_CLOUD_H
#define MQTT_CLOUD_H

#include <WiFiClientSecure.h>
#include <PubSubClient.h>

#ifndef MQTT_DEVICE_ID
  #define MQTT_DEVICE_ID "cyd1"
#endif
#define MQTT_TOPIC_CMD    "espy/" MQTT_DEVICE_ID "/cmd"
#define MQTT_TOPIC_ESTADO "espy/" MQTT_DEVICE_ID "/estado"
#define MQTT_FW_VERSION   "espy-mqtt-1"

#define MQTT_CMD_MAX         480    // bytes máx. por orden
#define MQTT_ESTADO_CADA_MS  60000  // heartbeat de estado
#define MQTT_KEEPALIVE_S     60
#define MQTT_HEAP_MIN        50000  // TLS necesita ~40 KB libres para el handshake

// Raíz que firma al broker: DigiCert Global Root G2 (vence 2038-01-15).
static const char MQTT_CA[] = R"EOF(-----BEGIN CERTIFICATE-----
MIIDjjCCAnagAwIBAgIQAzrx5qcRqaC7KGSxHQn65TANBgkqhkiG9w0BAQsFADBh
MQswCQYDVQQGEwJVUzEVMBMGA1UEChMMRGlnaUNlcnQgSW5jMRkwFwYDVQQLExB3
d3cuZGlnaWNlcnQuY29tMSAwHgYDVQQDExdEaWdpQ2VydCBHbG9iYWwgUm9vdCBH
MjAeFw0xMzA4MDExMjAwMDBaFw0zODAxMTUxMjAwMDBaMGExCzAJBgNVBAYTAlVT
MRUwEwYDVQQKEwxEaWdpQ2VydCBJbmMxGTAXBgNVBAsTEHd3dy5kaWdpY2VydC5j
b20xIDAeBgNVBAMTF0RpZ2lDZXJ0IEdsb2JhbCBSb290IEcyMIIBIjANBgkqhkiG
9w0BAQEFAAOCAQ8AMIIBCgKCAQEAuzfNNNx7a8myaJCtSnX/RrohCgiN9RlUyfuI
2/Ou8jqJkTx65qsGGmvPrC3oXgkkRLpimn7Wo6h+4FR1IAWsULecYxpsMNzaHxmx
1x7e/dfgy5SDN67sH0NO3Xss0r0upS/kqbitOtSZpLYl6ZtrAGCSYP9PIUkY92eQ
q2EGnI/yuum06ZIya7XzV+hdG82MHauVBJVJ8zUtluNJbd134/tJS7SsVQepj5Wz
tCO7TG1F8PapspUwtP1MVYwnSlcUfIKdzXOS0xZKBgyMUNGPHgm+F6HmIcr9g+UQ
vIOlCsRnKPZzFBQ9RnbDhxSJITRNrw9FDKZJobq7nMWxM4MphQIDAQABo0IwQDAP
BgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBhjAdBgNVHQ4EFgQUTiJUIBiV
5uNu5g/6+rkS7QYXjzkwDQYJKoZIhvcNAQELBQADggEBAGBnKJRvDkhj6zHd6mcY
1Yl9PMWLSn/pvtsrF9+wX3N3KjITOYFnQoQj8kVnNeyIv/iPsGEMNKSuIEyExtv4
NeF22d+mQrvHRAiGfzZ0JFrabA0UWTW98kndth/Jsw1HKj2ZL7tcu7XUIOGZX1NG
Fdtom/DzMNU+MeKNhJ7jitralj41E6Vf8PlwUHBHQRFXGU7Aj64GxJUTFy8bJZ91
8rGOmaFvE7FBcf6IKshPECBV1/MUReXgRPTqh5Uykw7+U0b6LJ3/iyK5S9kJRaTe
pLiaWN0bfVKfjllDiIGknibVb63dDcY3fe0Dkhvld1927jyNxF1WW6LZZm6zNTfl
MrY=
-----END CERTIFICATE-----
)EOF";

struct CmdRemoto { char data[MQTT_CMD_MAX + 1]; };

static QueueHandle_t   colaCmdRemoto = nullptr;
static WiFiClientSecure mqttNet;
static PubSubClient     mqtt(mqttNet);
volatile bool           mqttPublicarYa = false;   // loop() lo activa tras aplicar una orden
volatile bool           mqttConectado  = false;
// No hay memoria para dos conexiones TLS a la vez: para bajar datos, MQTT cede la suya.
static volatile bool    redPedida = false;   // taskBackground quiere bajar datos
static volatile bool    redCedida = false;   // MQTT ya cerro su conexion

static void pedirRed() {
  if (!colaCmdRemoto) return;
  redPedida = true;
  for (int i = 0; i < 300 && !redCedida; i++) vTaskDelay(pdMS_TO_TICKS(100));   // hasta 30 s
}

static void liberarRed() { redPedida = false; }

static void mqttCallback(char* topic, uint8_t* payload, unsigned int len) {
  if (len == 0 || len > MQTT_CMD_MAX) {
    Serial.printf("MQTT: orden descartada (%u bytes)\n", len);
    return;
  }
  CmdRemoto m;
  memcpy(m.data, payload, len);
  m.data[len] = 0;
  if (xQueueSend(colaCmdRemoto, &m, 0) != pdTRUE) Serial.println("MQTT: cola llena, orden descartada");
}

static void mqttPublicarEstado() {
  StaticJsonDocument<320> d;
  d["online"]    = true;
  d["fw"]        = MQTT_FW_VERSION;
  d["animation"] = stateToStr(estadoEspy);
  d["screen"]    = pantallaActiva;
  d["ip"]        = WiFi.localIP().toString();
  d["rssi"]      = WiFi.RSSI();
  d["heap"]      = ESP.getFreeHeap();
  d["uptime"]    = millis() / 1000;
  char buf[320];
  size_t n = serializeJson(d, buf, sizeof(buf));
  mqtt.publish(MQTT_TOPIC_ESTADO, (const uint8_t*)buf, n, true);
}

static bool mqttConectar() {
  if (ESP.getFreeHeap() < MQTT_HEAP_MIN) {
    Serial.printf("MQTT: heap insuficiente para TLS (%u)\n", ESP.getFreeHeap());
    return false;
  }
  String clientId = String("espy-") + MQTT_DEVICE_ID;   // fijo: un reinicio desplaza la sesión vieja
  bool ok = mqtt.connect(clientId.c_str(), MQTT_USER, MQTT_PASS,
                         MQTT_TOPIC_ESTADO, 1, true, "{\"online\":false}",
                         false);   // sesion persistente: el buzon guarda las ordenes mientras bajamos datos
  if (!ok) {
    char err[100] = "";
    mqttNet.lastError(err, sizeof(err));
    Serial.printf("MQTT: fallo conexion (estado=%d) %s\n", mqtt.state(), err);
    return false;
  }
  mqtt.subscribe(MQTT_TOPIC_CMD, 1);
  mqttPublicarEstado();
  Serial.println("MQTT: conectado, escuchando " MQTT_TOPIC_CMD);
  return true;
}

static void taskMqtt(void* param) {
  mqttNet.setCACert(MQTT_CA);
  mqttNet.setHandshakeTimeout(20);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(mqttCallback);
  mqtt.setBufferSize(768);
  mqtt.setKeepAlive(MQTT_KEEPALIVE_S);
  mqtt.setSocketTimeout(10);

  uint32_t esperaMs = 3000, ultimoIntento = 0, ultimoEstado = 0;
  bool hayIntento = false;
  while (true) {
    // TLS valida fechas del certificado: sin hora NTP no se puede conectar.
    bool listo = WiFi.status() == WL_CONNECTED && time(nullptr) > 1700000000;
    if (!listo) {
      if (mqtt.connected()) mqtt.disconnect();
      mqttConectado = false;
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }

    if (redPedida) {
      if (!redCedida) {
        if (mqtt.connected()) mqtt.disconnect();
        mqttNet.stop();                 // libera los buffers TLS
        mqttConectado = false;
        redCedida = true;
      }
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    if (redCedida) { redCedida = false; hayIntento = false; }   // reconectar ya

    if (!mqtt.connected()) {
      mqttConectado = false;
      if (!hayIntento || millis() - ultimoIntento >= esperaMs) {
        hayIntento = true;
        ultimoIntento = millis();
        if (mqttConectar()) { esperaMs = 3000; ultimoEstado = millis(); }
        else                 esperaMs = min<uint32_t>(esperaMs * 2, 60000);   // backoff 3s → 60s
      }
    } else {
      mqttConectado = true;
      mqtt.loop();
      if (mqttPublicarYa || millis() - ultimoEstado >= MQTT_ESTADO_CADA_MS) {
        mqttPublicarYa = false;
        ultimoEstado = millis();
        mqttPublicarEstado();
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void iniciarMqtt() {
  colaCmdRemoto = xQueueCreate(4, sizeof(CmdRemoto));
  xTaskCreatePinnedToCore(taskMqtt, "mqtt", 10240, NULL, 1, NULL, 0);
}

#endif  // MQTT_CLOUD_H
