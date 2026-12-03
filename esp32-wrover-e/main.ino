#include <WiFi.h>
#include <WebServer.h>
#include <SPI.h>
#include <MFRC522.h>
#include <DFRobotDFPlayerMini.h>

// ==================================================
// НАСТРОЙКИ WIFI
// ==================================================

const char* WIFI_SSID = "Umbrella_Network";
const char* WIFI_PASSWORD = "Umbrella2026";

IPAddress localIP(192, 168, 4, 1);
IPAddress gateway(192, 168, 4, 1);
IPAddress subnet(255, 255, 255, 0);

WebServer server(80);

// ==================================================
// RFID RC522
// ==================================================

#define RFID_SS_PIN  5
#define RFID_RST_PIN 22

MFRC522 rfid(RFID_SS_PIN, RFID_RST_PIN);

// Обычные пользовательские карты

byte card1[] = {0x09, 0xFE, 0x0C, 0xB4};
byte card2[] = {0x93, 0x94, 0x31, 0x30};

// Аварийная карта для открытия замка

byte emergencyCard[] = {0x39, 0xBC, 0x02, 0x07};

const byte CARD_LENGTH = 4;

unsigned long lastCardRead = 0;
const unsigned long CARD_DELAY = 1200;

// ==================================================
// DFPLAYER MINI
// ==================================================

HardwareSerial dfSerial(2);
DFRobotDFPlayerMini dfPlayer;

#define DFPLAYER_RX 26
#define DFPLAYER_TX 27

bool dfPlayerReady = false;

// ==================================================
// РЕЛЕ ЗАМКА
// ==================================================

#define RELAY_LOCK 32

const unsigned long LOCK_TIME = 1500;

bool lockIsOpen = false;
unsigned long lockOpenTime = 0;

// HIGH = замок открыт
// LOW  = замок закрыт

void openLock() {

  digitalWrite(RELAY_LOCK, HIGH);

  lockIsOpen = true;
  lockOpenTime = millis();

  Serial.println("ЗАМОК ОТКРЫТ");
}

void updateLock() {

  if (lockIsOpen &&
      millis() - lockOpenTime >= LOCK_TIME) {

    digitalWrite(RELAY_LOCK, LOW);

    lockIsOpen = false;

    Serial.println("ЗАМОК ЗАКРЫТ");
  }
}

// ==================================================
// ГОЛОСОВЫЕ СООБЩЕНИЯ
// ==================================================

void playSound(byte number) {

  if (!dfPlayerReady) {

    Serial.println("ОШИБКА: DFPLAYER НЕ ГОТОВ");

    return;
  }

  Serial.print("ВОСПРОИЗВОДИТСЯ СООБЩЕНИЕ №");
  Serial.println(number);

  dfPlayer.play(number);
}

// 1 — Возьмите, пожалуйста, зонт
// 2 — Положите зонт в бокс
// 3 — Зонт возвращён
// 4 — Карта не зарегистрирована
// 5 — Свободных зонтов нет

// ==================================================
// ДАННЫЕ ОТ ESP8266
// ==================================================

bool umbrellaPresent = false;
bool drying = false;
bool sensorError = true;

float temperature = 0;
float humidity = 0;

bool statusReceived = false;

unsigned long lastStatusTime = 0;

const unsigned long STATUS_TIMEOUT = 7000;

// ==================================================
// СОСТОЯНИЕ АРЕНДЫ
// ==================================================

bool hasBorrower = false;

bool awaitingPickup = false;
bool awaitingReturn = false;

bool umbrellaWasRemoved = false;

byte borrowerUID[CARD_LENGTH];

// ==================================================
// ВСПОМОГАТЕЛЬНЫЕ ФУНКЦИИ JSON
// ==================================================

String getJsonValue(String json, String key) {

  String searchKey = "\"" + key + "\"";

  int position = json.indexOf(searchKey);

  if (position < 0) {
    return "";
  }

  position = json.indexOf(':', position);

  if (position < 0) {
    return "";
  }

  int start = position + 1;

  while (start < json.length() &&
         json[start] == ' ') {
    start++;
  }

  int end = start;

  while (end < json.length() &&
         json[end] != ',' &&
         json[end] != '}') {
    end++;
  }

  String value = json.substring(start, end);

  value.trim();

  return value;
}

