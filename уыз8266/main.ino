#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <SPI.h>
#include <MFRC522.h>
#include <DHT.h>

// ==================================================
// WIFI
// ==================================================

const char* WIFI_SSID = "Umbrella_Network";
const char* WIFI_PASSWORD = "Umbrella2026";
const char* SERVER_URL = "http://192.168.4.1/status";

WiFiClient wifiClient;

// ==================================================
// RFID RC522
// ==================================================

#define RFID_SS_PIN  D4
#define RFID_RST_PIN D3

MFRC522 rfid(RFID_SS_PIN, RFID_RST_PIN);

byte umbrellaUID[] = {
  0x53, 0xEA, 0xC6, 0x2C, 0xA0, 0x00, 0x01
};

const byte UMBRELLA_UID_LENGTH = 7;

unsigned long lastRFIDCheck = 0;
const unsigned long RFID_INTERVAL = 100;

unsigned long lastUmbrellaSeen = 0;
const unsigned long UMBRELLA_TIMEOUT = 5000;

bool umbrellaPresent = false;

// ==================================================
// АВТОМАТИЧЕСКОЕ ВОССТАНОВЛЕНИЕ RC522
// ==================================================

unsigned long lastReaderCheck = 0;

const unsigned long READER_CHECK_INTERVAL = 2000;

byte readerErrorCount = 0;

const byte MAX_READER_ERRORS = 3;

bool readerReady = false;

unsigned long lastReaderReset = 0;

// Минимальный интервал между сбросами

const unsigned long RESET_COOLDOWN = 5000;

// ==================================================
// ДИАГНОСТИКА RFID
// ==================================================

unsigned long umbrellaReads = 0;
unsigned long otherTagReads = 0;
unsigned long selectErrors = 0;
unsigned long noTagReads = 0;

unsigned long diagnosticTimer = 0;

const unsigned long DIAGNOSTIC_INTERVAL = 5000;

// ==================================================
// DHT11
// ==================================================

#define DHT_PIN D2
#define DHT_TYPE DHT11

DHT dht(DHT_PIN, DHT_TYPE);

float temperature = 0;
float humidity = 0;

bool sensorError = true;

unsigned long lastSensorRead = 0;

const unsigned long SENSOR_INTERVAL = 2000;

// ==================================================
// РЕЛЕ
// ==================================================

#define RELAY_HEATER D1
#define RELAY_COOLER D0

bool drying = false;

// ==================================================
// WIFI И ОТПРАВКА ДАННЫХ
// ==================================================

unsigned long lastWiFiAttempt = 0;

const unsigned long WIFI_RECONNECT_INTERVAL = 5000;

unsigned long lastSendTime = 0;

const unsigned long SEND_INTERVAL = 2000;

// ==================================================
// ПРОВЕРКА UID
// ==================================================

bool isUmbrellaUID(MFRC522::Uid *uid) {

  if (uid->size != UMBRELLA_UID_LENGTH) {
    return false;
  }

  for (byte i = 0; i < UMBRELLA_UID_LENGTH; i++) {

    if (uid->uidByte[i] != umbrellaUID[i]) {
      return false;
    }
  }

  return true;
}

// ==================================================
// ПЕРЕИНИЦИАЛИЗАЦИЯ RC522
// ==================================================

void resetRFID() {

  if (millis() - lastReaderReset < RESET_COOLDOWN &&
      lastReaderReset != 0) {

    return;
  }

  lastReaderReset = millis();

  Serial.println();
  Serial.println("================================");
  Serial.println("ОШИБКА СВЯЗИ С RC522");
  Serial.println("ПЕРЕЗАПУСК RFID-СЧИТЫВАТЕЛЯ");
  Serial.println("================================");

  readerReady = false;

  // Аппаратный сброс через RST

  pinMode(RFID_RST_PIN, OUTPUT);

  digitalWrite(RFID_RST_PIN, LOW);
  delay(50);

  digitalWrite(RFID_RST_PIN, HIGH);
  delay(50);

  // Повторная инициализация SPI

  SPI.begin();

  rfid.PCD_Init();

  delay(50);

  byte version =
    rfid.PCD_ReadRegister(MFRC522::VersionReg);

  Serial.print("ВЕРСИЯ RC522 ПОСЛЕ СБРОСА: 0x");
  Serial.println(version, HEX);

  if (version != 0x00 && version != 0xFF) {

    readerReady = true;

    readerErrorCount = 0;

    Serial.println("RC522 УСПЕШНО ВОССТАНОВЛЕН");
    } else {

    readerReady = false;

    Serial.println("RC522 НЕ ОТВЕЧАЕТ");
  }

  Serial.println("================================");
}

