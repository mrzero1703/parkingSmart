#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include <stdlib.h>
#include <atomic>
#include <esp_random.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "emqx_ca.h"
#include "parking_secrets.h"

// ============================================================
// 1. CẤU HÌNH PHẦN CỨNG, WI-FI, NTP & EMQX
// ============================================================
const uint8_t UNO_I2C_ADDRESS = 0x08;
const int UNO_SDA_PIN = 21;
const int UNO_SCL_PIN = 22;

const uint32_t I2C_CLOCK_HZ  = 100000;
const uint32_t SERIAL_BAUD   = 115200;
const uint32_t LOOP_DELAY_MS = 10;

const uint8_t QUEUE_SIZE   = 16; // Giữ tối đa 15 gói trong lúc TCP/TLS reconnect có giới hạn timeout
const uint8_t MAX_UID_SIZE = 10;
const uint8_t SENSOR_COUNT = 4;


const char *WIFI_AP_NAME              = "BaiDoXe-Config";
const int      WIFI_RESET_PIN         = 0;
const uint32_t WIFI_RESET_HOLD_MS     = 3000;
const uint32_t WIFI_CONNECT_TIMEOUT_S = 15;

// Cấu hình đồng bộ giờ thực NTP (Việt Nam: UTC+7)
const long   NTP_GMT_OFFSET_SEC      = 7 * 3600;
const int    NTP_DAYLIGHT_OFFSET_SEC = 0;
const char  *NTP_SERVER_1            = "pool.ntp.org";
const char  *NTP_SERVER_2            = "time.google.com";
const time_t MIN_VALID_EPOCH         = 1700000000;

const char    *MQTT_HOST      = "s820d781.ala.asia-southeast1.emqxsl.com";
const uint16_t MQTT_PORT      = 8883;
const char    *MQTT_CLIENT_ID = "esp32_parking";

const uint16_t MQTT_BUFFER_SIZE           = 512;
const uint8_t  MQTT_OUTBOX_SIZE            = 12;
const uint16_t MQTT_KEEP_ALIVE_S          = 15;
const uint16_t MQTT_SOCKET_TIMEOUT_S      = 5;
const uint32_t MQTT_RETRY_INTERVAL_MS     = 5000;
const uint32_t MQTT_HEARTBEAT_INTERVAL_MS = 10000;
const uint32_t WIFI_TRIAL_TIMEOUT_MS       = 30000;
const uint32_t BARRIER_REPORT_TIMEOUT_MS   = 5000;

// Danh sách topic khớp với ACL đã cấu hình trên EMQX
const char *TOPIC_STATUS    = "parking/device/status";
const char *TOPIC_HEARTBEAT = "parking/device/heartbeat";
const char *TOPIC_SLOTS     = "parking/slots";
const char *TOPIC_BARRIER   = "parking/barrier";
const char *TOPIC_EVENT     = "parking/event";
const char *TOPIC_UID       = "parking/uid";
const char *TOPIC_CMD       = "parking/cmd/barrier";
const char *TOPIC_WIFI_CMD  = "parking/cmd/wifi";

const char    *PAYLOAD_ONLINE  = "{\"status\":\"online\"}";
const char    *PAYLOAD_OFFLINE = "{\"status\":\"offline\"}";
const uint8_t  MQTT_LWT_QOS    = 1;
const bool     MQTT_LWT_RETAIN = true;

// ============================================================
// 2. GIAO THỨC GÓI TIN I2C (ĐỒNG BỘ VỚI ARDUINO UNO)
// ============================================================
#define PACKET_UID     0x01
#define PACKET_OPEN    0x02
#define PACKET_CLOSE   0x03
#define PACKET_SENSORS 0x04
#define PACKET_PARKING 0x05
#define PACKET_COMMAND_ACK 0x06

#define EVENT_VAO 0x01
#define EVENT_RA  0x02

// ============================================================
// 3. KIỂU DỮ LIỆU & BIẾN TOÀN CỤC
// ============================================================
struct I2cPacket {
  uint8_t  type;
  uint8_t  eventType;
  uint8_t  uidSize;
  uint8_t  uid[MAX_UID_SIZE];
  uint8_t  sensorState;
  uint32_t vaoGiay;
  uint32_t raGiay;
  uint32_t thoiLuongGiay;
  uint32_t commandId;
};

struct PendingPublish {
  char topic[64];
  char payload[192];
};

enum class WifiChangePhase : uint8_t { Idle, Queued, Testing, Saved, Failed };

struct WifiChange {
  WifiChangePhase phase;
  uint32_t id;
  uint32_t startedAt;
  char ssid[33];
  char password[65];
  wifi_config_t previousConfig;
};