bool jsonBool(String json, String key) {

  String value = getJsonValue(json, key);

  return value == "true";
}

// ==================================================
// ЗАВЕРШЕНИЕ АРЕНДЫ
// ==================================================

void finishRental() {
  Serial.println();
  Serial.println("================================");
  Serial.println("ЗОНТ УСПЕШНО ВОЗВРАЩЕН!");
  Serial.println("АРЕНДА ЗАВЕРШЕНА");
  Serial.println("================================");

  playSound(3);

  hasBorrower = false;

  awaitingPickup = false;
  awaitingReturn = false;

  umbrellaWasRemoved = false;
}

// ==================================================
// ПРИЕМ ДАННЫХ ОТ ESP8266
// ==================================================

void handleStatus() {

  String body = server.arg("plain");

  Serial.println();
  Serial.println("===== ПОЛУЧЕНЫ ДАННЫЕ ОТ ESP8266 =====");

  Serial.println(body);

  if (body.length() == 0) {

    server.send(
      400,
      "application/json",
      "{\"error\":\"empty body\"}"
    );

    return;
  }

  umbrellaPresent = jsonBool(body, "umbrella_present");

  drying = jsonBool(body, "is_drying");

  sensorError = jsonBool(body, "sensor_error");

  String tempValue = getJsonValue(body, "temperature");
  String humValue = getJsonValue(body, "humidity");

  if (!sensorError &&
      tempValue.length() > 0 &&
      humValue.length() > 0 &&
      tempValue != "null" &&
      humValue != "null") {

    temperature = tempValue.toFloat();
    humidity = humValue.toFloat();

  } else {

    sensorError = true;
  }

  statusReceived = true;

  lastStatusTime = millis();

  Serial.print("НАЛИЧИЕ ЗОНТА: ");

  Serial.println(
    umbrellaPresent ? "ЗОНТ В БОКСЕ" : "ЗОНТА НЕТ"
  );

  Serial.print("СУШКА: ");

  Serial.println(
    drying ? "ВКЛЮЧЕНА" : "ВЫКЛЮЧЕНА"
  );

  if (!sensorError) {

    Serial.print("ТЕМПЕРАТУРА: ");
    Serial.print(temperature);
    Serial.println(" C");

    Serial.print("ВЛАЖНОСТЬ: ");
    Serial.print(humidity);
    Serial.println(" %");

  } else {

    Serial.println("ОШИБКА ДАТЧИКОВ");
  }

  // Если зонт забрали, ожидаем его возвращения

  if (hasBorrower && awaitingReturn) {

    if (!umbrellaPresent) {

      umbrellaWasRemoved = true;
    }

    // Зонт отсутствовал, а теперь снова обнаружен

    if (umbrellaWasRemoved && umbrellaPresent) {

      finishRental();
    }
  }

  Serial.println("======================================");

  server.send(
    200,
    "application/json",
    "{\"status\":\"ok\"}"
  );
}

// ==================================================
// СРАВНЕНИЕ UID
// ==================================================

bool compareUID(byte* scannedUID, byte* savedUID) {

  for (byte i = 0; i < CARD_LENGTH; i++) {

    if (scannedUID[i] != savedUID[i]) {

      return false;
    }
  }

  return true;
}

bool isRegisteredCard(byte* uid) {

  if (compareUID(uid, card1)) {
    return true;
  }

  if (compareUID(uid, card2)) {
    return true;
  }

  return false;
}

bool isEmergencyCard(byte* uid) {

  return compareUID(uid, emergencyCard);
}

bool isBorrowerCard(byte* uid) {

  return compareUID(uid, borrowerUID);
}

// ==================================================
// ОБРАБОТКА КАРТЫ
// ==================================================

