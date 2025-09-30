#include <WiFiNINA.h>
#include <Arduino_MKRIoTCarrier.h>
#include <IRremote.hpp>   

char ssid[] = "";//wifi name
char pass[] = "";//password

MKRIoTCarrier carrier;
extern bool CARRIER_CASE;

WiFiServer server(80);

const uint8_t  IR_SEND_PIN = 9;         
const uint16_t NEC_ADDR    = 0xDF00;
const uint8_t  CMD_POWER   = 0x1C;
const uint8_t  CMD_OK      = 0x06;
const uint8_t  NEC_REPEATS = 0;          
const uint8_t  BURSTS      = 2;         
const unsigned long INTER_BURST_MS = 120;

const int VIS_LED_PIN = LED_BUILTIN;

enum Status { NO_NET, WAITING, TIMER_SET };
Status statusState = NO_NET;

unsigned long timerEndMs = 0;
bool timerActive = false;

bool authorized = false;      
bool sentThisArm = false;     

const unsigned long BOOT_GUARD_MS = 3000;
unsigned long bootMs = 0;

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
const uint16_t COL_RED    = rgb565(255, 0, 0);
const uint16_t COL_YELLOW = rgb565(255, 215, 0);
const uint16_t COL_GREEN  = rgb565(0, 200, 0);
const uint16_t COL_BLACK  = rgb565(0, 0, 0);
const uint16_t COL_WHITE  = rgb565(255, 255, 255);

void tftCenteredText(const char* line1, const char* line2, uint16_t bg, uint16_t fg) {
  auto &tft = carrier.display;
  tft.fillScreen(bg);
  tft.setTextWrap(false);
  tft.setTextColor(fg);

  tft.setTextSize(3);
  int16_t x1, y1; uint16_t w, h;
  tft.getTextBounds(line1, 0, 0, &x1, &y1, &w, &h);
  int x = (240 - (int)w) / 2; int y = 90;
  tft.setCursor(x < 0 ? 0 : x, y);
  tft.print(line1);

  if (line2 && line2[0]) {
    tft.setTextSize(2);
    tft.getTextBounds(line2, 0, 0, &x1, &y1, &w, &h);
    x = (240 - (int)w) / 2; y = 140;
    tft.setCursor(x < 0 ? 0 : x, y);
    tft.print(line2);
  }
}

void showStatus(Status s, const String &extra = "") {
  statusState = s;
  switch (s) {
    case NO_NET:    tftCenteredText("NO INTERNET", extra.c_str(), COL_RED,    COL_WHITE); break;
    case WAITING:   tftCenteredText("WAITING",     extra.c_str(), COL_YELLOW, COL_BLACK); break;
    case TIMER_SET: tftCenteredText("TIMER SET",   extra.c_str(), COL_GREEN,  COL_BLACK); break;
  }
}

void logLine(const String& msg) {
  auto &tft = carrier.display;
  uint16_t bg = (statusState == NO_NET) ? COL_RED :
                (statusState == WAITING) ? COL_YELLOW : COL_GREEN;
  tft.fillRect(0, 200, 240, 40, bg);
  tft.setTextSize(1);
  tft.setTextColor(COL_BLACK);
  tft.setCursor(10, 210);
  tft.print(msg);
}

bool hasInternet() {
  if (WiFi.status() != WL_CONNECTED) return false;
  int r = WiFi.ping("8.8.8.8");
  return r >= 0;
}

void sendKey(const char* name, uint8_t cmd) {
  for (uint8_t i = 0; i < BURSTS; i++) {
    IrSender.sendNEC(NEC_ADDR, cmd, NEC_REPEATS);
    delay(INTER_BURST_MS);
  }
  digitalWrite(VIS_LED_PIN, HIGH); delay(80); digitalWrite(VIS_LED_PIN, LOW);
}

void sendPowerThenOk() {
  sendKey("POWER", CMD_POWER);
  for (int i = 3; i > 0; --i) { digitalWrite(VIS_LED_PIN, HIGH); delay(300); digitalWrite(VIS_LED_PIN, LOW); delay(700); }
  sendKey("OK", CMD_OK);
}

