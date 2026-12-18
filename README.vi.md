# Chia sẻ file P2P

[English](README.md)

Server quản lý tài khoản, phiên đăng nhập và tìm kiếm file. Các client chia sẻ
file cục bộ và truyền file trực tiếp qua TCP/IPv4. Dự án dùng C11, POSIX
socket, pthreads và OpenSSL, chạy trên Ubuntu 20.04 x86-64.

Build và chạy test tự động từ thư mục dự án.

```sh
make
make test
python3 tools/protocol_test.py selftest
```

Trên máy Ubuntu mới, cài `build-essential`, `libssl-dev` và `python3`.
VM nộp bài đã có các dependency để build.

- [Hướng dẫn sử dụng](docs/MANUAL.vi.md) có cách mở VMware, demo hai client và test qua TCP.
- [Đặc tả giao thức](docs/PROTOCOL.vi.md) ghi định dạng trên TCP, trạng thái và phản hồi.
- [Phân công nhóm](docs/TASK_ASSIGNMENTS.vi.md) đối chiếu các phần việc với thang điểm.

Makefile build `server` từ `src/server` và `client` từ `src/client`. Code dùng
chung để xử lý giao thức và TCP nằm trong `src/common` và `include`. Thư mục
`tests` chứa bộ test C và Python. `tools/protocol_test.py` là chương trình
test độc lập qua TCP.
