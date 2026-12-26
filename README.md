```
 ███████╗███████╗██████╗ ██╗   ██╗
 ██╔════╝██╔════╝██╔══██╗╚██╗ ██╔╝
 █████╗  ███████╗██████╔╝ ╚████╔╝
 ██╔══╝  ╚════██║██╔═══╝   ╚██╔╝
 ███████╗███████║██║        ██║
 ╚══════╝╚══════╝╚═╝        ╚═╝
```
> *Smart desk display for the ESP32 CYD — clock, weather, market prices & more.*

---

## ░ HARDWARE ░

| Part | Detail |
|------|--------|
| Board | ESP32-2432S028R (Cheap Yellow Display) |
| Screen | 320×240 ILI9341 TFT — driven by TFT_eSPI |
| Touch | XPT2046 resistive panel |
| Light sensor | LDR on GPIO 34 — adaptive backlight |

---

## ░ SCREENS ░

```
┌──────────────────────────┐
│  ESPY │ HOME │ WEATHER   │
│  MKTD │ APOD │           │  ← bottom nav bar
└──────────────────────────┘
```

| Tab | What it shows |
|-----|--------------|
| **ESPY** | Animated robot face — reacts to app commands |
| **HOME** | Digital clock + date + current weather + adaptive brightness |
| **WEATHER** | Current conditions + 3-day forecast |
| **MARKET** | Crypto (BTC/ETH/SOL), stocks (TSLA/NVDA/MSFT…), forex, Dolar Blue |
| **APOD** | NASA Astronomy Picture of the Day |

---

## ░ ESPY FACE ANIMATIONS ░

The face is controlled via HTTP from the companion desktop app.

```
idle    → default blinking loop
focus   → concentration mode + progress bar
break   → relax animation
love    → plays once and returns to idle
angry   → angry hold (shakes every 30s)
startup → boot sequence, plays once
```

---

## ░ WIFI SETUP ░

On first boot (or after reset), Espy creates a hotspot:

```
Network: espy-setup
Browser: 192.168.4.1
```

Enter your WiFi credentials once. They are saved to flash.

---

## ░ REST API ░

Once connected, the app can send commands over local network:

```
GET  /api/status
POST /api/animation   { "animation": "focus", "task": "...", "duration": 1500 }
```

Device is also discoverable via:
- UDP broadcast on port 5555 (`ESPY_DISCOVER`)
- mDNS: `espy.local`

---

## ░ MQTT (REMOTE, ANY WIFI) ░

Besides the LAN API, Espy keeps a TLS connection (port 8883, CA-verified,
DigiCert Global Root G2) to an MQTT broker, so it can be driven from anywhere.
Needs Wi-Fi + NTP time; reconnects with backoff (3s → 60s).

```
espy/<id>/cmd     ← orders (JSON, QoS 1)
espy/<id>/estado  → retained status; {"online":false} via Last Will on disconnect
```

```json
{"animation":"focus","task":"Estudiar","duration":1500,"oneshot":false}
{"screen":"espy"}                     // espy | inicio | clima | mercado | apod
{"text":"Hola, ¿cómo va?","seconds":15}   // seconds 0 = until touched
```

Fields can be combined in one message. Accents are folded to ASCII (GLCD font).
Credentials live in `secrets.h` (`MQTT_HOST/PORT/USER/PASS/DEVICE_ID`).

---

## ░ DATA SOURCES ░

| Data | Source |
|------|--------|
| Clock | NTP — pool.ntp.org |
| Location | Google Geolocation API + Nominatim |
| Weather | OpenWeatherMap |
| Crypto | Binance |
| BTC Dominance | CoinMarketCap |
| Stocks & ETFs | Finnhub |
| Forex | TwelveData |
| Dolar Blue | dolarapi.com |
| Space photo | NASA APOD |

API keys live in `secrets.h` — never committed.

---

## ░ ARCHITECTURE ░

```
Core 0  taskBackground  — fetches data every 8s (round-robin)
Core 1  taskClock       — redraws clock every 1s
Core 1  loop            — touch input + screen redraws on new data
```

---

## ░ LIBRARIES ░

```
TFT_eSPI
XPT2046_Touchscreen
WiFiManager
ArduinoJson
TJpg_Decoder
WiFiClientSecure
ESPmDNS
Preferences
```

---

## ░ BUILD ░

Open `espy.ino` in Arduino IDE (board **ESP32 Dev Module**, partition scheme
**Minimal SPIFFS (1.9MB APP with OTA)** — the default 1.2MB is too small).
Extra library: **PubSubClient**.
Copy `secrets.h.example` → `secrets.h` and fill in your API keys.

```cpp
// secrets.h
#define OPENWEATHER_KEY       "..."
#define GOOGLE_GEOLOCATION_KEY "..."
#define CMC_KEY               "..."
#define FINNHUB_KEY           "..."
#define TWELVEDATA_KEY        "..."
#define NASA_KEY              "..."
```

Flash to your CYD board. Done.

---

```
made with ♥ for the desk
```
