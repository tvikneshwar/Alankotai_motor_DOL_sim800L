// LoRa Node - Wemos D1 mini (ESP8266) + RA-02 (433 MHz)
// Matched to the ESP32 + W5500 gateway (SF7, BW125k, CR4/8, sync 0x12)
//
// Wiring:
//   RA-02 MOSI -> D7 (GPIO13)
//   RA-02 MISO -> D6 (GPIO12)
//   RA-02 SCK  -> D5 (GPIO14)
//   RA-02 NSS  -> D2 (GPIO4)
//   RA-02 RST  -> D0 (GPIO16)
//   RA-02 DIO0 -> D1 (GPIO5)
//   RA-02 3.3V -> 3V3 (NOT 5V), GND -> GND
//   Add a 100uF capacitor across 3V3/GND at the module. Connect antenna first.
//
// Uplink payload format (parsed by the gateway):
//   NODE:TYPE:R1=..:R2=..:LED=..:UPTIME=..
//
// Downlink commands (from MQTT topic lora/gateway/downlink via the gateway):
//   PING | STATUS | R1=ON|OFF | R2=ON|OFF | LED=ON|OFF
//   Optional addressing: "NODE1:R1=ON" (only NODE1 acts) or "ALL:R1=ON".
//   A bare command such as "R1=ON" is accepted by every node.
// Replies (uplink TYPE): PONG (to PING), ACK (command done), NACK (unknown command)

#include <SPI.h>
#include <LoRa.h>

#define LORA_SS   4    // D2
#define LORA_RST  16   // D0
#define LORA_DIO0 5    // D1

#define LORA_FREQ        433E6
#define NODE_ID          "NODE1"      // keep UPPERCASE
#define SEND_INTERVAL_MS 3000
#define STATUS_LED       LED_BUILTIN  // GPIO2 on Wemos D1 mini, active LOW

// Simulated relays (replace with real pins later); the LED drives the onboard LED
bool relay1 = false;
bool relay2 = false;
bool ledOn  = true;

unsigned long lastSend = 0;

const char* onOff(bool v) { return v ? "ON" : "OFF"; }

void applyOutputs() {
  digitalWrite(STATUS_LED, ledOn ? LOW : HIGH);
}

void sendStatus(const char* type) {
  String message = String(NODE_ID) + ":" + type +
                   ":R1=" + onOff(relay1) +
                   ":R2=" + onOff(relay2) +
                   ":LED=" + onOff(ledOn) +
                   ":UPTIME=" + String(millis() / 1000);

  Serial.print("Sending: ");
  Serial.println(message);

  LoRa.idle();
  LoRa.beginPacket();
  LoRa.print(message);
  LoRa.endPacket();     // blocks until transmission is done
  LoRa.receive();       // go back to listening for downlink commands
  lastSend = millis();
}

void handleCommand(String cmd) {
  cmd.trim();
  cmd.toUpperCase();

  // Optional "NODE1:" or "ALL:" prefix
  int colon = cmd.indexOf(':');
  if (colon > 0) {
    String target = cmd.substring(0, colon);
    if (target != NODE_ID && target != "ALL") return;   // meant for another node
    cmd = cmd.substring(colon + 1);
  }

  delay(100);   // give the gateway time to switch back to receive mode

  if (cmd == "PING")   { sendStatus("PONG");   return; }
  if (cmd == "STATUS") { sendStatus("STATUS"); return; }

  bool known = true;
  if      (cmd == "R1=ON")  relay1 = true;
  else if (cmd == "R1=OFF") relay1 = false;
  else if (cmd == "R2=ON")  relay2 = true;
  else if (cmd == "R2=OFF") relay2 = false;
  else if (cmd == "LED=ON")  ledOn = true;
  else if (cmd == "LED=OFF") ledOn = false;
  else known = false;

  if (known) {
    applyOutputs();
    sendStatus("ACK");
  } else {
    Serial.print("Unknown command: ");
    Serial.println(cmd);
    sendStatus("NACK");
  }
}

