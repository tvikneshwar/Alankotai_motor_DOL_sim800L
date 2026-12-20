#include <LoRa.h>

#define SS 15
#define RST 16
#define DIO0 2

String data = "Hi viky";

void setup()
{
  Serial.begin(9600);
  while (!Serial);
  Serial.println("Sender Host");

  LoRa.setPins(SS, RST, DIO0);
  
  if (!LoRa.begin(433E6)) {
    Serial.println("LoRa Error");
    delay(100);
    while (1);
  }

  LoRa.setTxPower(20); // Set maximum transmit power (20 dBm)
  LoRa.setSpreadingFactor(12); // Set spreading factor to SF12 for long-range communication
  LoRa.setSignalBandwidth(125E3); // Lower bandwidth for longer range
}

void loop()
{
  Serial.print("Sending Data: ");
  Serial.println(data);

  // Add Signal Strength (RSSI) and Signal-to-Noise Ratio (SNR)
  int rssi = LoRa.packetRssi();  // Get the RSSI value (received signal strength indicator)
  float snr = LoRa.packetSnr();  // Get the SNR value (Signal-to-Noise Ratio)
  
  String message = data + ", RSSI: " + String(rssi) + " dBm, SNR: " + String(snr);

  LoRa.beginPacket();
  LoRa.print(message);  // Send the message along with RSSI and SNR values
  LoRa.endPacket();
  
  delay(3000); // Send data every 3 seconds
}
