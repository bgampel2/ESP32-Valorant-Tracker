# ESP32-Valorant-Tracker
ESP32-based desk accessory that displays real-time Valorant competitive stats on an OLED display. Tracks K/D/A, ACS, HS%, and damage delta for you and your friends via the Henrik Dev API. Features match history, rotary encoder navigation, NVS persistence, and a screensaver.

[![Demo Video](https://img.youtube.com/vi/oxuDG-9aU9Y/0.jpg)](https://www.youtube.com/shorts/oxuDG-9aU9Y)

---

## Features

- **Match history** — stores the last 3 competitive matches in ESP32 flash memory, persists across reboots
- **Friend tracking** — tracks you and up to 4 friends by Riot ID, only shows players who were in the same match
- **Per-player stats** — K/D/A, Headshot %, ACS (Average Combat Score), DD/R (Damage Delta per Round)
- **Rotary encoder navigation** — browse matches, scroll players, flip stat pages with a single knob
- **Screensaver** — bouncing VALORANT text activates after 2 minutes idle to prevent OLED burn-in
- **Auto-refresh** — polls the API every 5 minutes, detects new matches automatically
- **SSL connection reuse** — shares one HTTPS connection across all API calls per cycle, reducing data usage by ~80%

---

## Hardware

| Component | Details |
|-----------|---------|
| ESP32 Dev Module | Main microcontroller with WiFi |
| SSD1306/SSD1309 OLED | 128x64, I2C interface |
| Rotary Encoder | With push button (KY-040 or similar) |

### Wiring

| Component | ESP32 Pin |
|-----------|-----------|
| OLED SDA | GPIO 21 |
| OLED SCL | GPIO 22 |
| OLED VCC | 3.3V |
| OLED GND | GND |
| Encoder CLK | GPIO 18 |
| Encoder DT | GPIO 19 |
| Encoder SW | GPIO 5 |
| Encoder VCC | 3.3V |
| Encoder GND | GND |

---

## Software Dependencies

Install all of these via the Arduino Library Manager:

- [Adafruit SSD1306](https://github.com/adafruit/Adafruit_SSD1306)
- [Adafruit GFX Library](https://github.com/adafruit/Adafruit-GFX-Library)
- [Adafruit BusIO](https://github.com/adafruit/Adafruit_BusIO)
- [ArduinoJson](https://arduinojson.org) (v6 or v7, by Benoit Blanchon)

The following are built into the ESP32 Arduino core and require no separate installation:

- `Wire.h`
- `WiFi.h`
- `HTTPClient.h`
- `WiFiClientSecure.h`
- `Preferences.h`

---

## Setup

### 1. Get a Henrik Dev API key

This project uses the [Henrik Dev unofficial Valorant API](https://github.com/Henrik-3/unofficial-valorant-api).

1. Join the Discord: [discord.gg/X3GaVkX2YN](https://discord.gg/X3GaVkX2YN)
2. Follow the instructions in the `#get-api-key` channel
3. The bot will give you a key instantly — no waiting required

### 2. Configure the sketch

Open `valorant_oled_tracker.ino` and fill in the following fields at the top of the file:

```cpp
// WiFi credentials
const char* WIFI_SSID     = "YOUR_SSID";
const char* WIFI_PASSWORD = "YOUR_PASSWORD";

// Henrik Dev API key
const char* HENRIK_API_KEY = "YOUR_HENRIK_API_KEY";

// Your Riot ID
const char* MY_NAME = "YOUR_RIOT_NAME";
const char* MY_TAG  = "YOUR_TAG";

// Friends to track (add or remove entries as needed)
const FriendConfig FRIENDS[] = {
  { "FriendRiotName1", "TAG1", "Friend1" },
  { "FriendRiotName2", "TAG2", "Friend2" },
};
```

### 3. Flash the ESP32

1. Open the sketch in Arduino IDE
2. Select your board under **Tools → Board → ESP32 Dev Module**
3. Select the correct port under **Tools → Port**
4. Click **Upload**
5. Open Serial Monitor at **115200 baud** to watch the connection and first fetch

---

## Navigation

| Input | Action |
|-------|--------|
| Rotate | Scroll matches / players / flip stat pages |
| Short click | Go forward one level |
| Long hold | Go back one level |
| Any input | Wake screensaver |

---

## How It Works

1. On boot the sketch loads saved match history from NVS flash immediately so the display shows something right away
2. It then opens a single SSL connection to the Henrik API and fetches your latest match plus each friend's latest match
3. Friends are only included if their latest match ID matches yours — confirming they were in the same game
4. Stats are calculated locally: HS% from raw shot counts, ACS from combat score divided by rounds played, DD/R from damage delta divided by rounds played
5. If the fetched match is new it gets inserted at the top of the history ring buffer and saved to NVS
6. The cycle repeats every 5 minutes

---

## Technical Notes

**Memory management** — The Henrik match endpoint returns ~318KB responses which exceeds the ESP32's available heap. This project uses the `stored-matches` endpoint instead (~800 bytes per player) which returns only the data needed.

**SSL overhead** — Each HTTPS connection requires a ~5KB SSL handshake. With 5 players to check per refresh cycle, a naive implementation would do 5 separate handshakes. This project reuses one SSL connection across all calls, cutting overhead by ~80%.

**Non-blocking design** — All timing uses `millis()` timestamp comparison instead of `delay()`, keeping the encoder and screensaver responsive between API calls.

**Burn-in protection** — The SSD1306/SSD1309 OLED can develop permanent burn-in from static images. The screensaver moves pixels continuously during idle periods.

---

## Acknowledgements

- [Henrik Dev API](https://github.com/Henrik-3/unofficial-valorant-api) — unofficial Valorant stats API
- [Adafruit](https://github.com/adafruit) — SSD1306 and GFX libraries
- [Benoit Blanchon](https://arduinojson.org) — ArduinoJson library
