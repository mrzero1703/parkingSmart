# Hệ thống bãi đỗ xe thông minh

Arduino Uno đọc thẻ RC522, điều khiển thanh chắn và nhận trạng thái từ bốn cảm biến hồng ngoại. ESP32 nhận dữ liệu từ Uno qua I²C và gửi lên EMQX qua Wi-Fi. Trang web kết nối trực tiếp tới cùng broker qua MQTT over WebSocket.

## Mở trang web

Kết nối Wi-Fi có Internet rồi mở [parkingWeb.html](parkingWeb.html). Trang tự kết nối MQTT khi mở và tự thử lại sau 5 giây nếu mất kết nối. Trình duyệt từng lưu tài khoản ở phiên bản trước có thể tiếp tục dùng thông tin đó khi trang chưa có cấu hình riêng.

### Cấu hình trang một lần

1. Để trình duyệt mới kết nối ngay, người quản trị sao chép [parkingWeb.config.example.js](parkingWeb.config.example.js) thành `parkingWeb.config.js`, rồi điền tài khoản MQTT dành cho web. Địa chỉ EMQX của sketch đã được điền sẵn trong mẫu. Với EMQX Serverless, trình duyệt dùng `wss://<địa-chỉ-broker>:8084/mqtt` và ESP32 dùng TLS cổng `8883` trên cùng tên miền. [Hướng dẫn kết nối EMQX Serverless](https://docs.emqx.com/en/cloud/latest/deployments/port_guide_serverless.html).
2. Giữ tệp cấu hình cạnh HTML, CSS, JavaScript và thư mục [vendor](vendor/). Chỉ cấp cho tài khoản web các quyền trong bảng bên dưới. Trình duyệt tải tệp cấu hình cùng trang, vì vậy hãy giới hạn quyền truy cập trang nội bộ nếu tài khoản web có quyền điều khiển thanh chắn hoặc đổi Wi-Fi.

**Online** xuất hiện khi trình duyệt đã kết nối broker và nhận heartbeat trực tiếp từ ESP32. ESP32 gửi heartbeat ngay khi nối MQTT và sau đó mỗi 10 giây. Web chuyển **Offline** khi mất MQTT, nhận thông báo offline của ESP32 hoặc quá 30 giây không nhận heartbeat. Lần đầu mở trang, trạng thái có thể cần chờ tới heartbeat kế tiếp.

## Nạp và kết nối ESP32

1. Trong Arduino IDE, cài gói bo `esp32` của Espressif Systems và các thư viện `WiFiManager`, `PubSubClient`. Mở [parkingESP.ino](parkingESP/parkingESP.ino) và chọn đúng bo, chẳng hạn **ESP32 Dev Module** cho ESP32-WROOM-32.
2. Nếu chưa có `parkingESP/parking_secrets.h`, sao chép [tệp mẫu](parkingESP/parking_secrets.example.h) thành tên đó rồi điền `MQTT_USER` và `MQTT_PASS` của ESP32. Nếu đổi broker, cập nhật `MQTT_HOST` trong sketch, dùng chứng chỉ CA tải từ trang deployment EMQX để cập nhật [emqx_ca.h](parkingESP/emqx_ca.h), rồi đổi URL trên trang web.
3. Nạp sketch ESP32. Nếu chưa lưu Wi-Fi, kết nối mạng **BaiDoXe-Config**, mở `http://192.168.4.1`, chọn Wi-Fi 2,4 GHz có Internet và lưu. Khi ESP32 đang ngoại tuyến và cần đổi Wi-Fi, giữ nút **BOOT** 3 giây để mở lại mạng cấu hình.
4. Mở Serial Monitor ở **115200 baud**. Khi có Wi-Fi, ESP32 ghi địa chỉ IP, trạng thái đồng bộ giờ và kết quả kết nối EMQX. ESP32 tự kết nối lại Wi-Fi và thử lại MQTT sau 5 giây nếu lần kết nối thất bại.

## Quyền MQTT

Tạo một tài khoản cho ESP32 và một tài khoản cho web trong **Access Control** của deployment EMQX. Cấp các quyền sau theo chức năng.

| Tài khoản | Quyền | Topic |
| --- | --- | --- |
| ESP32 | Publish | `parking/device/status`, `parking/device/heartbeat`, `parking/slots`, `parking/barrier`, `parking/uid`, `parking/event`, `parking/cmd/barrier/ack` |
| ESP32 | Subscribe | `parking/cmd/barrier`, `parking/cmd/wifi` |
| Web | Subscribe | `parking/device/status`, `parking/device/heartbeat`, `parking/slots`, `parking/barrier`, `parking/event`, `parking/cmd/barrier/ack` |
| Web điều khiển thanh chắn | Publish | `parking/cmd/barrier` |
| Web được phép đổi Wi-Fi | Publish | `parking/cmd/wifi` |

Nút **Mở thanh chắn** đợi xác nhận từ Uno. Quyền gửi lệnh do broker thực thi. Mục **Thanh chắn** hiển thị **Đang mở** hoặc **Đã đóng** theo trạng thái servo do Uno gửi. Uno gửi trạng thái khi khởi động, khi thay đổi và mỗi giây để ESP32 có thể đồng bộ lại sau khi kết nối. Nếu quá 5 giây chưa có báo cáo từ Uno, trang hiện **Chưa có dữ liệu**. Nạp lại cả hai sketch để dùng tính năng này. Phí mặc định là 5.000 ₫ mỗi giờ bắt đầu.

## Lưu và tra cứu vé xe bằng SQLite

Tiến trình Python nhận `parking/event` từ EMQX và lưu mã thẻ, thời gian vào, thời gian ra, thời lượng và phí trong `database/parking.sqlite3`. Có thể đóng trang web trong khi tiến trình này đang chạy. Trên trang, chọn **Ngày gửi xe**, nhập phần đầu mã thẻ nếu cần, rồi bấm **Tra cứu**. Kết quả gồm các vé có thời gian gửi giao với ngày đã chọn và được phân trang theo giờ Việt Nam.

### Chuẩn bị và chạy tiến trình lưu dữ liệu

1. Tạo tài khoản MQTT riêng cho tiến trình lưu dữ liệu. Điền tài khoản trong `database/config.json`. Nếu chưa có tệp này, sao chép [config.example.json](database/config.example.json). Cấp quyền topic cho tiến trình và tài khoản web như sau. [Phân quyền topic trong EMQX Cloud](https://docs.emqx.com/en/cloud/latest/deployments/default_authz.html).

   | Tài khoản | Quyền | Topic |
   | --- | --- | --- |
   | Tiến trình SQLite | Subscribe | `parking/event`, `parking/history/query` |
   | Tiến trình SQLite | Publish | `parking/history/result` |
   | Web có quyền đọc vé | Publish | `parking/history/query` |
   | Web có quyền đọc vé | Subscribe | `parking/history/result` |

2. Dùng Python 3.10 trở lên. Tại thư mục Parking, cài thư viện một lần rồi chạy tiến trình.

   ```powershell
   python -m venv database/.venv
   .\database\.venv\Scripts\python.exe -m pip install -r database/requirements.txt
   .\database\.venv\Scripts\python.exe database/mqtt_store.py
   ```

3. Đặt `historyDatabase: true` trong `parkingWeb.config.js` và tải lại trang. Khi kết quả đến từ database, bảng hiển thị **Dữ liệu SQLite**. Khi tiến trình SQLite chưa sẵn sàng, trang vẫn cho tra cứu các vé có trong bộ nhớ của trình duyệt.

Để truy vấn trực tiếp tệp SQLite theo ngày và mã thẻ, chạy lệnh sau. Bỏ `--uid` để xem tất cả mã thẻ trong ngày, hoặc thêm `--offset 25` để lấy trang tiếp theo.

```powershell
python -X utf8 database/mqtt_store.py --date 2026-12-18 --uid A1B2
```

Để ghi đầy đủ các sự kiện MQTT đến broker, giữ tiến trình SQLite chạy trong thời gian vận hành bãi xe. Lịch sử cũ lưu riêng trong từng trình duyệt vẫn có thể tra cứu ở chế độ dữ liệu trình duyệt khi `historyDatabase` để `false`.

## Đổi Wi-Fi từ trang web

1. Khi ESP32 đang **Online**, mở **Settings**, nhập tên Wi-Fi 2,4 GHz và mật khẩu, rồi bấm **Đổi Wi-Fi**. Mạng mở dùng mật khẩu trống.
2. ESP32 có thể tạm chuyển **Offline** trong khi thử mạng mới. Khi ESP32 kết nối được EMQX trên mạng mới, nó lưu cấu hình và trang hiện kết quả cùng tên mạng, IP mới. Nếu lần thử thất bại, ESP32 quay về cấu hình cũ.

Trang gửi mật khẩu Wi-Fi qua MQTT dùng TLS và gửi lệnh với `retain=false`. Giới hạn quyền publish `parking/cmd/wifi` cho tài khoản quản trị và chỉ cho ESP32 subscribe topic đó. Khi cấp quyền đọc dữ liệu, dùng các topic cụ thể trong bảng để tránh cấp quyền đọc lệnh Wi-Fi qua `parking/#`. [Phân quyền topic trong EMQX Cloud](https://docs.emqx.com/en/cloud/latest/deployments/default_authz.html).

## Arduino Uno và đấu dây

Cài thư viện `MFRC522` và `Servo`. Nạp [parkingUNO.ino](parkingUNO/parkingUNO.ino) nếu Uno chưa chạy sketch tương thích. Hai bo dùng địa chỉ I²C `0x08`.

| Thiết bị | Tín hiệu | Chân trong sketch |
| --- | --- | --- |
| RC522 | `SS`, `SCK`, `MOSI`, `MISO`, `RST` | Uno `D10`, `D13`, `D11`, `D12`, `D9` tương ứng |
| Cảm biến hồng ngoại | `OUT` của ô 1 đến ô 4 | Uno `D2`, `D4`, `D5`, `D6` tương ứng |
| Servo | `Signal` | Uno `D3` |
| I²C | `SDA`, `SCL` | Uno `A4`, `A5` ↔ ESP32 `GPIO21`, `GPIO22` |

Nối GND chung và dùng bộ chuyển mức phù hợp giữa Uno 5 V và ESP32 3,3 V trên bus I²C. Cấp nguồn 3,3 V cho RC522 và dùng bộ chuyển mức phù hợp với SPI. Cấp nguồn 5 V riêng cho servo. [Sơ đồ chân Uno R3](https://docs.arduino.cc/static/c57a658e0f7afad334f6f73e82dfd83d/A000066-full-pinout.pdf), [datasheet MFRC522](https://www.nxp.com/docs/en/data-sheet/MFRC522.pdf), [hướng dẫn servo Arduino](https://docs.arduino.cc/learn/electronics/servo-motors/).

## Kiểm tra khi mất mạng

1. Khi trang báo **Online**, tắt Wi-Fi của router mà ESP32 đang dùng. Giữ trình duyệt trên một đường truyền khác nếu cần quan sát thông báo offline từ broker. Trang sẽ chuyển **Offline**.
2. Bật lại router. ESP32 dùng lại Wi-Fi đã lưu, nối MQTT, rồi gửi heartbeat và trạng thái cảm biến. Trang sẽ trở lại **Online** khi nhận heartbeat.
3. Ngắt mạng trên máy mở web rồi kết nối lại. Giữ nguyên tab để quan sát trình duyệt tự đăng ký lại các topic MQTT. Khi nhận heartbeat mới, trạng thái về **Online**.