void checkDownlink() {
  int packetSize = LoRa.parsePacket();
  if (packetSize > 0) {
    String cmd = "";
    while (LoRa.available()) {
      cmd += (char)LoRa.read();
    }
    Serial.print("Downlink received: ");
    Serial.print(cmd);
    Serial.print(" | RSSI: ");
    Serial.print(LoRa.packetRssi());
    Serial.print(" dBm, SNR: ");
    Serial.println(LoRa.packetSnr());
    handleCommand(cmd);
  }
}

void setup() {
  Serial.begin(9600);
  delay(500);
  Serial.println();
  Serial.println("LoRa Node " NODE_ID);

  pinMode(STATUS_LED, OUTPUT);
  applyOutputs();

  LoRa.setPins(LORA_SS, LORA_RST, LORA_DIO0);

  if (!LoRa.begin(LORA_FREQ)) {
    Serial.println("LoRa init failed. Check wiring and 3.3V supply.");
    while (true) {
      delay(1000);   // delay() feeds the watchdog
    }
  }

  // Must match the gateway exactly
  LoRa.setSignalBandwidth(125E3);
  LoRa.setSpreadingFactor(7);
  LoRa.setCodingRate4(8);
  LoRa.setPreambleLength(8);
  LoRa.setSyncWord(0x12);
  LoRa.enableCrc();
  LoRa.setTxPower(10);   // fine for bench testing; raise (max 20) for range tests

  LoRa.receive();
  Serial.println("LoRa init OK");
}

void loop() {
  if (millis() - lastSend >= SEND_INTERVAL_MS) {
    sendStatus("STATUS");
  }
  checkDownlink();
}
//***gateway****/
/*

Signal         ESP32   W5500   RA-02 LoRa
MISO      (DO) GPIO19  MISO    MISO
MOSI      (DI) GPIO23  MOSI    MOSI
SCK       (CLK)GPIO18  SCK     SCK
CS        (SS) GPIO5   CS   
CS        (SS) GPIO4           NSS (CS)
RST            GPIO14  RST     RST
IRQ            GPIO2   INT     DIO0
*/
#include <SPI.h>
#include <LoRa.h>
#include <Ethernet.h>
#include <PubSubClient.h>
#include <string.h>

// =====================================================
// PHYSICAL PIN DEFINITIONS (Identical to your original setup)
// =====================================================
const int SPI_SCK   = 18;
const int SPI_MISO  = 19;
const int SPI_MOSI  = 23;

const int ETH_CS    = 5;
const int LORA_CS   = 4;
const int LORA_RST  = 14;
const int LORA_DIO0 = 26; 

// =====================================================
// NETWORK & MQTT CONFIGURATION
// =====================================================
byte mac[] = { 0xDE, 0xAD, 0xBE, 0xEF, 0xFE, 0xED };
IPAddress mqtt_broker(192, 168, 50, 4); // Change to your Broker IP
const int MQTT_PORT = 1883;

const char* MQTT_PUB_TOPIC = "lora/gateway/uplink";
const char* MQTT_SUB_TOPIC = "lora/gateway/downlink";

// =====================================================
// LORA CONFIGURATION (Matches your fixed node settings)
// =====================================================
const long LORA_FREQUENCY = 433E6;
const long LORA_BANDWIDTH = 125000;      // 125kHz for speed
const int LORA_SPREADING_FACTOR = 7;     // SF7 for instant delivery
const int LORA_CODING_RATE = 8;
const size_t MESSAGE_SIZE = 160;

// =====================================================
// FREERTOS & MULTI-CORE MEMORY QUEUES
// =====================================================
QueueHandle_t uplinkQueue;   // Packets moving from LoRa Node -> MQTT
QueueHandle_t downlinkQueue; // Commands moving from MQTT -> LoRa Node
SemaphoreHandle_t spiMutex;  // Hardware lock to prevent SPI data crashes

struct LoRaPacket {
  char text[MESSAGE_SIZE];
  int rssi;
  float snr;
};

EthernetClient ethClient;
PubSubClient mqttClient(ethClient);
unsigned long lastReconnectAttempt = 0;

// Forward Declarations for Tasks
void NetworkTask(void *pvParameters);
void RadioTask(void *pvParameters);

