# Mô hình bãi đỗ xe thông minh

Arduino Uno R3 đọc thẻ RC522, điều khiển servo và đo số ô đỗ có xe. LCD 1602 I²C hiện số xe trên tổng số ô. ESP32 nhận trạng thái và UID thẻ từ Uno qua I²C. Trang web hiện tổng số ô đỗ, số ô trống, số xe trong bãi và vé gửi xe.

Mặc định có **hai ô đỗ, mỗi ô một cảm biến hồng ngoại**. Số xe thay đổi khi đặt xe vào hoặc lấy xe khỏi ô. Khi tất cả các ô đều có xe, LCD hiện `Day` và trang web hiện `Bãi đã đầy`. Thẻ hợp lệ vẫn mở được thanh chắn để xe có thể ra khi bãi đầy.

## Đấu dây

### Uno và các thiết bị

| Thiết bị | Chân thiết bị | Nối tới |
| --- | --- | --- |
| RFID RC522 | `SDA` hoặc `SS` | Uno `D10` qua chuyển mức 5 V → 3,3 V |
| RFID RC522 | `SCK` | Uno `D13` qua chuyển mức 5 V → 3,3 V |
| RFID RC522 | `MOSI` | Uno `D11` qua chuyển mức 5 V → 3,3 V |
| RFID RC522 | `MISO` | Uno `D12` qua chuyển mức 3,3 V → 5 V |
| RFID RC522 | `RST` | Uno `D8` qua chuyển mức 5 V → 3,3 V |
| RFID RC522 | `3.3V`, `GND` | Nguồn 3,3 V, GND chung |
| LCD 1602 I2C | `SDA`, `SCL` | Uno `A4`, `A5` |
| LCD 1602 I2C | `VCC`, `GND` | Uno `5V`, GND chung |
| IR ô 1, IR ô 2 | `OUT` hoặc `DO` | Uno `D2`, `D3` tương ứng |
| IR dưới thanh chắn, nếu lắp | `OUT` hoặc `DO` | Uno `D4` |
| Các module IR loại 5 V | `VCC`, `GND` | Uno `5V`, GND chung |
| Servo SG90 | `Signal`, `V+`, `GND` | Uno `D9`, nguồn 5 V riêng, GND chung |

