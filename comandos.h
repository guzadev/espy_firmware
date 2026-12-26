// ── comandos.h ────────────────────────────────────────
// Lógica de comandos compartida entre HTTP (red local) y MQTT (internet).
// Depende de: enum EspyState, estadoEspy, tareaActual, tiempoInicioMs,
//             tiempoDuracion, espyOneShot (en espy.ino)
// ──────────────────────────────────────────────────────
#ifndef COMANDOS_H
#define COMANDOS_H

// Aplica una animación. Devuelve false si el nombre es desconocido.
// Siempre llamar desde loop() (Core 1): toca Strings que dibujarEspy() lee.
static bool aplicarAnimacion(const char* anim, const char* task, uint32_t dur, bool oneshot) {
  if      (strcmp(anim, "startup") == 0) { estadoEspy = ESPY_STARTUP; tareaActual = "";   tiempoDuracion = 0; }
  else if (strcmp(anim, "idle")    == 0) { estadoEspy = ESPY_IDLE;    tareaActual = "";   tiempoDuracion = 0; }
  else if (strcmp(anim, "focus")   == 0) { estadoEspy = ESPY_FOCUS;   tareaActual = task; }
  else if (strcmp(anim, "break")   == 0) { estadoEspy = ESPY_BREAK;   tareaActual = ""; }
  else if (strcmp(anim, "love")    == 0) { estadoEspy = ESPY_LOVE;    tareaActual = "";   tiempoDuracion = 0; }
  else if (strcmp(anim, "angry")   == 0 ||
           strcmp(anim, "paused")  == 0) { estadoEspy = ESPY_ANGRY;   tareaActual = "";   tiempoDuracion = 0; }
  else return false;

  espyOneShot = oneshot;
  if (dur > 0 && (estadoEspy == ESPY_FOCUS || estadoEspy == ESPY_BREAK)) {
    tiempoDuracion = dur;
    tiempoInicioMs = millis();
  }
  return true;
}

// Copia src → dst reemplazando acentos UTF-8 por ASCII (la fuente GLCD no los tiene).
static void plegarAscii(const char* src, char* dst, size_t dstSize) {
  size_t o = 0;
  for (size_t i = 0; src[i] && o + 1 < dstSize; ) {
    uint8_t c = (uint8_t)src[i];
    if (c < 0x80) { dst[o++] = (c == '\n' || c == '\r' || c == '\t') ? ' ' : (char)c; i++; continue; }
    char r = '?';
    int  n = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
    if (c == 0xC3 && src[i + 1]) {
      switch ((uint8_t)src[i + 1]) {
        case 0xA1: case 0xA0: case 0xA4: case 0xA2: r = 'a'; break;
        case 0xA9: case 0xA8: case 0xAB: case 0xAA: r = 'e'; break;
        case 0xAD: case 0xAC: case 0xAF: case 0xAE: r = 'i'; break;
        case 0xB3: case 0xB2: case 0xB6: case 0xB4: r = 'o'; break;
        case 0xBA: case 0xB9: case 0xBC: case 0xBB: r = 'u'; break;
        case 0xB1: r = 'n'; break;
        case 0x81: case 0x80: case 0x84: r = 'A'; break;
        case 0x89: case 0x88: case 0x8B: r = 'E'; break;
        case 0x8D: case 0x8C: case 0x8F: r = 'I'; break;
        case 0x93: case 0x92: case 0x96: r = 'O'; break;
        case 0x9A: case 0x99: case 0x9C: r = 'U'; break;
        case 0x91: r = 'N'; break;
      }
    } else if (c == 0xC2 && src[i + 1]) {
      if ((uint8_t)src[i + 1] == 0xBF) r = '?';
      else if ((uint8_t)src[i + 1] == 0xA1) r = '!';
    }
    dst[o++] = r;
    for (int k = 0; k < n && src[i]; k++) i++;   // saltar la secuencia completa
  }
  dst[o] = 0;
}

#endif  // COMANDOS_H