void sendHomePage(WiFiClient &client, const String &msg = "") {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html; charset=utf-8");
  client.println("Cache-Control: no-store");
  client.println("Connection: close");
  client.println();
  client.println(F("<!doctype html><html><head><meta name='viewport' content='width=device-width, initial-scale=1'>"
                   "<title>MKR Timer</title>"
                   "<style>"
                   "html,body{height:100%;}"
                   "body{font-family:sans-serif;margin:0;padding:0;display:flex;align-items:center;justify-content:center;background:#f4f5f6}"
                   ".card{width:min(92%,520px);margin:auto;padding:24px;border-radius:16px;box-shadow:0 6px 24px rgba(0,0,0,.15);background:#fff}"
                   "h1{font-size:1.4rem;margin:0 0 12px}"
                   "label{display:block;margin:12px 0 6px;font-weight:600}"
                   "input[type=number]{width:100%;font-size:1.6rem;padding:18px 16px;border-radius:12px;border:1px solid #ccc;}"
                   ".btn{display:inline-block;margin-top:16px;padding:16px 18px;font-size:1.2rem;border-radius:12px;border:none;background:#0b5;color:#fff;}"
                   ".btn.cancel{background:#d33;margin-left:8px}"
                   ".msg{margin-top:12px;color:#333;font-size:1rem}"
                   "</style></head><body><div class='card'>"
                   "<h1>MKR Timer Controller</h1>"));
  if (msg.length()) { client.print("<div class='msg'>"); client.print(msg); client.println("</div>"); }
  client.println(F(
    "<form action='/start' method='get'>"
    "<label>Seconds</label>"
    "<input type='number' name='sec' min='1' max='86400' placeholder='e.g. 30' required>"
    "<button class='btn' type='submit'>Start Timer</button>"
    "</form>"
    "<form action='/cancel' method='get'>"
    "<button class='btn cancel' type='submit'>Cancel Timer</button>"
    "</form>"
    "<p style='margin-top:16px;color:#666'>Status is shown on the MKR Carrier screen.</p>"
    "</div></body></html>"
  ));
}

void handleClient(WiFiClient &client) {
  String req = client.readStringUntil('\r');
  client.readStringUntil('\n');
  req.trim();

  if (req.startsWith("GET /start")) {
    int i = req.indexOf("sec=");
    long sec = 0;
    if (i >= 0) {
      int j = req.indexOf(' ', i);
      String qs = req.substring(i + 4, j >= 0 ? j : req.length());
      int amp = qs.indexOf('&'); if (amp >= 0) qs = qs.substring(0, amp);
      sec = qs.toInt();
    }
    if (sec > 0) {
      timerEndMs  = millis() + (unsigned long)sec * 1000UL;
      timerActive = true;
      authorized  = true;      
      sentThisArm = false;     
      showStatus(TIMER_SET, "Timer: " + String(sec) + "s");
      logLine("Timer started: " + String(sec) + "s");
      sendHomePage(client, "Timer started for " + String(sec) + " seconds.");
    } else {
      sendHomePage(client, "Invalid seconds.");
    }

  } else if (req.startsWith("GET /cancel")) {
    timerActive = false;
    authorized  = false;       
    sentThisArm = false;
    showStatus(WAITING, "Canceled");
    logLine("Timer canceled");
    sendHomePage(client, "Timer canceled.");

  } else {
    sendHomePage(client);
  }
}

void setup() {
  pinMode(VIS_LED_PIN, OUTPUT);
  digitalWrite(VIS_LED_PIN, LOW);

  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 200) {}

  bootMs = millis();

  CARRIER_CASE = false;   
  carrier.begin();
  delay(200);
  showStatus(NO_NET, "Connecting...");

  IrSender.begin(IR_SEND_PIN);

  int attempts = 0;
  while (WiFi.begin(ssid, pass) != WL_CONNECTED && attempts < 20) {
    delay(500);
    attempts++;
    if (attempts % 6 == 0) logLine("Still connecting...");
  }

  if (WiFi.status() == WL_CONNECTED) {
    IPAddress ip = WiFi.localIP();
    if (hasInternet()) {
      showStatus(WAITING, ip.toString());
      logLine("Connected: " + ip.toString());
    } else {
      showStatus(NO_NET, "WiFi ok; no internet");
      logLine("WiFi ok; ping failed");
    }
    server.begin();
  } else {
    showStatus(NO_NET, "Failed to connect");
  }
}

unsigned long lastNetCheck = 0;
unsigned long lastCountdownDraw = 0;

void loop() {
  WiFiClient client = server.available();
  if (client) {
    client.setTimeout(2000);
    handleClient(client);
    delay(1);
    client.stop();
  }

  if (millis() - lastNetCheck > 10000) {
    lastNetCheck = millis();
    bool net = hasInternet();
    if (!net && statusState != NO_NET) {
      showStatus(NO_NET, "Disconnected");
      logLine("Internet lost");
    } else if (net && !timerActive && statusState != WAITING) {
      showStatus(WAITING, WiFi.localIP().toString());
      logLine("Back online");
    }
  }

  if (timerActive) {
    long remaining = (long)(timerEndMs - millis());
    if (remaining < 0) remaining = 0;

    if (millis() - lastCountdownDraw > 200) {
      lastCountdownDraw = millis();
      showStatus(TIMER_SET, "Left: " + String(remaining / 1000) + "s");
    }

    if ((long)(millis() - timerEndMs) >= 0) {
      if (authorized && !sentThisArm && (millis() - bootMs > BOOT_GUARD_MS)) {
        sentThisArm = true;     
        authorized  = false;    
        logLine("Sending commands...");
        sendPowerThenOk();
        logLine("Commands sent");
      }
      timerActive = false;      
      if (hasInternet()) showStatus(WAITING, WiFi.localIP().toString());
      else               showStatus(NO_NET, "Disconnected");
    }
  }
}