const uint8_t STATE_UNKNOWN = 0xFF;
const uint8_t STATE_NOT_PUBLISHED = 0;
std::atomic<uint8_t> slotState{STATE_UNKNOWN};
uint8_t barrierState = STATE_UNKNOWN;
uint32_t lastBarrierReportMs = 0;
portMUX_TYPE dataMux = portMUX_INITIALIZER_UNLOCKED;
I2cPacket rxQueue[QUEUE_SIZE];
volatile uint8_t qHead = 0;
volatile uint8_t qTail = 0;
volatile bool hasInvalidPacket = false;
volatile bool hasDroppedPacket = false;
volatile bool hasPendingGateCommand = false;
volatile uint32_t pendingGateCommandId = 0;
QueueHandle_t mqttOutboxQueue = nullptr;

WiFiManager wm;
bool wifiWasConnected    = false;
bool isResetBtnPressed   = false;
uint32_t resetBtnStartMs = 0;

WiFiClientSecure tlsClient;
PubSubClient mqtt(tlsClient);
// Owned by the MQTT worker and its message callback.
WifiChange wifiChange = {};
uint32_t wifiSessionNonce = 0;

bool ntpStarted           = false;
bool ntpSynced            = false;

// ============================================================
// 4. HÀM TIỆN ÍCH (ĐỌC BYTE & ĐỊNH DẠNG DỮ LIỆU)
// ============================================================
uint32_t readUint32LE(const uint8_t *buf) {
  return (uint32_t)buf[0]
         | ((uint32_t)buf[1] << 8)
         | ((uint32_t)buf[2] << 16)
         | ((uint32_t)buf[3] << 24);
}

void flushWire() {
  while (Wire.available()) Wire.read();
}

bool readBytesFromWire(uint8_t *dest, uint8_t count) {
  for (uint8_t i = 0; i < count; i++) {
    if (!Wire.available()) return false;
    dest[i] = (uint8_t)Wire.read();
  }
  return true;
}

void bytesToHexString(const uint8_t *bytes, size_t count, char *outBuf, size_t outSize) {
  if (outSize == 0) return;
  size_t pos = 0;
  for (size_t i = 0; i < count && (pos + 2) < outSize; i++) {
    snprintf(outBuf + pos, outSize - pos, "%02X", (unsigned int)bytes[i]);
    pos += 2;
  }
  outBuf[pos] = '\0';
}

void printUid(const uint8_t *uid, uint8_t uidSize) {
  char uidStr[MAX_UID_SIZE * 2 + 1];
  bytesToHexString(uid, uidSize, uidStr, sizeof(uidStr));
  Serial.print(uidStr);
}

void formatSecondsToHHMMSS(uint32_t tongGiay, char *outBuf, size_t outSize) {
  uint32_t gio  = tongGiay / 3600UL;
  uint8_t  phut = (uint8_t)((tongGiay % 3600UL) / 60UL);
  uint8_t  giay = (uint8_t)(tongGiay % 60UL);
  snprintf(outBuf, outSize, "%02lu:%02u:%02u", (unsigned long)gio, phut, giay);
}

void printTimeHHMMSS(uint32_t tongGiay) {
  char buf[16];
  formatSecondsToHHMMSS(tongGiay, buf, sizeof(buf));
  Serial.print(buf);
}

void formatEpochToString(time_t epoch, char *outBuf, size_t outSize) {
  struct tm timeinfo;
  if (localtime_r(&epoch, &timeinfo) == nullptr) {
    snprintf(outBuf, outSize, "0000-00-00 00:00:00");
    return;
  }
  strftime(outBuf, outSize, "%Y-%m-%d %H:%M:%S", &timeinfo);
}

// ============================================================
// 5. QUẢN LÝ HÀNG ĐỢI I2C (AN TOÀN GIỮA CALLBACK & LOOP)
// ============================================================
void markInvalidPacket() {
  portENTER_CRITICAL_SAFE(&dataMux);
  hasInvalidPacket = true;
  portEXIT_CRITICAL_SAFE(&dataMux);
}