void processCard(byte* uid) {

  Serial.println();
  Serial.println("================================");
  Serial.println("ОБНАРУЖЕНА RFID-КАРТА");

  Serial.print("UID КАРТЫ: ");

  for (byte i = 0; i < CARD_LENGTH; i++) {

    if (uid[i] < 0x10) {
      Serial.print("0");
    }

    Serial.print(uid[i], HEX);

    Serial.print(" ");
  }

  Serial.println();

  // -----------------------------------------------
  // АВАРИЙНЫЙ ПРОПУСК
  // -----------------------------------------------

  if (isEmergencyCard(uid)) {

    Serial.println("АВАРИЙНЫЙ ПРОПУСК РАСПОЗНАН");
    Serial.println("ПРИНУДИТЕЛЬНОЕ ОТКРЫТИЕ ЗАМКА");

    openLock();

    Serial.println("СОСТОЯНИЕ АРЕНДЫ НЕ ИЗМЕНЕНО");

    return;
  }

  // -----------------------------------------------
  // ПРОВЕРКА РЕГИСТРАЦИИ
  // -----------------------------------------------

  if (!isRegisteredCard(uid)) {

    Serial.println("КАРТА НЕ ЗАРЕГИСТРИРОВАНА");

    playSound(4);

    return;
  }
  // -----------------------------------------------
  // ПРОВЕРКА СВЯЗИ
  // -----------------------------------------------

  bool connectionOK =
    statusReceived &&
    millis() - lastStatusTime <= STATUS_TIMEOUT;

  if (!connectionOK) {

    Serial.println("НЕТ СВЯЗИ С ESP8266");

    return;
  }

  // -----------------------------------------------
  // ПРОВЕРКА ДАТЧИКОВ
  // -----------------------------------------------

  if (sensorError) {

    Serial.println("ОШИБКА ДАТЧИКОВ");

    return;
  }

  // =================================================
  // СЦЕНАРИЙ 1. ЗОНТ СВОБОДЕН
  // =================================================

  if (!hasBorrower) {

    if (!umbrellaPresent) {

      Serial.println("СВОБОДНЫХ ЗОНТОВ НЕТ");

      playSound(5);

      return;
    }

    // Сохраняем карту владельца

    for (byte i = 0; i < CARD_LENGTH; i++) {

      borrowerUID[i] = uid[i];
    }

    hasBorrower = true;

    awaitingPickup = true;
    awaitingReturn = false;

    umbrellaWasRemoved = false;

    Serial.println("НАЧАТА АРЕНДА ЗОНТА");
    Serial.println("ОЖИДАЕТСЯ, ЧТО ПОЛЬЗОВАТЕЛЬ ЗАБЕРЕТ ЗОНТ");

    playSound(1);

    openLock();

    return;
  }

  // =================================================
  // СЦЕНАРИЙ 2. ЗОНТ УЖЕ ВЫДАН ДРУГОМУ ПОЛЬЗОВАТЕЛЮ
  // =================================================

  if (!isBorrowerCard(uid)) {

    Serial.println("ЗОНТ УЖЕ ВЫДАН ДРУГОМУ ПОЛЬЗОВАТЕЛЮ");

    playSound(5);

    return;
  }

  // =================================================
  // СЦЕНАРИЙ 3. ПОЛЬЗОВАТЕЛЬ ЗАБИРАЕТ ЗОНТ
  // =================================================

  if (awaitingPickup) {

    if (umbrellaPresent) {

      Serial.println("ЗОНТ ВСЕ ЕЩЕ В БОКСЕ");
      Serial.println("ПОВТОРНОЕ ОТКРЫТИЕ ДЛЯ ПОЛУЧЕНИЯ");

      playSound(1);

      openLock();

      return;
    }

    // Зонт уже забрали.
    // Теперь пользователь может начать возврат.

    awaitingPickup = false;

    Serial.println("ЗОНТ ЗАБРАН ПОЛЬЗОВАТЕЛЕМ");
  }

  // =================================================
  // СЦЕНАРИЙ 4. ВОЗВРАТ ЗОНТА
  // =================================================

  if (!awaitingReturn) {

    awaitingReturn = true;

    umbrellaWasRemoved = !umbrellaPresent;

    Serial.println("НАЧАТ ПРОЦЕСС ВОЗВРАТА");

    playSound(2);

    openLock();

    return;
  }

  // =================================================
  // СЦЕНАРИЙ 5. ПОВТОРНОЕ ОТКРЫТИЕ ПРИ ВОЗВРАТЕ
  // =================================================

  if (awaitingReturn) {

    if (!umbrellaPresent) {

      Serial.println("ЗОНТ ЕЩЕ НЕ ВЕРНУТ");
      Serial.println("ПОВТОРНОЕ ОТКРЫТИЕ ДЛЯ ВОЗВРАТА");

      playSound(2);

      openLock();

      return;
    }

    Serial.println("ЗОНТ УЖЕ ОБНАРУЖЕН В БОКСЕ");
    Serial.println("ОЖИДАЕТСЯ ПОДТВЕРЖДЕНИЕ ВОЗВРАТА");

    return;
  }
}

