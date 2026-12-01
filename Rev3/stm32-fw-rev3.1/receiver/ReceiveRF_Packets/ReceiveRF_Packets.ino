// ReceiveRF_Packets - E32 receiver for GeoSat demo packets (Rev 3.1).
//
// Prints every packet the E32 hears as ONE line of hex, for hil/decode_lora.py:
//     PKT 58 D1 01 0C 00 ...
// Binary packets can contain 0x00 and non-printable bytes, so they can't go
// through String / receiveMessage() like the text sketch did; this reads raw
// bytes instead. A packet ends when no byte arrives for GAP_MS.
//
// Wiring: same as SendRF_Nov10 (Uno, E32 in normal mode: M0 = M1 = GND).
//   RX pin 12 <- E32 TXD
//   TX pin 11 -> E32 RXD (through the level shifter)
// The E32 must use the same channel / air rate / address as the node's E32.

#include <SoftwareSerial.h>

SoftwareSerial e32(12, 11);   // RX, TX

const unsigned long GAP_MS = 50;   // silence that ends a packet
const int MAX_LEN = 128;

uint8_t buf[MAX_LEN];
int len = 0;
unsigned long lastByte = 0;

void setup() {
  Serial.begin(9600);
  while (!Serial) { ; }
  e32.begin(9600);
  Serial.println("Receiver ready (GeoSat demo packets)");
}

void loop() {
  while (e32.available()) {
    uint8_t c = e32.read();
    if (len < MAX_LEN) {
      buf[len++] = c;
    }
    lastByte = millis();
  }

  if (len > 0 && millis() - lastByte >= GAP_MS) {
    Serial.print("PKT ");
    Serial.print(len);
    for (int i = 0; i < len; i++) {
      Serial.print(' ');
      if (buf[i] < 0x10) Serial.print('0');
      Serial.print(buf[i], HEX);
    }
    Serial.println();
    len = 0;
  }
}