void pushPacketToQueue(const I2cPacket &pkt) {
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

bool popPacketFromQueue(I2cPacket &outPkt) {
  bool hasPacket = false;

  portENTER_CRITICAL(&dataMux);
  if (qTail != qHead) {
    outPkt = rxQueue[qTail];
    qTail = (uint8_t)((qTail + 1) % QUEUE_SIZE);
    hasPacket = true;
  }
  portEXIT_CRITICAL(&dataMux);

  return hasPacket;
}

void takeQueueErrorFlags(bool &outInvalid, bool &outDropped) {
  portENTER_CRITICAL(&dataMux);
  outInvalid = hasInvalidPacket;
  outDropped = hasDroppedPacket;
  hasInvalidPacket = false;
  hasDroppedPacket = false;
  portEXIT_CRITICAL(&dataMux);
}

// ============================================================
// 6. TÁC VỤ GIẢI MÃ GÓI TIN I2C (CHẠY TRONG CALLBACK RECEIVE)
// ============================================================
bool parseSensorsPacket(int byteCount, I2cPacket &pkt) {
  if (byteCount < 1 || !Wire.available()) return false;

  pkt.type = PACKET_SENSORS;
  pkt.sensorState = (uint8_t)Wire.read();
  return true;
}

bool parseUidPacket(int byteCount, I2cPacket &pkt) {
  if (byteCount < 1 || !Wire.available()) return false;

  uint8_t uidSize = (uint8_t)Wire.read();
  byteCount--;

  if (uidSize == 0 || uidSize > MAX_UID_SIZE || uidSize > byteCount) {
    return false;
  }

  if (!readBytesFromWire(pkt.uid, uidSize)) {
    return false;
  }

  pkt.type = PACKET_UID;
  pkt.uidSize = uidSize;
  return true;
}

bool parseParkingPacket(int byteCount, I2cPacket &pkt) {
  // Sau byte type (0x05), tối thiểu: event(1) + uidSize(1) + uid(>=1) + 3*uint32(12) = 15 byte
  if (byteCount < 15) return false;

  uint8_t header[2];
  if (!readBytesFromWire(header, 2)) return false;

  uint8_t eventType = header[0];
  uint8_t uidSize   = header[1];
  byteCount -= 2;

  if ((eventType != EVENT_VAO && eventType != EVENT_RA)
      || uidSize == 0 || uidSize > MAX_UID_SIZE
      || byteCount != (int)(uidSize + 12)) {
    return false;
  }

  if (!readBytesFromWire(pkt.uid, uidSize)) return false;

  uint8_t timeBuf[12];
  if (!readBytesFromWire(timeBuf, 12)) return false;

  pkt.type          = PACKET_PARKING;
  pkt.eventType     = eventType;
  pkt.uidSize       = uidSize;
  pkt.vaoGiay       = readUint32LE(timeBuf);
  pkt.raGiay        = readUint32LE(timeBuf + 4);
  pkt.thoiLuongGiay = readUint32LE(timeBuf + 8);
  return true;
}

bool parseCommandAckPacket(int byteCount, I2cPacket &pkt) {
  if (byteCount != 4) return false;
  uint8_t idBytes[4];
  if (!readBytesFromWire(idBytes, sizeof(idBytes))) return false;
  pkt.type = PACKET_COMMAND_ACK;
  pkt.commandId = readUint32LE(idBytes);
  return pkt.commandId > 0;
}

void onI2cReceive(int byteCount) {
  if (byteCount < 1 || !Wire.available()) {
    flushWire();
    return;
  }

  uint8_t type = (uint8_t)Wire.read();
  byteCount--;

  // Keep only the latest barrier report so periodic updates cannot fill the event queue.
  if (byteCount == 0 && (type == PACKET_OPEN || type == PACKET_CLOSE)) {
    const uint32_t receivedAt = millis();
    portENTER_CRITICAL_SAFE(&dataMux);
    barrierState = type;
    lastBarrierReportMs = receivedAt;
    portEXIT_CRITICAL_SAFE(&dataMux);
    return;
  }

  I2cPacket pkt = {};
  bool valid = false;

  switch (type) {
    case PACKET_SENSORS:
      valid = parseSensorsPacket(byteCount, pkt);
      break;

    case PACKET_UID:
      valid = parseUidPacket(byteCount, pkt);
      break;

    case PACKET_PARKING:
      valid = parseParkingPacket(byteCount, pkt);
      break;

    case PACKET_COMMAND_ACK:
      valid = parseCommandAckPacket(byteCount, pkt);
      break;

    default:
      valid = false;
      break;
  }

  // Luôn xả sạch byte dư còn sót trên bus Wire dù thành công hay lỗi
  flushWire();

  if (valid) {
    pushPacketToQueue(pkt);
  } else {
    markInvalidPacket();
  }
}

// ============================================================
// 7. TÁC VỤ XỬ LÝ TỪNG SỰ KIỆN (LOG SERIAL + GỬI JSON LÊN EMQX)
// ============================================================
bool enqueueMqtt(const char *topic, const char *payload);

void handleUidEvent(const I2cPacket &pkt) {
  char uidStr[MAX_UID_SIZE * 2 + 1];
  bytesToHexString(pkt.uid, pkt.uidSize, uidStr, sizeof(uidStr));

  Serial.print("UID: ");
  Serial.println(uidStr);

  char payload[48];
  snprintf(payload, sizeof(payload), "{\"uid\":\"%s\"}", uidStr);
  enqueueMqtt(TOPIC_UID, payload);
}

void handleParkingEvent(const I2cPacket &pkt) {
  char uidStr[MAX_UID_SIZE * 2 + 1];
  bytesToHexString(pkt.uid, pkt.uidSize, uidStr, sizeof(uidStr));

  time_t now = time(nullptr);
  bool hasRealTime = ntpSynced && (now >= MIN_VALID_EPOCH);

  char timeInStr[32]  = "";
  char timeOutStr[32] = "";
  char payload[192];

  if (pkt.eventType == EVENT_VAO) {
    Serial.print("XE VAO | UID: ");
    Serial.print(uidStr);
    Serial.print(" | Vao: ");
    printTimeHHMMSS(pkt.vaoGiay);
    Serial.printf(" (%lus)\n", (unsigned long)pkt.vaoGiay);

    if (hasRealTime) {
      formatEpochToString(now, timeInStr, sizeof(timeInStr));
    } else {
      formatSecondsToHHMMSS(pkt.vaoGiay, timeInStr, sizeof(timeInStr));
    }

    snprintf(payload, sizeof(payload),
             "{\"event\":\"IN\",\"uid\":\"%s\",\"time_in\":\"%s\",\"time_out\":\"\",\"duration_sec\":0}",
             uidStr, timeInStr);
    enqueueMqtt(TOPIC_EVENT, payload);
  } else if (pkt.eventType == EVENT_RA) {
    Serial.print("XE RA  | UID: ");
    Serial.print(uidStr);
    Serial.print(" | Vao: ");
    printTimeHHMMSS(pkt.vaoGiay);
    Serial.print(" | Ra: ");
    printTimeHHMMSS(pkt.raGiay);
    Serial.print(" | Gui: ");
    printTimeHHMMSS(pkt.thoiLuongGiay);
    Serial.printf(" (%lus)\n", (unsigned long)pkt.thoiLuongGiay);

    if (hasRealTime) {
      time_t entryEpoch = (now > (time_t)pkt.thoiLuongGiay)
                          ? (now - (time_t)pkt.thoiLuongGiay)
                          : now;
      formatEpochToString(entryEpoch, timeInStr, sizeof(timeInStr));
      formatEpochToString(now, timeOutStr, sizeof(timeOutStr));
    } else {
      formatSecondsToHHMMSS(pkt.vaoGiay, timeInStr, sizeof(timeInStr));
      formatSecondsToHHMMSS(pkt.raGiay, timeOutStr, sizeof(timeOutStr));
    }

    snprintf(payload, sizeof(payload),
             "{\"event\":\"OUT\",\"uid\":\"%s\",\"time_in\":\"%s\",\"time_out\":\"%s\",\"duration_sec\":%lu}",
             uidStr, timeInStr, timeOutStr, (unsigned long)pkt.thoiLuongGiay);
    enqueueMqtt(TOPIC_EVENT, payload);
  }
}

void handleSensorsEvent(uint8_t state) {
  slotState.store(state & 0x0F);
  Serial.println("TRANG THAI 4 CAM BIEN:");
  for (uint8_t i = 0; i < SENSOR_COUNT; i++) {
    Serial.print("Cho ");
    Serial.print(i + 1);
    Serial.print(": ");
    Serial.println((state & (1 << i)) ? "CO XE" : "TRONG");
  }
}

void handleCommandAck(const I2cPacket &pkt) {
  char payload[64];
  snprintf(payload, sizeof(payload), "{\"id\":%lu,\"status\":\"received\"}",
           (unsigned long)pkt.commandId);
  enqueueMqtt("parking/cmd/barrier/ack", payload);
  Serial.printf("Uno da nhan lenh barrier id=%lu\n", (unsigned long)pkt.commandId);
}

void dispatchPacket(const I2cPacket &pkt) {
  switch (pkt.type) {
    case PACKET_UID:
      handleUidEvent(pkt);
      break;

    case PACKET_PARKING:
      handleParkingEvent(pkt);
      break;

    case PACKET_SENSORS:
      handleSensorsEvent(pkt.sensorState);
      break;

    case PACKET_COMMAND_ACK:
      handleCommandAck(pkt);
      break;

    default:
      break;
  }
}

void reportQueueErrors() {
  bool invalidPacket = false;
  bool droppedPacket = false;
  takeQueueErrorFlags(invalidPacket, droppedPacket);

  if (invalidPacket) {
    Serial.println("Du lieu I2C khong hop le.");
  }
  if (droppedPacket) {
    Serial.println("Canh bao: Hang doi I2C bi day, co goi tin bi bo qua.");
  }
}

void processI2cQueue() {
  I2cPacket pkt;
  while (popPacketFromQueue(pkt)) {
    dispatchPacket(pkt);
  }
}

// ============================================================
// 8. KHỞI TẠO GIAO TIẾP I2C SLAVE
// ============================================================
bool initI2cSlave() {
  // Đăng ký callback trước khi khởi động Wire ở chế độ Slave
  Wire.onReceive(onI2cReceive);
  Wire.onRequest([]() {
    uint8_t response[5] = {0, 0, 0, 0, 0};
    portENTER_CRITICAL_SAFE(&dataMux);
    if (hasPendingGateCommand) {
      response[0] = PACKET_OPEN;
      response[1] = (uint8_t)(pendingGateCommandId & 0xFF);
      response[2] = (uint8_t)((pendingGateCommandId >> 8) & 0xFF);
      response[3] = (uint8_t)((pendingGateCommandId >> 16) & 0xFF);
      response[4] = (uint8_t)((pendingGateCommandId >> 24) & 0xFF);
      hasPendingGateCommand = false;
    }
    portEXIT_CRITICAL_SAFE(&dataMux);
    Wire.write(response, sizeof(response));
  });
  return Wire.begin((uint8_t)UNO_I2C_ADDRESS,
                    UNO_SDA_PIN,
                    UNO_SCL_PIN,
                    I2C_CLOCK_HZ);
}

// ============================================================
// 9. QUẢN LÝ WI-FI & TRANG CẤU HÌNH (WIFIMANAGER - NON-BLOCKING)
// ============================================================
void initWifiManager() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  wm.setWiFiAutoReconnect(true);

  // Chế độ không chặn để không làm treo vòng lặp xử lý I2C
  wm.setConfigPortalBlocking(false);
  wm.setConnectTimeout(WIFI_CONNECT_TIMEOUT_S);
  wm.setConfigPortalTimeout(0); // Giữ mở trang config tới khi lưu Wi-Fi

  // AP config không đặt mật khẩu; nếu không kết nối được Wi-Fi đã lưu, ESP32 phát AP mở.
  if (wm.autoConnect(WIFI_AP_NAME)) {
    wifiWasConnected = true;
    Serial.print("Da ket noi Wi-Fi: ");
    Serial.print(WiFi.SSID());
    Serial.print(" | IP: ");
    Serial.println(WiFi.localIP());
  } else {
    wifiWasConnected = false;
    Serial.print("Dang phat AP cau hinh: ");
    Serial.print(WIFI_AP_NAME);
    Serial.println(" | Mo http://192.168.4.1 neu dien thoai khong tu bat trang.");
  }
}

