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

// Timing & safety constants
static const unsigned long SAMPLE_INTERVAL_MS = 3000UL;        // 3s telemetry cadence
static const unsigned long CALIBRATION_DURATION_MS = 60000UL;  // 60s clean-air baseline
static const unsigned long MUTE_NORMAL_RESET_MS = 60000UL;     // 60s continuous NORMAL to clear mute
static const unsigned long WEB_MUTE_TIMEOUT_MS = 300000UL;     // 5-min expiry for web-initiated mute
static const float TEMP_MAX_LOWER_BOUND = 10.0f;
static const float TEMP_MAX_UPPER_BOUND = 60.0f;
static const int AIR_MAX_PCT_LOWER_BOUND = 10;
static const int AIR_MAX_PCT_UPPER_BOUND = 95;
static const float MUTE_REALARM_TEMP_DELTA = 2.0f;             // +2.0 C above muted peak -> re-alarm
static const float MUTE_REALARM_AIR_DELTA = 15.0f;             // +15% above muted peak -> re-alarm
static const float TEMP_RATE_WARNING_THRESHOLD = 2.0f;         // >= 2.0 C/min
static const int TEMP_RATE_DEBOUNCE_SAMPLES = 3;               // 3 consecutive samples
static const int TEMP_WINDOW_SIZE = 20;                        // 20 * 3s = 60s sliding window
static const int AIR_AVG_WINDOW = 10;                          // 10-sample moving average
static const long HMAC_MAX_DRIFT_SEC = 30;                     // Anti-replay time window
static const int NONCE_CACHE_SIZE = 16;                        // Last 16 nonces ring buffer
static const int WDT_TIMEOUT_SEC = 15;                         // Hardware watchdog timeout
static const time_t MIN_VALID_EPOCH = 1700000000;              // Sanity floor for NTP sync

// MQTT Topics built from secret prefix
const String TOPIC_TELEMETRY = String(MQTT_TOPIC_PREFIX) + "/telemetry";
const String TOPIC_COMMAND   = String(MQTT_TOPIC_PREFIX) + "/command";
const String TOPIC_STATUS    = String(MQTT_TOPIC_PREFIX) + "/status";
const String TOPIC_CONFIG    = String(MQTT_TOPIC_PREFIX) + "/config";
const String TOPIC_ACK       = String(MQTT_TOPIC_PREFIX) + "/ack";

DHT dht(PIN_DHT, DHTTYPE);
WiFiClientSecure espClient;
PubSubClient mqtt(espClient);
Preferences prefs;

// Sensor & filtering state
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

// Calibration state
bool isCalibrating = false;
unsigned long calStartTime = 0;
long calSum = 0;
int calSamples = 0;
int airBaseline = 0;

// Safety FSM & Mute state
String currentState = "CALIBRATING";
float tempMax = 35.0f;
int airMaxPct = 80;  // % above clean-air baseline
bool isMuted = false;
bool mutedByWeb = false;
unsigned long mutedAtMs = 0;
float mutedPeakTemp = 0.0f;
float mutedPeakAirPct = 0.0f;
unsigned long normalSinceMs = 0;

// Timing trackers
unsigned long lastSampleTime = 0;
unsigned long lastBlinkTime = 0;
unsigned long lastBtnTime = 0;
bool lastBtnState = HIGH;

// Anti-replay nonce ring buffer
String usedNonces[NONCE_CACHE_SIZE];
int nonceIdx = 0;

// --- Utility helpers ---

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

// --- MQTT Publish Helpers ---

void publishConfig() {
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
  mqtt.publish(TOPIC_TELEMETRY.c_str(), buffer);
  Serial.println(buffer);
}

// --- Calibration & Safety FSM ---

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
    // Web-initiated mute expires automatically after 5 minutes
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

    // Re-alarm if hazard escalates beyond muted peak + safety margin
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

    // Clear mute only after 60 continuous seconds in NORMAL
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

// --- Verified MQTT Command Handler ---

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

  // Build canonical message bound to device_id matching web Web Crypto HMAC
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

  // Signature valid -> record nonce to prevent replay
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
    // Device-side sanity bounds: reject unsafe thresholds outright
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

// --- Network & Time Setup ---

void setupWifi() {
  delay(10);
  Serial.print("Menghubungkan ke WiFi: ");
  Serial.println(WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  while (WiFi.status() != WL_CONNECTED) {
    esp_task_wdt_reset();
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi Terhubung! IP: " + WiFi.localIP().toString());
}

void setupNtp() {
  configTime(7 * 3600, 0, "pool.ntp.org", "time.nist.gov");
  Serial.print("Sinkronisasi waktu NTP");
  unsigned long start = millis();
  while (!isTimeSynced() && (millis() - start < 15000UL)) {
    esp_task_wdt_reset();
    delay(500);
    Serial.print(".");
  }
  if (isTimeSynced()) {
    Serial.printf("\nNTP sinkron! Epoch: %ld\n", currentEpoch());
  } else {
    Serial.println("\nNTP belum sinkron (akan terus mencoba di background).");
  }
}

void reconnectMqtt() {
  while (!mqtt.connected()) {
    esp_task_wdt_reset();
    if (WiFi.status() != WL_CONNECTED) {
      setupWifi();
    }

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
      Serial.printf(" Gagal, rc=%d. Coba lagi dalam 5 detik...\n", mqtt.state());
      for (int i = 0; i < 10; i++) {
        esp_task_wdt_reset();
        delay(500);
      }
    }
  }
}

void setup() {
  Serial.begin(115200);
  dht.begin();
  pinMode(PIN_LED_HIJAU, OUTPUT);
  pinMode(PIN_LED_MERAH, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_BTN, INPUT_PULLUP);

  // Load persisted thresholds & clean-air baseline from NVS flash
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

  // Enable Hardware Watchdog Timer (auto-restart if loop hangs > 15s)
  esp_task_wdt_init(WDT_TIMEOUT_SEC, true);
  esp_task_wdt_add(NULL);

  setupWifi();
  setupNtp();

  // Verified TLS using Root CA (no setInsecure())
  espClient.setCACert(EMQX_ROOT_CA);

  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  mqtt.setKeepAlive(10);
  mqtt.setBufferSize(512);

  // Only auto-calibrate on first boot when no baseline exists in NVS.
  // On subsequent reboots/reconnects, keep the saved NVS baseline so a
  // smoky room after reboot still triggers the alarm immediately.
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

  if (!mqtt.connected()) {
    reconnectMqtt();
  }
  mqtt.loop();

  // Physical mute button (active LOW, 200ms debounce)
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

    // 10-sample moving average for MQ-135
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

    // 60-second sliding window for temperature rate (20 samples * 3s)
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

    // Handle 60s baseline calibration vs normal monitoring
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
