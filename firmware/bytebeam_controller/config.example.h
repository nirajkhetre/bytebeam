// Copy this file to config.h (same folder) and fill it in. config.h is git-ignored.
#pragma once

// ---- Wi-Fi (2.4 GHz only — the ESP32 cannot join 5 GHz networks) ----
#define WIFI_SSID       "your-wifi-name"
#define WIFI_PASSWORD   "your-wifi-password"

// ---- Controller name ----
// Unique per ESP32: lowercase letters, digits and dashes, e.g. "living-room".
// It is also this controller's MQTT username. Create it on the Pi with:
//   sudo ./scripts/bytebeam add-controller living-room
#define NODE_NAME       "living-room"

// ---- MQTT broker = your Raspberry Pi ----
// Its hostname WITHOUT ".local" (found by mDNS), a DNS name, or an IP address.
#define MQTT_HOST       "bytebeam"
#define MQTT_PASSWORD   "paste-the-password-printed-by-add-controller"
// #define MQTT_PORT    1883

// ---- Over-the-air updates (Arduino IDE: Tools > Port > network port) ----
#define OTA_PASSWORD    "choose-an-ota-password"

// ---- Relays ----
// One GPIO per relay channel, in order: channel 1, 2, 3 ... (1 to 14 entries).
// This order keeps the wires straight on a DevKit V1 (see docs/images/esp32-pin-map.svg):
//   1 channel : {32}
//   4 channels: {32, 33, 25, 26}
//   8 channels: {32, 33, 25, 26, 27, 13, 23, 22}
//  14 channels: {32, 33, 25, 26, 27, 13, 23, 22, 21, 19, 18, 17, 16, 4}   (every safe pin)
// Avoid 0 2 5 12 15 (boot strapping), 14 (pulses at boot), 1 3 (USB serial), 6-11 (flash),
// 34-39 (input only). On WROVER boards 16 and 17 are also taken.
// Need more than 14? Add a second ESP32 with its own NODE_NAME — the Pi handles many controllers.
#define RELAY_PINS      {32, 33, 25, 26}

// Most opto-isolated relay boards switch ON when the input is pulled LOW.
// If your relays are ON when they should be OFF, change this to false.
#define RELAY_ACTIVE_LOW true

// After a power cut: true = restore each relay's last state, false = start all OFF.
// Use false if anything connected could be unsafe to switch on unattended (heaters, pumps).
#define RESTORE_ON_BOOT true

// ---- Optional fixed IP (default: DHCP). Uncomment all three to use. ----
// #define STATIC_IP       192, 168, 1, 50
// #define STATIC_GATEWAY  192, 168, 1, 1
// #define STATIC_SUBNET   255, 255, 255, 0