void checkWifiResetButton() {
  if (digitalRead(WIFI_RESET_PIN) == LOW) {
    if (!isResetBtnPressed) {
      isResetBtnPressed = true;
      resetBtnStartMs = millis();
      Serial.println("Dang giu nut BOOT... Giu 3 giay de xoa cau hinh Wi-Fi.");
    } else if (millis() - resetBtnStartMs >= WIFI_RESET_HOLD_MS) {
      Serial.println("Da xoa cau hinh Wi-Fi! Khoi dong lai de phat AP cau hinh...");
      wm.resetSettings();
      delay(200);
      ESP.restart();
    }
  } else {
    isResetBtnPressed = false;
  }
}

void handleWifiTask() {
  wm.process();
  checkWifiResetButton();

  bool connected = (WiFi.status() == WL_CONNECTED);
  if (connected && !wifiWasConnected) {
    wifiWasConnected = true;
    Serial.print("Da ket noi Wi-Fi: ");
    Serial.print(WiFi.SSID());
    Serial.print(" | IP: ");
    Serial.println(WiFi.localIP());
  } else if (!connected && wifiWasConnected) {
    wifiWasConnected = false;
    Serial.println("Mat ket noi Wi-Fi!");
  }
}

// ============================================================
// 10. ĐỒNG BỘ GIỜ THỰC NTP (UTC+7) & EMQX MQTT (TLS 8883)
// ============================================================
void receiveWifiChange(const uint8_t *payload, unsigned int length) {
  // Frame: session nonce (LE32), request ID (LE32), SSID length, SSID, password.
  const unsigned int headerSize = 9;
  if (length <= headerSize || wifiSessionNonce == 0 ||
      wifiChange.phase == WifiChangePhase::Queued || wifiChange.phase == WifiChangePhase::Testing) return;
  if (readUint32LE(payload) != wifiSessionNonce) return;
  const uint32_t id = readUint32LE(payload + 4);
  const uint8_t ssidLength = payload[8];
  if (id == 0 || id == wifiChange.id || ssidLength == 0 || ssidLength >= sizeof(wifiChange.ssid) ||
      length < headerSize + ssidLength) return;

  const unsigned int passwordLength = length - headerSize - ssidLength;
  if (passwordLength >= sizeof(wifiChange.password) || (passwordLength > 0 && passwordLength < 8)) return;
  const uint8_t *ssid = payload + headerSize;
  const uint8_t *password = ssid + ssidLength;
  if (memchr(ssid, 0, ssidLength)) return;
  for (unsigned int i = 0; i < passwordLength; i++) {
    const uint8_t character = password[i];
    if (character < 32 || character > 126 || (passwordLength == 64 && !isxdigit(character))) return;
  }

  memcpy(wifiChange.ssid, ssid, ssidLength);
  wifiChange.ssid[ssidLength] = '\0';
  memcpy(wifiChange.password, password, passwordLength);
  wifiChange.password[passwordLength] = '\0';
  wifiChange.id = id;
  wifiChange.phase = WifiChangePhase::Queued;
}

