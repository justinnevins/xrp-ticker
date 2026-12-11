// Hardware probe build: checks serial, partitions, OLED power, frame buffer and TLS on a real board.
#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <WebSocketsClient.h>
#include <SSD1306Wire.h>
#include <esp_partition.h>
#include <esp_mac.h>
#include "board.h"
#include "certs.h"

#ifndef FW_VERSION
#define FW_VERSION "0.0.0-probe"
#endif

static SSD1306Wire display(OLED_I2C_ADDR, PIN_OLED_SDA, PIN_OLED_SCL, GEOMETRY_128_64, I2C_ONE);
static Preferences prefs;
static String line;
static bool wifiStarted = false;
static bool testsDone = false;
static String lanUrl;
static bool oledOk = false;
static int vextUsed = -1;

static void logf(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.print("XRPT LOG ");
  Serial.println(buf);
}

static bool i2cAck() {
  Wire.beginTransmission(OLED_I2C_ADDR);
  return Wire.endTransmission() == 0;
}

static void resetOled() {
  pinMode(PIN_OLED_RST, OUTPUT);
  digitalWrite(PIN_OLED_RST, LOW);
  delay(20);
  digitalWrite(PIN_OLED_RST, HIGH);
  delay(20);
}

static void probeOled() {
  // Guess 5, pass 1: leave Vext alone (v1 behavior).
  pinMode(PIN_VEXT, INPUT);
  delay(50);
  resetOled();
  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL);
  bool ackOff = i2cAck();
  logf("oled vext=untouched ack=%d", ackOff ? 1 : 0);
  // Pass 2: drive Vext LOW.
  pinMode(PIN_VEXT, OUTPUT);
  digitalWrite(PIN_VEXT, LOW);
  delay(100);
  resetOled();
  bool ackOn = i2cAck();
  logf("oled vext=low ack=%d", ackOn ? 1 : 0);
  vextUsed = 1;
  oledOk = display.init();
  display.flipScreenVertically();
  display.setFont(ArialMT_Plain_16);
  display.clear();
  display.drawString(0, 0, "probe ok");
  display.setFont(ArialMT_Plain_10);
  display.drawString(0, 20, String("fw ") + FW_VERSION);
  display.drawString(0, 34, String("vext ack ") + (ackOff ? "1" : "0") + "/" + (ackOn ? "1" : "0"));
  display.display();
  // Guess 4: the frame buffer is a public member.
  logf("oled init=%d fb=%s", oledOk ? 1 : 0, display.buffer ? "public" : "null");
}

static void printPartitions() {
  esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
  while (it) {
    const esp_partition_t *p = esp_partition_get(it);
    logf("part %s type=%d sub=0x%02x off=0x%06x size=0x%06x", p->label, p->type, p->subtype,
         (unsigned)p->address, (unsigned)p->size);
    it = esp_partition_next(it);
  }
  esp_partition_iterator_release(it);
}

// One WebSocket attempt; returns true when server_info answers.
static bool wsTest(const char *host, uint16_t port, const char *path, int mode /*0 ws,1 wss CA*/) {
  WebSocketsClient ws;
  volatile bool connected = false, answered = false;
  ws.onEvent([&](WStype_t t, uint8_t *payload, size_t len) {
    if (t == WStype_CONNECTED) {
      connected = true;
      ws.sendTXT("{\"id\":1,\"command\":\"server_info\"}");
    } else if (t == WStype_TEXT) {
      if (len && strstr((const char *)payload, "server_state")) answered = true;
    }
  });
  if (mode == 0) ws.begin(host, port, path);
  else ws.beginSslWithCA(host, port, path, XRPT_CA_BUNDLE);
  ws.setReconnectInterval(60000);
  uint32_t t0 = millis();
  while (millis() - t0 < 10000 && !answered) {
    ws.loop();
    delay(5);
  }
  uint32_t ms = millis() - t0;
  ws.disconnect();
  logf("%s %s:%u %s connected=%d ms=%u", mode ? "tls" : "ws", host, port, answered ? "ok" : "fail",
       connected ? 1 : 0, (unsigned)ms);
  return answered;
}

