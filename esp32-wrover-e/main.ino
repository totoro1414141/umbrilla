/*
 * ==========================================================
 *  Umbria — Стойка аренды зонтов
 *  Один считыватель карт, реле с двойным щелчком
 * ==========================================================
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <MFRC522.h>
#include "DFRobotDFPlayerMini.h"

// ──────────────── НАСТРОЙКИ ────────────────
const char* WIFI_SSID     = "Vtf1234";
const char* WIFI_PASSWORD = "12121212";
//сервер сейчас: http://83.141.95.60:8000
const char* URL_CARD      = "http://83.141.95.60:8000/api/rent/";
const char* DEVICE_TOKEN  = "BMSTU2026";

// Пины
#define RFID_SS_PIN     21
#define RFID_RST_PIN    22
#define DFPLAYER_RX     26
#define DFPLAYER_TX     27
#define DFPLAYER_VOL    25
#define RELAY_PIN       32

// 🎯 НАСТРОЙКА РЕЛЕ
// HIGH-active: модуль срабатывает по +3.3V на IN (большинство китайских)
// LOW-active:  модуль срабатывает по 0V на IN (некоторые модули)
const bool RELAY_ACTIVE_HIGH  = false;
const int  RELAY_IMPULSE_MS   = 1500;   // 3 сек открыто

const unsigned long READ_COOLDOWN_MS = 1500;

// ──────────────── ОБЪЕКТЫ ────────────────
MFRC522               rfid(RFID_SS_PIN, RFID_RST_PIN);
DFRobotDFPlayerMini   dfplayer;
HardwareSerial        dfSerial(2);

bool          dfReady          = false;
String        lastUid          = "";
unsigned long lastReadTime     = 0;

// ──────────────── РЕЛЕ ────────────────
void relayOff() {
  digitalWrite(RELAY_PIN, RELAY_ACTIVE_HIGH ? LOW : HIGH);
}

void relayOn() {
  digitalWrite(RELAY_PIN, RELAY_ACTIVE_HIGH ? HIGH : LOW);
}

void initRelay() {
  // Сначала выставляем уровень "выключено", потом делаем пин выходом
  // Иначе при загрузке ESP может на доли секунды дёрнуть пин
  digitalWrite(RELAY_PIN, RELAY_ACTIVE_HIGH ? LOW : HIGH);
  pinMode(RELAY_PIN, OUTPUT);
  delay(50);
  relayOff();
  Serial.println("🔧 Реле инициализировано");
}

void openLock() {
  Serial.println();
  Serial.println("┌─────────────────────────┐");
  Serial.println("│  🔓 ОТКРЫВАЮ ЗАМОК      │");
  Serial.println("└─────────────────────────┘");
  
  Serial.println("  ► Щелчок 1 (включаем реле)");
  relayOn();
  
  Serial.printf("  ⏱  Держим %d мс...\n", RELAY_IMPULSE_MS);
  delay(RELAY_IMPULSE_MS);
  
  Serial.println("  ► Щелчок 2 (выключаем реле)");
  relayOff();
  
  delay(100);
  Serial.println("  🔒 Замок закрыт");
  Serial.println();
}



// ──────────────── УТИЛИТЫ ────────────────
String uidToString(const MFRC522::Uid &uid) {
  String r = "";
  for (byte i = 0; i < uid.size; i++) {
    if (uid.uidByte[i] < 0x10) r += "0";
    r += String(uid.uidByte[i], HEX);
    if (i < uid.size - 1) r += " ";
  }
  r.toUpperCase();
  return r;
}

void playPhrase(int num) {
  if (!dfReady || num <= 0) return;
  Serial.printf("🔊 Фраза %d\n", num);
  dfplayer.play(num);
}

int jsonGetInt(const String &resp, const String &key, int def = 0) {
  int idx = resp.indexOf("\"" + key + "\"");
  if (idx == -1) return def;
  idx = resp.indexOf(":", idx);
  if (idx == -1) return def;
  idx++;
  while (idx < (int)resp.length() &&
         (resp[idx] == ' ' || resp[idx] == '"')) idx++;
  int end = idx;
  while (end < (int)resp.length() &&
         (isdigit(resp[end]) || resp[end] == '-')) end++;
  if (end == idx) return def;
  return resp.substring(idx, end).toInt();
}

bool jsonGetBool(const String &resp, const String &key) {
  int idx = resp.indexOf("\"" + key + "\"");
  if (idx == -1) return false;
  idx = resp.indexOf(":", idx);
  if (idx == -1) return false;
  String tail = resp.substring(idx, min((int)resp.length(), idx + 20));
  return tail.indexOf("true") != -1;
}

String jsonGetStr(const String &resp, const String &key) {
  int idx = resp.indexOf("\"" + key + "\"");
  if (idx == -1) return "";
  idx = resp.indexOf(":", idx);
  if (idx == -1) return "";
  int q1 = resp.indexOf("\"", idx);
  if (q1 == -1) return "";
  int q2 = resp.indexOf("\"", q1 + 1);
  if (q2 == -1) return "";
  return resp.substring(q1 + 1, q2);
}

// ──────────────── WI-FI ────────────────
void connectWiFi() {
  Serial.print("📶 Wi-Fi: ");
  Serial.println(WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 20000) {
    delay(500); Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("✅ IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("❌ Wi-Fi нет");
  }
}

// ──────────────── HTTP POST ────────────────
String httpPost(const char* url, const String &body) {
  if (WiFi.status() != WL_CONNECTED) {
    connectWiFi();
    if (WiFi.status() != WL_CONNECTED) return "";
  }

  HTTPClient http;
  if (!http.begin(url)) return "";

  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Token", DEVICE_TOKEN);
  http.setTimeout(10000);

  Serial.print("→ POST "); Serial.println(url);
  Serial.print("  body: "); Serial.println(body);

  int code = http.POST(body);
  Serial.printf("  HTTP %d\n", code);

  String resp = "";
  if (code > 0) {
    resp = http.getString();
    Serial.print("  resp: "); Serial.println(resp);
  } else {
    Serial.print("  err:  "); Serial.println(http.errorToString(code));
  }
  http.end();
  return resp;
}

// 🎯 Обработать ответ от сервера
void handleResponse(const String &resp) {
  if (resp.length() == 0) {
    playPhrase(5);
    return;
  }

  String action = jsonGetStr(resp, "action");
  int    sound  = jsonGetInt(resp, "sound", 0);
  bool   openDr = jsonGetBool(resp, "open_door");

  Serial.printf("  → action=%s sound=%d open=%d\n",
                action.c_str(), sound, openDr ? 1 : 0);

  // 🎯 СНАЧАЛА открываем замок (механика), ПОТОМ играем звук
  if (openDr) openLock();
  if (sound > 0) playPhrase(sound);
}

// ──────────────── SETUP ────────────────
void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.println();
  Serial.println("╔══════════════════════════════════════╗");
  Serial.println("║   Umbria — Стойка зонтов             ║");
  Serial.println("╚══════════════════════════════════════╝");

  // 🎯 РЕЛЕ — инициализируем самым первым делом
  initRelay();
  
  // 🧪 Раскомментируйте для проверки реле при каждой загрузке:
  // testRelay();

  connectWiFi();

  // RFID
  SPI.begin();
  Serial.print("🔷 RFID... ");
  rfid.PCD_Init();
  Serial.println("ok");

  // DFPlayer
  Serial.print("🔷 DFPlayer... ");
  dfSerial.begin(9600, SERIAL_8N1, DFPLAYER_RX, DFPLAYER_TX);
  delay(300);
  if (dfplayer.begin(dfSerial, true, true)) {
    dfplayer.volume(DFPLAYER_VOL);
    dfReady = true;
    delay(300);
    int files = dfplayer.readFileCounts();
    Serial.printf("ok (на SD %d файлов)\n", files);
  } else {
    Serial.println("FAIL");
  }

  Serial.println();
  Serial.println("✨ Готово. Приложите карту.");
}

// ──────────────── LOOP ────────────────
void loop() {
  if (!rfid.PICC_IsNewCardPresent()) return;
  if (!rfid.PICC_ReadCardSerial())   return;

  String uid = uidToString(rfid.uid);

  if (uid == lastUid && millis() - lastReadTime < READ_COOLDOWN_MS) {
    rfid.PICC_HaltA();
    rfid.PCD_StopCrypto1();
    return;
  }
  lastUid      = uid;
  lastReadTime = millis();

  Serial.println();
  Serial.println("═══════════════════════════════════════");
  Serial.print("💳 КАРТА: "); Serial.println(uid);
  Serial.println("═══════════════════════════════════════");

  String body = "{\"card\":\"" + uid + "\",\"box_has_umbrella\":true}";
  String resp = httpPost(URL_CARD, body);
  handleResponse(resp);

  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
  delay(500);
}
