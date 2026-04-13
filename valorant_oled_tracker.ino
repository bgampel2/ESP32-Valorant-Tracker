/*
  Valorant Tracker
  Made by Bernie Gampel
  Made March 2026
*/

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <Preferences.h>

// Display configuration
#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT  64
#define OLED_RESET     -1
#define OLED_ADDRESS  0x3C

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// WiFi credentials — fill in before flashing
const char* WIFI_SSID     = "YOUR_SSID";
const char* WIFI_PASSWORD = "YOUR_PASSWORD";

// Henrik Dev API key — get yours free at discord.gg/X3GaVkX2YN
// Paste your key here before flashing
const char* HENRIK_API_KEY = "YOUR_HENRIK_API_KEY";
const char* API_HOST       = "api.henrikdev.xyz";

// Your Riot ID — the name and tag you use in Valorant
const char* MY_NAME = "YOUR_RIOT_NAME";
const char* MY_TAG  = "YOUR_TAG";

// Friends to track — add or remove entries as needed
// displayName is what shows on the OLED, keep it under 10 chars
struct FriendConfig {
  const char* name;
  const char* tag;
  const char* displayName;
};

const FriendConfig FRIENDS[] = {
  { "FriendRiotName1", "TAG1", "Friend1" },
  { "FriendRiotName2", "TAG2", "Friend2" },
  { "FriendRiotName3", "TAG3", "Friend3" },
  { "FriendRiotName4", "TAG4", "Friend4" },
};
const int FRIEND_COUNT = 4;

// Rotary encoder GPIO pins
#define ENC_CLK       18
#define ENC_DT        19
#define ENC_SW         5
#define LONG_PRESS_MS 600

// Timing intervals
const unsigned long REFRESH_INTERVAL_MS    = 5UL * 60UL * 1000UL;
const unsigned long SCREENSAVER_TIMEOUT_MS = 2UL * 60UL * 1000UL;
const unsigned long SCREENSAVER_FRAME_MS   = 50UL;

#define MAX_MATCHES  3
#define MAX_PLAYERS  5

// Holds stats for a single player in a match
struct PlayerStats {
  String name;
  String agent;
  String kills;
  String deaths;
  String assists;
  String hs_pct;
  String acs;
  String dd_per_round;
  bool   isMe;
};

// Holds all data for a single match including all tracked players
struct MatchRecord {
  String matchId;
  String mapName;
  int    scoreUs;
  int    scoreThem;
  bool   won;
  PlayerStats players[MAX_PLAYERS];
  int    playerCount;
  bool   valid;
};

// Ring buffer storing the last MAX_MATCHES competitive matches
MatchRecord g_matches[MAX_MATCHES];
int         g_matchCount = 0;

// UI navigation modes
// HISTORY  = browsing past matches
// LIST     = viewing players in a selected match
// DETAIL   = viewing stats for a selected player
// SCREENSAVER = idle burn-in protection
enum UIMode { HISTORY, LIST, DETAIL, SCREENSAVER };

UIMode        g_mode           = HISTORY;
UIMode        g_prevMode       = HISTORY;
int           g_selectedMatch  = 0;
int           g_selectedPlayer = 0;
int           g_statPage       = 0;
bool          g_dataReady      = false;
unsigned long g_lastFetch      = 0;
unsigned long g_lastInput      = 0;

// Screensaver animation state — bouncing VALORANT text
struct {
  float  bx           = 10.0f;
  float  by           = 28.0f;
  float  vx           = 1.5f;
  float  vy           = 1.0f;
  unsigned long lastFrame = 0;
} ss;

// Rotary encoder tracking variables
int           g_lastCLK      = HIGH;
bool          g_btnPressed   = false;
unsigned long g_btnPressTime = 0;

// Persistent SSL connection reused across all API calls
// in a single refresh cycle to avoid repeated handshakes
WiFiClientSecure g_client;
bool             g_clientConnected = false;

// NVS storage for match history persistence across reboots
Preferences prefs;

// Forward declarations
bool   fetchAllMatches();
bool   fetchMatchForPlayer(const char* name, const char* tag,
                           const char* displayName, bool isMe,
                           MatchRecord& record);
