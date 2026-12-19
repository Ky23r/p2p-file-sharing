# Chạy và kiểm thử dự án

[English](MANUAL.md)

## Mở VM trong VMware

Giải nén gói VM vào cùng một thư mục rồi mở `p2p-file-sharing.vmx` trong
VMware Workstation. Nếu được hỏi, chọn **I copied it**. Khi khởi động,
Ubuntu 20.04 Desktop tự đăng nhập bằng user `p2p-file-sharing`. Nhấn
Ctrl+Alt+T trong Ubuntu để mở Terminal, hoặc tìm **Terminal** trong
**Activities**. Có thể mở **Files** từ thanh ứng dụng để xem thư mục dự án.
User Ubuntu dùng được `sudo` mà không cần mật khẩu. Xem `VM_CREDENTIALS.txt`
cạnh VMX. Tài khoản của ứng dụng được tạo trong client và dùng mật khẩu riêng.

Source, dependency và binary đã build nằm trên đĩa VM. VM dùng mạng NAT và
đã tắt firewall trong Ubuntu để chấm bài. Kiểm tra bằng `sudo ufw status verbose`.

```sh
cd ~/p2p-file-sharing
make
make test
python3 tools/protocol_test.py selftest
```

`make test` chạy các test C, TCP, bộ giả lập phía tải file và test tích hợp
client/server. Một số test chờ timeout nên có thể mất vài phút. Có một test
server chỉ chạy dưới root để kiểm tra việc hạ quyền, nên lượt chạy bằng user
thường sẽ bỏ qua test đó. `selftest` mở các tiến trình riêng trong thư mục tạm,
kiểm tra giao thức control và xác minh transfer file rỗng và file nhị phân.
Khi thành công, chương trình in `ALL SUBMISSION PROTOCOL CHECKS PASSED`.
Cả hai lệnh dùng dữ liệu và cổng tạm.

## Demo thủ công

Trong Terminal, chạy `cd ~/p2p-file-sharing` và `bash scripts/demo.sh init`.
Nhấn Ctrl+Shift+T hai lần để mở thêm hai tab. Chạy `cd ~/p2p-file-sharing`
trong mỗi tab, rồi khởi động server và các client theo bảng dưới đây.

| Tab Terminal | Lệnh trong `~/p2p-file-sharing` | Kết quả |
| --- | --- | --- |
| 1 | `bash scripts/demo.sh server` | `READY`, lắng nghe TCP cổng 9000 |
| 2 | `bash scripts/demo.sh a` | Client A, ID 20, cổng peer 9001 |
| 3 | `bash scripts/demo.sh b` | Client B, ID 10, cổng peer 9002 |

Nếu dùng bản VM chỉ có console, chạy các lệnh tương tự trong ba console ảo.
Dùng Ctrl+Alt+F1/F2/F3 để chuyển giữa `tty1`, `tty2` và `tty3`. Nếu VMware
giữ tổ hợp phím, giữ Ctrl+Alt, nhấn rồi nhả Space, sau đó nhấn phím chức
năng. Khi được hỏi, đăng nhập bằng user `p2p-file-sharing` và để trống mật khẩu.

Trong A, nhập `register demo` rồi nhập `DemoPass123!` khi được hỏi mật khẩu.
Chỉ đăng ký một lần với mỗi database demo. Nếu chạy lại demo, chuyển các
file tải cũ ra khỏi `.demo/b/downloads` trước khi thử tải file. Trong cả hai
client, nhập `login demo` rồi dùng cùng mật khẩu. Đợi `Logged in` và dấu nhắc
`p2p>` hiện lại. Nhập các lệnh dưới đây trực tiếp vào client tương ứng.

| Bước | Lệnh client | Kết quả |
| --- | --- | --- |
| 1 | A: `share .demo/source/hello.txt` | `Shared` |
| 2 | B: `search hello.txt`, rồi `download 1` | `Found 1`, có dòng client 20, rồi `Downloaded hello.txt` |
| 3 | B: `download 1` lần nữa | Giữ nguyên file đích đã có |
| 4 | A: `share .demo/source/empty.bin`; B: `search empty.bin`, rồi `download 1` | Tải được file rỗng |
| 5 | A: `share .demo/source/sample +%.bin`; B: `search sample +%.bin`, rồi `download 1` | Tải được file nhị phân |
| 6 | A: `unshare hello.txt`; B: `search hello.txt` | `Unshared`, sau đó `Found 0` |
| 7 | A: `logout`; B: `search empty.bin` | `Found 0` |
| 8 | A: `login demo`, đợi `Shared` và dấu nhắc `p2p>`; B: `search empty.bin` | `Found 1` sau khi A chia sẻ lại file đã lưu |

