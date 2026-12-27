#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <DHT.h>
#include <ArduinoJson.h>
#include <time.h>
#include <esp_task_wdt.h>
#include <mbedtls/md.h>
#include <Preferences.h>

#include "secrets.h"
#include "ca_cert.h"

#define DHTTYPE DHT22

#define PIN_DHT 21
#define PIN_MQ135 34
#define PIN_LED_HIJAU 19
#define PIN_LED_MERAH 18
#define PIN_BUZZER 5
#define PIN_BTN 4


static const unsigned long SAMPLE_INTERVAL_MS = 3000UL;
static const unsigned long CALIBRATION_DURATION_MS = 60000UL;
static const unsigned long MUTE_NORMAL_RESET_MS = 60000UL;
static const unsigned long WEB_MUTE_TIMEOUT_MS = 300000UL;
static const unsigned long WIFI_RETRY_INTERVAL_MS = 10000UL;
static const unsigned long MQTT_RETRY_INTERVAL_MS = 5000UL;
static const float TEMP_MAX_LOWER_BOUND = 10.0f;
static const float TEMP_MAX_UPPER_BOUND = 60.0f;
static const int AIR_MAX_PCT_LOWER_BOUND = 10;
static const int AIR_MAX_PCT_UPPER_BOUND = 95;
static const float MUTE_REALARM_TEMP_DELTA = 2.0f;
static const float MUTE_REALARM_AIR_DELTA = 15.0f;
static const float TEMP_RATE_WARNING_THRESHOLD = 2.0f;
static const int TEMP_RATE_DEBOUNCE_SAMPLES = 3;
static const int TEMP_WINDOW_SIZE = 20;
static const int AIR_AVG_WINDOW = 10;
static const long HMAC_MAX_DRIFT_SEC = 30;
static const int NONCE_CACHE_SIZE = 16;
static const int WDT_TIMEOUT_SEC = 15;
static const time_t MIN_VALID_EPOCH = 1700000000;


const String TOPIC_TELEMETRY = String(MQTT_TOPIC_PREFIX) + "/telemetry";
const String TOPIC_COMMAND   = String(MQTT_TOPIC_PREFIX) + "/command";
const String TOPIC_STATUS    = String(MQTT_TOPIC_PREFIX) + "/status";
const String TOPIC_CONFIG    = String(MQTT_TOPIC_PREFIX) + "/config";
const String TOPIC_ACK       = String(MQTT_TOPIC_PREFIX) + "/ack";

DHT dht(PIN_DHT, DHTTYPE);
WiFiClientSecure espClient;
PubSubClient mqtt(espClient);
Preferences prefs;


int airBuffer[AIR_AVG_WINDOW] = {0};
int airBufferIdx = 0;
int airBufferCount = 0;

float tempWindow[TEMP_WINDOW_SIZE] = {0};
int tempWindowIdx = 0;
int tempWindowCount = 0;
int rateHighCount = 0;

float lastTemp = 0.0f;
float lastHum = 0.0f;
int lastAirRaw = 0;
int lastAirAvg = 0;
float lastAirPct = 0.0f;
float lastTempRate = 0.0f;


bool isCalibrating = false;
unsigned long calStartTime = 0;
long calSum = 0;
int calSamples = 0;
int airBaseline = 0;


String currentState = "CALIBRATING";
float tempMax = 35.0f;
int airMaxPct = 80;  
bool isMuted = false;
bool mutedByWeb = false;
unsigned long mutedAtMs = 0;
float mutedPeakTemp = 0.0f;
float mutedPeakAirPct = 0.0f;
unsigned long normalSinceMs = 0;


unsigned long lastSampleTime = 0;
unsigned long lastBlinkTime = 0;
unsigned long lastBtnTime = 0;
unsigned long lastWifiAttemptMs = 0;
unsigned long lastMqttAttemptMs = 0;
bool lastBtnState = HIGH;
bool wifiWasConnected = false;
bool ntpConfigured = false;


String usedNonces[NONCE_CACHE_SIZE];
int nonceIdx = 0;



bool isTimeSynced() {
  return time(nullptr) >= MIN_VALID_EPOCH;
}