void onMqttMessage(char *topic, byte *payload, unsigned int length) {
  if (strcmp(topic, TOPIC_WIFI_CMD) == 0) {
    receiveWifiChange(payload, length);
    return;
  }
  if (strcmp(topic, TOPIC_CMD) != 0) return;
  char msgBuf[128];
  unsigned int copyLen = (length < sizeof(msgBuf) - 1) ? length : (sizeof(msgBuf) - 1);
  if (copyLen > 0) {
    memcpy(msgBuf, payload, copyLen);
  }
  msgBuf[copyLen] = '\0';

  Serial.print("[MQTT CMD] ");
  Serial.print(topic);
  Serial.print(": ");
  Serial.println(msgBuf);

  char *commandField = strstr(msgBuf, "\"command\"");
  char *idField = strstr(msgBuf, "\"id\"");
  if (!commandField || !idField) return;
  commandField = strchr(commandField, ':');
  idField = strchr(idField, ':');
  if (!commandField || !idField) return;
  commandField++;
  while (*commandField == ' ' || *commandField == '\"') commandField++;
  if (strncmp(commandField, "OPEN", 4) != 0) return;
  uint32_t commandId = (uint32_t)strtoul(idField + 1, nullptr, 10);
  if (commandId == 0) return;

  portENTER_CRITICAL_SAFE(&dataMux);
  pendingGateCommandId = commandId;
  hasPendingGateCommand = true;
  portEXIT_CRITICAL_SAFE(&dataMux);
}

