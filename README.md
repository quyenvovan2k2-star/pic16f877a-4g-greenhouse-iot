# Hệ thống giám sát và điều khiển nhiệt độ nhà kính qua mạng 4G LTE

Kho lưu trữ mã nguồn phục vụ đồ án thiết kế hệ thống giám sát và điều khiển nhiệt độ nhà kính sử dụng vi điều khiển **PIC16F877A**, module **4G LTE A7680C**, cơ sở dữ liệu **Firebase Realtime Database** và giao diện Web **dashboard.html**.

## Cấu trúc thư mục
- `config.h`: Khai báo tần số thạch anh (16 MHz), tốc độ UART (9600 bps), chu kỳ đồng bộ 4G (10 giây) và ngưỡng bật/tắt tự động (32,0°C / 30,0°C).
- `main.c`: Chương trình nhúng đọc cảm biến DS18B20, hiển thị LCD 16x2, xử lý logic điều khiển có vùng trễ nhiệt, tự hoàn nguyên AUTO sau 60 giây mất mạng và giao tiếp HTTPS/TLS qua tập lệnh AT.
- `database.rules.json`: Quy tắc phân quyền truy cập theo mã định danh thiết bị và kiểm soát định dạng lệnh điều khiển trên Firebase.
- `dashboard.html`: Giao diện Web độc lập giám sát nhiệt độ theo thời gian thực và gửi lệnh điều khiển từ xa.

## Lưu ý bảo mật
Các thông số kết nối thực tế (`SERVER_URL`, `DEVICE_TOKEN`) đã được ẩn khỏi mã nguồn công khai nhằm đảm bảo an toàn vận hành cho mô hình phần cứng.