// =====================================================
// SETUP (System Entry)
// =====================================================
void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== DEPLOYING DUAL-CORE ASYNCHRONOUS GATEWAY ===");

  // Configure CS lines strictly to avoid floating states at boot
  pinMode(ETH_CS, OUTPUT);
  pinMode(LORA_CS, OUTPUT);
  digitalWrite(ETH_CS, HIGH);
  digitalWrite(LORA_CS, HIGH);

  // Initialize the Mutex Lock and FreeRTOS Memory Queues
  spiMutex = xSemaphoreCreateMutex();
  uplinkQueue = xQueueCreate(10, sizeof(LoRaPacket));
  downlinkQueue = xQueueCreate(5, MESSAGE_SIZE * sizeof(char));

  if (spiMutex == NULL || uplinkQueue == NULL || downlinkQueue == NULL) {
    Serial.println("[CRITICAL] Memory allocation failed! System halted.");
    while (true);
  }

  // Spin up Core 0 for Network Operations
  xTaskCreatePinnedToCore(NetworkTask, "NetworkTask", 4096, NULL, 1, NULL, 0);

  // Spin up Core 1 for Radio Operations
  xTaskCreatePinnedToCore(RadioTask, "RadioTask", 4096, NULL, 1, NULL, 1);

  Serial.println("=== OS Core Engines Online ===");
}

// =====================================================
// CORE 0 ENGINE: ETHERNET & MQTT MANAGER
// =====================================================
void mqttCallback(char* topic, byte* payload, unsigned int length) {
  char incomingMsg[MESSAGE_SIZE];
  if (length >= MESSAGE_SIZE) length = MESSAGE_SIZE - 1;
  memcpy(incomingMsg, payload, length);
  incomingMsg[length] = '\0';

  // Drop raw MQTT text straight into the downlink radio processing queue
  xQueueSend(downlinkQueue, &incomingMsg, 0);
}

bool connectMQTT() {
  if (mqttClient.connect("ESP32_LoRa_Gateway")) {
    mqttClient.subscribe(MQTT_SUB_TOPIC);
    return true;
  }
  return false;
}

void parseAndPublishJSON(LoRaPacket packet) {
  char buffer[MESSAGE_SIZE];
  strncpy(buffer, packet.text, sizeof(buffer));
  buffer[sizeof(buffer) - 1] = '\0';

  char node_id[20] = "UNKNOWN";
  char type[20]    = "UNKNOWN";
  char r1[10]      = "UNKNOWN";
  char r2[10]      = "UNKNOWN";
  char led[10]     = "UNKNOWN";
  char uptime[15]  = "0";

  char* token = strtok(buffer, ":");
  if (token != NULL) strncpy(node_id, token, sizeof(node_id) - 1);
  
  token = strtok(NULL, ":");
  if (token != NULL) strncpy(type, token, sizeof(type) - 1);

  while ((token = strtok(NULL, ":")) != NULL) {
    if (strncmp(token, "R1=", 3) == 0) strncpy(r1, token + 3, sizeof(r1) - 1);
    else if (strncmp(token, "R2=", 3) == 0) strncpy(r2, token + 3, sizeof(r2) - 1);
    else if (strncmp(token, "LED=", 4) == 0) strncpy(led, token + 4, sizeof(led) - 1);
    else if (strncmp(token, "UPTIME=", 7) == 0) strncpy(uptime, token + 7, sizeof(uptime) - 1);
  }

  char json[300];
  snprintf(json, sizeof(json),
           "{\"node\":\"%s\",\"msg_type\":\"%s\",\"uptime\":%s,\"relay1\":\"%s\",\"relay2\":\"%s\",\"led\":\"%s\",\"node_rssi\":%d,\"node_snr\":%.1f,\"gw_rssi\":%d,\"gw_snr\":%.1f}",
           node_id, type, uptime, r1, r2, led, packet.rssi, packet.snr, packet.rssi, packet.snr);

  mqttClient.publish(MQTT_PUB_TOPIC, json);
  Serial.print("[MQTT Outbound] -> ");
  Serial.println(json);
}