void   saveHistory();
void   loadHistory();
void   shiftAndInsert(MatchRecord& newMatch);
bool   connectClient();
void   disconnectClient();
String makeRequest(const char* path);
void   renderHistory();
void   renderList();
void   renderDetail(PlayerStats& p, MatchRecord& match);
void   renderScreensaver();
void   wakeFromScreensaver();
void   showMessage(const char* line1, const char* line2 = nullptr);
void   handleEncoder();


void setup() {
  Serial.begin(115200);

  pinMode(ENC_CLK, INPUT_PULLUP);
  pinMode(ENC_DT,  INPUT_PULLUP);
  pinMode(ENC_SW,  INPUT_PULLUP);
  g_lastCLK   = digitalRead(ENC_CLK);
  g_lastInput = millis();

  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS)) {
    Serial.println(F("SSD1306 init failed"));
    for (;;) delay(1000);
  }
  display.clearDisplay();
  display.display();

  showMessage("Connecting", "WiFi...");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 30) {
    delay(500);
    Serial.print('.');
    attempts++;
  }

  if (WiFi.status() != WL_CONNECTED) {
    showMessage("WiFi Failed", "Check creds");
    for (;;) delay(1000);
  }

  Serial.println("\nWiFi connected: " + WiFi.localIP().toString());

  // Load any saved match history from NVS so the display
  // shows something immediately before the first API fetch
  loadHistory();

  if (g_matchCount > 0) {
    g_dataReady = true;
    renderHistory();
  }

  showMessage("Fetching", "latest match...");
  fetchAllMatches();
  renderHistory();
}


void loop() {
  unsigned long now = millis();

  // Activate screensaver after idle timeout
  if (g_mode != SCREENSAVER &&
      g_dataReady &&
      now - g_lastInput >= SCREENSAVER_TIMEOUT_MS) {
    g_prevMode   = g_mode;
    g_mode       = SCREENSAVER;
    ss.lastFrame = now;
    Serial.println("Screensaver activated");
  }

  // Advance screensaver animation frame
  if (g_mode == SCREENSAVER &&
      now - ss.lastFrame >= SCREENSAVER_FRAME_MS) {
    ss.lastFrame = now;
    renderScreensaver();
  }

  handleEncoder();

  // Periodic data refresh
  if (now - g_lastFetch >= REFRESH_INTERVAL_MS) {
    g_lastFetch = now;
    if (g_mode == SCREENSAVER) {
      // Refresh silently in background without waking the screensaver
      fetchAllMatches();
    } else {
      showMessage("Refreshing", "stats...");
      fetchAllMatches();
      g_mode          = HISTORY;
      g_selectedMatch = 0;
      renderHistory();
    }
  }

  delay(10);
}


// Bounces "VALORANT" text around the screen to prevent OLED burn-in.
// Velocity reverses when the text hits any edge of the display.
void renderScreensaver() {
  ss.bx += ss.vx;
  ss.by += ss.vy;

  const int textW = 8 * 6;
  const int textH = 8;

  if (ss.bx <= 0) { ss.bx = 0; ss.vx = abs(ss.vx); }
  if (ss.bx >= SCREEN_WIDTH  - textW) { ss.bx = SCREEN_WIDTH  - textW; ss.vx = -abs(ss.vx); }
  if (ss.by <= 0) { ss.by = 0; ss.vy = abs(ss.vy); }
  if (ss.by >= SCREEN_HEIGHT - textH) { ss.by = SCREEN_HEIGHT - textH; ss.vy = -abs(ss.vy); }

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor((int)ss.bx, (int)ss.by);
  display.print(F("VALORANT"));
  display.display();
}


// Restores the screen that was active before the screensaver activated.
void wakeFromScreensaver() {
  g_mode = g_prevMode;
  Serial.println("Screensaver dismissed");

  switch (g_mode) {
    case HISTORY: renderHistory(); break;
    case LIST:    renderList();    break;
    case DETAIL:
      renderDetail(
        g_matches[g_selectedMatch].players[g_selectedPlayer],
        g_matches[g_selectedMatch]);
      break;
    default: renderHistory(); break;
  }
}


