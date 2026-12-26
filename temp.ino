/*
 Improved gate-code (ESP32 + W5500)
 - publishes per-relay retained state so broker knows hardware state after reboot
 - keeps safe relay startup and efficient Preferences usage (open once)
 - retains Ethernet maintain/reinit and non-blocking reconnect/backoff
 - DOORBELLS: no buffering/saving. Ring is published only when MQTT is connected.
 - Doorbell on GPIO 22 (button to GND), must be stable for 50 ms
*/

#include <SPI.h>
#include <Ethernet.h>
#include <PubSubClient.h>
#include <Preferences.h>   // For state retention across reboots (ESP32 NVS)

//////////////////// Network & MQTT ////////////////////
byte mac[] = { 0xDE, 0xAD, 0xBE, 0xEF, 0xFE, 0xED };
const char* mqtt_server = "192.168.18.69";   // static IP of Raspberry Pi

// Static IP for this device
IPAddress ip(192,168,18,50);
IPAddress dns(192,168,18,1);
IPAddress gateway(192,168,18,1);
IPAddress subnet(255,255,255,0);

//////////////////// Topics ////////////////////
const char* relayTopic      = "home/gate/relay";     // payload: relay1_on / relay1_off / ...
const char* allControlTopic = "home/all/control";    // payload: on_all / off_all
const char* statusTopic     = "home/gate/status";    // heartbeat + LWT
const char* bellTopic       = "home/front_gate/bell";
const char* stateTopicBase  = "home/gate/relay/state"; // per-relay: home/gate/relay/state/1 (retained)

//////////////////// Hardware ////////////////////
const int relayPins[] = {32, 33, 25, 26, 27, 14};
const int numRelays   = sizeof(relayPins) / sizeof(relayPins[0]);
const int doorbellPin = 22; // INPUT_PULLUP, button to GND
const unsigned long doorbellStableMs = 50;

//////////////////// Globals ////////////////////
EthernetClient ethClient;
PubSubClient client(ethClient);
Preferences prefs; // opened once in setup using namespace "relays"

//////////////////// Timing & link ////////////////////
unsigned long lastReconnectAttempt = 0;
unsigned long lastEthMaintain = 0;
unsigned long lastEthReinit = 0;
unsigned long lastBeatLocal = 0;
unsigned long lastOnlineTime = 0;
bool linkWasDown = false;

//////////////////// Helpers ////////////////////
void setupRelaysPinsOnly() {
  for (int i = 0; i < numRelays; i++) {
    pinMode(relayPins[i], OUTPUT);
    // Safe default: OFF (HIGH for ACTIVE-LOW relays)
    digitalWrite(relayPins[i], HIGH);
  }
}

// Apply ON/OFF to a relay index with ACTIVE-LOW logic
void writeRelay(int idx, bool on) {
  if (idx < 0 || idx >= numRelays) return;
  digitalWrite(relayPins[idx], on ? LOW : HIGH);
}

// Save a single relay state in NVS (prefs already opened in setup)
void saveRelayState(int idx, bool on) {
  if (idx < 0 || idx >= numRelays) return;
  char key[8];
  snprintf(key, sizeof(key), "r%d", idx);
  prefs.putBool(key, on);
}

// Load a single relay state from NVS (default OFF=false)
bool loadRelayState(int idx) {
  if (idx < 0 || idx >= numRelays) return false;
  char key[8];
  snprintf(key, sizeof(key), "r%d", idx);
  return prefs.getBool(key, false);
}

// Restore all relays from saved states (physical outputs only)
void restoreAllRelays() {
  for (int i = 0; i < numRelays; i++) {
    bool on = loadRelayState(i);
    writeRelay(i, on);
  }
}

// Turn all ON and save + publish
void turnAllRelaysOn() {
  for (int i = 0; i < numRelays; i++) {
    writeRelay(i, true);
    saveRelayState(i, true);
  }
  Serial.println("All relays: ON (restored/saved)");
}

// Turn all OFF and save + publish
void turnAllRelaysOff() {
  for (int i = 0; i < numRelays; i++) {
    writeRelay(i, false);
    saveRelayState(i, false);
  }
  Serial.println("All relays: OFF (restored/saved)");
}

