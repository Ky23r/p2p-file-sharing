# Phân công công việc

[English](TASK_ASSIGNMENTS.md)

## Cao Trường Xuân (20236016)

Phụ trách thiết lập dự án, Makefile, server và phần xử lý TCP dùng chung.

| Công việc | Trạng thái | Phần đã triển khai |
| --- | --- | --- |
| Đọc dữ liệu TCP theo dòng | Hoàn tất | Dùng bộ đệm để ghép dữ liệu thành từng dòng CRLF và giữ phần chưa đọc cho lần sau. |
| Xử lý socket trên server | Hoàn tất | Phục vụ nhiều control connection cùng lúc và xử lý lệnh theo thứ tự nhận trên mỗi kết nối. |
| Đăng ký và quản lý tài khoản | Hoàn tất | Tạo tài khoản và lưu hash mật khẩu có salt bằng PBKDF2-HMAC-SHA256. |
| Đăng nhập và quản lý phiên | Hoàn tất | Kích hoạt ID, địa chỉ và cổng đã khai báo khi đăng nhập. Giải phóng ID và gỡ các mục chia sẻ khi đăng xuất hoặc ngắt kết nối. |
| Lưu thông tin hoạt động của client | Hoàn tất | Giữ địa chỉ, cổng và danh sách file chia sẻ trong bộ nhớ. Lưu sự kiện kết nối và xử lý yêu cầu ra đĩa. |
| Tìm file theo tên | Hoàn tất | Tìm đúng tên file và trả về ID, địa chỉ IPv4 và cổng của các peer đang chia sẻ, bỏ qua client gửi lệnh. |
| Ghi log dịch vụ | Hoàn tất | Ghi thời điểm khởi động, dừng dịch vụ, sự kiện kết nối và kết quả xử lý yêu cầu theo UTC. |

## Nguyễn Đức Thắng (20235998)

Phụ trách client dòng lệnh, dữ liệu lưu trên máy client và truyền file trực
tiếp giữa các peer.

| Công việc | Trạng thái | Phần đã triển khai |
| --- | --- | --- |
| Xử lý socket trên client | Hoàn tất | Mở control connection tới server, kết nối tới peer để tải file và lắng nghe yêu cầu tải từ peer khác. |
| Gửi ID và cổng lắng nghe | Hoàn tất | Lưu ID ngẫu nhiên 32 bit không dấu trong `config.txt`. Gửi ID và cổng nhận yêu cầu tải bằng `HELLO` khi khởi động. |
| Đăng ký chia sẻ file | Hoàn tất | Lưu tên và đường dẫn trong `index.txt`. Gửi `SHARE <id> <filename>` để đăng ký với server và đăng ký lại các file vẫn đọc được sau khi đăng nhập. |
| Hủy chia sẻ file | Hoàn tất | Xóa mục khỏi danh sách chia sẻ trên máy client và gửi `UNSHARE` khi đã đăng nhập. |
| Truyền file trực tiếp | Hoàn tất | Gửi và tải file qua peer connection, giữ nguyên file đích nếu đã có và dọn file tạm khi tải thất bại. |

## Công việc chung

Hai thành viên đã hoàn tất giao thức và tích hợp client với server.

Xem thêm [giao thức P2P](PROTOCOL.vi.md) và [hướng dẫn xử lý lỗi](ERROR_HANDLING.vi.md).
