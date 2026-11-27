Thiết kế bộ khoá cửa nhiều chức năng sử dụng các module: AS608 (cảm biến vân tay), keypad, RC522 (rfid), OLED SSD1306 (hiển thị UI), servo (mô phỏng chốt cửa) với bộ điều khiển trung tâm là ESP32

MÔ TẢ CHI TIẾT:
   - 20 user (slot 1..20).
   - Mỗi user có:
       + UID thẻ RFID
       + ID vân tay
   - Lưu vĩnh viễn (MASTER_PIN, ADMIN_PIN, users[]) bằng Preferences của ESP32.

   MENU ADMIN qua keypad:
     - Nhấn A (ở trạng thái thường) -> nhập ADMIN PIN -> vào chế độ Admin
     - Trong Admin:
         A = Add user (chọn slot 01-20) -> A=Card, B=Finger
         B = Delete user (chọn slot 01-20) -> xóa all / card / FP
         C = Đổi MASTER PIN (nhập 2 lần để xác nhận)
         D = Đổi ADMIN PIN (nhập 2 lần để xác nhận)

   PHẦN CỨNG:
     - ESP32
     - OLED SSD1306 I2C (addr 0x3C)
     - Keypad I2C (PCF8574, addr 0x20)
     - RC522 RFID: SS=5, RST=4, SPI: SCK=18, MISO=19, MOSI=23
     - Cảm biến vân tay AS608: UART2 (RX=16, TX=17)
     - Servo SG90 điều khiển chốt cửa: SERVO_PIN = 13

   Watchdog Timer:
     - Dùng Task Watchdog của ESP32, timeout = 10 giây.
     - Mỗi vòng loop + các đoạn chờ lâu đều gọi esp_task_wdt_reset().

   Idle animation:
     - Khi hệ thống rảnh (không admin, không gõ PIN) sẽ vẽ thanh trắng chạy qua lại ở dòng dưới cùng.