bool enqueueMqtt(const char *topic, const char *payload) {
  if (!mqttOutboxQueue) return false;
  PendingPublish pending = {};
  snprintf(pending.topic, sizeof(pending.topic), "%s", topic);
  snprintf(pending.payload, sizeof(pending.payload), "%s", payload);
  if (xQueueSend(mqttOutboxQueue, &pending, 0) != pdTRUE) {
    Serial.println("Canh bao: MQTT outbox day, su kien moi bi bo qua.");
    return false;
  }
  return true;
}

bool flushMqttOutbox() {
  if (!mqttOutboxQueue) return true;
  PendingPublish pending;
  while (xQueuePeek(mqttOutboxQueue, &pending, 0) == pdTRUE) {
    if (!mqtt.publish(pending.topic, pending.payload)) return false;
    xQueueReceive(mqttOutboxQueue, &pending, 0);
  }
  return true;
}

bool publishParkingState(uint8_t &sentSlots, uint8_t &sentBarrier) {
  // Send the latest sensor and barrier states even if the event outbox filled while offline.
  const uint8_t slots = slotState.load();
  if (slots != STATE_UNKNOWN && slots != sentSlots) {
    char payload[64];
    snprintf(payload, sizeof(payload), "{\"mask\":%u,\"slots\":[%d,%d,%d,%d]}",
             (unsigned int)slots, slots & 1, (slots >> 1) & 1, (slots >> 2) & 1, (slots >> 3) & 1);
    if (!mqtt.publish(TOPIC_SLOTS, payload, true)) return false;
    sentSlots = slots;
  }
  portENTER_CRITICAL(&dataMux);
  if (millis() - lastBarrierReportMs >= BARRIER_REPORT_TIMEOUT_MS) barrierState = STATE_UNKNOWN;
  const uint8_t barrier = barrierState;
  portEXIT_CRITICAL(&dataMux);
  if (barrier != sentBarrier) {
    const char *payload = "{\"state\":\"UNKNOWN\"}";
    if (barrier == PACKET_OPEN) payload = "{\"state\":\"OPEN\"}";
    else if (barrier == PACKET_CLOSE) payload = "{\"state\":\"CLOSE\"}";
    if (!mqtt.publish(TOPIC_BARRIER, payload, true)) return false;
    sentBarrier = barrier;
  }
  return true;
}

