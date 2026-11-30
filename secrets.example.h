// Copy this file to secrets.h and fill in what you need. secrets.h is private:
// do not share it. Use \" for a quote and \\ for a backslash inside a value.
#pragma once

// WiFi (2.4 GHz only)
#define WIFI_SSID "your-network"
#define WIFI_PASSWORD "your-password"

// Password for over-the-air uploads. Choose a long one; while it is empty they
// are switched off.
#define OTA_PASSWORD ""

// MQTT
#define MQTT_HOST ""
#define MQTT_PORT 1883
#define MQTT_USER ""
#define MQTT_PASSWORD ""
#define MQTT_CONFIG "homeassistant"  // auto discovery prefix
#define MQTT_TOPIC "bionny/state"

// Optional, see README.md
// #define BAND_ADDRESS "AA:BB:CC:DD:EE:FF"  // default: first device named "Bionny..."
// #define BIRTH_YEAR 1980   // for the cardio fitness estimate
// #define BP_MINUTES 60     // measure the blood pressure every hour
// #define POLL_SECONDS 900
// #define TIMEZONE "CET-1CEST,M3.5.0,M10.5.0/3"
// #define DEVICE_HOSTNAME "bionny-poller"
// Several pollers for one band: the ID of the first one, the same for all.
// #define SHARED_ID "BIONNY-AABBCCDDEEFF"