// Opens a single SSL connection to the Henrik API host.
// Reused across all API calls in one refresh cycle to avoid
// repeating the expensive SSL handshake for every request.
bool connectClient() {
  if (g_clientConnected) return true;

  g_client.setInsecure();
  g_client.setTimeout(15000);

  Serial.println("Opening SSL connection...");
  if (!g_client.connect(API_HOST, 443)) {
    Serial.println("SSL connect failed");
    g_clientConnected = false;
    return false;
  }

  g_clientConnected = true;
  Serial.println("SSL connection established");
  return true;
}


// Closes the persistent SSL connection after all requests are done.
void disconnectClient() {
  if (g_clientConnected) {
    g_client.stop();
    g_clientConnected = false;
    Serial.println("SSL connection closed");
  }
}


// Sends an HTTP GET request over the persistent SSL connection
// and returns the response body as a String.
// Reconnects automatically if the connection dropped mid-cycle.
// Returns empty string on any failure.
String makeRequest(const char* path) {
  if (!g_clientConnected || !g_client.connected()) {
    g_clientConnected = false;
    if (!connectClient()) return "";
  }

  g_client.printf("GET %s HTTP/1.1\r\n", path);
  g_client.printf("Host: %s\r\n", API_HOST);
  g_client.printf("Authorization: %s\r\n", HENRIK_API_KEY);
  g_client.print("Accept: application/json\r\n");
  g_client.print("Accept-Encoding: identity\r\n");
  g_client.print("Connection: keep-alive\r\n");
  g_client.print("\r\n");

  unsigned long timeout = millis() + 10000;
  int httpCode = 0;

  // Read response headers line by line until the blank line
  // that separates headers from the response body
  while (g_client.connected() && millis() < timeout) {
    String line = g_client.readStringUntil('\n');
    line.trim();
    if (line.startsWith("HTTP/")) {
      httpCode = line.substring(9, 12).toInt();
      Serial.printf("HTTP %d  %s\n", httpCode, path);
    }
    if (line.length() == 0) break;
  }

  if (httpCode != 200) {
    Serial.printf("HTTP error: %d\n", httpCode);
    disconnectClient();
    return "";
  }

  String response = "";
  response.reserve(1024);
  timeout = millis() + 10000;

  // Read response body until connection signals completion
  // or 500ms passes with no new data
  while (g_client.connected() && millis() < timeout) {
    if (g_client.available()) {
      response += (char)g_client.read();
    } else {
      delay(5);
      if (response.length() > 0 && !g_client.available()) {
        unsigned long wait = millis() + 500;
        while (millis() < wait && !g_client.available()) delay(5);
        if (!g_client.available()) break;
      }
    }
  }

  Serial.printf("Response: %d bytes\n", response.length());
  return response;
}