// ==================================================
// ПРОВЕРКА СВЯЗИ С RC522
// ==================================================

void checkReaderHealth() {

  if (millis() - lastReaderCheck <
      READER_CHECK_INTERVAL) {

    return;
  }

  lastReaderCheck = millis();

  byte version =
    rfid.PCD_ReadRegister(MFRC522::VersionReg);

  // 0x00 и 0xFF обычно означают отсутствие
  // нормального ответа от считывателя

  if (version == 0x00 || version == 0xFF) {

    readerErrorCount++;

    Serial.print("ОШИБКА ПРОВЕРКИ RC522: ");
    Serial.print(readerErrorCount);
    Serial.print("/");
    Serial.println(MAX_READER_ERRORS);

    if (readerErrorCount >= MAX_READER_ERRORS) {

      resetRFID();
    }

  } else {

    if (!readerReady) {

      Serial.println("СВЯЗЬ С RC522 ВОССТАНОВЛЕНА");
    }

    readerReady = true;

    readerErrorCount = 0;
  }
}

// ==================================================
// СЧИТЫВАНИЕ RFID
// ==================================================

void checkRFID() {

  if (!readerReady) {
    return;
  }

  if (millis() - lastRFIDCheck < RFID_INTERVAL) {
    return;
  }

  lastRFIDCheck = millis();

  byte bufferATQA[2];

  byte bufferSize = sizeof(bufferATQA);

  MFRC522::StatusCode status =
    rfid.PICC_WakeupA(bufferATQA, &bufferSize);

  if (status != MFRC522::STATUS_OK &&
      status != MFRC522::STATUS_COLLISION) {

    noTagReads++;

    return;
  }

  MFRC522::Uid scannedUID;

  status = rfid.PICC_Select(&scannedUID);

  if (status != MFRC522::STATUS_OK) {

    selectErrors++;

    return;
  }

  if (isUmbrellaUID(&scannedUID)) {

    umbrellaReads++;

    lastUmbrellaSeen = millis();

    if (!umbrellaPresent) {

      umbrellaPresent = true;

      Serial.println();
      Serial.println("================================");
      Serial.println("ЗОНТ ОБНАРУЖЕН В БОКСЕ");
      Serial.println("МЕТКА СНОВА СЧИТЫВАЕТСЯ");
      Serial.println("================================");
    }

  } else {

    otherTagReads++;
  }

  rfid.PICC_HaltA();

  rfid.PCD_StopCrypto1();
}

// ==================================================
// ДИАГНОСТИКА RFID
// ==================================================

void printRFIDDiagnostics() {

  if (millis() - diagnosticTimer <
      DIAGNOSTIC_INTERVAL) {

    return;
  }

  diagnosticTimer = millis();

  Serial.println();
  Serial.println("========== ДИАГНОСТИКА RFID ==========");

  Serial.print("УСПЕШНЫХ СЧИТЫВАНИЙ: ");
  Serial.println(umbrellaReads);

  Serial.print("ПОСТОРОННИХ МЕТОК: ");
  Serial.println(otherTagReads);

  Serial.print("ОШИБОК ВЫБОРА КАРТЫ: ");
  Serial.println(selectErrors);

  Serial.print("ОПРОСОВ БЕЗ МЕТКИ: ");
  Serial.println(noTagReads);

  Serial.print("СВЯЗЬ С RC522: ");
  Serial.println(readerReady ? "НОРМАЛЬНАЯ" : "НЕТ СВЯЗИ");

  Serial.print("ЗОНТ: ");
  Serial.println(umbrellaPresent ? "В БОКСЕ" : "ОТСУТСТВУЕТ");

  Serial.println("======================================");

  umbrellaReads = 0;
  otherTagReads = 0;
  selectErrors = 0;
  noTagReads = 0;
}