Nếu chạy thêm [test qua TCP](#test-qua-tcp), hãy thử `GET` thành công và
thử sai ID sau bước 1, trước bước 6. Thử mã `404` ngay sau bước 6, khi A
vẫn đang đăng nhập.

Mở một tab Terminal khác trong thư mục dự án để đối chiếu file tải về.

```sh
cmp .demo/source/hello.txt .demo/b/downloads/hello.txt
cmp .demo/source/empty.bin .demo/b/downloads/empty.bin
cmp '.demo/source/sample +%.bin' '.demo/b/downloads/sample +%.bin'
```

Sau khi kiểm tra xong, nhập `quit` ở client và dùng Ctrl+C để dừng server.

### Kiểm tra sinh ID tự động

Giữ server demo đang chạy và mở thêm một tab Terminal trong thư mục dự án.
Chạy lần lượt các lệnh dưới đây. Ghi lại ID client hiện lúc khởi động và
nhập `quit` sau mỗi lượt chạy.

```sh
id_dir=$(mktemp -d)
./client --config "$id_dir/a.id" --index "$id_dir/a.index" --peer-port 9011
./client --config "$id_dir/b.id" --index "$id_dir/b.index" --peer-port 9012
./client --config "$id_dir/a.id" --index "$id_dir/a.index" --peer-port 9011
```

Hai lượt đầu sinh và lưu ID vào hai file cấu hình mới. So sánh hai ID này,
rồi kiểm tra lượt thứ ba dùng lại ID của lượt đầu.

## Test qua TCP

Giữ server demo và client A đang chạy. Với mỗi hệ điều hành, chạy khối lệnh
đầu khi `hello.txt` đang được chia sẻ và khối sau khi A hủy chia sẻ file.

### Từ Ubuntu trong VM

Chạy khối này sau khi A chia sẻ `hello.txt` và hiện `Shared`.

```sh
python3 tools/protocol_test.py server --host 127.0.0.1 --port 9000
python3 tools/protocol_test.py peer --host 127.0.0.1 --port 9001 \
  --id 20 --file hello.txt --expected .demo/source/hello.txt
python3 tools/protocol_test.py peer --host 127.0.0.1 --port 9001 \
  --id 21 --file hello.txt --expect-status 409
```

Trong A, chạy `unshare hello.txt` và đợi `Unshared`. Giữ A đăng nhập rồi
chạy khối này.

```sh
python3 tools/protocol_test.py peer --host 127.0.0.1 --port 9001 \
  --id 20 --file hello.txt --expect-status 404
```

### Từ Windows host hoặc máy khác trên LAN

Trong Ubuntu, chạy `ip -4 addr` để lấy IPv4 của VM trên mạng mà máy test
có thể truy cập. Khi dùng NAT, Windows host cần kết nối được với mạng ảo
của VM, thường là VMnet8. Nếu test từ máy khác trên LAN, dùng Bridged khi
mạng LAN cho phép và kiểm tra máy đó kết nối được tới VM. Nếu dùng NAT có
chuyển tiếp cổng, có thể test TCP trực tiếp qua địa chỉ và cổng đã ánh xạ
trên host. Để test trọn luồng `SEARCH` và `GET`, máy tải còn phải kết nối
được đến endpoint peer mà `SEARCH` trả về.

`SEARCH` trả địa chỉ IPv4 nguồn của kết nối control từ bên chia sẻ. Theo
mặc định, A kết nối qua `127.0.0.1`, nên kết quả chứa `127.0.0.1` ngay cả
khi bên tải ở ngoài VM. Để test từ ngoài VM bằng endpoint được trả về,
khởi động A trong Ubuntu với IPv4 của VM trước khi đăng nhập và chia sẻ.
Nếu A đang chạy, hãy thoát rồi mở lại.

```sh
read -r -p 'IPv4 của VM: ' vm_ip
SERVER_IP="$vm_ip" bash scripts/demo.sh a
```

Trên Windows, mở PowerShell trong thư mục source đã giải nén. Chạy khối
này khi server và A đang chạy, và `hello.txt` đang được chia sẻ. Cả hai cổng
phải hiện `TcpTestSucceeded : True`.

```powershell
$vmIp = Read-Host 'IPv4 cua VM'
Test-NetConnection -ComputerName $vmIp -Port 9000
Test-NetConnection -ComputerName $vmIp -Port 9001
python tools/protocol_test.py server --host $vmIp --port 9000
python tools/protocol_test.py peer --host $vmIp --port 9001 --id 20 --file hello.txt
python tools/protocol_test.py peer --host $vmIp --port 9001 --id 21 --file hello.txt --expect-status 409
```

Trong A, chạy `unshare hello.txt` và đợi `Unshared`. Giữ A đăng nhập rồi
chạy khối này trong cùng cửa sổ PowerShell.

```powershell
python tools/protocol_test.py peer --host $vmIp --port 9001 --id 20 --file hello.txt --expect-status 404
```

Test server tạo một tài khoản ứng dụng tên ngẫu nhiên trong database.
Test peer kiểm tra các frame và in kích thước cùng SHA-256. Thêm `--expected`
kèm đường dẫn tới bản sao file nguồn nếu muốn đối chiếu nội dung tải được.
Mỗi client đang chạy cần file ID và cổng peer riêng. Xem tùy chọn bằng
`./server --help` và `./client --help`.

Nếu thầy viết test program riêng, xem [PROTOCOL.vi.md](PROTOCOL.vi.md).
Giữ socket control của client chia sẻ mở sau SHARE, đọc đủ số dòng SEARCH
đã báo, rồi mở socket riêng tới peer được chọn. Đọc payload nhị phân theo
độ dài. `READY` xuất hiện trên console server. TCP không gửi lời chào.

## Khôi phục sau khi di chuyển hoặc chỉnh sửa file

- Client đọc lại `index.txt` trước khi đăng nhập. Nếu client báo lỗi danh mục,
  hãy sửa file danh mục đã lưu rồi thử đăng nhập lại. Giữ file `index.txt.lock`
  khi client đang chạy.
- Dừng server trước khi di chuyển hoặc sửa file tài khoản. Khi phát hiện file
  bị mất, bị sửa hoặc bị thay thế, server trả `500` cho `REGISTER` và `LOGIN`
  nếu lệnh cần truy cập kho tài khoản. Hãy khôi phục
  đúng file tại đường dẫn đã cấu hình rồi khởi động lại server.
- Có thể đổi tên file log khi server đang chạy. Server sẽ mở lại đường dẫn
  log đã cấu hình khi ghi sự kiện tiếp theo.
