// ── screen_espy.h ─────────────────────────────────────
// Cara animada OLED → TFT_eSPI 320x240 (pantalla completa, sin nav)
// Bitmaps 128x64 (1bpp PROGMEM) escalados y centrados
// Depende de: tft, COLOR_BG, COLOR_WHITE, SCREEN_W, SCREEN_H
//             enum EspyState, estadoEspy, tareaActual (en espy.ino)
// ──────────────────────────────────────────────────────
#ifndef SCREEN_ESPY_H
#define SCREEN_ESPY_H

#include "bitmaps/idle01.h"
#include "bitmaps/focus01.h"
#include "bitmaps/relax01.h"
#include "bitmaps/love01.h"
#include "bitmaps/startup01.h"
#include "bitmaps/angry_bitmap.h"

// ── TAMAÑO DE LA CARA ─────────────────────────────────
// Bitmap original: 128×64 px  |  Pantalla completa: 320×240 px
//
// Estos son los ÚNICOS dos valores que necesitás cambiar:
//   3.75f, 3.75f → llena 320×240 exacto
//   3.7f,  3.7f  → 474×237 px (casi lleno, 1px de margen arriba y abajo)
//
// Si excede el ancho/alto se recorta simétricamente desde el centro.
#define FACE_SCALE_X 3.7f
#define FACE_SCALE_Y 3.7f

// No toques esta función — solo ajustá los defines de arriba.
static void drawBitmapToTFT(const uint8_t* bmp, int srcW, int srcH,
                             uint16_t fg, uint16_t bg) {
  int fullW = (int)(srcW * FACE_SCALE_X + 0.5f);
  int fullH = (int)(srcH * FACE_SCALE_Y + 0.5f);
  int xOff  = (SCREEN_W - fullW) / 2;
  int yOff  = (SCREEN_H - fullH) / 2;  // usa SCREEN_H (240) para pantalla completa
  int bpr   = (srcW + 7) / 8;

  int scrX0 = max(0, xOff);
  int scrX1 = min(SCREEN_W, xOff + fullW);
  int scrY0 = max(0, yOff);
  int scrY1 = min(SCREEN_H, yOff + fullH);  // límite SCREEN_H
  int visW  = scrX1 - scrX0;
  if (visW <= 0) return;

  uint16_t lineBuf[SCREEN_W];

  for (int y = 0; y < srcH; y++) {
    int rowY0  = yOff + (int)(y       * FACE_SCALE_Y + 0.5f);
    int rowY1  = yOff + (int)((y + 1) * FACE_SCALE_Y + 0.5f);
    int pushY0 = max(rowY0, scrY0);
    int pushY1 = min(rowY1, scrY1);
    if (pushY0 >= pushY1) continue;

    for (int x = 0; x < srcW; x++) {
      int colX0 = xOff + (int)(x       * FACE_SCALE_X + 0.5f);
      int colX1 = xOff + (int)((x + 1) * FACE_SCALE_X + 0.5f);
      int visS  = max(colX0, scrX0) - scrX0;
      int visE  = min(colX1, scrX1) - scrX0;
      if (visS >= visE) continue;
      uint8_t  b = pgm_read_byte(&bmp[y * bpr + x / 8]);
      uint16_t c = ((b >> (7 - (x & 7))) & 1) ? fg : bg;
      for (int s = visS; s < visE; s++) lineBuf[s] = c;
    }
    for (int s = pushY0; s < pushY1; s++)
      tft.pushImage(scrX0, s, visW, 1, lineBuf);
  }
}

// ── Estado interno ─────────────────────────────────────
static int           espyFrame      = 0;
static unsigned long lastFrameMs    = 0;
static EspyState     prevEspyState  = (EspyState)255;
static bool          taskLabelDrawn = false;
static int           lastBarWidth   = -1;  // para redibujar solo cuando cambia

// ── Función principal ──────────────────────────────────
void dibujarEspy() {
  unsigned long now = millis();

  if (estadoEspy != prevEspyState) {
    tft.fillScreen(COLOR_BG);  // limpia pantalla completa (240px)
    espyFrame      = 0;
    lastFrameMs    = 0;
    taskLabelDrawn = false;
    lastBarWidth   = -1;
    prevEspyState  = estadoEspy;
  }

  const uint16_t FG = COLOR_WHITE;
  const uint16_t BG = COLOR_BG;

  switch (estadoEspy) {

    case ESPY_STARTUP:
      if (now - lastFrameMs >= STARTUP01_FRAME_DELAY) {
        lastFrameMs = now;
        const uint8_t* fd = (const uint8_t*)pgm_read_ptr(&startup01_frames[espyFrame]);
        drawBitmapToTFT(fd, 128, 64, FG, BG);
        espyFrame++;
        if (espyFrame >= STARTUP01_FRAME_COUNT) {
          estadoEspy = ESPY_IDLE;
        }
      }
      break;

    case ESPY_IDLE:
      if (now - lastFrameMs >= IDLE01_FRAME_DELAY) {
        lastFrameMs = now;
        const uint8_t* fd = (const uint8_t*)pgm_read_ptr(&idle01_frames[espyFrame]);
        drawBitmapToTFT(fd, 128, 64, FG, BG);
        espyFrame = (espyFrame + 1) % IDLE01_FRAME_COUNT;
      }
      break;

    case ESPY_FOCUS:
      if (now - lastFrameMs >= FOCUS01_FRAME_DELAY) {
        lastFrameMs = now;
        const uint8_t* fd = (const uint8_t*)pgm_read_ptr(&focus01_frames[espyFrame]);
        drawBitmapToTFT(fd, 128, 64, FG, BG);
        espyFrame++;
        if (espyOneShot && espyFrame >= FOCUS01_FRAME_COUNT) {
          espyOneShot = false;
          estadoEspy  = ESPY_IDLE;
          break;
        }
        espyFrame = espyFrame % FOCUS01_FRAME_COUNT;
      }
      break;

    case ESPY_BREAK:
      if (now - lastFrameMs >= RELAX01_FRAME_DELAY) {
        lastFrameMs = now;
        const uint8_t* fd = (const uint8_t*)pgm_read_ptr(&relax01_frames[espyFrame]);
        drawBitmapToTFT(fd, 128, 64, FG, BG);
        espyFrame++;
        if (espyOneShot && espyFrame >= RELAX01_FRAME_COUNT) {
          espyOneShot = false;
          estadoEspy  = ESPY_IDLE;
          break;
        }
        espyFrame = espyFrame % RELAX01_FRAME_COUNT;
      }
      break;

    case ESPY_LOVE:
      if (now - lastFrameMs >= LOVE01_FRAME_DELAY) {
        lastFrameMs = now;
        const uint8_t* fd = (const uint8_t*)pgm_read_ptr(&love01_frames[espyFrame]);
        drawBitmapToTFT(fd, 128, 64, FG, BG);
        espyFrame++;
        if (espyFrame >= LOVE01_FRAME_COUNT) {
          estadoEspy = ESPY_IDLE;
        }
      }
      break;

    case ESPY_ANGRY:
      if (espyFrame == 0) {
        drawBitmapToTFT(angry_bitmap, 128, 64, FG, BG);
        espyFrame = 1;
      }
      break;
  }
}

#endif  // SCREEN_ESPY_H
