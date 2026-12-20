// LoRa link test - ESP32 gateway board, radio only
#include <SPI.h>
#include <LoRa.h>

#define SPI_SCK   18
#define SPI_MISO  19
#define SPI_MOSI  23
#define ETH_CS    5     // W5500: keep deselected
#define LORA_CS   4
#define LORA_RST  14
#define LORA_DIO0 26

unsigned long lastTx = 0;
int txCount = 0, rxCount = 0;

void setup() {
  Serial.begin(115200);
  delay(1000);

  pinMode(ETH_CS, OUTPUT);
  digitalWrite(ETH_CS, HIGH);          // stop the W5500 from touching the bus

  SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI, LORA_CS);
  LoRa.setPins(LORA_CS, LORA_RST, LORA_DIO0);

  if (!LoRa.begin(433E6)) {
    Serial.println("LoRa init FAILED - check wiring/3.3V");
    while (true) delay(1000);
  }
  LoRa.setSignalBandwidth(125E3);
  LoRa.setSpreadingFactor(7);
  LoRa.setCodingRate4(8);
  LoRa.setPreambleLength(8);
  LoRa.setSyncWord(0x12);
  LoRa.enableCrc();
  LoRa.setTxPower(17, PA_OUTPUT_PA_BOOST_PIN);
  LoRa.receive();
  Serial.println("LoRa init OK");
}

void loop() {
  if (millis() - lastTx >= 5000) {
    lastTx = millis();
    LoRa.idle();
    LoRa.beginPacket();
    LoRa.print("NODE1:PING");
    LoRa.endPacket();                  // blocks until sent
    LoRa.receive();
    txCount++;
    Serial.printf("[TX #%d] NODE1:PING\n", txCount);
  }

  int size = LoRa.parsePacket();
  if (size > 0) {
    String msg = "";
    while (LoRa.available()) msg += (char)LoRa.read();
    rxCount++;
    Serial.printf("[RX #%d] %s | RSSI %d dBm, SNR %.1f\n",
                  rxCount, msg.c_str(), LoRa.packetRssi(), LoRa.packetSnr());
  }
}