bool publishHeartbeat() {
  if (WiFi.status() != WL_CONNECTED) return false;
  const IPAddress ip = WiFi.localIP();
  if (ip == IPAddress(0, 0, 0, 0)) return false;
  const String ssid = WiFi.SSID();
  char ssidHex[65];
  bytesToHexString(reinterpret_cast<const uint8_t *>(ssid.c_str()), ssid.length(), ssidHex, sizeof(ssidHex));

  const char *changeStatus = "idle";
  if (wifiChange.phase == WifiChangePhase::Testing) changeStatus = "testing";
  else if (wifiChange.phase == WifiChangePhase::Saved) changeStatus = "saved";
  else if (wifiChange.phase == WifiChangePhase::Failed) changeStatus = "failed";

  char payload[256];
  snprintf(payload, sizeof(payload),
           "{\"rssi\":%d,\"ip\":\"%s\",\"uptime_sec\":%lu,\"ssid_hex\":\"%s\","
           "\"wifi_nonce\":%lu,\"wifi_change_id\":%lu,\"wifi_change_status\":\"%s\"}",
           (int)WiFi.RSSI(), ip.toString().c_str(), (unsigned long)(millis() / 1000UL), ssidHex,
           (unsigned long)wifiSessionNonce, (unsigned long)wifiChange.id, changeStatus);
  return mqtt.publish(TOPIC_HEARTBEAT, payload);
}

void restoreWifi() {
  wifiChange.phase = WifiChangePhase::Failed;
  memset(wifiChange.password, 0, sizeof(wifiChange.password));
  tlsClient.stop();
  WiFi.disconnect(false, false, 1000);
  if (esp_wifi_set_storage(WIFI_STORAGE_FLASH) != ESP_OK ||
      esp_wifi_set_config(WIFI_IF_STA, &wifiChange.previousConfig) != ESP_OK) {
    Serial.println("Khong khoi phuc duoc Wi-Fi ngay. Khoi dong lai voi cau hinh da luu.");
    ESP.restart();
    return;
  }
  memset(&wifiChange.previousConfig, 0, sizeof(wifiChange.previousConfig));
  WiFi.setAutoReconnect(true);
  WiFi.reconnect();
  Serial.println("Wi-Fi moi that bai. Dang quay lai Wi-Fi cu.");
}

void beginWifiChange() {
  if (esp_wifi_get_config(WIFI_IF_STA, &wifiChange.previousConfig) != ESP_OK ||
      esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK) {
    wifiChange.phase = WifiChangePhase::Failed;
    memset(wifiChange.password, 0, sizeof(wifiChange.password));
    memset(&wifiChange.previousConfig, 0, sizeof(wifiChange.previousConfig));
    publishHeartbeat();
    return;
  }

  wifiChange.phase = WifiChangePhase::Testing;
  wifiChange.startedAt = millis();
  wifiSessionNonce = 0;
  publishHeartbeat();
  if (mqtt.publish(TOPIC_STATUS, PAYLOAD_OFFLINE, true)) mqtt.disconnect();
  else tlsClient.stop();

  WiFi.setAutoReconnect(false);
  if (!WiFi.disconnect(false, false, 1000)) {
    restoreWifi();
    return;
  }
  WiFi.begin(wifiChange.ssid, wifiChange.password);
  memset(wifiChange.password, 0, sizeof(wifiChange.password));
  Serial.println("Dang thu Wi-Fi moi.");
}

bool saveWifiChange() {
  wifi_config_t trialConfig = {};
  const bool saved = esp_wifi_get_config(WIFI_IF_STA, &trialConfig) == ESP_OK &&
                     esp_wifi_set_storage(WIFI_STORAGE_FLASH) == ESP_OK &&
                     esp_wifi_set_config(WIFI_IF_STA, &trialConfig) == ESP_OK;
  memset(&trialConfig, 0, sizeof(trialConfig));
  if (saved) {
    memset(&wifiChange.previousConfig, 0, sizeof(wifiChange.previousConfig));
    WiFi.setAutoReconnect(true);
    wifiChange.phase = WifiChangePhase::Saved;
    Serial.println("Da ket noi MQTT va luu Wi-Fi moi.");
  }
  return saved;
}

void initMqtt() {
  tlsClient.setCACert(EMQX_CA_CERT);
  tlsClient.setHandshakeTimeout(MQTT_SOCKET_TIMEOUT_S);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  mqtt.setBufferSize(MQTT_BUFFER_SIZE);
  mqtt.setKeepAlive(MQTT_KEEP_ALIVE_S);
  mqtt.setSocketTimeout(MQTT_SOCKET_TIMEOUT_S);
}

void handleNtpTask() {
  if (WiFi.status() != WL_CONNECTED) return;

  if (!ntpStarted) {
    configTime(NTP_GMT_OFFSET_SEC, NTP_DAYLIGHT_OFFSET_SEC, NTP_SERVER_1, NTP_SERVER_2);
    ntpStarted = true;
    Serial.println("Dang dong bo gio thuc NTP (UTC+7)...");
  }

  if (!ntpSynced) {
    time_t now = time(nullptr);
    if (now >= MIN_VALID_EPOCH) {
      ntpSynced = true;
      char timeBuf[32];
      formatEpochToString(now, timeBuf, sizeof(timeBuf));
      Serial.print("Da dong bo NTP (UTC+7): ");
      Serial.println(timeBuf);
    }
  }
}