// ==================================================
// КОНТРОЛЬ ПРИСУТСТВИЯ ЗОНТА
// ==================================================

void updateUmbrellaPresence() {

  bool previousState = umbrellaPresent;

  if (lastUmbrellaSeen == 0) {

    umbrellaPresent = false;

  } else {

    umbrellaPresent =
      (millis() - lastUmbrellaSeen <= UMBRELLA_TIMEOUT);
  }

  if (previousState && !umbrellaPresent) {

    Serial.println();
    Serial.println("МЕТКА НЕ ОБНАРУЖЕНА 5 СЕКУНД");
    Serial.println("ЗОНТ СЧИТАЕТСЯ ОТСУТСТВУЮЩИМ");
  }
}

// ==================================================
// ЧТЕНИЕ DHT11
// ==================================================

void checkSensors() {

  if (millis() - lastSensorRead < SENSOR_INTERVAL) {
    return;
  }

  lastSensorRead = millis();
  float newHumidity = dht.readHumidity();

  float newTemperature = dht.readTemperature();

  if (isnan(newHumidity) || isnan(newTemperature)) {

    sensorError = true;

    Serial.println("ОШИБКА ЧТЕНИЯ DHT11");

    return;
  }

  humidity = newHumidity;

  temperature = newTemperature;

  sensorError = false;
}

// ==================================================
// УПРАВЛЕНИЕ СУШКОЙ
// ==================================================

void updateDrying() {

  bool previousDrying = drying;

  if (!umbrellaPresent) {

    drying = false;

  } else if (sensorError) {

    drying = false;

  } else if (temperature > 45.0) {

    drying = false;

  } else if (humidity > 45.0) {

    drying = true;

  } else {

    drying = false;
  }

  digitalWrite(
    RELAY_HEATER,
    drying ? HIGH : LOW
  );

  digitalWrite(
    RELAY_COOLER,
    drying ? HIGH : LOW
  );

  if (previousDrying != drying) {

    Serial.println();

    if (drying) {

      Serial.println("СУШКА ВКЛЮЧЕНА");
      Serial.println("ОБА РЕЛЕ ВКЛЮЧЕНЫ");

    } else {

      Serial.println("СУШКА ВЫКЛЮЧЕНА");
      Serial.println("ОБА РЕЛЕ ВЫКЛЮЧЕНЫ");
    }
  }
}

// ==================================================
// WIFI
// ==================================================