long currentEpoch() {
  time_t now = time(nullptr);
  return (now >= MIN_VALID_EPOCH) ? (long)now : 0;
}

String getUniqueClientId() {
  String mac = WiFi.macAddress();
  mac.replace(":", "");
  return "AxonSense-" + mac;
}

bool computeHmacSha256Hex(const String& message, char outHex[65]) {
  unsigned char hmacResult[32];
  const mbedtls_md_info_t* mdInfo = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (!mdInfo) return false;

  int rc = mbedtls_md_hmac(
    mdInfo,
    (const unsigned char*)COMMAND_SECRET,
    strlen(COMMAND_SECRET),
    (const unsigned char*)message.c_str(),
    message.length(),
    hmacResult
  );
  if (rc != 0) return false;

  for (int i = 0; i < 32; i++) {
    snprintf(outHex + (i * 2), 3, "%02x", hmacResult[i]);
  }
  outHex[64] = '\0';
  return true;
}

bool constantTimeEqual(const char* a, const char* b, size_t len) {
  unsigned char diff = 0;
  for (size_t i = 0; i < len; i++) {
    diff |= (unsigned char)(a[i] ^ b[i]);
  }
  return diff == 0;
}

bool isNonceUsed(const String& nonce) {
  for (int i = 0; i < NONCE_CACHE_SIZE; i++) {
    if (usedNonces[i].length() > 0 && usedNonces[i] == nonce) {
      return true;
    }
  }
  return false;
}

void recordNonce(const String& nonce) {
  usedNonces[nonceIdx] = nonce;
  nonceIdx = (nonceIdx + 1) % NONCE_CACHE_SIZE;
}

void publishConfig() {
  if (!mqtt.connected()) return;
  StaticJsonDocument<192> doc;
  doc["device_id"] = getUniqueClientId();
  doc["temp_max"] = serialized(String(tempMax, 1));
  doc["air_max_pct"] = airMaxPct;
  doc["air_baseline"] = airBaseline;
  char buffer[192];
  serializeJson(doc, buffer);
  mqtt.publish(TOPIC_CONFIG.c_str(), buffer, true);
}

void publishAck(const char* cmd, bool ok, const char* source, const char* reason = "") {
  if (!mqtt.connected()) return;
  StaticJsonDocument<256> doc;
  doc["cmd"] = cmd;
  doc["ok"] = ok;
  doc["source"] = source;
  doc["state"] = currentState;
  doc["ts"] = currentEpoch();
  if (strlen(reason) > 0) {
    doc["reason"] = reason;
  }
  char buffer[256];
  serializeJson(doc, buffer);
  mqtt.publish(TOPIC_ACK.c_str(), buffer);
}

void publishTelemetry(unsigned long now) {
  StaticJsonDocument<384> doc;
  doc["device_id"] = getUniqueClientId();
  doc["temp"] = serialized(String(lastTemp, 1));
  doc["hum"] = serialized(String(lastHum, 1));
  doc["air_pct"] = serialized(String(lastAirPct, 1));
  doc["air_baseline"] = isCalibrating ? 0 : airBaseline;
  doc["temp_rate"] = serialized(String(lastTempRate, 2));
  doc["state"] = currentState;
  doc["ts"] = currentEpoch();

  if (isCalibrating) {
    unsigned long elapsed = now - calStartTime;
    unsigned long remaining = (elapsed >= CALIBRATION_DURATION_MS)
      ? 0
      : (CALIBRATION_DURATION_MS - elapsed + 999) / 1000;
    doc["cal_remaining"] = remaining;
  }

  char buffer[384];
  serializeJson(doc, buffer);
  if (mqtt.connected()) {
    mqtt.publish(TOPIC_TELEMETRY.c_str(), buffer);
  }
  Serial.println(buffer);
}



void startCalibration(unsigned long now) {
  isCalibrating = true;
  calStartTime = now;
  calSum = 0;
  calSamples = 0;
  isMuted = false;
  mutedByWeb = false;
  mutedAtMs = 0;
  normalSinceMs = 0;
  rateHighCount = 0;
  currentState = "CALIBRATING";
  Serial.println("Memulai kalibrasi baseline MQ-135 selama 60 detik...");
}

