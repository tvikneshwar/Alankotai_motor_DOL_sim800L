// =====================================================
// ESP32 + W5500 + RA-02 LoRa Gateway  (LoRa <-> MQTT)
// Dual-core FreeRTOS: Core 0 = Ethernet/MQTT, Core 1 = LoRa
//
// Wiring:
//   SCK  GPIO18   MISO GPIO19   MOSI GPIO23   (shared SPI bus)
//   W5500  CS GPIO5
//   RA-02  NSS GPIO4, RST GPIO14, DIO0 GPIO26
// =====================================================
#include <SPI.h>
#include <LoRa.h>
#include <Ethernet.h>
#include <PubSubClient.h>
#include <string.h>

// ---------------- Pins ----------------
const int SPI_SCK   = 18;
const int SPI_MISO  = 19;
const int SPI_MOSI  = 23;

const int ETH_CS    = 5;
const int LORA_CS   = 4;
const int LORA_RST  = 14;
const int LORA_DIO0 = 26;

// ---------------- Network / MQTT ----------------
byte mac[] = { 0xDE, 0xAD, 0xBE, 0xEF, 0xFE, 0xED };
IPAddress mqtt_broker(192, 168, 50, 5);
const int MQTT_PORT = 1883;

const char* MQTT_PUB_TOPIC = "lora/gateway/uplink";
const char* MQTT_SUB_TOPIC = "lora/gateway/downlink";

// ---------------- LoRa ----------------
const long LORA_FREQUENCY       = 433E6;
const long LORA_BANDWIDTH       = 125000;
const int  LORA_SPREADING_FACTOR = 7;
const int  LORA_CODING_RATE     = 8;
const size_t MESSAGE_SIZE       = 160;

// ---------------- FreeRTOS objects ----------------
QueueHandle_t uplinkQueue;     // LoRa -> MQTT
QueueHandle_t downlinkQueue;   // MQTT -> LoRa
SemaphoreHandle_t spiMutex;    // protects the shared SPI bus (W5500 + RA-02)

struct LoRaPacket {
  char  text[MESSAGE_SIZE];
  int   rssi;
  float snr;
};

EthernetClient ethClient;
PubSubClient mqttClient(ethClient);

void NetworkTask(void *pvParameters);
void RadioTask(void *pvParameters);

// =====================================================
// SETUP
// =====================================================
void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== LoRa <-> MQTT Gateway starting ===");

  // Both chip-selects high so neither device listens during boot
  pinMode(ETH_CS, OUTPUT);
  pinMode(LORA_CS, OUTPUT);
  digitalWrite(ETH_CS, HIGH);
  digitalWrite(LORA_CS, HIGH);

  SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);

  spiMutex      = xSemaphoreCreateMutex();
  uplinkQueue   = xQueueCreate(10, sizeof(LoRaPacket));
  downlinkQueue = xQueueCreate(5, MESSAGE_SIZE * sizeof(char));

  if (spiMutex == NULL || uplinkQueue == NULL || downlinkQueue == NULL) {
    Serial.println("[CRITICAL] Memory allocation failed! System halted.");
    while (true) delay(1000);
  }

  xTaskCreatePinnedToCore(NetworkTask, "NetworkTask", 8192, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(RadioTask,   "RadioTask",   4096, NULL, 1, NULL, 1);

  Serial.println("=== Tasks started ===");
}

// =====================================================
// MQTT helpers (always call with spiMutex held)
// =====================================================
void mqttCallback(char* topic, byte* payload, unsigned int length) {
  if (length == 0) return;
  char incomingMsg[MESSAGE_SIZE];
  if (length >= MESSAGE_SIZE) length = MESSAGE_SIZE - 1;
  memcpy(incomingMsg, payload, length);
  incomingMsg[length] = '\0';

  Serial.printf("[MQTT Inbound] %s -> %s\n", topic, incomingMsg);
  if (xQueueSend(downlinkQueue, incomingMsg, 0) != pdTRUE) {
    Serial.println("[MQTT] Downlink queue full, command dropped");
  }
}

bool connectMQTT() {
  Serial.print("[MQTT] Connecting... ");
  if (mqttClient.connect("ESP32_LoRa_Gateway")) {
    mqttClient.subscribe(MQTT_SUB_TOPIC);
    Serial.println("OK");
    return true;
  }
  Serial.printf("failed, rc=%d\n", mqttClient.state());
  return false;
}

void parseAndPublishJSON(const LoRaPacket &packet) {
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
    if      (strncmp(token, "R1=", 3) == 0)     strncpy(r1, token + 3, sizeof(r1) - 1);
    else if (strncmp(token, "R2=", 3) == 0)     strncpy(r2, token + 3, sizeof(r2) - 1);
    else if (strncmp(token, "LED=", 4) == 0)    strncpy(led, token + 4, sizeof(led) - 1);
    else if (strncmp(token, "UPTIME=", 7) == 0) strncpy(uptime, token + 7, sizeof(uptime) - 1);
  }

  unsigned long up = strtoul(uptime, NULL, 10);   // keeps the JSON number valid

  char json[300];
  snprintf(json, sizeof(json),
           "{\"node\":\"%s\",\"msg_type\":\"%s\",\"uptime\":%lu,"
           "\"relay1\":\"%s\",\"relay2\":\"%s\",\"led\":\"%s\","
           "\"node_rssi\":%d,\"node_snr\":%.1f,\"gw_rssi\":%d,\"gw_snr\":%.1f}",
           node_id, type, up, r1, r2, led,
           packet.rssi, packet.snr, packet.rssi, packet.snr);

  if (mqttClient.publish(MQTT_PUB_TOPIC, json)) {
    Serial.print("[MQTT Outbound] -> ");
    Serial.println(json);
  } else {
    Serial.println("[MQTT] Publish failed");
  }
}