// Fetches the latest competitive match for one player from the
// Henrik stored-matches endpoint. If isMe is true, populates
// the full MatchRecord including map and score. If isMe is false,
// only adds the player if their latest match ID matches the record,
// meaning they were in the same game. Returns true if the player
// was successfully added to the record.
bool fetchMatchForPlayer(const char* name, const char* tag,
                         const char* displayName, bool isMe,
                         MatchRecord& record) {
  char path[128];
  snprintf(path, sizeof(path),
    "/valorant/v1/stored-matches/na/%s/%s?mode=competitive&size=1",
    name, tag);

  String raw = makeRequest(path);
  if (raw.length() == 0) return false;

  DynamicJsonDocument doc(4096);
  if (deserializeJson(doc, raw)) return false;

  JsonObject match = doc["data"][0];
  if (match.isNull()) return false;

  String playerMatchId = match["meta"]["id"].as<String>();

  if (isMe) {
    record.matchId     = playerMatchId;
    record.mapName     = match["meta"]["map"]["name"].as<String>();
    record.valid       = true;
    record.playerCount = 0;

    int redRounds  = match["teams"]["red"].as<int>();
    int blueRounds = match["teams"]["blue"].as<int>();
    String ourTeam = match["stats"]["team"].as<String>();
    ourTeam.toLowerCase();
    bool won       = (ourTeam == "red") ? (redRounds > blueRounds)
                                        : (blueRounds > redRounds);
    record.won       = won;
    record.scoreUs   = (ourTeam == "red") ? redRounds  : blueRounds;
    record.scoreThem = (ourTeam == "red") ? blueRounds : redRounds;

  } else {
    if (playerMatchId != record.matchId) {
      Serial.printf("%s not in match — skipping\n", name);
      return false;
    }
  }

  if (record.playerCount >= MAX_PLAYERS) return false;

  PlayerStats ps;
  ps.name    = String(displayName);
  ps.agent   = match["stats"]["character"]["name"].as<String>();
  ps.isMe    = isMe;
  ps.kills   = match["stats"]["kills"].as<String>();
  ps.deaths  = match["stats"]["deaths"].as<String>();
  ps.assists = match["stats"]["assists"].as<String>();

  int hs    = match["stats"]["shots"]["head"].as<int>();
  int body  = match["stats"]["shots"]["body"].as<int>();
  int leg   = match["stats"]["shots"]["leg"].as<int>();
  int total = hs + body + leg;
  if (total > 0) {
    char buf[6];
    snprintf(buf, sizeof(buf), "%d%%", (int)round((hs * 100.0) / total));
    ps.hs_pct = String(buf);
  } else {
    ps.hs_pct = "0%";
  }

  int redR   = match["teams"]["red"].as<int>();
  int blueR  = match["teams"]["blue"].as<int>();
  int rounds = redR + blueR;
  int score  = match["stats"]["score"].as<int>();
  if (rounds > 0) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", (int)round((float)score / rounds));
    ps.acs = String(buf);
  } else {
    ps.acs = "N/A";
  }

  int dmgMade     = match["stats"]["damage"]["made"].as<int>();
  int dmgReceived = match["stats"]["damage"]["received"].as<int>();
  if (rounds > 0) {
    char buf[10];
    int dd = (int)round((float)(dmgMade - dmgReceived) / rounds);
    snprintf(buf, sizeof(buf), dd >= 0 ? "+%d" : "%d", dd);
    ps.dd_per_round = String(buf);
  } else {
    ps.dd_per_round = "N/A";
  }

  record.players[record.playerCount++] = ps;
  Serial.printf("Added %s (%s)\n", displayName, ps.agent.c_str());
  return true;
}


// Orchestrates a full refresh cycle. Opens one SSL connection,
// fetches your stats first to get the match ID, then checks
// each friend — only including them if their latest match ID
// matches yours. Inserts the result into history if it's a
// new match, otherwise updates the existing entry in place.
bool fetchAllMatches() {
  if (WiFi.status() != WL_CONNECTED) return false;

  if (!connectClient()) {
    showMessage("Connect", "failed");
    return false;
  }

  MatchRecord newMatch;
  newMatch.valid       = false;
  newMatch.playerCount = 0;

  showMessage("Fetching", "your stats...");
  if (!fetchMatchForPlayer(MY_NAME, MY_TAG, "YOU", true, newMatch)) {
    showMessage("No match", "data found");
    disconnectClient();
    return false;
  }

  for (int i = 0; i < FRIEND_COUNT; i++) {
    char msg[22];
    snprintf(msg, sizeof(msg), "Checking %s", FRIENDS[i].displayName);
    showMessage("Friends...", msg);
    fetchMatchForPlayer(
      FRIENDS[i].name, FRIENDS[i].tag,
      FRIENDS[i].displayName, false, newMatch);
    delay(300);
  }

  disconnectClient();

  bool isNew = (g_matchCount == 0 ||
                g_matches[0].matchId != newMatch.matchId);

  if (isNew) {
    shiftAndInsert(newMatch);
    Serial.println("New match saved");
  } else {
    g_matches[0] = newMatch;
    Serial.println("Existing match updated");
  }

  saveHistory();
  g_dataReady = true;
  g_lastFetch = millis();
  return true;
}


// Inserts a new match at the front of the history ring buffer,
// shifting older entries down by one. The oldest entry at index
// MAX_MATCHES-1 is dropped when the buffer is full.
void shiftAndInsert(MatchRecord& newMatch) {
  for (int i = MAX_MATCHES - 1; i > 0; i--) {
    g_matches[i] = g_matches[i - 1];
  }
  g_matches[0] = newMatch;
  if (g_matchCount < MAX_MATCHES) g_matchCount++;
}


