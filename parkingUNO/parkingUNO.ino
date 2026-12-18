#include <SPI.h>
#include <MFRC522.h>
#include <Wire.h>
#include <Servo.h>

// ============================================================
// 1. CẤU HÌNH CHÂN
// ============================================================
#define RFID_SS_PIN   10
#define RFID_RST_PIN  9
#define SERVO_PIN     3

// A4 = SDA, A5 = SCL -> nối sang ESP32 GPIO21, GPIO22 (chung GND)
// D7, D8 hiện đang trống (đã bỏ cảm biến siêu âm HC-SR04)
const uint8_t SENSOR_PINS[4] = {2, 4, 5, 6};

// ============================================================
// 2. GIAO THỨC I2C & THÔNG SỐ HỆ THỐNG
// ============================================================
#define PACKET_UID     0x01   // Giữ lại để đồng bộ định nghĩa với ESP32
#define PACKET_OPEN    0x02
#define PACKET_CLOSE   0x03
#define PACKET_SENSORS 0x04
#define PACKET_PARKING 0x05
#define PACKET_COMMAND_ACK 0x06

#define EVENT_VAO 0x01
#define EVENT_RA  0x02

const uint8_t ESP_I2C_ADDRESS = 0x08;


const int GOC_DONG = 130;
const int GOC_MO   = 30;
const unsigned int DO_TRE_SERVO = 0;
const unsigned long THOI_GIAN_MO_BARRIER_MS = 5000;
const unsigned long BARRIER_REPORT_INTERVAL_MS = 1000;


#define SENSOR_ACTIVE_LEVEL LOW
const unsigned long SENSOR_STABLE_TIME = 100;       // Chống rung (ms)


const uint8_t MAX_XE_DANG_GUI = 10;                 // Lưu tối đa 10 thẻ cùng lúc
const unsigned long CHONG_QUET_LAP_MS = 2000;       // Tránh quét đúp sát nhau
const unsigned long CHU_KY_QUET_MS = 20;            // Chu kỳ quét loop (ms)

// ============================================================
// 3. KIỂU DỮ LIỆU & BIẾN TOÀN CỤC
// ============================================================
struct PhienGuiXe {
  bool dangSuDung;
  uint8_t uidSize;
  uint8_t uidByte[10];
  unsigned long thoiGianVaoMs;
};

MFRC522 rfid(RFID_SS_PIN, RFID_RST_PIN);
Servo barrierServo;

PhienGuiXe danhSachXe[MAX_XE_DANG_GUI];

int gocHienTai = GOC_DONG;
unsigned long lastBarrierReportMs = 0;
uint8_t lastSensorState = 0;
uint8_t candidateSensorState = 0;
unsigned long sensorCandidateSince = 0;

// ============================================================
// 4. HÀM TIỆN ÍCH
// ============================================================
void writeUint32LE(uint8_t *buf, uint32_t value) {
  buf[0] = (uint8_t)(value & 0xFF);
  buf[1] = (uint8_t)((value >> 8) & 0xFF);
  buf[2] = (uint8_t)((value >> 16) & 0xFF);
  buf[3] = (uint8_t)((value >> 24) & 0xFF);
}

void inUidHex(const MFRC522::Uid &uid) {
  for (uint8_t i = 0; i < uid.size; i++) {
    if (uid.uidByte[i] < 0x10) Serial.print('0');
    Serial.print(uid.uidByte[i], HEX);
  }
}

void inThoiGianHHMMSS(uint32_t tongGiay) {
  uint32_t gio = tongGiay / 3600UL;
  uint8_t phut = (uint8_t)((tongGiay % 3600UL) / 60UL);
  uint8_t giay = (uint8_t)(tongGiay % 60UL);

  if (gio < 10) Serial.print('0');
  Serial.print(gio);
  Serial.print(':');
  if (phut < 10) Serial.print('0');
  Serial.print(phut);
  Serial.print(':');
  if (giay < 10) Serial.print('0');
  Serial.print(giay);
}

// ============================================================
// 5. GIAO TIẾP I2C SANG ESP32
// ============================================================
void khoiTaoI2C() {
  Wire.begin();
  Wire.setClock(100000);
#if defined(WIRE_HAS_TIMEOUT)
  Wire.setWireTimeout(3000, true);
#endif
}

byte sendPacket(const uint8_t *data, uint8_t size) {
  byte error = 255;
  for (uint8_t attempt = 0; attempt < 3; attempt++) {
    Wire.beginTransmission(ESP_I2C_ADDRESS);
    Wire.write(data, size);
    error = Wire.endTransmission();

    if (error == 0) break;
    delay(30);
  }
  return error;
}

void sendServoState() {
  lastBarrierReportMs = millis();
  const uint8_t state = gocHienTai == GOC_MO ? PACKET_OPEN : PACKET_CLOSE;
  byte error = sendPacket(&state, 1);

  if (error != 0) {
    Serial.print(F("Gui trang thai thanh chan loi, ma="));
    Serial.println(error);
  }
}

void reportBarrierPeriodically() {
  if (millis() - lastBarrierReportMs >= BARRIER_REPORT_INTERVAL_MS) sendServoState();
}

