# Giao thức chia sẻ file P2P

[English](PROTOCOL.md)

## Kiến trúc

Server quản lý tài khoản, phiên đăng nhập và chỉ mục file chia sẻ trong bộ
nhớ. Chỉ mục lưu ID, địa chỉ IPv4, cổng nhận yêu cầu tải file và tên các
file mà mỗi client đang chia sẻ.

Ứng dụng dùng TCP qua IPv4 cho hai loại kết nối.

- **Control connection** là kết nối giữa client và server để đăng nhập,
  đăng ký chia sẻ và tìm file.
- **Peer connection** là kết nối trực tiếp giữa hai client để gửi yêu cầu
  tải và truyền dữ liệu file.

## Định dạng thông điệp

- Mỗi dòng kết thúc bằng CRLF (`\r\n`). Tên lệnh và các đối số cách nhau
  đúng một dấu cách ASCII. Tên lệnh không phân biệt hoa thường.
- Server xử lý lệnh theo thứ tự nhận. Tính cả CRLF, mỗi dòng dài tối đa
  65.537 byte trên control connection và 771 byte trên peer connection.
  Khi trao đổi dữ liệu, mỗi lần đọc hoặc ghi chờ tối đa 30 giây. Trong lúc
  chờ client gửi lệnh mới, server dùng TCP keepalive để phát hiện mất kết
  nối. Gói thăm dò đầu tiên được gửi sau 60 giây không có lưu lượng. Các
  gói cách nhau 10 giây, tối đa ba gói không có phản hồi. Nếu kết nối đóng
  giữa dòng, bên nhận bỏ phần còn dở.
- Username có ít nhất một ký tự và chỉ gồm chữ cái ASCII, chữ số và dấu
  gạch dưới. Mật khẩu có ít nhất tám ký tự ASCII hiển thị được và không
  chứa dấu cách. Thông tin đăng nhập được gửi dưới dạng plaintext trên
  control connection. Chỉ dùng ứng dụng trong mạng tin cậy.
- ID client và cổng được ghi bằng số thập phân không dấu. ID nằm trong
  khoảng từ 0 đến 4.294.967.295, cổng từ 1 đến 65.535.
