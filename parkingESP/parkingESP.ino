#include <Arduino.h>
#include <Wire.h>

#define PACKET_UID     0x01
#define PACKET_OPEN    0x02
#define PACKET_CLOSE   0x03
#define PACKET_SENSORS 0x04
#define PACKET_PARKING 0x05

#define EVENT_VAO 0x01
#define EVENT_RA  0x02

const uint8_t UNO_I2C_ADDRESS = 0x08;
const int UNO_SDA_PIN = 21;
const int UNO_SCL_PIN = 22;

const uint8_t QUEUE_SIZE = 8;

struct I2cPacket {
  uint8_t type;
  uint8_t eventType;
  uint8_t uidSize;
  uint8_t uid[10];
  uint8_t sensorState;
  uint32_t vaoGiay;
  uint32_t raGiay;
  uint32_t thoiLuongGiay;
};

portMUX_TYPE dataMux = portMUX_INITIALIZER_UNLOCKED;
I2cPacket rxQueue[QUEUE_SIZE];
volatile uint8_t qHead = 0;
volatile uint8_t qTail = 0;
volatile bool hasInvalidPacket = false;
volatile bool hasDroppedPacket = false;

uint32_t readUint32LE(const uint8_t *buf) {
  return (uint32_t)buf[0]
         | ((uint32_t)buf[1] << 8)
         | ((uint32_t)buf[2] << 16)
         | ((uint32_t)buf[3] << 24);
}

void flushWire() {
  while (Wire.available()) Wire.read();
}

void markInvalid() {
  portENTER_CRITICAL_SAFE(&dataMux);
  hasInvalidPacket = true;
  portEXIT_CRITICAL_SAFE(&dataMux);
}

void pushPacket(const I2cPacket &pkt) {
  portENTER_CRITICAL_SAFE(&dataMux);
  uint8_t nextHead = (uint8_t)((qHead + 1) % QUEUE_SIZE);
  if (nextHead != qTail) {
    rxQueue[qHead] = pkt;
    qHead = nextHead;
  } else {
    hasDroppedPacket = true;
  }
  portEXIT_CRITICAL_SAFE(&dataMux);
}

void inUid(const uint8_t *uid, uint8_t uidSize) {
  for (uint8_t i = 0; i < uidSize; i++) {
    if (uid[i] < 0x10) Serial.print('0');
    Serial.print(uid[i], HEX);
  }
}

void inThoiGianHHMMSS(uint32_t tongGiay) {
  uint32_t gio = tongGiay / 3600UL;
  uint8_t phut = (uint8_t)((tongGiay % 3600UL) / 60UL);
  uint8_t giay = (uint8_t)(tongGiay % 60UL);
  Serial.printf("%02lu:%02u:%02u", (unsigned long)gio, phut, giay);
}

void receivePacket(int byteCount) {
  if (byteCount < 1) {
    flushWire();
    return;
  }

  uint8_t type = (uint8_t)Wire.read();
  byteCount--;

  I2cPacket pkt = {};

  if (type == PACKET_OPEN) {
    flushWire();
    pkt.type = PACKET_OPEN;
    pushPacket(pkt);
    return;
  }

  if (type == PACKET_CLOSE) {
    flushWire();
    pkt.type = PACKET_CLOSE;
    pushPacket(pkt);
    return;
  }

  if (type == PACKET_SENSORS) {
    if (byteCount < 1) {
      flushWire();
      markInvalid();
      return;
    }

    uint8_t state = (uint8_t)Wire.read();
    flushWire();

    pkt.type = PACKET_SENSORS;
    pkt.sensorState = state;
    pushPacket(pkt);
    return;
  }

  if (type == PACKET_PARKING) {
    // Sau byte type (0x05), toi thieu: event(1) + uidSize(1) + uid(>=1) + 3*uint32(12) = 15 byte
    if (byteCount < 15) {
      flushWire();
      markInvalid();
      return;
    }

    uint8_t eventType = (uint8_t)Wire.read();
    uint8_t uidSize = (uint8_t)Wire.read();
    byteCount -= 2;

    if ((eventType != EVENT_VAO && eventType != EVENT_RA)
        || uidSize == 0 || uidSize > 10
        || byteCount != (int)(uidSize + 12)) {
      flushWire();
      markInvalid();
      return;
    }

    pkt.type = PACKET_PARKING;
    pkt.eventType = eventType;
    pkt.uidSize = uidSize;

    uint8_t readCount = 0;
    for (uint8_t i = 0; i < uidSize; i++) {
      if (!Wire.available()) break;
      pkt.uid[readCount++] = (uint8_t)Wire.read();
    }

    uint8_t timeBuf[12];
    uint8_t timeCount = 0;
    for (uint8_t i = 0; i < 12; i++) {
      if (!Wire.available()) break;
      timeBuf[timeCount++] = (uint8_t)Wire.read();
    }
    flushWire();

    if (readCount != uidSize || timeCount != 12) {
      markInvalid();
      return;
    }

    pkt.vaoGiay = readUint32LE(timeBuf);
    pkt.raGiay = readUint32LE(timeBuf + 4);
    pkt.thoiLuongGiay = readUint32LE(timeBuf + 8);
    pushPacket(pkt);
    return;
  }

  if (type != PACKET_UID || byteCount < 1) {
    flushWire();
    markInvalid();
    return;
  }

  uint8_t uidSize = (uint8_t)Wire.read();
  byteCount--;

  if (uidSize == 0 || uidSize > 10 || uidSize > byteCount) {
    flushWire();
    markInvalid();
    return;
  }

  uint8_t readCount = 0;
  for (uint8_t i = 0; i < uidSize; i++) {
    if (!Wire.available()) break;
    pkt.uid[readCount++] = (uint8_t)Wire.read();
  }
  flushWire();

  if (readCount != uidSize) {
    markInvalid();
    return;
  }

  pkt.type = PACKET_UID;
  pkt.uidSize = readCount;
  pushPacket(pkt);
}

