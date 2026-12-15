#pragma once

// Copy this file to include/secrets.h and fill in your credentials.
// include/secrets.h is git-ignored so secrets are never committed.

#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASS "YOUR_WIFI_PASSWORD"

#define MQTT_BROKER "broker.emqx.io"
#define MQTT_PORT 8883
#define MQTT_USER ""  // Optional: fill in if using an authenticated private broker
#define MQTT_PASS ""  // Optional: fill in if using an authenticated private broker

// Random topic prefix shared between ESP32 and dashboard/.env
#define MQTT_TOPIC_PREFIX "sidra/axon-sense-change-me"

// Shared HMAC-SHA256 secret (must match VITE_COMMAND_SECRET in dashboard/.env)
#define COMMAND_SECRET "change-this-to-a-long-random-secret"