void connectWiFi() {

  if (WiFi.status() == WL_CONNECTED) {
    return;
  }

  if (millis() - lastWiFiAttempt <
      WIFI_RECONNECT_INTERVAL) {

    return;
  }

  lastWiFiAttempt = millis();

  Serial.println("ПОДКЛЮЧЕНИЕ К WIFI ESP32...");

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

// ==================================================
// ОТПРАВКА ДАННЫХ НА ESP32
// ==================================================

void sendStatus() {

  if (WiFi.status() != WL_CONNECTED) {
    return;
  }

  String json = "{";

  json += "\"umbrella_present\":";
  json += umbrellaPresent ? "true" : "false";

  json += ",\"is_drying\":";
  json += drying ? "true" : "false";

  json += ",\"temperature\":";

  if (sensorError) {
    json += "null";
  } else {
    json += String(temperature, 1);
  }

  json += ",\"humidity\":";

  if (sensorError) {
    json += "null";
  } else {
    json += String(humidity, 1);
  }

  json += ",\"sensor_error\":";
  json += sensorError ? "true" : "false";

  json += "}";

  HTTPClient http;

  http.begin(wifiClient, SERVER_URL);

  http.addHeader(
    "Content-Type",
    "application/json"
  );

  int httpCode = http.POST(json);

  if (httpCode > 0) {

    Serial.print("ОТПРАВКА НА ESP32: ");
    Serial.println(httpCode);

  } else {

    Serial.print("ОШИБКА ОТПРАВКИ: ");
    Serial.println(http.errorToString(httpCode));
  }

  http.end();
}

// ==================================================
// ОБЩИЙ СТАТУС
// ==================================================

void printSystemStatus() {

  static unsigned long lastPrint = 0;

  if (millis() - lastPrint < 5000) {
    return;
  }

  lastPrint = millis();

  Serial.println();
  Serial.println("========== СОСТОЯНИЕ СИСТЕМЫ ==========");

  Serial.print("ЗОНТ: ");
  Serial.println(umbrellaPresent ? "В БОКСЕ" : "ОТСУТСТВУЕТ");

  Serial.print("ВЛАЖНОСТЬ: ");

  if (sensorError) {
    Serial.println("ОШИБКА");
  } else {
    Serial.print(humidity);
    Serial.println(" %");
  }

  Serial.print("ТЕМПЕРАТУРА: ");

  if (sensorError) {
    Serial.println("ОШИБКА");
  } else {
    Serial.print(temperature);
    Serial.println(" C");
  }

  Serial.print("СУШКА: ");
  Serial.println(drying ? "ВКЛЮЧЕНА" : "ВЫКЛЮЧЕНА");

  Serial.print("RC522: ");
  Serial.println(readerReady ? "ГОТОВ" : "НЕ ОТВЕЧАЕТ");

  Serial.print("WIFI: ");

  Serial.println(
    WiFi.status() == WL_CONNECTED
    ? "ПОДКЛЮЧЕН"
    : "НЕТ СВЯЗИ"
  );

  Serial.println("=======================================");
}

// ==================================================
// SETUP
// ==================================================

void setup() {

  Serial.begin(115200);

  delay(500);

  Serial.println();
  Serial.println("=======================================");
  Serial.println("СИСТЕМА UMBRELLA");
  Serial.println("КОНТРОЛЛЕР ESP8266");
  Serial.println("АВТОМАТИЧЕСКОЕ ВОССТАНОВЛЕНИЕ RC522");
  Serial.println("=======================================");

  // Реле

  pinMode(RELAY_HEATER, OUTPUT);

  pinMode(RELAY_COOLER, OUTPUT);

  digitalWrite(RELAY_HEATER, LOW);

  digitalWrite(RELAY_COOLER, LOW);

  drying = false;

  Serial.println("РЕЛЕ ВЫКЛЮЧЕНЫ");

  // DHT11

  dht.begin();

  Serial.println("DHT11 ЗАПУЩЕН");

  // RFID

  SPI.begin();

  rfid.PCD_Init();

  delay(100);

  byte version =
    rfid.PCD_ReadRegister(MFRC522::VersionReg);

  Serial.print("ВЕРСИЯ RC522: 0x");

  Serial.println(version, HEX);

  if (version != 0x00 && version != 0xFF) {

    readerReady = true;

    Serial.println("RC522 ГОТОВ");

  } else {

    readerReady = false;

    Serial.println("RC522 НЕ ОТВЕЧАЕТ");
  }

  // WIFI

  WiFi.mode(WIFI_STA);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.println("ПОДКЛЮЧЕНИЕ К ESP32...");

  // Первое чтение датчика

  checkSensors();

  diagnosticTimer = millis();

  Serial.println("СИСТЕМА ГОТОВА");
}

// ==================================================
// LOOP
// ==================================================

void loop() {

  // Проверка работоспособности RC522

  checkReaderHealth();

  // Считывание RFID

  checkRFID();

  // Контроль присутствия зонта

  updateUmbrellaPresence();

  // Датчики

  checkSensors();

  // Сушка

  updateDrying();

  // Диагностика

  printRFIDDiagnostics();

  // WIFI

  connectWiFi();

  // Отправка ESP32

  if (millis() - lastSendTime >= SEND_INTERVAL) {

    lastSendTime = millis();

    sendStatus();
  }

  // Общая информация

  printSystemStatus();
}