void xuLyGoiTin(const I2cPacket &pkt) {
  if (pkt.type == PACKET_UID) {
    Serial.print("UID: ");
    inUid(pkt.uid, pkt.uidSize);
    Serial.println();
  } else if (pkt.type == PACKET_PARKING) {
    if (pkt.eventType == EVENT_VAO) {
      Serial.print("XE VAO | UID: ");
      inUid(pkt.uid, pkt.uidSize);
      Serial.print(" | Vao: ");
      inThoiGianHHMMSS(pkt.vaoGiay);
      Serial.printf(" (%lus)\n", (unsigned long)pkt.vaoGiay);
    } else if (pkt.eventType == EVENT_RA) {
      Serial.print("XE RA  | UID: ");
      inUid(pkt.uid, pkt.uidSize);
      Serial.print(" | Vao: ");
      inThoiGianHHMMSS(pkt.vaoGiay);
      Serial.print(" | Ra: ");
      inThoiGianHHMMSS(pkt.raGiay);
      Serial.print(" | Gui: ");
      inThoiGianHHMMSS(pkt.thoiLuongGiay);
      Serial.printf(" (%lus)\n", (unsigned long)pkt.thoiLuongGiay);
    }
  } else if (pkt.type == PACKET_OPEN) {
    Serial.println("LENH: MO SERVO");
  } else if (pkt.type == PACKET_CLOSE) {
    Serial.println("LENH: DONG SERVO");
  } else if (pkt.type == PACKET_SENSORS) {
    Serial.println("TRANG THAI 4 CAM BIEN:");
    for (uint8_t i = 0; i < 4; i++) {
      Serial.print("Cho ");
      Serial.print(i + 1);
      Serial.print(": ");
      Serial.println((pkt.sensorState & (1 << i)) ? "CO XE" : "TRONG");
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);

  Wire.onReceive(receivePacket);

  bool ok = Wire.begin((uint8_t)UNO_I2C_ADDRESS,
                       UNO_SDA_PIN,
                       UNO_SCL_PIN,
                       100000);

  if (!ok) {
    Serial.println("LOI: Khong khoi tao duoc I2C Slave tren ESP32!");
    return;
  }

  Serial.println("ESP32 da san sang nhan UID, thoi gian vao/ra va trang thai.");
}

void loop() {
  bool invalidPacket;
  bool droppedPacket;

  portENTER_CRITICAL(&dataMux);
  invalidPacket = hasInvalidPacket;
  droppedPacket = hasDroppedPacket;
  hasInvalidPacket = false;
  hasDroppedPacket = false;
  portEXIT_CRITICAL(&dataMux);

  if (invalidPacket) {
    Serial.println("Du lieu I2C khong hop le.");
  }

  if (droppedPacket) {
    Serial.println("Canh bao: Hang doi I2C bi day, co goi tin bi bo qua.");
  }

  while (true) {
    I2cPacket pkt;
    bool hasPacket = false;

    portENTER_CRITICAL(&dataMux);
    if (qTail != qHead) {
      pkt = rxQueue[qTail];
      qTail = (uint8_t)((qTail + 1) % QUEUE_SIZE);
      hasPacket = true;
    }
    portEXIT_CRITICAL(&dataMux);

    if (!hasPacket) break;
    xuLyGoiTin(pkt);
  }

  delay(10);
}