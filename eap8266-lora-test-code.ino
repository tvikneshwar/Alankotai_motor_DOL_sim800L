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