// ==================================================
// СЧИТЫВАНИЕ RFID
// ==================================================

void checkRFID() {

  if (millis() - lastCardRead < CARD_DELAY) {

    return;
  }

  if (!rfid.PICC_IsNewCardPresent()) {

    return;
  }

  if (!rfid.PICC_ReadCardSerial()) {

    return;
  }

  lastCardRead = millis();

  if (rfid.uid.size == CARD_LENGTH) {

    processCard(rfid.uid.uidByte);

  } else {

    Serial.println("ОШИБКА: НЕПОДХОДЯЩАЯ ДЛИНА UID");
  }

  rfid.PICC_HaltA();

  rfid.PCD_StopCrypto1();
}

// ==================================================
// ЗАПУСК WIFI
// ==================================================

void startWiFi() {

  WiFi.mode(WIFI_AP);

  WiFi.softAPConfig(
    localIP,
    gateway,
    subnet
  );

  bool result = WiFi.softAP(
    WIFI_SSID,
    WIFI_PASSWORD
  );

  if (result) {

    Serial.println("ТОЧКА ДОСТУПА WIFI ЗАПУЩЕНА");

    Serial.print("ИМЯ СЕТИ: ");
    Serial.println(WIFI_SSID);

    Serial.print("IP-АДРЕС: ");
    Serial.println(WiFi.softAPIP());

  } else {

    Serial.println("ОШИБКА ЗАПУСКА WIFI");
  }
}
// ==================================================
// SETUP
// ==================================================

void setup() {

  Serial.begin(115200);

  delay(500);

  Serial.println();
  Serial.println("========================================");
  Serial.println("СИСТЕМА UMBRELLA");
  Serial.println("ГЛАВНЫЙ КОНТРОЛЛЕР ESP32");
  Serial.println("========================================");

  // Реле замка

  pinMode(RELAY_LOCK, OUTPUT);

  digitalWrite(RELAY_LOCK, LOW);

  Serial.println("ЗАМОК: ЗАКРЫТ");

  // RFID

  SPI.begin(
    18, // SCK
    19, // MISO
    23, // MOSI
    RFID_SS_PIN
  );

  rfid.PCD_Init();

  delay(100);

  byte version =
    rfid.PCD_ReadRegister(MFRC522::VersionReg);

  Serial.print("ВЕРСИЯ RFID RC522: 0x");

  Serial.println(version, HEX);

  // DFPlayer

  dfSerial.begin(
    9600,
    SERIAL_8N1,
    DFPLAYER_RX,
    DFPLAYER_TX
  );

  Serial.println("ЗАПУСК DFPLAYER...");

  if (dfPlayer.begin(dfSerial)) {

    dfPlayerReady = true;

    dfPlayer.volume(30);

    Serial.println("DFPLAYER ГОТОВ К РАБОТЕ");

  } else {

    dfPlayerReady = false;

    Serial.println("ОШИБКА DFPLAYER");
  }

  // WIFI

  startWiFi();

  // HTTP

  server.on(
    "/status",
    HTTP_POST,
    handleStatus
  );

  server.on("/", HTTP_GET, []() {

    server.send(
      200,
      "text/plain",
      "Umbrella ESP32 Server"
    );

  });

  server.begin();

  Serial.println("HTTP-СЕРВЕР ЗАПУЩЕН");

  Serial.println("ОЖИДАНИЕ ДАННЫХ ОТ ESP8266...");

  Serial.println("========================================");
}

// ==================================================
// LOOP
// ==================================================

void loop() {

  server.handleClient();

  checkRFID();

  updateLock();

  // Контроль связи с ESP8266

  if (statusReceived &&
      millis() - lastStatusTime > STATUS_TIMEOUT) {

    statusReceived = false;

    Serial.println("ВНИМАНИЕ: ПОТЕРЯНА СВЯЗЬ С ESP8266");
  }
}