void enterMuted(unsigned long now, const char* source) {
  isMuted = true;
  mutedByWeb = (strcmp(source, "web") == 0);
  mutedAtMs = now;
  currentState = "MUTED";
  mutedPeakTemp = lastTemp;
  mutedPeakAirPct = lastAirPct;
  normalSinceMs = 0;
  Serial.printf("Alarm di-mute (%s). Peak -> Temp: %.1f C, Udara: %.1f%%\n",
                source, mutedPeakTemp, mutedPeakAirPct);
  publishTelemetry(now);
  publishAck("MUTE", true, source);
}

void evaluateState(unsigned long now, float temp, float airPct) {
  if (isCalibrating) {
    currentState = "CALIBRATING";
    return;
  }

  bool isCritical = (temp >= tempMax) || (airPct >= (float)airMaxPct);
  bool isWarning = (rateHighCount >= TEMP_RATE_DEBOUNCE_SAMPLES) ||
                   (airPct >= ((float)airMaxPct * 0.8f));

  if (isMuted) {
    if (mutedByWeb && (now - mutedAtMs >= WEB_MUTE_TIMEOUT_MS)) {
      isMuted = false;
      mutedByWeb = false;
      mutedAtMs = 0;
      normalSinceMs = 0;
      if (isCritical) {
        currentState = "CRITICAL";
        Serial.println("Batas waktu mute dari web (5 menit) habis. Alarm aktif kembali.");
        publishAck("REALARM", true, "web_mute_expired");
        return;
      }
      currentState = isWarning ? "WARNING" : "NORMAL";
      return;
    }

    bool escalated = (temp >= (mutedPeakTemp + MUTE_REALARM_TEMP_DELTA)) ||
                     (airPct >= (mutedPeakAirPct + MUTE_REALARM_AIR_DELTA));
    if (escalated) {
      isMuted = false;
      mutedByWeb = false;
      mutedAtMs = 0;
      normalSinceMs = 0;
      currentState = "CRITICAL";
      Serial.println("Bahaya meningkat di atas puncak saat mute! Alarm aktif kembali.");
      publishAck("REALARM", true, "sensor");
      return;
    }

    if (!isCritical && !isWarning) {
      if (normalSinceMs == 0) {
        normalSinceMs = now;
      }
      if (now - normalSinceMs >= MUTE_NORMAL_RESET_MS) {
        isMuted = false;
        mutedByWeb = false;
        mutedAtMs = 0;
        normalSinceMs = 0;
        currentState = "NORMAL";
        Serial.println("Kondisi NORMAL selama 60 detik berturut-turut. Mute di-reset.");
      } else {
        currentState = "MUTED";
      }
    } else {
      normalSinceMs = 0;
      currentState = "MUTED";
    }
    return;
  }

  if (isCritical) {
    currentState = "CRITICAL";
  } else if (isWarning) {
    currentState = "WARNING";
  } else {
    currentState = "NORMAL";
  }
}

void updateActuators(unsigned long now) {
  if (currentState == "CALIBRATING") {
    digitalWrite(PIN_LED_MERAH, LOW);
    digitalWrite(PIN_BUZZER, LOW);
    if (now - lastBlinkTime >= 1000) {
      lastBlinkTime = now;
      digitalWrite(PIN_LED_HIJAU, !digitalRead(PIN_LED_HIJAU));
    }
  } else if (currentState == "NORMAL") {
    digitalWrite(PIN_LED_HIJAU, HIGH);
    digitalWrite(PIN_LED_MERAH, LOW);
    digitalWrite(PIN_BUZZER, LOW);
  } else if (currentState == "WARNING") {
    digitalWrite(PIN_LED_HIJAU, LOW);
    digitalWrite(PIN_LED_MERAH, HIGH);
    digitalWrite(PIN_BUZZER, LOW);
  } else if (currentState == "CRITICAL") {
    digitalWrite(PIN_LED_HIJAU, LOW);
    if (now - lastBlinkTime >= 300) {
      lastBlinkTime = now;
      digitalWrite(PIN_LED_MERAH, !digitalRead(PIN_LED_MERAH));
      digitalWrite(PIN_BUZZER, !digitalRead(PIN_BUZZER));
    }
  } else if (currentState == "MUTED") {
    digitalWrite(PIN_LED_HIJAU, LOW);
    digitalWrite(PIN_BUZZER, LOW);
    if (now - lastBlinkTime >= 500) {
      lastBlinkTime = now;
      digitalWrite(PIN_LED_MERAH, !digitalRead(PIN_LED_MERAH));
    }
  }
}