- Chỉ gửi tên file, bỏ phần đường dẫn. Tên dài 1–255 byte và phân biệt hoa
  thường. Tên `.`, `..` hay tên chứa dấu `/`, `\` hoặc ký tự điều khiển
  ASCII đều không hợp lệ. Giữ nguyên chữ cái ASCII, chữ số và các ký tự
  `-`, `.`, `_`, `~`. Mã hóa các byte hợp lệ còn lại thành `%HH` với
  chữ số hex viết hoa. Ví dụ, `my notes.txt` được gửi thành
  `my%20notes.txt`. Mỗi tên file chỉ có một cách mã hóa hợp lệ.

## Control connection

Lần đầu chạy, client tạo một ID ngẫu nhiên là số nguyên không dấu 32 bit
và lưu vào `config.txt`. Sau khi mở cổng nhận yêu cầu tải file, client
kết nối tới server và gửi `HELLO`. Server lưu ID, cổng client gửi và địa
chỉ IPv4 lấy từ kết nối TCP.

Khi đăng nhập thành công, phiên bắt đầu sử dụng ID, địa chỉ và cổng đã
khai báo. Khi đăng xuất, server giải phóng ID và xóa các mục chia sẻ của
phiên. Client có thể dùng lại thông tin đã khai báo để đăng nhập trên
cùng kết nối. Khi kết nối đóng, server xóa cả thông tin khai báo.

Phản hồi thông thường có dạng `<code>\r\n`. Server kiểm tra cú pháp trước
khi kiểm tra trạng thái đăng nhập. Nếu lệnh sai cú pháp hoặc không được
hỗ trợ, server trả `400` rồi tiếp tục nhận lệnh. Nếu dòng quá dài, server
gửi `400` nếu còn gửi được, sau đó đóng kết nối. Nếu không tạo được phiên,
server cố gửi `503` rồi đóng kết nối.

| Yêu cầu | Thành công | Các trường hợp còn lại khi yêu cầu đúng cú pháp |
| --- | --- | --- |
| `HELLO <id> <port>` | `200` lưu ID và cổng cho kết nối. | `400` nếu đã gửi `HELLO` thành công trên kết nối này. |
| `REGISTER <username> <password>` | `200` tạo tài khoản. Client vẫn ở trạng thái chưa đăng nhập. | `409` nếu username đã tồn tại hoặc client đã đăng nhập. `500` nếu server gặp lỗi khi tạo tài khoản. |
| `LOGIN <username> <password>` | `200` xác thực người dùng và kích hoạt ID, địa chỉ và cổng đã lưu. | `401` nếu sai username hoặc mật khẩu. Khi thông tin đăng nhập đúng, `400` nếu chưa gửi `HELLO` thành công hoặc ID đang được phiên khác sử dụng. `409` nếu client đã đăng nhập. `500` nếu server gặp lỗi khi xác thực. |
| `LOGOUT` | `200` giải phóng ID và xóa các mục chia sẻ của phiên. | `401` nếu client chưa đăng nhập. |
| `SHARE <id> <filename>` | `200` đăng ký tên file cho phiên. Gửi lại vẫn thành công và chỉ có một mục trong chỉ mục. | `401` nếu chưa đăng nhập. `400` nếu ID không khớp với ID của phiên. `500` nếu server không thêm được mục chia sẻ. |
| `UNSHARE <filename>` | `200` gỡ mục chia sẻ của phiên. Yêu cầu vẫn thành công nếu mục đã được gỡ. | `401` nếu chưa đăng nhập. |
| `SEARCH <filename>` | `200 <count>` mở đầu danh sách các client đang chia sẻ file. | `401` nếu chưa đăng nhập. `500` nếu server không tạo được danh sách kết quả. |

Client lưu tên và đường dẫn của các file thông thường mà nó đọc được.
Khi đã đăng nhập, client gửi `SHARE` để đăng ký với server. Nếu người dùng
chọn một thư mục hoặc một file ở đường dẫn khác nhưng trùng tên với file
đã lưu trong danh sách, client từ chối ngay trên máy trước khi gửi
`SHARE`. Các client khác nhau có thể chia sẻ file cùng tên.

## Kết quả tìm kiếm

Ví dụ dưới đây là một phản hồi cho lệnh `SEARCH my%20notes.txt`.

```text
200 2
12 127.0.0.1 9001
34 127.0.0.1 9002
```

Sau dòng trạng thái là đúng `count` dòng theo định dạng
`<id> <IPv4> <port>`. Server tìm theo tên file chính xác, bỏ qua client
đang tìm và sắp xếp kết quả theo ID tăng dần. Nếu không có kết quả, server
chỉ trả `200 0`. Nếu gặp lỗi khi tìm, server chỉ trả một dòng mã phản hồi.

Khi tìm lần mới, client xóa lựa chọn cũ. Client chỉ hiển thị kết quả sau
khi nhận đủ và kiểm tra tất cả các dòng. Nếu phản hồi sai định dạng hoặc
bị thiếu, client đóng control connection. Kết quả phản ánh chỉ mục tại
thời điểm tìm kiếm. Đến lúc tải, peer có thể đã ngắt kết nối hoặc file
có thể đã bị gỡ.

## Tải file qua peer connection

Client tải file kết nối trực tiếp tới peer được chọn và gửi
`GET <filename>`. Mỗi kết nối xử lý một yêu cầu. Peer gửi file chỉ tìm
trong danh sách các file đang chia sẻ.

| Mã | Ý nghĩa |
| --- | --- |
| `200` | Peer đã mở được file. Dữ liệu nhị phân theo ngay sau dòng phản hồi. |
| `400` | Yêu cầu sai cú pháp, không được hỗ trợ hoặc quá dài. |
| `404` | File đã bị hủy chia sẻ, không tồn tại hoặc không truy cập được. |
| `503` | Peer gặp lỗi tạm thời khi mở file nguồn. |

Khi gặp lỗi, peer cố gửi mã phản hồi rồi đóng kết nối. Sau `200\r\n`,
peer chia dữ liệu thành một hoặc nhiều frame.

| Header | Payload |
| --- | --- |
| `<data> <length>\r\n` | 1–65.536 byte, sau đó là frame tiếp theo. |
| `<end> <length>\r\n` | 0–65.536 byte, kết thúc file. |

Hai chuỗi `<data>` và `<end>` được gửi nguyên văn, kể cả dấu ngoặc.
`length` là độ dài tính theo byte của phần dữ liệu nhị phân ngay sau
header. Ví dụ sau truyền nội dung `abcde`.

```text
200\r\n<data> 3\r\nabc<end> 2\r\nde
```

Với file rỗng, peer gửi `200\r\n<end> 0\r\n`. Client ghi dữ liệu vào
file tạm. Khi đã nhận đủ frame cuối và đồng bộ dữ liệu xuống đĩa,
client mới lưu file vào đường dẫn đích. Nếu file đích đã tồn tại,
client báo lỗi và giữ nguyên file đó. Nếu kết nối đóng trước khi nhận
đủ frame cuối, lần tải thất bại.

## Dữ liệu lưu trữ

| Nơi lưu | Nội dung |
| --- | --- |
| Bộ nhớ server | ID client đang hoạt động, địa chỉ IPv4, cổng nhận yêu cầu tải file và các tên file đang chia sẻ. |
| Cơ sở dữ liệu tài khoản | Username và hash mật khẩu có salt. |
| Log dịch vụ | Thời điểm khởi động, dừng dịch vụ, các sự kiện kết nối và kết quả xử lý yêu cầu theo UTC. |
| `config.txt` | ID client lưu dưới dạng số thập phân. |
| `index.txt` | Mỗi dòng lưu tên file và đường dẫn tuyệt đối. Cả hai được mã hóa dạng hex và cách nhau bằng tab. |

Sau khi đăng nhập, client đăng ký chia sẻ lại các file vẫn đọc được trong
`index.txt`.