//////////////////// MQTT state publishing ////////////////////
// Publish per-relay retained state (topic: home/gate/relay/state/<n>)
void publishRelayStateToBroker(int idx) {
  if (idx < 0 || idx >= numRelays) return;
  char topic[64];
  snprintf(topic, sizeof(topic), "%s/%d", stateTopicBase, idx + 1); // 1-based index in topic
  bool isOn = loadRelayState(idx);
  const char* payload = isOn ? "on" : "off";

  if (client.connected()) {
    client.publish(topic, payload, true); // retained = true
    Serial.printf("Published retained %s -> %s\n", topic, payload);
  } else {
    Serial.printf("MQTT not connected, skipped publishing %s\n", topic);
  }
}

void publishAllRelayStatesToBroker() {
  for (int i = 0; i < numRelays; ++i) {
    publishRelayStateToBroker(i);
  }
}

//////////////////// Command handling ////////////////////
void handleRelayCommand(const String& message) {
  // message format: "relay<NUM>_<on|off>"
  if (!message.startsWith("relay")) return;
  int underscore = message.indexOf('_');
  if (underscore <= 5) return;

  int relayNum = message.substring(5, underscore).toInt(); // 1-based
  String cmd   = message.substring(underscore + 1);
  int idx = relayNum - 1;

  if (idx < 0 || idx >= numRelays) return;

  bool turnOn = (cmd == "on");
  writeRelay(idx, turnOn);
  saveRelayState(idx, turnOn);
  publishRelayStateToBroker(idx); // keep broker retained state updated

  Serial.printf("Relay %d -> %s (saved + published)\n", relayNum, turnOn ? "ON" : "OFF");
}

//////////////////// MQTT ////////////////////
void callback(char* topic, byte* payload, unsigned int length) {
  String t = String(topic);
  String message;
  message.reserve(length);
  for (unsigned int i = 0; i < length; i++) message += (char)payload[i];
  message.trim();

  if (t == relayTopic) {
    handleRelayCommand(message);
  } else if (t == allControlTopic) {
    if (message == "on_all") {
      turnAllRelaysOn();
      publishAllRelayStatesToBroker();
    } else if (message == "off_all") {
      turnAllRelaysOff();
      publishAllRelayStatesToBroker();
    }
  }
}

void doEthernetMaintainIfNeeded() {
  // keep ARP / link alive every 5 minutes
  if (millis() - lastEthMaintain >= 300000UL) { // 300000 ms = 5 minutes
    lastEthMaintain = millis();
    Ethernet.maintain();
    Serial.println("Ethernet.maintain() called");
  }
}

void doPeriodicEthernetReinit() {
  // periodic reinit to poke ARP/router every 6 hours
  if (millis() - lastEthReinit >= 6UL * 3600000UL) { // 6 hours
    lastEthReinit = millis();
    Serial.println("Periodic Ethernet reinit...");
    Ethernet.begin(mac, ip, dns, gateway, subnet);
  }
}

void checkLinkAndRecover() {
  #ifdef LinkOFF
  if (Ethernet.linkStatus() == LinkOFF) {
    if (!linkWasDown) {
      linkWasDown = true;
      Serial.println("⚠️ Ethernet link lost!");
    }
  } else {
    if (linkWasDown) {
      linkWasDown = false;
      Serial.println("✅ Ethernet link restored, reinitializing interface...");
      Ethernet.begin(mac, ip, dns, gateway, subnet);
      // after reinit, force MQTT reconnect attempt immediately
      lastReconnectAttempt = 0;
    }
  }
  #endif
}

void ensureMQTTAliveOrRestart() {
  // track last time we were connected
  if (client.connected()) {
    lastOnlineTime = millis();
  } else {
    // if disconnected for >15 minutes, restart device to recover
    if (lastOnlineTime != 0 && millis() - lastOnlineTime > 900000UL) { // 900000 ms = 15 min
      Serial.println("MQTT disconnected for >15 minutes — restarting ESP...");
      delay(200); // flush prints
      ESP.restart();
    }
  }
}

void sendHeartbeatIfNeeded() {
  if (millis() - lastBeatLocal >= 30000UL) { // 30s
    lastBeatLocal = millis();
    if (client.connected()) {
      client.publish(statusTopic, "online", true);
      Serial.println("Heartbeat sent (online)");
    }
  }
}