void sendSensorStateToEsp(uint8_t state) {
  uint8_t packet[2] = {PACKET_SENSORS, state};
  sendPacket(packet, 2);
}

void acknowledgeEspCommand(uint32_t commandId) {
  uint8_t packet[5] = {PACKET_COMMAND_ACK};
  writeUint32LE(packet + 1, commandId);
  sendPacket(packet, sizeof(packet));
}

void sendParkingEventToEsp(
    uint8_t eventType,
    const MFRC522::Uid &uid,
    uint32_t vaoGiay,
    uint32_t raGiay,
    uint32_t thoiLuongGiay) {
  if (uid.size == 0 || uid.size > 10) {
    Serial.println(F("UID khong hop le."));
    return;
  }

  // Cấu trúc: [0x05][event][uidSize][uid...][vao(4B)][ra(4B)][tong(4B)]
  // Tối đa 25 byte (an toàn trong bộ đệm 32 byte của Wire AVR)
  uint8_t packet[25];
  packet[0] = PACKET_PARKING;
  packet[1] = eventType;
  packet[2] = uid.size;
  memcpy(packet + 3, uid.uidByte, uid.size);

  uint8_t offset = 3 + uid.size;
  writeUint32LE(packet + offset, vaoGiay);
  writeUint32LE(packet + offset + 4, raGiay);
  writeUint32LE(packet + offset + 8, thoiLuongGiay);

  byte error = sendPacket(packet, (uint8_t)(offset + 12));
  Serial.println(error == 0
                 ? F("Da gui du lieu vao/ra den ESP.")
                 : F("Gui du lieu vao/ra that bai."));
}

// ============================================================
// 6. ĐIỀU KHIỂN SERVO BARRIER
// ============================================================
void quayServoCham(int gocDich, unsigned int treMoiDo) {
  int buoc = (gocDich > gocHienTai) ? 1 : -1;

  while (gocHienTai != gocDich) {
    gocHienTai += buoc;
    barrierServo.write(gocHienTai);
    delay(treMoiDo);
  }
}

void khoiTaoServo() {
  gocHienTai = GOC_DONG;
  barrierServo.attach(SERVO_PIN);
  barrierServo.write(gocHienTai);
  delay(500);
  sendServoState();
}

void moBarrier() {
  quayServoCham(GOC_MO, DO_TRE_SERVO);
  sendServoState();
  Serial.println(F("Barrier: MO"));
}

void dongBarrier() {
  quayServoCham(GOC_DONG, DO_TRE_SERVO);
  sendServoState();
  Serial.println(F("Barrier: DONG"));
}

// ============================================================
// 7. BỐN CẢM BIẾN HỒNG NGOẠI
// ============================================================
uint8_t docTrangThaiHongNgoai() {
  uint8_t state = 0;

  for (uint8_t i = 0; i < 4; i++) {
    bool occupied = digitalRead(SENSOR_PINS[i]) == SENSOR_ACTIVE_LEVEL;
    if (occupied) state |= (1 << i);
  }

  return state;
}

void khoiTaoHongNgoai() {
  for (uint8_t i = 0; i < 4; i++) {
    pinMode(SENSOR_PINS[i], INPUT_PULLUP);
  }

  lastSensorState = 0;
  candidateSensorState = 0;
  sensorCandidateSince = millis();
  sendSensorStateToEsp(lastSensorState);
}

void xuLyHongNgoai() {
  uint8_t reading = docTrangThaiHongNgoai();
  unsigned long now = millis();

  if (reading != candidateSensorState) {
    candidateSensorState = reading;
    sensorCandidateSince = now;
  }

  if (candidateSensorState == lastSensorState) return;
  if (now - sensorCandidateSince < SENSOR_STABLE_TIME) return;

  lastSensorState = candidateSensorState;
  sendSensorStateToEsp(lastSensorState);

  Serial.print(F("Hong ngoai: "));
  Serial.println(lastSensorState, BIN);
}

// ============================================================
// 8. RFID & QUẢN LÝ PHIÊN XE VÀO / RA
// ============================================================
void khoiTaoDanhSachXe() {
  for (uint8_t i = 0; i < MAX_XE_DANG_GUI; i++) {
    danhSachXe[i].dangSuDung = false;
    danhSachXe[i].uidSize = 0;
    danhSachXe[i].thoiGianVaoMs = 0;
  }
}

void khoiTaoRFID() {
  SPI.begin();
  rfid.PCD_Init();

  byte version = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  Serial.print(F("RC522 firmware: 0x"));
  Serial.println(version, HEX);

  if (version == 0x00 || version == 0xFF) {
    Serial.println(F("Canh bao: khong thay RC522"));
  }
}

int timTheTrongBai(const MFRC522::Uid &uid) {
  for (uint8_t i = 0; i < MAX_XE_DANG_GUI; i++) {
    if (danhSachXe[i].dangSuDung
        && danhSachXe[i].uidSize == uid.size
        && memcmp(danhSachXe[i].uidByte, uid.uidByte, uid.size) == 0) {
      return i;
    }
  }
  return -1;
}

