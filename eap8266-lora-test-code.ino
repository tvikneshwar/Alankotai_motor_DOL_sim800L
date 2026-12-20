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

#include <SPI.h>
#include <LoRa.h>

#define LORA_SS   4    // D2
#define LORA_RST  16   // D0
#define LORA_DIO0 5    // D1

#define LORA_FREQ        433E6
#define NODE_ID          "NODE1"
#define SEND_INTERVAL_MS 3000

// Simulated node state (replace with real relay/LED pins later)
String relay1 = "OFF";
String relay2 = "OFF";
String led    = "ON";

unsigned long lastSend = 0;

void sendStatus() {
  String message = String(NODE_ID) + ":STATUS" +
                   ":R1=" + relay1 +
                   ":R2=" + relay2 +
                   ":LED=" + led +
                   ":UPTIME=" + String(millis() / 1000);

  Serial.print("Sending: ");
  Serial.println(message);

  LoRa.idle();
  LoRa.beginPacket();
  LoRa.print(message);
  LoRa.endPacket();     // blocks until transmission is done
  LoRa.receive();       // go back to listening for downlink commands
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
    // TODO: parse cmd here and drive relays/LED
  }
}

void setup() {
  Serial.begin(9600);
  delay(500);
  Serial.println();
  Serial.println("LoRa Node " NODE_ID);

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
    lastSend = millis();
    sendStatus();
  }
  checkDownlink();
}