// Serializes the match history ring buffer to ESP32 NVS flash
// so it survives reboots and power cuts. Each match is stored
// as a compact JSON string under keys m0, m1, m2.
void saveHistory() {
  prefs.begin("valtracker", false);

  for (int m = 0; m < g_matchCount && m < MAX_MATCHES; m++) {
    if (!g_matches[m].valid) continue;

    DynamicJsonDocument doc(4096);
    doc["id"]  = g_matches[m].matchId;
    doc["map"] = g_matches[m].mapName;
    doc["su"]  = g_matches[m].scoreUs;
    doc["st"]  = g_matches[m].scoreThem;
    doc["won"] = g_matches[m].won;

    JsonArray players = doc.createNestedArray("p");
    for (int p = 0; p < g_matches[m].playerCount; p++) {
      JsonObject po = players.createNestedObject();
      PlayerStats& ps = g_matches[m].players[p];
      po["n"]  = ps.name;
      po["ag"] = ps.agent;
      po["k"]  = ps.kills;
      po["d"]  = ps.deaths;
      po["a"]  = ps.assists;
      po["hs"] = ps.hs_pct;
      po["ac"] = ps.acs;
      po["dd"] = ps.dd_per_round;
      po["me"] = ps.isMe;
    }

    String json;
    serializeJson(doc, json);

    char key[8];
    snprintf(key, sizeof(key), "m%d", m);
    prefs.putString(key, json);
  }

  prefs.putInt("count", g_matchCount);
  prefs.end();
}


// Reads match history from NVS flash back into the ring buffer.
// Called once at boot before the first API fetch so the display
// shows previous match data immediately on startup.
void loadHistory() {
  prefs.begin("valtracker", true);
  g_matchCount = prefs.getInt("count", 0);

  for (int m = 0; m < g_matchCount && m < MAX_MATCHES; m++) {
    char key[8];
    snprintf(key, sizeof(key), "m%d", m);
    String json = prefs.getString(key, "");
    if (json.length() == 0) continue;

    DynamicJsonDocument doc(4096);
    if (deserializeJson(doc, json)) continue;

    g_matches[m].matchId     = doc["id"].as<String>();
    g_matches[m].mapName     = doc["map"].as<String>();
    g_matches[m].scoreUs     = doc["su"].as<int>();
    g_matches[m].scoreThem   = doc["st"].as<int>();
    g_matches[m].won         = doc["won"].as<bool>();
    g_matches[m].valid       = true;
    g_matches[m].playerCount = 0;

    JsonArray players = doc["p"].as<JsonArray>();
    for (JsonObject po : players) {
      if (g_matches[m].playerCount >= MAX_PLAYERS) break;
      PlayerStats& ps = g_matches[m].players[g_matches[m].playerCount++];
      ps.name         = po["n"].as<String>();
      ps.agent        = po["ag"].as<String>();
      ps.kills        = po["k"].as<String>();
      ps.deaths       = po["d"].as<String>();
      ps.assists      = po["a"].as<String>();
      ps.hs_pct       = po["hs"].as<String>();
      ps.acs          = po["ac"].as<String>();
      ps.dd_per_round = po["dd"].as<String>();
      ps.isMe         = po["me"].as<bool>();
    }
  }

  prefs.end();
  Serial.printf("Loaded %d matches from NVS\n", g_matchCount);
}