void NetworkTask(void *pvParameters) {
  // Safe Isolated W5500 SPI Init
  xSemaphoreTake(spiMutex, portMAX_DELAY);
  SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);
  Ethernet.init(ETH_CS);
  if (Ethernet.begin(mac) == 0) {
    Serial.println("[W5500] Link Down / DHCP Failed.");
  } else {
    Serial.print("[W5500] Connected. IP: ");
    Serial.println(Ethernet.localIP());
  }
  xSemaphoreGive(spiMutex);

  mqttClient.setServer(mqtt_broker, MQTT_PORT);
  mqttClient.setCallback(mqttCallback);

  LoRaPacket incomingRadioJob;

  for (;;) {
    // 1. Manage Connectivity Network Handshakes
    if (Ethernet.linkStatus() != LinkOFF) {
      if (!mqttClient.connected()) {
        unsigned long now = millis();
        if (now - lastReconnectAttempt > 5000) {
          lastReconnectAttempt = now;
          // Claim physical bus to execute MQTT TCP frames securely
          xSemaphoreTake(spiMutex, portMAX_DELAY);
          if (connectMQTT()) lastReconnectAttempt = 0;
          xSemaphoreGive(spiMutex);
        }
      } else {
        xSemaphoreTake(spiMutex, portMAX_DELAY);
        mqttClient.loop();
        xSemaphoreGive(spiMutex);
      }
    }

    // 2. Consume items sent over from Core 1's Radio listener
    if (xQueueReceive(uplinkQueue, &incomingRadioJob, 0) == pdTRUE) {
      if (mqttClient.connected()) {
        parseAndPublishJSON(incomingRadioJob);
      }
    }

    vTaskDelay(5 / portTICK_PERIOD_MS); // Context yield to ESP32 core components
  }
}

// =====================================================
// CORE 1 ENGINE: DEDICATED RADIO (LORA) MANAGER
// =====================================================
void RadioTask(void *pvParameters) {
  // Safe Isolated LoRa Radio SPI Init
  xSemaphoreTake(spiMutex, portMAX_DELAY);
  LoRa.setPins(LORA_CS, LORA_RST, LORA_DIO0);
  if (!LoRa.begin(LORA_FREQUENCY)) {
    Serial.println("[LoRa] Module Connection Failed!");
    while (true);
  }
  LoRa.setSignalBandwidth(LORA_BANDWIDTH);
  LoRa.setSpreadingFactor(LORA_SPREADING_FACTOR);
  LoRa.setCodingRate4(LORA_CODING_RATE);
  LoRa.setPreambleLength(8);
  LoRa.setSyncWord(0x12);
  LoRa.setTxPower(17, PA_OUTPUT_PA_BOOST_PIN);
  LoRa.setGain(6);
  LoRa.receive();
  xSemaphoreGive(spiMutex);

  char outboundCommand[MESSAGE_SIZE];

  for (;;) {
    // 1. Process Outbound Downlink Command Requests from MQTT
    if (xQueueReceive(downlinkQueue, &outboundCommand, 0) == pdTRUE) {
      xSemaphoreTake(spiMutex, portMAX_DELAY);
      LoRa.idle();
      if (LoRa.beginPacket()) {
        LoRa.print(outboundCommand);
        LoRa.endPacket();
        Serial.print("[LoRa Transmitted Downlink] -> ");
        Serial.println(outboundCommand);
      }
      LoRa.receive(); // Revert directly back to listening mode
      xSemaphoreGive(spiMutex);
    }

    // 2. Scan for Inbound LoRa Packets
    xSemaphoreTake(spiMutex, portMAX_DELAY);
    int packetSize = LoRa.parsePacket();
    if (packetSize > 0) {
      LoRaPacket rxJob;
      size_t index = 0;

      while (LoRa.available() && index < sizeof(rxJob.text) - 1) {
        rxJob.text[index++] = (char)LoRa.read();
      }
      rxJob.text[index] = '\0';
      rxJob.rssi = LoRa.packetRssi();
      rxJob.snr = LoRa.packetSnr();

      xSemaphoreGive(spiMutex); // Hand bus back immediately before processing allocation

      // Ship data package out of radio task memory stack over to Network Task (Core 0)
      xQueueSend(uplinkQueue, &rxJob, 0);
    } else {
      xSemaphoreGive(spiMutex);
    }

    vTaskDelay(5 / portTICK_PERIOD_MS);
  }
}

// Unused inside FreeRTOS environment architectures
void loop() {}