static void runNetTests() {
  // Guess 3: TLS with the certs.h bundle against every preset + the validator hostname (Q6).
  wsTest("xrplcluster.com", 443, "/", 1);
  wsTest("s1.ripple.com", 443, "/", 1);
  wsTest("s2.ripple.com", 443, "/", 1);
  wsTest("xrpl.carbonvibe.com", 6006, "/", 1);
  IPAddress ip;
  bool dnsOk = WiFi.hostByName("xrpl.carbonvibe.com", ip);
  logf("dns xrpl.carbonvibe.com %s %s", dnsOk ? "ok" : "fail", ip.toString().c_str());
  if (lanUrl.startsWith("ws://")) {
    String rest = lanUrl.substring(5);
    int slash = rest.indexOf('/');
    String hp = slash >= 0 ? rest.substring(0, slash) : rest;
    int colon = hp.indexOf(':');
    String h = colon >= 0 ? hp.substring(0, colon) : hp;
    uint16_t port = colon >= 0 ? hp.substring(colon + 1).toInt() : 80;
    wsTest(h.c_str(), port, "/", 0);
  }
  logf("tests done");
}

static void startWifi() {
  prefs.begin("xrpt", true);
  String ssid = prefs.getString("ssid", "");
  String pass = prefs.getString("pass", "");
  lanUrl = prefs.getString("lan", "");
  prefs.end();
  if (ssid.isEmpty()) {
    logf("no wifi configured");
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  wifiStarted = true;
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(100);
  if (WiFi.status() != WL_CONNECTED) {
    logf("wifi fail reason=%d", (int)WiFi.status());
    return;
  }
  Serial.printf("XRPT IP %s\n", WiFi.localIP().toString().c_str());
  configTime(0, 0, "pool.ntp.org");
  t0 = millis();
  while (time(nullptr) < 1700000000 && millis() - t0 < 10000) delay(100);
  logf("time %ld", (long)time(nullptr));
}

static void frameHex() {
  static const char *hx = "0123456789abcdef";
  Serial.print("XRPT OK ");
  for (int i = 0; i < 1024; i++) {
    uint8_t b = display.buffer ? display.buffer[i] : 0;
    Serial.write(hx[b >> 4]);
    Serial.write(hx[b & 15]);
  }
  Serial.println();
}

static void handleLine(const String &l) {
  if (l == "XRPT PING") {
    Serial.printf("XRPT OK PONG %s\n", FW_VERSION);
  } else if (l == "XRPT FRAME") {
    frameHex();
  } else if (l == "XRPT STATE") {
    JsonDocument d;
    d["fw"] = FW_VERSION;
    d["board"] = BOARD_NAME;
    d["mode"] = "probe";
    d["wifi"]["ip"] = WiFi.isConnected() ? WiFi.localIP().toString() : "";
    d["display"]["inverted"] = false;
    d["display"]["brightness"] = 255;
    d["display"]["view"] = "probe";
    Serial.print("XRPT OK ");
    serializeJson(d, Serial);
    Serial.println();
  } else if (l.startsWith("XRPT SET ")) {
    JsonDocument d;
    if (deserializeJson(d, l.substring(9))) {
      Serial.println("XRPT ERR [{\"path\":\"\",\"msg\":\"Bad JSON\"}]");
      return;
    }
    prefs.begin("xrpt", false);
    if (d["wifi"]["ssid"].is<const char *>()) prefs.putString("ssid", d["wifi"]["ssid"].as<const char *>());
    if (d["wifi"]["pass"].is<const char *>()) prefs.putString("pass", d["wifi"]["pass"].as<const char *>());
    if (d["nodes"][0]["url"].is<const char *>()) prefs.putString("lan", d["nodes"][0]["url"].as<const char *>());
    prefs.end();
    Serial.println("XRPT OK SAVED REBOOT");
    Serial.flush();
    delay(300);
    ESP.restart();
  } else if (l == "XRPT RESET") {
    prefs.begin("xrpt", false);
    prefs.clear();
    prefs.end();
    Serial.println("XRPT OK FACTORY");
    Serial.flush();
    delay(300);
    ESP.restart();
  } else if (l.startsWith("XRPT ")) {
    Serial.println("XRPT ERR UNKNOWN");
  }
}

void setup() {
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  delay(50);
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  Serial.printf("XRPT BOOT fw=%s board=%s mac=%02X%02X%02X%02X%02X%02X\n", FW_VERSION, BOARD_NAME, mac[0],
                mac[1], mac[2], mac[3], mac[4], mac[5]);
  logf("probe cdc_on_boot=%d reset=%d", ARDUINO_USB_CDC_ON_BOOT, (int)esp_reset_reason());
  printPartitions();
  probeOled();
  startWifi();
}

void loop() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n') {
      line.trim();
      if (line.length()) handleLine(line);
      line = "";
    } else if (line.length() < 4000) {
      line += c;
    }
  }
  if (!testsDone && WiFi.isConnected()) {
    testsDone = true;
    runNetTests();
  }
  delay(2);
}