// =====================================================
// CORE 0: ETHERNET + MQTT
// =====================================================
void NetworkTask(void *pvParameters) {
  xSemaphoreTake(spiMutex, portMAX_DELAY);
  Ethernet.init(ETH_CS);
  xSemaphoreGive(spiMutex);

  mqttClient.setServer(mqtt_broker, MQTT_PORT);
  mqttClient.setCallback(mqttCallback);
  mqttClient.setBufferSize(512);
  mqttClient.setSocketTimeout(2);

  LoRaPacket job;
  unsigned long lastDhcpAttempt = 0;
  bool dhcpTried = false;
  unsigned long lastMqttAttempt = 0;
  unsigned long lastHeartbeat = 0;

  for (;;) {
    unsigned long now = millis();

    // 1. Uplink: packets received by the radio task, published to MQTT
    bool haveJob = (xQueueReceive(uplinkQueue, &job, 0) == pdTRUE);

    xSemaphoreTake(spiMutex, portMAX_DELAY);

    bool linkUp = (Ethernet.linkStatus() != LinkOFF);
    bool hasIP  = (Ethernet.localIP() != IPAddress(0, 0, 0, 0));

    if (linkUp && !hasIP) {
      // 2. DHCP: try at boot, then retry every 10 s until it works
      if (!dhcpTried || now - lastDhcpAttempt > 10000) {
        dhcpTried = true;
        lastDhcpAttempt = now;
        Serial.println("[W5500] Requesting IP via DHCP...");
        if (Ethernet.begin(mac, 8000, 2000) == 0) {
          Serial.println("[W5500] DHCP failed");
        } else {
          Serial.print("[W5500] Connected. IP: ");
          Serial.println(Ethernet.localIP());
        }
      }
    } else if (linkUp && hasIP) {
      Ethernet.maintain();   // renew the DHCP lease

      // 3. MQTT connection / service
      if (!mqttClient.connected()) {
        if (now - lastMqttAttempt > 5000) {
          lastMqttAttempt = now;
          connectMQTT();
        }
      } else {
        mqttClient.loop();
      }
    }

    if (haveJob) {
      if (linkUp && hasIP && mqttClient.connected()) {
        parseAndPublishJSON(job);
      } else {
        Serial.println("[MQTT] Not connected, uplink dropped");
      }
    }

    bool mqttOk = mqttClient.connected();
    xSemaphoreGive(spiMutex);

    // Status line every 10 s
    if (now - lastHeartbeat > 10000) {
      lastHeartbeat = now;
      Serial.printf("[GW] link=%s ip=%s mqtt=%s\n",
                    linkUp ? "UP" : "DOWN",
                    hasIP ? "OK" : "none",
                    mqttOk ? "connected" : "disconnected");
    }

    vTaskDelay(5 / portTICK_PERIOD_MS);
  }
}

// =====================================================
// CORE 1: LORA RADIO
// =====================================================
void RadioTask(void *pvParameters) {
  xSemaphoreTake(spiMutex, portMAX_DELAY);
  LoRa.setPins(LORA_CS, LORA_RST, LORA_DIO0);
  if (!LoRa.begin(LORA_FREQUENCY)) {
    xSemaphoreGive(spiMutex);
    Serial.println("[LoRa] Module connection FAILED - check wiring and 3.3V");
    vTaskDelete(NULL);   // stop only this task, network side keeps running
  }
  LoRa.setSignalBandwidth(LORA_BANDWIDTH);
  LoRa.setSpreadingFactor(LORA_SPREADING_FACTOR);
  LoRa.setCodingRate4(LORA_CODING_RATE);
  LoRa.setPreambleLength(8);
  LoRa.setSyncWord(0x12);
  LoRa.enableCrc();
  LoRa.setTxPower(17, PA_OUTPUT_PA_BOOST_PIN);
  LoRa.setGain(6);
  LoRa.receive();
  xSemaphoreGive(spiMutex);
  Serial.println("[LoRa] init OK");

  char outboundCommand[MESSAGE_SIZE];

  for (;;) {
    // 1. Downlink: commands from MQTT, sent over the radio
    if (xQueueReceive(downlinkQueue, outboundCommand, 0) == pdTRUE) {
      xSemaphoreTake(spiMutex, portMAX_DELAY);
      LoRa.idle();
      if (LoRa.beginPacket()) {
        LoRa.print(outboundCommand);
        LoRa.endPacket();
        Serial.print("[LoRa TX Downlink] -> ");
        Serial.println(outboundCommand);
      }
      LoRa.receive();
      xSemaphoreGive(spiMutex);
    }

    // 2. Uplink: packets from the nodes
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
      rxJob.snr  = LoRa.packetSnr();
      xSemaphoreGive(spiMutex);

      Serial.printf("[LoRa RX] %s | RSSI %d dBm, SNR %.1f\n",
                    rxJob.text, rxJob.rssi, rxJob.snr);

      if (xQueueSend(uplinkQueue, &rxJob, 0) != pdTRUE) {
        Serial.println("[LoRa] Uplink queue full, packet dropped");
      }
    } else {
      xSemaphoreGive(spiMutex);
    }

    vTaskDelay(5 / portTICK_PERIOD_MS);
  }
}

void loop() {}   // everything runs in the FreeRTOS tasks
