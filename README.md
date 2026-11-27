# ESP32-Fingerprint-RFID-Door-Lock

## Giới thiệu
Hệ thống khóa cửa đa chức năng sử dụng ESP32 làm bộ điều khiển trung tâm, tích hợp các phương thức xác thực bằng vân tay, thẻ RFID và mã PIN. Hệ thống hỗ trợ quản lý người dùng, hiển thị giao diện trên OLED và mô phỏng cơ chế đóng/mở cửa bằng servo.

## Tính năng
- Xác thực bằng vân tay thông qua cảm biến AS608.
- Xác thực bằng thẻ RFID thông qua RC522.
- Nhập mã PIN bằng keypad.
- Hiển thị trạng thái và giao diện quản lý trên OLED SSD1306.
- Điều khiển servo SG90 mô phỏng chốt khóa cửa.
- Quản lý tối đa 20 người dùng, mỗi người dùng có ID vân tay và UID thẻ RFID.
- Thêm, xóa người dùng và thay đổi MASTER PIN, ADMIN PIN.
- Lưu trữ dữ liệu lâu dài bằng ESP32 Preferences.
- Sử dụng Watchdog Timer nhằm giám sát hoạt động hệ thống.

## Phần cứng
| Linh kiện | Chức năng |
|---|---|
| ESP32 | Bộ điều khiển trung tâm |
| AS608 | Cảm biến vân tay |
| RC522 | Đầu đọc thẻ RFID |
| Keypad PCF8574 | Nhập PIN và điều hướng menu |
| OLED SSD1306 | Hiển thị giao diện |
| SG90 | Mô phỏng chốt cửa |

## Công nghệ sử dụng
- Arduino Framework
- UART, SPI, I2C
- ESP32 Preferences
- Task Watchdog Timer

## Thành viên nhóm
- Huỳnh Trần Tiến Thịnh
- Đỗ Thanh Sơn
- Hoàng Gia Phát

## Mục đích
Dự án được thực hiện nhằm tìm hiểu lập trình Embedded Software trên ESP32, giao tiếp với các ngoại vi và xây dựng hệ thống kiểm soát truy cập đa phương thức.

