// LoRa Sender - Wemos D1 mini (ESP8266) + RA-02 (433 MHz)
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

#include <SPI.h>
#include <LoRa.h>

#define LORA_SS   4    // D2
#define LORA_RST  16   // D0
#define LORA_DIO0 5    // D1

#define LORA_FREQ 433E6
#define SEND_INTERVAL_MS 3000

uint32_t counter = 0;

void setup() {
  Serial.begin(9600);
  delay(500);
  Serial.println();
  Serial.println("LoRa Sender");

  LoRa.setPins(LORA_SS, LORA_RST, LORA_DIO0);

  if (!LoRa.begin(LORA_FREQ)) {
    Serial.println("LoRa init failed. Check wiring and 3.3V supply.");
    while (true) {
      delay(1000);   // delay() feeds the watchdog
    }
  }

  // These must match the receiver exactly
  LoRa.setTxPower(20);              // PA_BOOST, up to 20 dBm
  LoRa.setSpreadingFactor(12);
  LoRa.setSignalBandwidth(125E3);
  LoRa.setCodingRate4(5);
  LoRa.setSyncWord(0x12);
  LoRa.enableCrc();

  Serial.println("LoRa init OK");
}

void loop() {
  String message = "Hi viky #" + String(counter++);

  Serial.print("Sending: ");
  Serial.println(message);

  LoRa.beginPacket();
  LoRa.print(message);
  LoRa.endPacket();   // blocks until transmission is done

  delay(SEND_INTERVAL_MS);
}
