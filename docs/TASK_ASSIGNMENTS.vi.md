# Phân công công việc

[English](TASK_ASSIGNMENTS.md)

## Cao Trường Xuân (20236016)

Phụ trách thiết lập dự án, Makefile, server và phần xử lý TCP dùng chung.

| Công việc | Điểm | Trạng thái | Phần đã triển khai |
| --- | ---: | --- | --- |
| Đọc dữ liệu TCP theo dòng | 1 | Hoàn tất | Dùng bộ đệm để ghép dữ liệu thành từng dòng CRLF và giữ phần chưa đọc cho lần sau. |
| Xử lý socket trên server | 2 | Hoàn tất | Phục vụ nhiều control connection cùng lúc và xử lý lệnh theo thứ tự nhận trên mỗi kết nối. |
| Đăng ký và quản lý tài khoản | 2 | Hoàn tất | Tạo tài khoản và lưu hash mật khẩu có salt bằng PBKDF2-HMAC-SHA256. |
| Đăng nhập và quản lý phiên | 2 | Hoàn tất | Kích hoạt ID, địa chỉ và cổng đã khai báo khi đăng nhập. Giải phóng ID và gỡ các mục chia sẻ khi đăng xuất hoặc ngắt kết nối. |
| Lưu thông tin hoạt động của client | 1 | Hoàn tất | Lưu địa chỉ, cổng, các mục đang chờ hoặc đã sẵn sàng và lỗi tải gần nhất. Chỉ chủ file có quyền rút phiên bản. |
| Tìm file theo tên | 1 | Hoàn tất | Tìm đúng tên trong các mục đã sẵn sàng, bỏ qua bên tìm. Trả ID, IPv4, cổng, lần đăng ký, kích thước và SHA-256. |
| Ghi log dịch vụ | 1 | Hoàn tất | Ghi thời điểm khởi động, dừng dịch vụ, kết nối và kết quả xử lý theo UTC, gồm dòng quá dài và tác động của `REPORT` hợp lệ. |
| **Tổng** | **10** | | |

## Nguyễn Đức Thắng (20235998)

Phụ trách client dòng lệnh, dữ liệu lưu trên máy client và truyền file trực
tiếp giữa các peer.

| Công việc | Điểm | Trạng thái | Phần đã triển khai |
| --- | ---: | --- | --- |
| Xử lý socket trên client | 2 | Hoàn tất | Mở control connection tới server, kết nối tới peer để tải file và lắng nghe yêu cầu tải từ peer khác. |
| Gửi ID và cổng lắng nghe | 1 | Hoàn tất | Lưu ID ngẫu nhiên 32 bit không dấu trong `config.txt`. Gửi ID và cổng nhận yêu cầu tải bằng `HELLO <id> <port> 2` khi khởi động. |
| Đăng ký chia sẻ file | 2 | Hoàn tất | Lưu tên và đường dẫn trong `index.txt`. Gửi `SHARE <id> <filename> <size> <sha256>` rồi `READY`. Đăng nhập sẽ đăng lại các file còn đọc được. |
| Hủy chia sẻ file | 2 | Hoàn tất | Xóa mục khỏi danh sách chia sẻ trên máy client và gửi `UNSHARE` khi đã đăng nhập. |
| Truyền file trực tiếp | 3 | Hoàn tất | Kiểm tra ID và lần chia sẻ khi `GET`, số byte và SHA-256 trước khi lưu đích. Hai peer báo sự cố theo vai trò. |
| **Tổng** | **10** | | |

## Công việc chung

Hai thành viên cùng phụ trách giao thức v2, cập nhật đồng bộ và kiểm thử tích hợp client với server.

Xem thêm [giao thức P2P](PROTOCOL.vi.md) và [hướng dẫn xử lý lỗi](ERROR_HANDLING.vi.md).