void onMqttMessage(char* topic, byte* payload, unsigned int length) {
  StaticJsonDocument<384> doc;
  DeserializationError error = deserializeJson(doc, payload, length);
  if (error) {
    Serial.print("Gagal parse JSON command: ");
    Serial.println(error.c_str());
    return;
  }

  const char* cmdDeviceId = doc["device_id"] | "";
  const char* action = doc["action"] | "";
  long cmdTs = doc["ts"] | 0L;
  const char* nonce = doc["nonce"] | "";
  const char* sig = doc["sig"] | "";

  if (strlen(cmdDeviceId) == 0 || strlen(action) == 0 || cmdTs == 0 ||
      strlen(nonce) == 0 || strlen(sig) != 64) {
    Serial.println("Command ditolak: format tidak lengkap.");
    publishAck(strlen(action) > 0 ? action : "UNKNOWN", false, "rejected", "invalid_format");
    return;
  }

  String myDeviceId = getUniqueClientId();
  if (myDeviceId != String(cmdDeviceId)) {
    Serial.println("Command ditolak: device_id tidak cocok.");
    publishAck(action, false, "rejected", "wrong_device");
    return;
  }

  if (!isTimeSynced()) {
    Serial.println("Command ditolak: waktu NTP belum sinkron.");
    publishAck(action, false, "rejected", "ntp_unsynced");
    return;
  }

  long nowSec = currentEpoch();
  if (labs(nowSec - cmdTs) > HMAC_MAX_DRIFT_SEC) {
    Serial.printf("Command ditolak: timestamp kedaluwarsa (drift %ld dtk).\n", labs(nowSec - cmdTs));
    publishAck(action, false, "rejected", "expired");
    return;
  }

  String nonceStr = String(nonce);
  if (isNonceUsed(nonceStr)) {
    Serial.println("Command ditolak: replay nonce terdeteksi.");
    publishAck(action, false, "rejected", "replay");
    return;
  }

  String canonical;
  float newTempMax = tempMax;
  int newAirMaxPct = airMaxPct;

  if (strcmp(action, "CONFIG") == 0) {
    if (!doc.containsKey("temp_max") || !doc.containsKey("air_max_pct")) {
      publishAck("CONFIG", false, "rejected", "missing_fields");
      return;
    }
    newTempMax = doc["temp_max"].as<float>();
    newAirMaxPct = doc["air_max_pct"].as<int>();
    char tempBuf[16];
    snprintf(tempBuf, sizeof(tempBuf), "%.1f", newTempMax);
    canonical = myDeviceId + "|CONFIG|" + tempBuf + "|" + String(newAirMaxPct) + "|" +
                String(cmdTs) + "|" + nonceStr;
  } else {
    canonical = myDeviceId + "|" + String(action) + "|" + String(cmdTs) + "|" + nonceStr;
  }

  char expectedHex[65];
  if (!computeHmacSha256Hex(canonical, expectedHex) || !constantTimeEqual(expectedHex, sig, 64)) {
    Serial.println("Command ditolak: tanda tangan HMAC tidak valid.");
    publishAck(action, false, "rejected", "invalid_sig");
    return;
  }

  recordNonce(nonceStr);
  unsigned long nowMs = millis();

  if (strcmp(action, "MUTE") == 0) {
    if (currentState == "CRITICAL") {
      enterMuted(nowMs, "web");
    } else {
      publishAck("MUTE", false, "web", "not_critical");
    }
  } else if (strcmp(action, "CALIBRATE") == 0) {
    startCalibration(nowMs);
    publishTelemetry(nowMs);
    publishAck("CALIBRATE", true, "web");
  } else if (strcmp(action, "CONFIG") == 0) {
    if (newTempMax < TEMP_MAX_LOWER_BOUND || newTempMax > TEMP_MAX_UPPER_BOUND ||
        newAirMaxPct < AIR_MAX_PCT_LOWER_BOUND || newAirMaxPct > AIR_MAX_PCT_UPPER_BOUND) {
      Serial.printf("CONFIG ditolak (out of bounds): TempMax=%.1f, AirMaxPct=%d\n",
                    newTempMax, newAirMaxPct);
      publishAck("CONFIG", false, "rejected", "out_of_bounds");
      return;
    }
    tempMax = newTempMax;
    airMaxPct = newAirMaxPct;
    prefs.putFloat("temp_max", tempMax);
    prefs.putInt("air_max_pct", airMaxPct);
    Serial.printf("Batas diperbarui & disimpan ke NVS -> TempMax: %.1f C, AirMaxPct: %d%%\n",
                  tempMax, airMaxPct);
    publishConfig();
    evaluateState(nowMs, lastTemp, lastAirPct);
    publishTelemetry(nowMs);
    publishAck("CONFIG", true, "web");
  } else {
    publishAck(action, false, "rejected", "unknown_action");
  }
}

void setupWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  lastWifiAttemptMs = millis();
  Serial.print("Menghubungkan ke WiFi (non-blocking): ");
  Serial.println(WIFI_SSID);
}

void setupNtp() {
  if (ntpConfigured) return;
  configTime(7 * 3600, 0, "pool.ntp.org", "time.nist.gov");
  ntpConfigured = true;
  Serial.println("Sinkronisasi waktu NTP dimulai di background.");
}

void handleNetwork(unsigned long now) {
  if (WiFi.status() != WL_CONNECTED) {
    if (wifiWasConnected) {
      wifiWasConnected = false;
      Serial.println("WiFi terputus. Perangkat tetap berjalan dalam mode offline.");
    }
    if (now - lastWifiAttemptMs >= WIFI_RETRY_INTERVAL_MS) {
      lastWifiAttemptMs = now;
      Serial.println("Mencoba menghubungkan ulang WiFi...");
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
    return;
  }

  if (!wifiWasConnected) {
    wifiWasConnected = true;
    Serial.println("WiFi Terhubung! IP: " + WiFi.localIP().toString());
    setupNtp();
  }

  if (mqtt.connected()) {
    mqtt.loop();
    return;
  }

  if (lastMqttAttemptMs != 0 && (now - lastMqttAttemptMs < MQTT_RETRY_INTERVAL_MS)) {
    return;
  }
  lastMqttAttemptMs = now;

  Serial.print("Menghubungkan ke broker MQTT TLS...");
  String clientId = getUniqueClientId();
  bool connected = false;

  if (strlen(MQTT_USER) > 0) {
    connected = mqtt.connect(
      clientId.c_str(),
      MQTT_USER,
      MQTT_PASS,
      TOPIC_STATUS.c_str(),
      1,
      true,
      "{\"online\":false}"
    );
  } else {
    connected = mqtt.connect(
      clientId.c_str(),
      TOPIC_STATUS.c_str(),
      1,
      true,
      "{\"online\":false}"
    );
  }

  if (connected) {
    Serial.println(" Terhubung! (" + clientId + ")");
    mqtt.publish(TOPIC_STATUS.c_str(), "{\"online\":true}", true);
    publishConfig();
    mqtt.subscribe(TOPIC_COMMAND.c_str());
  } else {
    Serial.printf(" Gagal, rc=%d. Coba lagi nanti...\n", mqtt.state());
  }
}

void setup() {
  Serial.begin(115200);
  dht.begin();
  pinMode(PIN_LED_HIJAU, OUTPUT);
  pinMode(PIN_LED_MERAH, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_BTN, INPUT_PULLUP);

  prefs.begin("axon-sense", false);
  float savedTemp = prefs.getFloat("temp_max", 35.0f);
  int savedAir = prefs.getInt("air_max_pct", 80);
  int savedBaseline = prefs.getInt("air_baseline", 0);
  if (savedTemp >= TEMP_MAX_LOWER_BOUND && savedTemp <= TEMP_MAX_UPPER_BOUND) {
    tempMax = savedTemp;
  }
  if (savedAir >= AIR_MAX_PCT_LOWER_BOUND && savedAir <= AIR_MAX_PCT_UPPER_BOUND) {
    airMaxPct = savedAir;
  }
  Serial.printf("NVS dimuat -> TempMax: %.1f C, AirMaxPct: %d%%, Baseline: %d\n",
                tempMax, airMaxPct, savedBaseline);

  esp_task_wdt_init(WDT_TIMEOUT_SEC, true);
  esp_task_wdt_add(NULL);

  espClient.setCACert(EMQX_ROOT_CA);
  espClient.setTimeout(3);

  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  mqtt.setKeepAlive(10);
  mqtt.setSocketTimeout(3);
  mqtt.setBufferSize(512);

  setupWifi();

  if (savedBaseline > 0) {
    airBaseline = savedBaseline;
    isCalibrating = false;
    currentState = "NORMAL";
    Serial.printf("Menggunakan baseline NVS (%d) tanpa kalibrasi ulang.\n", airBaseline);
  } else {
    startCalibration(millis());
  }
}

void loop() {
  esp_task_wdt_reset();
  unsigned long now = millis();

  handleNetwork(now);

  bool currentBtnState = digitalRead(PIN_BTN);
  if (lastBtnState == HIGH && currentBtnState == LOW && (now - lastBtnTime > 200)) {
    lastBtnTime = now;
    if (currentState == "CRITICAL") {
      enterMuted(now, "button");
    }
  }
  lastBtnState = currentBtnState;

  if (now - lastSampleTime >= SAMPLE_INTERVAL_MS) {
    lastSampleTime = now;

    float temp = dht.readTemperature();
    float hum = dht.readHumidity();
    int airRaw = analogRead(PIN_MQ135);

    if (isnan(temp) || isnan(hum)) {
      Serial.println("Gagal membaca sensor DHT22!");
      return;
    }

    lastTemp = temp;
    lastHum = hum;
    lastAirRaw = airRaw;

    airBuffer[airBufferIdx] = airRaw;
    airBufferIdx = (airBufferIdx + 1) % AIR_AVG_WINDOW;
    if (airBufferCount < AIR_AVG_WINDOW) {
      airBufferCount++;
    }
    long airSum = 0;
    for (int i = 0; i < airBufferCount; i++) {
      airSum += airBuffer[i];
    }
    lastAirAvg = (int)(airSum / airBufferCount);


    if (tempWindowCount == TEMP_WINDOW_SIZE) {
      float temp60sAgo = tempWindow[tempWindowIdx];
      lastTempRate = temp - temp60sAgo;
      if (lastTempRate >= TEMP_RATE_WARNING_THRESHOLD) {
        rateHighCount++;
      } else {
        rateHighCount = 0;
      }
    } else {
      lastTempRate = 0.0f;
      rateHighCount = 0;
    }
    tempWindow[tempWindowIdx] = temp;
    tempWindowIdx = (tempWindowIdx + 1) % TEMP_WINDOW_SIZE;
    if (tempWindowCount < TEMP_WINDOW_SIZE) {
      tempWindowCount++;
    }

    if (isCalibrating) {
      calSum += airRaw;
      calSamples++;
      lastAirPct = 0.0f;

      if (now - calStartTime >= CALIBRATION_DURATION_MS) {
        airBaseline = max(1, (int)(calSum / max(1, calSamples)));
        prefs.putInt("air_baseline", airBaseline);
        isCalibrating = false;
        Serial.printf("Kalibrasi selesai! Baseline udara bersih tersimpan di NVS: %d\n", airBaseline);
        publishConfig();
        evaluateState(now, temp, lastAirPct);
        publishTelemetry(now);
        publishAck("CALIBRATE", true, "system");
        return;
      }
    } else {
      float pct = ((float)(lastAirAvg - airBaseline) / (float)airBaseline) * 100.0f;
      lastAirPct = (pct > 0.0f) ? pct : 0.0f;
    }

    evaluateState(now, temp, lastAirPct);
    publishTelemetry(now);
  }

  updateActuators(now);
}