void reconnect() {
  if (client.connected()) return;

  // simple reconnect with backoff (attempt every ~5s)
  if (millis() - lastReconnectAttempt < 5000) return;
  lastReconnectAttempt = millis();

  Serial.print("MQTT connect...");

  // create client id using mac (stable)
  char clientId[32];
  snprintf(clientId, sizeof(clientId), "GateController-%02X%02X%02X",
           mac[3], mac[4], mac[5]);

  // LWT: send retained "offline" if we drop
  if (client.connect(clientId, statusTopic, 0, true, "offline")) {
    Serial.println("OK");
    client.subscribe(relayTopic);
    client.subscribe(allControlTopic);
    client.publish(statusTopic, "online", true); // retained online
    lastOnlineTime = millis();

    // Publish retained per-relay states so broker/subscribers see actual hardware state
    publishAllRelayStatesToBroker();
  } else {
    Serial.printf("failed rc=%d\n", client.state());
  }
}

//////////////////// Doorbell ////////////////////
// Rings once per press. The input must stay unchanged for doorbellStableMs.
void handleDoorbell() {
  static bool lastRaw = HIGH;
  static bool stableState = HIGH;
  static unsigned long changedAt = 0;

  bool raw = digitalRead(doorbellPin);
  if (raw != lastRaw) {
    lastRaw = raw;
    changedAt = millis();
  }

  if (millis() - changedAt >= doorbellStableMs && raw != stableState) {
    stableState = raw;
    if (stableState == LOW) {
      if (client.connected()) {
        client.publish(bellTopic, "Ring");
        Serial.println("Doorbell pressed -> Ring published");
      } else {
        // Do not buffer. Log only and drop the event to avoid false rings later.
        Serial.println("Doorbell pressed but MQTT not connected -> dropping (no buffer)");
      }
    }
  }
}

//////////////////// Setup/Loop ////////////////////
void setup() {
  Serial.begin(115200);
  delay(100);

  // Open preferences once (read/write)
  prefs.begin("relays", false);

  // initialize relays to safe state immediately
  setupRelaysPinsOnly();

  // Ethernet (W5500) init
  Ethernet.init(5); // CS pin
  Serial.println("Starting Ethernet...");
  Ethernet.begin(mac, ip, dns, gateway, subnet);
  delay(1500);

  // Basic checks
  if (Ethernet.hardwareStatus() == EthernetNoHardware) {
    Serial.println("Ethernet hardware not found!");
  } else {
    Serial.print("IP: "); Serial.println(Ethernet.localIP());
  }

  // restore last known relay state after hardware is ready (physical outputs)
  restoreAllRelays();

  // after restore, attempt to publish retained states (if broker reachable)
  // (Also guaranteed again after MQTT connect)
  publishAllRelayStatesToBroker();

  pinMode(doorbellPin, INPUT_PULLUP);

  client.setServer(mqtt_server, 1883);
  client.setCallback(callback);
  client.setKeepAlive(60); // seconds

  // init timers
  lastEthMaintain = millis();
  lastEthReinit = millis();
  lastOnlineTime = millis(); // assume online at start until proven otherwise
  lastBeatLocal = millis();
}

void loop() {
  // Maintain Ethernet stack periodically (ARP, link keepalive)
  doEthernetMaintainIfNeeded();

  // Check physical link and reinitialize Ethernet if link restored
  checkLinkAndRecover();

  // Try reconnection to MQTT in a non-blocking fashion
  if (!client.connected()) reconnect();
  client.loop();

  // Doorbell with stable-state debounce
  handleDoorbell();

  // Heartbeat every 30s (retained "online")
  sendHeartbeatIfNeeded();

  // Periodically reinit Ethernet stack every 6 hours to poke routers
  doPeriodicEthernetReinit();

  // If MQTT disconnected for too long, restart to recover
  ensureMQTTAliveOrRestart();

  // Optional: log link status occasionally (guarded)
  #ifdef LinkOFF
  static unsigned long lastLinkLog = 0;
  if (millis() - lastLinkLog >= 60000UL) { // every 60s
    lastLinkLog = millis();
    if (Ethernet.linkStatus() == LinkOFF) Serial.println("Ethernet link DOWN!");
  }
  #endif
}