Dùng bộ chuyển mức logic phù hợp với SPI cho RC522, với phía Uno ở 5 V và phía RC522 ở 3,3 V. Để chân `IRQ` của RC522 trống. Với servo SG90, dùng nguồn 5 V có dòng cấp tối thiểu 1 A và nối GND nguồn này với GND Uno. [Sơ đồ chân Uno R3](https://docs.arduino.cc/static/c57a658e0f7afad334f6f73e82dfd83d/A000066-full-pinout.pdf), [datasheet MFRC522](https://www.nxp.com/docs/en/data-sheet/MFRC522.pdf), [hướng dẫn cấp nguồn cho servo](https://docs.arduino.cc/learn/electronics/servo-motors/).

### Uno và ESP32 qua I²C

Uno điều khiển bus I²C ở 100 kHz. LCD nối vào phía Uno và ESP32 dùng địa chỉ `0x12`. Tháo đường nối UART cũ `D1/TX` → `GPIO27` nếu đã lắp. [Sơ đồ chân Uno R3](https://docs.arduino.cc/static/c57a658e0f7afad334f6f73e82dfd83d/A000066-full-pinout.pdf), [I²C trên ESP32](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/i2c.html).

| Uno và LCD, phía 5 V | Bộ chuyển mức I²C hai chiều | ESP32, phía 3,3 V |
| --- | --- | --- |
| Uno `A4`, LCD `SDA` | Kênh `SDA` | `GPIO21` |
| Uno `A5`, LCD `SCL` | Kênh `SCL` | `GPIO22` |
| Uno `5V` | `HV` hoặc nguồn tham chiếu 5 V | Nối `LV` vào `3V3` của ESP32 |
| Uno `GND`, LCD `GND` | `GND` chung | `GND` |

Cấp nguồn mỗi bo bằng USB. Dùng module chuyển mức có hai kênh I²C và điện trở kéo lên phù hợp ở cả phía 5 V và 3,3 V. [Bộ chuyển mức I²C hai chiều](https://www.ti.com/product/PCA9306), [giới hạn GPIO của ESP32](https://docs.espressif.com/projects/esp-faq/en/latest/hardware-related/hardware-design.html).

## Nạp chương trình

1. Trong **Library Manager** của Arduino IDE, cài `MFRC522`, `Servo` và `LiquidCrystal I2C` phiên bản `1.1.2` của Frank de Brabander. Mở [sketch Uno](parkingUNO/parkingUNO.ino), chọn **Arduino Uno** và cổng USB của Uno, rồi nhấn **Upload**. [MFRC522](https://github.com/miguelbalboa/rfid), [LiquidCrystal I2C](https://github.com/johnrickman/LiquidCrystal_I2C).
2. Trong **File → Preferences → Additional Boards Manager URLs**, thêm `https://espressif.github.io/arduino-esp32/package_esp32_index.json`. Mở **Boards Manager** và cài gói `esp32` của Espressif Systems. [Cài ESP32](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html).
3. Mở [sketch ESP32](parkingESP/parkingESP.ino). Với ESP32 DevKit dùng ESP32-WROOM-32, chọn **ESP32 Dev Module**, cổng USB của ESP32 và **Tools → Partition Scheme → Default 4MB with spiffs**. Nhấn **Upload** để nạp sketch.
4. Cài **LittleFS Uploader** cho Arduino IDE 2.2.1 trở lên bằng cách chép file `.vsix` vào `%USERPROFILE%\.arduinoIDE\plugins` và khởi động lại IDE. Mở sketch ESP32, chọn cổng của ESP32, đóng **Serial Monitor**, rồi nhấn **Ctrl+Shift+P**. Tìm `Upload LittleFS` và chạy lệnh tải lên để nạp thư mục `parkingESP/data` chứa [file giao diện](parkingESP/data/parkingWeb.html). [Tải và cài LittleFS Uploader](https://github.com/earlephilhower/arduino-littlefs-upload#installation).
5. Trên điện thoại hoặc máy tính, kết nối Wi-Fi `BaiDoXe` với mật khẩu `Parking123`, sau đó mở `http://192.168.4.1`. Giữ kết nối nếu điện thoại báo mạng Wi-Fi này không có Internet. [Wi-Fi AP ESP32](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/wifi.html#ap-mode).

Khi sửa giao diện, chạy lại lệnh nạp LittleFS ở bước 4. [HTML](parkingESP/data/parkingWeb.html), [CSS](parkingESP/data/parkingWeb.css), [JavaScript](parkingESP/data/parkingWeb.js).

## Cài đặt Wi-Fi cho ESP32

1. Mở **Settings** tại địa chỉ IP của ESP32 trên mạng Wi-Fi hiện tại, hoặc kết nối Wi-Fi `BaiDoXe` và mở `http://192.168.4.1`.
2. Nhập tên và mật khẩu của mạng Wi-Fi 2,4 GHz, rồi bấm **Lưu và kết nối**. Với mạng mở, để trống mật khẩu. ESP32 lưu cấu hình sau khi kết nối thành công và tự dùng lại cấu hình khi khởi động.
3. Xem **Địa chỉ IP trên mạng Wi-Fi** trong Settings. Để mở dashboard qua địa chỉ này, kết nối điện thoại hoặc máy tính vào cùng mạng Wi-Fi rồi truy cập `http://<địa-chỉ-IP>`.

Nếu mất kết nối khi đổi mạng, kết nối Wi-Fi `BaiDoXe` và mở lại `http://192.168.4.1/#settings` để xem kết quả và địa chỉ IP mới. Nút **Mở thanh chắn** dùng qua `BaiDoXe`. Nếu thử mạng mới thất bại, ESP32 thử kết nối lại mạng đã lưu trước đó. [Chế độ AP và STA của ESP32](https://docs.espressif.com/projects/esp-idf/en/v5.4.2/esp32/api-guides/wifi.html), [Bộ nhớ cấu hình ESP32](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/preferences.html).

## Mở thanh chắn từ web

Kết nối Wi-Fi `BaiDoXe` và mở `http://192.168.4.1`. Khi Uno đã kết nối, bấm **Mở thanh chắn** trong khung **Quản lý hệ thống** và đợi thông báo xác nhận. Uno nhận lệnh qua I²C, mở servo trong 5 giây và vẫn kiểm tra cảm biến dưới thanh chắn nếu đã bật.

Nút này chỉ điều khiển thanh chắn. Quẹt thẻ RFID để ghi giờ vào, giờ ra và tính phí cho vé xe. Cần nạp lại cả hai sketch và thư mục `data` khi cập nhật chức năng này.

## Vé gửi xe và cách tính tiền

1. Mở `http://192.168.4.1` sau mỗi lần ESP32 khởi động để lấy giờ từ điện thoại hoặc máy tính. Các lượt quẹt chờ đồng bộ được giữ tạm trong RAM.
2. Quẹt thẻ hợp lệ khi vào. Bảng hiện **STT**, **Mã thẻ**, **Thời gian vào**, **Thời gian ra** và **Tiền gửi xe**. Mã thẻ là UID do RC522 đọc.
3. Khi xe ra, quẹt lại đúng thẻ đã dùng lúc vào. ESP32 bỏ qua lần quẹt lặp cùng thẻ trong vòng dưới 3 giây. Cảm biến ở ô đỗ tiếp tục cập nhật số xe và số chỗ trống.

Mức mặc định là **5.000 ₫ mỗi giờ bắt đầu**, tối thiểu một giờ. Gửi đúng 60 phút tính 5.000 ₫. Gửi quá 60 phút đến 120 phút tính 10.000 ₫. Đổi `PARKING_HOURLY_FEE` trong [sketch ESP32](parkingESP/parkingESP.ino) để dùng mức giá khác.

Trang hiện các vé còn mở và các vé đã ra trong ngày theo giờ Việt Nam. ESP32 giữ vé đang gửi qua đêm trong LittleFS để lần quẹt tiếp theo tính đủ thời gian gửi. Nạp lại thư mục `data` sẽ ghi đè phân vùng LittleFS chứa giao diện và vé xe.

## Cấu hình và chạy thử

- **RFID.** Bản demo mở thanh chắn 5 giây khi quẹt một thẻ tương thích với RC522. Để giới hạn thẻ, mở **Serial Monitor** của Uno ở **9600 baud**, quẹt thẻ và chép dòng `UID:`. Ví dụ `UID: A3 07 24 9C` tương ứng mục `{4, {0xA3, 0x07, 0x24, 0x9C}}` trong `ALLOWED_CARDS`. Thay UID mẫu, đặt `ALLOW_ANY_CARD_FOR_DEMO = false` rồi nạp lại Uno. Số đầu mục là số byte của UID.
- **Ô đỗ.** Đặt xe lần lượt vào hai ô rồi lấy ra. LCD hiển thị số xe trên tổng số ô. Trên trang web, ô **Số xe trong bãi** hiển thị lần lượt `0`, `1`, `2` khi thêm xe. Đặt một xe trong ô và khởi động lại Uno để kiểm tra số đếm. Với mô hình một ô, sửa `BAY_PINS` thành `{2}`. Nếu module IR xuất `HIGH` khi thấy xe, sửa `BAY_ACTIVE_LEVEL` thành `HIGH`.
- **Thanh chắn.** Chỉnh `CLOSED_ANGLE` và `OPEN_ANGLE` theo vị trí lắp servo. Nếu có thêm IR dưới thanh chắn, nối vào `D4` và đặt `USE_GATE_IR = true`. Khi cổng đang mở, Uno đợi cảm biến báo đường trống liên tục khoảng 0,9 giây và hết thời gian mở tối thiểu mới đóng. Chỉnh `GATE_IR_ACTIVE_LEVEL` theo module.
- **LCD.** Nếu đèn nền sáng nhưng chưa đọc được chữ, chỉnh biến trở tương phản trên module I2C và kiểm tra địa chỉ của module. Code dùng `0x27` mặc định. Sửa `LCD_ADDRESS` nếu module dùng địa chỉ khác, chẳng hạn `0x3F`.
- **I²C.** Nếu trang web báo đang chờ Uno, kiểm tra GND chung và hai đường `SDA`, `SCL` qua bộ chuyển mức. Uno vẫn in UID qua cổng USB ở **9600 baud** để bạn đăng ký thẻ bằng Serial Monitor.
