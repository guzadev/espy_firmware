// ── udp_discovery.h ───────────────────────────────────
// UDP auto-discovery: la app envía "ESPY_DISCOVER" por broadcast
// y el ESP32 responde con su IP real.
// Puerto: 5555
// ──────────────────────────────────────────────────────
#ifndef UDP_DISCOVERY_H
#define UDP_DISCOVERY_H

#include <WiFiUdp.h>

WiFiUDP udpDiscovery;
#define UDP_DISCOVERY_PORT 5555

void iniciarUDP() {
  udpDiscovery.begin(UDP_DISCOVERY_PORT);
  Serial.println("UDP discovery en puerto " + String(UDP_DISCOVERY_PORT));
}

void tickUDP() {
  int packetSize = udpDiscovery.parsePacket();
  if (packetSize <= 0) return;

  char buf[32];
  int len = udpDiscovery.read(buf, sizeof(buf) - 1);
  buf[len] = '\0';

  if (strcmp(buf, "ESPY_DISCOVER") == 0) {
    String ip = WiFi.localIP().toString();
    String response = "{\"ip\":\"" + ip + "\",\"name\":\"espy\"}";
    udpDiscovery.beginPacket(udpDiscovery.remoteIP(), udpDiscovery.remotePort());
    udpDiscovery.print(response);
    udpDiscovery.endPacket();
    Serial.println("Discovery: respondido con IP " + ip);
  }
}

#endif  // UDP_DISCOVERY_H