void mqttWorkerTask(void *parameter) {
  (void)parameter;
  if (MQTT_USER[0] == '\0' || MQTT_PASS[0] == '\0') {
    Serial.println("Hay dien MQTT_USER va MQTT_PASS trong parking_secrets.h.");
    vTaskDelete(nullptr);
    return;
  }

  bool hadWifi = false;
  bool waitingToRetry = false;
  uint32_t lastRetryMs = 0;
  uint32_t lastHeartbeatMs = 0;
  uint8_t sentSlots = STATE_UNKNOWN;
  uint8_t sentBarrier = STATE_NOT_PUBLISHED;

  for (;;) {
    if (wifiChange.phase == WifiChangePhase::Queued) {
      beginWifiChange();
      waitingToRetry = false;
    }
    const bool testingWifi = wifiChange.phase == WifiChangePhase::Testing;
    if (testingWifi && millis() - wifiChange.startedAt >= WIFI_TRIAL_TIMEOUT_MS) {
      restoreWifi();
      waitingToRetry = false;
      continue;
    }
    if (WiFi.status() != WL_CONNECTED || WiFi.localIP() == IPAddress(0, 0, 0, 0)) {
      if (hadWifi) {
        // Close without MQTT DISCONNECT so the broker can publish the offline will.
        tlsClient.stop();
        hadWifi = false;
        waitingToRetry = false;
      }
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    hadWifi = true;

    if (!mqtt.connected()) {
      if (waitingToRetry && millis() - lastRetryMs < MQTT_RETRY_INTERVAL_MS) {
        vTaskDelay(pdMS_TO_TICKS(100));
        continue;
      }
      Serial.println("Dang ket noi EMQX TLS...");
      const bool connected = mqtt.connect(
          MQTT_CLIENT_ID, MQTT_USER, MQTT_PASS, TOPIC_STATUS,
          MQTT_LWT_QOS, MQTT_LWT_RETAIN, PAYLOAD_OFFLINE);
      if (!connected || !mqtt.subscribe(TOPIC_CMD, 1) || !mqtt.subscribe(TOPIC_WIFI_CMD, 1)) {
        Serial.printf("MQTT chua san sang (mqtt.state=%d). Se ket noi lai.\n", mqtt.state());
        tlsClient.stop();
        lastRetryMs = millis();
        waitingToRetry = true;
        continue;
      }
      if (testingWifi && (millis() - wifiChange.startedAt >= WIFI_TRIAL_TIMEOUT_MS ||
                          WiFi.SSID() != wifiChange.ssid || !saveWifiChange())) {
        restoreWifi();
        waitingToRetry = false;
        continue;
      }
      wifiSessionNonce = esp_random();
      if (wifiSessionNonce == 0) wifiSessionNonce = 1;
      sentSlots = STATE_UNKNOWN;
      sentBarrier = STATE_NOT_PUBLISHED;
      if (!publishParkingState(sentSlots, sentBarrier) ||
          !mqtt.publish(TOPIC_STATUS, PAYLOAD_ONLINE, true) || !publishHeartbeat()) {
        tlsClient.stop();
        lastRetryMs = millis();
        waitingToRetry = true;
        continue;
      }
      Serial.println("Da ket noi EMQX TLS!");
      waitingToRetry = false;
      lastHeartbeatMs = millis();
    }

    if (!mqtt.loop() || !publishParkingState(sentSlots, sentBarrier) || !flushMqttOutbox()) {
      tlsClient.stop();
    } else if (millis() - lastHeartbeatMs >= MQTT_HEARTBEAT_INTERVAL_MS) {
      lastHeartbeatMs = millis();
      if (!publishHeartbeat()) tlsClient.stop();
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ============================================================
// 11. KHỞI TẠO & VÒNG LẶP CHÍNH
// ============================================================
void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(200);
  mqttOutboxQueue = xQueueCreate(MQTT_OUTBOX_SIZE, sizeof(PendingPublish));
  if (!mqttOutboxQueue) Serial.println("LOI: Khong tao duoc MQTT outbox.");

  pinMode(WIFI_RESET_PIN, INPUT_PULLUP);

  if (!initI2cSlave()) {
    Serial.println("LOI: Khong khoi tao duoc I2C Slave tren ESP32!");
    return;
  }

  Serial.println("ESP32 da san sang nhan UID, thoi gian vao/ra va trang thai.");
  initWifiManager();
  initMqtt();
  if (xTaskCreate(mqttWorkerTask, "mqtt-worker", 8192, nullptr, 1, nullptr) != pdPASS) {
    Serial.println("LOI: Khong khoi tao duoc MQTT worker task.");
  }
}

void loop() {
  handleWifiTask();
  handleNtpTask();
  reportQueueErrors();
  processI2cQueue();

  delay(LOOP_DELAY_MS);
}