// Reads the rotary encoder and button on every loop iteration.
// Rotation direction is determined by reading DT when CLK falls.
// Button distinguishes short click (go forward) from long hold
// (go back one level). Any input resets the idle timer to
// prevent the screensaver from activating while in use.
void handleEncoder() {
  int currentCLK = digitalRead(ENC_CLK);

  if (currentCLK != g_lastCLK && currentCLK == LOW) {
    g_lastInput = millis();

    if (g_mode == SCREENSAVER) {
      wakeFromScreensaver();
      g_lastCLK = currentCLK;
      return;
    }

    if (g_mode == HISTORY && g_matchCount > 0) {
      if (digitalRead(ENC_DT) == HIGH) {
        g_selectedMatch = (g_selectedMatch + 1) % g_matchCount;
      } else {
        g_selectedMatch = (g_selectedMatch - 1 + g_matchCount) % g_matchCount;
      }
      renderHistory();

    } else if (g_mode == LIST) {
      int count = g_matches[g_selectedMatch].playerCount;
      if (count > 0) {
        if (digitalRead(ENC_DT) == HIGH) {
          g_selectedPlayer = (g_selectedPlayer + 1) % count;
        } else {
          g_selectedPlayer = (g_selectedPlayer - 1 + count) % count;
        }
        renderList();
      }

    } else if (g_mode == DETAIL) {
      if (digitalRead(ENC_DT) == HIGH) {
        g_statPage = (g_statPage + 1) % 2;
      } else {
        g_statPage = (g_statPage - 1 + 2) % 2;
      }
      renderDetail(
        g_matches[g_selectedMatch].players[g_selectedPlayer],
        g_matches[g_selectedMatch]);
    }
  }
  g_lastCLK = currentCLK;

  int btnState = digitalRead(ENC_SW);

  if (btnState == LOW && !g_btnPressed) {
    g_btnPressed   = true;
    g_btnPressTime = millis();
    g_lastInput    = millis();
  }

  if (btnState == HIGH && g_btnPressed) {
    g_btnPressed = false;
    unsigned long held = millis() - g_btnPressTime;

    if (g_mode == SCREENSAVER) {
      wakeFromScreensaver();
      return;
    }

    if (held >= LONG_PRESS_MS) {
      if (g_mode == DETAIL) {
        g_mode = LIST;
        renderList();
      } else if (g_mode == LIST) {
        g_mode = HISTORY;
        renderHistory();
      }

    } else {
      if (g_mode == HISTORY && g_dataReady) {
        g_mode           = LIST;
        g_selectedPlayer = 0;
        renderList();

      } else if (g_mode == LIST) {
        g_mode     = DETAIL;
        g_statPage = 0;
        renderDetail(
          g_matches[g_selectedMatch].players[g_selectedPlayer],
          g_matches[g_selectedMatch]);
      }
    }
  }
}


