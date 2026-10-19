/* ByteBeam controller firmware v3 — ESP32 + any relay board (1-14 channels on safe pins)

   Setup: copy config.example.h to config.h, fill it in, flash. See docs/setup-controller.md.

   MQTT topics (all under bytebeam/<NODE_NAME>/):
     status        retained  "online" / "offline" (last will)
     info          retained  JSON: fw, ip, mac, rssi, heap, uptime_s, channels, restore_on_boot
     <ch>/state    retained  "1" / "0"   (ch = 1..channel count)
     <ch>/set      command   "1" / "0"   — the controller always answers with <ch>/state
*/
#include <WiFi.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include <esp_system.h>

#if __has_include("config.h")
#include "config.h"
#else
#error "Copy config.example.h to config.h and fill in your Wi-Fi, MQTT and relay pins."
#endif

#ifndef MQTT_PORT
#define MQTT_PORT 1883
#endif
#ifndef RESTORE_ON_BOOT
#define RESTORE_ON_BOOT true
#endif

#define FW_VERSION "3.0.0"

const uint8_t PINS[] = RELAY_PINS;
const int NUM = sizeof(PINS) / sizeof(PINS[0]);
static_assert(NUM >= 1 && NUM <= 16, "RELAY_PINS must list 1 to 16 GPIOs (14 safe pins; use more controllers beyond that)");

Preferences prefs;
WiFiClient net;
PubSubClient mqtt(net);
bool st[NUM];
uint32_t lastSw[NUM];
volatile bool statesDirty = true;
bool infoDue = true;
uint32_t lastMqttTry = 0, lastInfo = 0, wifiDownSince = 0;

String topic(const String& leaf){ return String("bytebeam/") + NODE_NAME + "/" + leaf; }

inline void apply(int i){ digitalWrite(PINS[i], (st[i] ^ RELAY_ACTIVE_LOW) ? HIGH : LOW); }

void persist(){
  uint32_t bits = 0;
  for(int i=0;i<NUM;i++) if(st[i]) bits |= 1u << i;
  prefs.putUInt("s32", bits);
}

void loadState(){
  prefs.begin("relay");
  // v1/v2 stored 8 bits under "st"; read it once so an upgrade keeps the old state.
  uint32_t bits = prefs.isKey("s32") ? prefs.getUInt("s32", 0) : prefs.getUChar("st", 0);
  for(int i=0;i<NUM;i++) st[i] = RESTORE_ON_BOOT && (bits & (1u << i));
}

bool setRelay(int i, bool on){
  if(millis() - lastSw[i] < 200) return false;     // protects relay contacts from chatter
  lastSw[i] = millis();
  if(st[i] != on){ st[i] = on; apply(i); persist(); }
  return true;
}

String infoJson(){
  JsonDocument d;
  d["fw"] = FW_VERSION; d["ip"] = WiFi.localIP().toString(); d["mac"] = WiFi.macAddress();
  d["rssi"] = WiFi.RSSI(); d["heap"] = ESP.getFreeHeap(); d["uptime_s"] = millis() / 1000;
  d["channels"] = NUM; d["restore_on_boot"] = RESTORE_ON_BOOT;
  String s; serializeJson(d, s); return s;
}

void onMqtt(char* t, byte* payload, unsigned int len){
  String s(t);
  int end = s.lastIndexOf("/set"), start = s.lastIndexOf('/', end - 1);
  int ch = s.substring(start + 1, end).toInt();
  if(ch < 1 || ch > NUM || len != 1 || (payload[0] != '0' && payload[0] != '1')) return;
  setRelay(ch - 1, payload[0] == '1');
  statesDirty = true;                               // always answer, even when rate-limited
}

IPAddress brokerAddress(){
  IPAddress ip;
  if(ip.fromString(MQTT_HOST)) return ip;           // configured as an IP address
  ip = MDNS.queryHost(MQTT_HOST, 1500);             // "raspberrypi" -> raspberrypi.local
  if(ip == IPAddress()) WiFi.hostByName(MQTT_HOST, ip);  // plain DNS name
  return ip;
}

