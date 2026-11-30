// Default settings. Do not put private values here: define them in secrets.h
// (copy secrets.example.h), then upload again.
#pragma once

#if __has_include("secrets.h")
#include "secrets.h"
#endif

#define APP_VERSION "1.4"

// Several pollers for one band: give all of them the same ID, the one the first
// poller shows at the bottom of its web page ("BIONNY-" and 12 hex digits).
// Empty = this poller works on its own.
#ifndef SHARED_ID
#define SHARED_ID ""
#endif

// Network name of the poller: http://<name>.local/ and the OTA upload target.
// With SHARED_ID the other pollers add the end of their own ID to it.
#ifndef DEVICE_HOSTNAME
#define DEVICE_HOSTNAME "bionny-poller"
#endif

// The band: its Bluetooth address, or "" to take the first device whose name
// starts with BAND_NAME_PREFIX.
#ifndef BAND_ADDRESS
#define BAND_ADDRESS ""
#endif
#ifndef BAND_NAME_PREFIX
#define BAND_NAME_PREFIX "Bionny"
#endif

// Seconds between readings, and the shorter wait after a failed one (band out
// of range, or connected to the phone).
#ifndef POLL_SECONDS
#define POLL_SECONDS 900
#endif
#ifndef RETRY_SECONDS
#define RETRY_SECONDS 120
#endif

// Minutes between blood pressure measurements. Each one runs the band's sensor
// for about half a minute. 0 = only when asked on the web page.
#ifndef BP_MINUTES
#define BP_MINUTES 0
#endif

// Your year of birth, for the cardio fitness estimate. 0 = no estimate.
#ifndef BIRTH_YEAR
#define BIRTH_YEAR 0
#endif

// Time zone, in POSIX TZ notation. The default is Central European time with
// summer time.
#ifndef TIMEZONE
#define TIMEZONE "CET-1CEST,M3.5.0,M10.5.0/3"
#endif

// WiFi. Leave WIFI_SSID empty to only print to the serial port.
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif

// Protects over-the-air uploads, which are off while this is empty.
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif

// MQTT. Leave MQTT_HOST empty to not publish.
#ifndef MQTT_HOST
#define MQTT_HOST ""
#endif
#ifndef MQTT_PORT
#define MQTT_PORT 1883
#endif
#ifndef MQTT_USER
#define MQTT_USER ""
#endif
#ifndef MQTT_PASSWORD
#define MQTT_PASSWORD ""
#endif
// Auto discovery prefix ("config topic").
#ifndef MQTT_CONFIG
#define MQTT_CONFIG "homeassistant"
#endif
// Topic for the readings; <MQTT_TOPIC>/availability says online or offline.
#ifndef MQTT_TOPIC
#define MQTT_TOPIC "bionny/state"
#endif
