# Phân công công việc

[English](TASK_ASSIGNMENTS.md)

## Cao Trường Xuân (20236016)

Phụ trách thiết lập dự án, Makefile, server và phần xử lý TCP dùng chung.

| Công việc | Điểm | Trạng thái | Phần đã triển khai |
| --- | ---: | --- | --- |
| Đọc dữ liệu TCP theo dòng | 1 | Hoàn tất | Dùng bộ đệm để ghép dữ liệu thành từng dòng CRLF và giữ phần chưa đọc cho lần sau. |
| Xử lý socket trên server | 2 | Hoàn tất | Phục vụ nhiều kết nối control cùng lúc và xử lý lệnh theo thứ tự nhận trên mỗi kết nối. |
| Đăng ký và quản lý tài khoản | 2 | Hoàn tất | Tạo tài khoản và lưu hash mật khẩu có salt bằng PBKDF2-HMAC-SHA256. |
| Đăng nhập và quản lý phiên | 2 | Hoàn tất | Kích hoạt endpoint đã khai báo khi đăng nhập. Đăng xuất giải phóng ID và gỡ các mục chia sẻ của phiên, nhưng vẫn giữ endpoint. Ngắt kết nối thì xóa cả endpoint. |
| Lưu thông tin hoạt động của client | 1 | Hoàn tất | Giữ địa chỉ, cổng và danh sách file chia sẻ trong bộ nhớ. Lưu sự kiện kết nối và xử lý yêu cầu ra đĩa. |
| Tìm file theo tên | 1 | Hoàn tất | Tìm theo đúng tên file, trả về ID, địa chỉ IPv4 và cổng của những peer khác đang đăng nhập và chia sẻ tên đó. |
| Ghi log dịch vụ | 1 | Hoàn tất | Ghi thời điểm khởi động, dừng dịch vụ, sự kiện kết nối và kết quả xử lý yêu cầu theo UTC. Với `REPORT` hợp lệ từ client đã đăng nhập, log có ID của client gửi báo cáo, ID chủ file và tên file. |
| **Tổng** | **10** | | |

## Nguyễn Đức Thắng (20235998)

Phụ trách client dòng lệnh, dữ liệu lưu trên máy client và truyền file trực
tiếp giữa các peer.

| Công việc | Điểm | Trạng thái | Phần đã triển khai |
| --- | ---: | --- | --- |
| Xử lý socket trên client | 2 | Hoàn tất | Mở kết nối control tới server, kết nối tới peer để tải file và lắng nghe yêu cầu tải từ peer khác. |
| Gửi ID và cổng lắng nghe | 1 | Hoàn tất | Lưu ID ngẫu nhiên 32 bit không dấu trong `config.txt`. Gửi ID và cổng nhận yêu cầu tải bằng `HELLO` khi khởi động. |
| Đăng ký chia sẻ file | 2 | Hoàn tất | Lưu tên và đường dẫn trong `index.txt`. Gửi `SHARE <id> <filename>` để đăng ký với server và đăng ký lại các file vẫn đọc được sau khi đăng nhập. |
| Hủy chia sẻ file | 2 | Hoàn tất | Xóa mục trong danh mục local và gửi `UNSHARE` khi đã đăng nhập. File nguồn vẫn nằm trên đĩa. |
| Truyền file trực tiếp | 3 | Hoàn tất | Bên gửi kiểm tra ID chủ file và gửi các frame. Bên tải giữ nguyên file đích đã có, cố dọn file tải dở và báo lỗi peer khi phiên control còn dùng được. Báo cáo của chủ file gỡ mục chia sẻ tương ứng của chính chủ file. |
| **Tổng** | **10** | | |

## Công việc chung

Hai thành viên đã hoàn tất giao thức và tích hợp client với server.

Xem thêm [giao thức P2P](PROTOCOL.vi.md) và [hướng dẫn xử lý lỗi](ERROR_HANDLING.vi.md).