void mqttTick(uint32_t now){
  if(WiFi.status() != WL_CONNECTED) return;
  if(!mqtt.connected()){
    if(now - lastMqttTry < 5000) return;
    lastMqttTry = now;
    IPAddress ip = brokerAddress();
    if(ip == IPAddress()){ Serial.printf("[mqtt] cannot resolve %s\n", MQTT_HOST); return; }
    mqtt.setServer(ip, MQTT_PORT);
    String will = topic("status");
    if(!mqtt.connect(NODE_NAME, NODE_NAME, MQTT_PASSWORD, will.c_str(), 1, true, "offline")){
      Serial.printf("[mqtt] connect to %s failed, rc=%d (4/5 = wrong user/password)\n", ip.toString().c_str(), mqtt.state());
      return;
    }
    Serial.printf("[mqtt] connected to %s as %s\n", ip.toString().c_str(), NODE_NAME);
    mqtt.publish(will.c_str(), "online", true);
    mqtt.subscribe(topic("+/set").c_str(), 1);
    statesDirty = infoDue = true;
  }
  mqtt.loop();
  if(statesDirty){
    statesDirty = false;
    for(int i=0;i<NUM;i++) mqtt.publish(topic(String(i + 1) + "/state").c_str(), st[i] ? "1" : "0", true);
  }
  if(infoDue || now - lastInfo > 60000){
    infoDue = false; lastInfo = now;
    mqtt.publish(topic("info").c_str(), infoJson().c_str(), true);
  }
}

void setup(){
  Serial.begin(115200);
  for(int i=0;i<NUM;i++){                           // drive OFF before enabling outputs: no click at boot
    digitalWrite(PINS[i], RELAY_ACTIVE_LOW ? HIGH : LOW);
    pinMode(PINS[i], OUTPUT);
  }
  loadState();
  for(int i=0;i<NUM;i++) apply(i);

  esp_reset_reason_t rr = esp_reset_reason();
  Serial.printf("\n[boot] ByteBeam fw %s, node %s, %d channels, reset: %s\n", FW_VERSION, NODE_NAME, NUM,
    rr == ESP_RST_BROWNOUT ? "BROWNOUT - power supply too weak for relays + Wi-Fi" :
    rr == ESP_RST_POWERON  ? "power-on" : rr == ESP_RST_SW ? "software restart" : "other");

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(NODE_NAME);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
#ifdef STATIC_IP
  WiFi.config(IPAddress(STATIC_IP), IPAddress(STATIC_GATEWAY), IPAddress(STATIC_SUBNET), IPAddress(STATIC_GATEWAY));
#endif
  WiFi.onEvent([](WiFiEvent_t e, WiFiEventInfo_t){
    if(e == ARDUINO_EVENT_WIFI_STA_GOT_IP){
      wifiDownSince = 0;
      Serial.print("[wifi] connected, IP "); Serial.println(WiFi.localIP());
      MDNS.end(); MDNS.begin(NODE_NAME);            // re-announce after every reconnect
    }
    if(e == ARDUINO_EVENT_WIFI_STA_DISCONNECTED && !wifiDownSince) wifiDownSince = millis();
  });
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  for(int i=0;i<40 && WiFi.status()!=WL_CONNECTED;i++){ delay(500); Serial.print("."); }
  Serial.println();

  ArduinoOTA.setHostname(NODE_NAME);
  ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.begin();

  mqtt.setBufferSize(512);
  mqtt.setCallback(onMqtt);
}

void loop(){
  ArduinoOTA.handle();
  uint32_t now = millis();

  // Wi-Fi recovery: reconnect -> re-associate after 30 s -> restart after 2 min
  static uint32_t lastWifi = 0;
  if(now - lastWifi > 10000){
    lastWifi = now;
    if(WiFi.status() != WL_CONNECTED){
      if(!wifiDownSince) wifiDownSince = now;
      uint32_t down = (now - wifiDownSince) / 1000;
      Serial.printf("[wifi] down for %lus\n", (unsigned long)down);
      if(down > 120) ESP.restart();
      else if(down > 30){ WiFi.disconnect(true, false); delay(100); WiFi.begin(WIFI_SSID, WIFI_PASSWORD); }
      else WiFi.reconnect();
    }
  }

  mqttTick(now);
  delay(10);
}