// Renders the match history screen showing the last 3 matches
// with map name, score, and W/L result. The selected match
// is highlighted with an inverted row and arrow indicator.
void renderHistory() {
  display.clearDisplay();

  display.fillRect(0, 0, SCREEN_WIDTH, 10, SSD1306_WHITE);
  display.setTextColor(SSD1306_BLACK);
  display.setTextSize(1);
  display.setCursor(25, 2);
  display.print(F("MATCH HISTORY"));

  if (!g_dataReady || g_matchCount == 0) {
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(4, 24);
    display.print(F("No matches yet"));
    display.setCursor(4, 36);
    display.print(F("Fetching..."));
    display.display();
    return;
  }

  int y = 12;
  for (int i = 0; i < g_matchCount && y < SCREEN_HEIGHT; i++) {
    MatchRecord& mr = g_matches[i];
    bool selected = (i == g_selectedMatch);

    if (selected) {
      display.fillRect(0, y, SCREEN_WIDTH, 11, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    } else {
      display.setTextColor(SSD1306_WHITE);
    }

    display.setCursor(2, y + 2);
    display.print(selected ? F(">") : F(" "));
    display.print(mr.mapName);

    char scoreStr[12];
    snprintf(scoreStr, sizeof(scoreStr), "%d-%d %s",
             mr.scoreUs, mr.scoreThem, mr.won ? "W" : "L");
    int scoreX = SCREEN_WIDTH - (strlen(scoreStr) * 6) - 2;
    display.setCursor(scoreX, y + 2);
    display.print(scoreStr);

    y += 11;
  }

  display.display();
}


// Renders the player list for the selected match showing
// each player's name and agent. Your entry is marked with *.
// The selected player is highlighted with an inverted row.
// Map name is shown centered below the header.
void renderList() {
  display.clearDisplay();

  if (!g_dataReady || g_matchCount == 0) {
    showMessage("No Data", "Check WiFi");
    return;
  }

  MatchRecord& mr = g_matches[g_selectedMatch];

  display.fillRect(0, 0, SCREEN_WIDTH, 10, SSD1306_WHITE);
  display.setTextColor(SSD1306_BLACK);
  display.setTextSize(1);
  display.setCursor(16, 2);
  display.print(F("VALORANT TRACKER"));

  display.setTextColor(SSD1306_WHITE);
  int mapX = (SCREEN_WIDTH - (mr.mapName.length() * 6)) / 2;
  display.setCursor(mapX, 12);
  display.print(mr.mapName);

  int y = 22;
  for (int i = 0; i < mr.playerCount && y < SCREEN_HEIGHT; i++) {
    PlayerStats& p = mr.players[i];
    bool selected  = (i == g_selectedPlayer);

    if (selected) {
      display.fillRect(0, y, SCREEN_WIDTH, 9, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    } else {
      display.setTextColor(SSD1306_WHITE);
    }

    display.setCursor(2, y + 1);
    display.print(p.isMe ? F("*") : F(" "));

    String name = p.name;
    if (name.length() > 9) name = name.substring(0, 9);
    display.print(name);

    String agentStr = p.agent;
    if (agentStr.length() > 8) agentStr = agentStr.substring(0, 8);
    int agentX = SCREEN_WIDTH - (agentStr.length() * 6) - 2;
    display.setCursor(agentX, y + 1);
    display.print(agentStr);

    y += 9;
  }

  display.display();
}


// Renders the detail view for a single player. Page 0 shows
// K/D/A centered on screen. Page 1 shows HS%, ACS, and DD/R
// right-aligned. Page indicator dots are centered at the bottom.
// Rotation cycles between pages, click goes back to list.
void renderDetail(PlayerStats& p, MatchRecord& match) {
  display.clearDisplay();

  display.fillRect(0, 0, SCREEN_WIDTH, 12, SSD1306_WHITE);
  display.setTextColor(SSD1306_BLACK);
  display.setTextSize(1);
  display.setCursor(16, 2);
  display.print(F("VALORANT TRACKER"));

  display.setTextColor(SSD1306_WHITE);
  display.setCursor(2, 15);
  String nm = p.name;
  if (nm.length() > 6) nm = nm.substring(0, 6);
  display.print(nm);

  int agX = (SCREEN_WIDTH - (p.agent.length() * 6)) / 2;
  display.setCursor(agX, 15);
  display.print(p.agent);

  char scoreStr[8];
  snprintf(scoreStr, sizeof(scoreStr), "%d-%d",
           match.scoreUs, match.scoreThem);
  int scoreX = SCREEN_WIDTH - (strlen(scoreStr) * 6) - 2;
  display.setCursor(scoreX, 15);
  display.print(scoreStr);

  display.drawLine(0, 25, SCREEN_WIDTH, 25, SSD1306_WHITE);

  if (g_statPage == 0) {
    display.setCursor(37, 29);
    display.print(F("K / D / A"));

    String kda = p.kills + " / " + p.deaths + " / " + p.assists;
    int kdaX = (SCREEN_WIDTH - (kda.length() * 6)) / 2;
    display.setCursor(kdaX, 42);
    display.print(kda);

  } else {
    display.setCursor(2, 29);
    display.print(F("HS%"));
    display.setCursor(SCREEN_WIDTH - (p.hs_pct.length() * 6) - 2, 29);
    display.print(p.hs_pct);

    display.setCursor(2, 40);
    display.print(F("ACS"));
    display.setCursor(SCREEN_WIDTH - (p.acs.length() * 6) - 2, 40);
    display.print(p.acs);

    display.setCursor(2, 51);
    display.print(F("^DD"));
    display.setCursor(SCREEN_WIDTH - (p.dd_per_round.length() * 6) - 2, 51);
    display.print(p.dd_per_round);
  }

  if (g_statPage == 0) {
    display.fillCircle(61, 60, 2, SSD1306_WHITE);
    display.drawCircle(67, 60, 2, SSD1306_WHITE);
  } else {
    display.drawCircle(61, 60, 2, SSD1306_WHITE);
    display.fillCircle(67, 60, 2, SSD1306_WHITE);
  }

  display.display();
}


// Displays a one or two line status message centered on screen.
// Used for WiFi connecting, loading states, and error messages.
void showMessage(const char* line1, const char* line2) {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 20);
  display.println(line1);
  if (line2) {
    display.setCursor(0, 34);
    display.println(line2);
  }
  display.display();
}