int timSlotTrong() {
  for (uint8_t i = 0; i < MAX_XE_DANG_GUI; i++) {
    if (!danhSachXe[i].dangSuDung) return i;
  }
  return -1;
}

void cho5GiayRoiDongBarrier() {
  unsigned long thoiDiemMoXong = millis();

  while (millis() - thoiDiemMoXong < THOI_GIAN_MO_BARRIER_MS) {
    xuLyHongNgoai();
    reportBarrierPeriodically();
    delay(CHU_KY_QUET_MS);
  }

  dongBarrier();
}

void xuLyQuetThe(const MFRC522::Uid &uid) {
  if (uid.size == 0 || uid.size > 10) {
    Serial.println(F("UID khong hop le."));
    return;
  }

  unsigned long nowMs = millis();
  int viTri = timTheTrongBai(uid);

  if (viTri < 0) {
    // QUẸT LẦN 1: XE VÀO
    int slotTrong = timSlotTrong();
    if (slotTrong < 0) {
      Serial.println(F("Bo nho danh sach xe da day, khong mo barrier."));
      return;
    }

    danhSachXe[slotTrong].dangSuDung = true;
    danhSachXe[slotTrong].uidSize = uid.size;
    memcpy(danhSachXe[slotTrong].uidByte, uid.uidByte, uid.size);
    danhSachXe[slotTrong].thoiGianVaoMs = nowMs;

    uint32_t vaoGiay = nowMs / 1000UL;

    Serial.print(F("LAN 1 - XE VAO | UID: "));
    inUidHex(uid);
    Serial.print(F(" | Vao: "));
    inThoiGianHHMMSS(vaoGiay);
    Serial.print(F(" ("));
    Serial.print(vaoGiay);
    Serial.println(F("s)"));

    sendParkingEventToEsp(EVENT_VAO, uid, vaoGiay, 0, 0);
  } else {
    // QUẸT LẦN 2: XE RA
    if (nowMs - danhSachXe[viTri].thoiGianVaoMs < CHONG_QUET_LAP_MS) {
      return;
    }

    uint32_t vaoGiay = danhSachXe[viTri].thoiGianVaoMs / 1000UL;
    uint32_t raGiay = nowMs / 1000UL;
    uint32_t thoiLuongGiay = (nowMs - danhSachXe[viTri].thoiGianVaoMs) / 1000UL;

    danhSachXe[viTri].dangSuDung = false;

    Serial.print(F("LAN 2 - XE RA | UID: "));
    inUidHex(uid);
    Serial.print(F(" | Vao: "));
    inThoiGianHHMMSS(vaoGiay);
    Serial.print(F(" | Ra: "));
    inThoiGianHHMMSS(raGiay);
    Serial.print(F(" | Gui: "));
    inThoiGianHHMMSS(thoiLuongGiay);
    Serial.print(F(" ("));
    Serial.print(thoiLuongGiay);
    Serial.println(F("s)"));

    sendParkingEventToEsp(EVENT_RA, uid, vaoGiay, raGiay, thoiLuongGiay);
  }

  moBarrier();
  cho5GiayRoiDongBarrier();
}

void xuLyRfid() {
  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) {
    return;
  }

  MFRC522::Uid uidCopy = rfid.uid;
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();

  xuLyQuetThe(uidCopy);
}

void pollEsp32Command() {
  static unsigned long lastPollMs = 0;
  unsigned long now = millis();
  if (now - lastPollMs < 100) return;
  lastPollMs = now;

  uint8_t response[5] = {0, 0, 0, 0, 0};
  uint8_t received = Wire.requestFrom((uint8_t)ESP_I2C_ADDRESS, (uint8_t)sizeof(response));
  if (received != sizeof(response)) {
    while (Wire.available()) Wire.read();
    return;
  }
  for (uint8_t i = 0; i < sizeof(response); i++) {
    response[i] = (uint8_t)Wire.read();
  }

  if (response[0] != PACKET_OPEN) return;
  uint32_t commandId = (uint32_t)response[1]
      | ((uint32_t)response[2] << 8)
      | ((uint32_t)response[3] << 16)
      | ((uint32_t)response[4] << 24);
  if (commandId == 0) return;

  acknowledgeEspCommand(commandId);
  Serial.print(F("Nhan lenh mo barrier qua ESP32, id="));
  Serial.println(commandId);
  moBarrier();
  cho5GiayRoiDongBarrier();
}

// ============================================================
// 9. KHỞI TẠO & VÒNG LẶP CHÍNH
// ============================================================
void setup() {
  Serial.begin(9600);

  khoiTaoDanhSachXe();
  khoiTaoI2C();
  khoiTaoRFID();
  khoiTaoServo();
  khoiTaoHongNgoai();

  Serial.println(F("He thong RFID (VAO/RA), servo va hong ngoai da san sang"));
}

void loop() {
  xuLyHongNgoai();
  reportBarrierPeriodically();
  xuLyRfid();
  pollEsp32Command();
  delay(CHU_KY_QUET_MS);
}
