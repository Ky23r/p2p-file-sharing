# Giao thức chia sẻ file P2P v2

[English](PROTOCOL.md)

**Nâng cấp cùng lúc cả server và mọi client.** Bản cũ thiếu phiên bản trong
`HELLO` và thiếu thông tin kiểm tra file. Hai phiên bản từ chối nhau ở bước
khai báo. Giữ nguyên tài khoản, `config.txt`, `index.txt` và các file đã tải.
Kết nối lại và đăng nhập để đăng lại các file đã lưu.

## Kiến trúc

Server quản lý tài khoản, phiên đăng nhập và chỉ mục file chia sẻ trong bộ
nhớ. Chỉ mục lưu ID, địa chỉ IPv4, cổng nhận yêu cầu tải file và danh sách file
của từng phiên. Mỗi mục có tên, mã lần chia sẻ do server cấp (`rev`),
kích thước, SHA-256, cờ sẵn sàng và lý do lỗi tải gần nhất.

Ứng dụng dùng TCP qua IPv4 cho hai loại kết nối.

- **Control connection** là kết nối giữa client và server để đăng nhập,
  đăng ký chia sẻ và tìm file.
- **Peer connection** là kết nối trực tiếp giữa hai client để gửi yêu cầu
  tải và truyền dữ liệu file.

## Định dạng thông điệp

- Mỗi dòng kết thúc bằng CRLF (`\r\n`). Tên lệnh và các đối số cách nhau
  đúng một dấu cách ASCII. Tên lệnh không phân biệt hoa thường.
- Server xử lý lệnh theo thứ tự nhận. Tính cả CRLF, mỗi dòng dài tối đa
  65.537 byte trên control connection và 803 byte trên peer connection.
  Khi trao đổi dữ liệu, mỗi lần đọc hoặc ghi chờ tối đa 30 giây. Trong lúc
  chờ client gửi lệnh mới, server dùng TCP keepalive để phát hiện mất kết
  nối. Gói thăm dò đầu tiên được gửi sau 60 giây không có lưu lượng. Các
  gói cách nhau 10 giây, tối đa ba gói không có phản hồi. Nếu kết nối đóng
  giữa dòng, bên nhận bỏ phần còn dở.
- Username phân biệt hoa thường, có ít nhất một ký tự và chỉ gồm chữ cái
  ASCII, chữ số và dấu gạch dưới. Mật khẩu có ít nhất tám ký tự ASCII
  hiển thị được và không chứa dấu cách. Thông tin đăng nhập được gửi dưới
  dạng plaintext trên control connection. Chỉ dùng ứng dụng trong mạng tin cậy.
- ID client và cổng được ghi bằng số thập phân không dấu. ID nằm trong
  khoảng từ 0 đến 4.294.967.295, cổng từ 1 đến 65.535.
- `size` là số byte từ 0 đến 2⁶⁴−1. `rev` là số từ 1 đến 2⁶⁴−1.
  Hai trường dùng số thập phân không dấu. `sha256` gồm đúng 64 ký tự
  hex viết thường, tính trên toàn bộ byte file theo thứ tự, bỏ qua header.
  `rev` phân biệt các lần đăng ký, kể cả khi nội dung giống nhau.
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

Trên control connection, phản hồi có dạng `<code>\r\n`, với response code
gồm ba chữ số. Khi thành công, `SHARE` thêm `rev` và `SEARCH` thêm số lượng
kết quả vào dòng trạng thái. Server kiểm tra cú pháp trước khi kiểm tra
trạng thái đăng nhập. Nếu lệnh sai cú pháp hoặc không được hỗ trợ,
server trả `400` rồi tiếp tục nhận lệnh. Nếu dòng quá dài, server cố gửi
`400` rồi đóng kết nối. Nếu không tạo được phiên, server cố gửi `503`
rồi đóng kết nối.

Khi kết nối chưa có lệnh mới, server chờ byte đầu tiên của lệnh. Nếu gặp
EOF hoặc timeout trước khi đọc hết dòng lệnh đã bắt đầu, server bỏ phần
đã nhận và đóng kết nối mà không gửi response code.

### HELLO

`HELLO <id> <port> 2` khai báo ID, cổng lắng nghe và phiên bản.
Trường cuối phải là ký tự `2`. Thiếu hoặc khác phiên bản nhận `400`.
Server cho phép `REGISTER` trước `HELLO`.

| Tình huống | Phản hồi |
| --- | --- |
| Server lưu ID và cổng từ yêu cầu hợp lệ đầu tiên trên kết nối này. | `200` |
| Thiếu hoặc thừa đối số, hoặc ID hay cổng không hợp lệ. | `400` |
| Client đã gửi `HELLO` thành công trên kết nối này. Server giữ nguyên thông tin đã lưu. | `400` |

### REGISTER

`REGISTER <username> <password>` tạo tài khoản. Sau khi đăng ký, client vẫn chưa đăng nhập.

| Tình huống | Phản hồi |
| --- | --- |
| Client chưa đăng nhập và server tạo được tài khoản. | `200` |
| Username hoặc mật khẩu sai định dạng, hoặc số đối số không đúng. | `400` |
| Client gửi yêu cầu hợp lệ khi đã đăng nhập. | `409` |
| Client chưa đăng nhập và username đã được đăng ký. | `409` |
| Server gặp lỗi nội bộ khi tạo tài khoản. | `500` |

### LOGIN

`LOGIN <username> <password>` xác thực người dùng và kích hoạt ID, địa chỉ và cổng đã khai báo.

| Tình huống | Phản hồi |
| --- | --- |
| Client chưa đăng nhập, thông tin đăng nhập đúng và ID đã khai báo chưa được phiên nào sử dụng. | `200` |
| Username hoặc mật khẩu sai định dạng, hoặc số đối số không đúng. | `400` |
| Client gửi yêu cầu hợp lệ khi đã đăng nhập. | `409` |
| Client chưa đăng nhập và username không tồn tại hoặc mật khẩu không đúng. | `401` |
| Thông tin đăng nhập đúng nhưng client chưa gửi `HELLO` thành công trên kết nối này. | `400` |
| Thông tin đăng nhập đúng nhưng phiên khác đang dùng ID đã khai báo. | `409` |
| Server gặp lỗi nội bộ khi xác thực. | `500` |

Nhiều client có thể đăng nhập cùng một tài khoản nếu mỗi client có ID
riêng. Nếu client chưa đăng nhập và nhận `409` khi gửi `LOGIN`, client có
thể thử lại trên cùng kết nối khi ID được giải phóng. Để chạy đồng thời
cả hai client, hãy khởi động lại một client với file `--config` riêng để
dùng ID khác.

### LOGOUT

`LOGOUT` kết thúc phiên đăng nhập và giữ control connection mở.

| Tình huống | Phản hồi |
| --- | --- |
| Client đang đăng nhập. Server giải phóng ID, gỡ các mục chia sẻ của phiên và giữ thông tin khai báo để client đăng nhập lại. | `200` |
| Yêu cầu có đối số. | `400` |
| Client gửi `LOGOUT` khi chưa đăng nhập. | `401` |

### SHARE

`SHARE <id> <filename> <size> <sha256>` đăng ký một phiên bản chưa xuất hiện
trong `SEARCH`. Hai peer có thể chia sẻ cùng tên với nội dung khác nhau.

| Tình huống | Phản hồi |
| --- | --- |
| Client đã đăng nhập, ID khớp và server thêm hoặc thay thế mục cho tên này. | `200 <rev>` |
| Sai cú pháp, kích thước, hash, tên file hoặc ID của phiên. | `400` |
| Yêu cầu đúng cú pháp nhưng chưa đăng nhập. | `401` |
| Lỗi cấp phát hoặc hết số thứ tự. Mục cũ được giữ nguyên. | `500` |

Client lưu tên và đường dẫn trước. Client từ chối thư mục và đường dẫn
khác trùng tên. Khi đăng ký, client đọc file theo khối để tính SHA-256,
kiểm tra kích thước và so sánh thông tin file trước và sau lần đọc.
Server tăng `rev` theo từng lần đăng ký thành công trong vòng đời tiến trình.
Khi đăng lại cùng tên, server thay mục cũ bằng mục mới đang chờ, xóa lỗi
cũ và cấp `rev` mới. Server khởi động lại sẽ hủy cả phiên và chỉ mục.

### READY

`READY <filename> <rev>` đưa mục của chính phiên gửi vào kết quả tìm kiếm.
Sau khi nhận `200 <rev>`, client cho phép `GET` đúng phiên bản rồi mới
gửi `READY`. CLI in `Shared` khi nhận `200` cho `READY`. Khi phản hồi này
đang trên đường về, peer khác đã có thể tìm và tải file.

| Tình huống | Phản hồi |
| --- | --- |
| Đúng phiên, tên và `rev`, kể cả khi lặp lại. | `200` |
| Sai cú pháp. | `400` |
| Chưa đăng nhập. | `401` |
| Không có mục tương ứng hoặc `rev` đã cũ. | `409` |

### REPORT

`REPORT <owner-id> <rev> <filename> <reason>` báo sự cố trên control
connection của người gửi. Server đối chiếu đúng ID chủ, tên và `rev`
trong một lần giữ khóa. `reason` phân biệt chữ hoa và chữ thường.

| Bên gửi | Lý do | Tác động khi khớp |
| --- | --- | --- |
| Chủ file | `SOURCE_MISSING` khi không còn mở được nguồn, `SOURCE_CHANGED` khi phát hiện thay đổi | Gỡ đúng mục đó. Giữ ý định chia sẻ trong catalog của chủ ở trạng thái `pending`. |
| Bên tải | `NOT_FOUND` khi nhận 404, `STALE` khi nhận 409, `UNAVAILABLE` khi nhận 503 | Ghi lý do gần nhất, giữ mục trong kết quả tìm kiếm. |
| Bên tải | `CONNECT`, `TIMEOUT`, `TRANSFER` hoặc `INTEGRITY` khi kết nối lỗi, hết hạn, luồng sai hoặc SHA-256 sai | Cùng cách ghi nhận. Lỗi lưu cục bộ và hủy do tín hiệu được xử lý tại máy tải. |

Server trả `200` kể cả khi mục đã biến mất hoặc được thay thế. Log phân
biệt `effect=recorded`, `unchanged`, `ignored` và `withdrawn`. Sai cú pháp,
lý do lạ hay dùng sai vai trò nhận `400`. Yêu cầu đúng cú pháp khi chưa
đăng nhập nhận `401`. Worker upload chỉ đánh dấu lỗi và đánh thức luồng
giám sát qua `eventfd`. Luồng này dùng chung khóa trao đổi control với
CLI. Nếu mất phiên, server dọn các mục của phiên. Báo lỗi chưa gửi không
được phát lại ở phiên sau.

### UNSHARE

`UNSHARE <filename>` gỡ cả mục đang chờ hoặc đã sẵn sàng của phiên hiện tại.

| Tình huống | Phản hồi |
| --- | --- |
| Client đã đăng nhập và server gỡ mục chia sẻ khỏi phiên đó. | `200` |
| Client đã đăng nhập và phiên này đã không còn chia sẻ tên file đó. | `200` |
| Tên file không hợp lệ hoặc số đối số không đúng. | `400` |
| Client gửi yêu cầu hợp lệ khi chưa đăng nhập. | `401` |

### SEARCH

`SEARCH <filename>` tìm các client khác đang chia sẻ đúng tên file.

| Tình huống | Phản hồi |
| --- | --- |
| Client đã đăng nhập và tìm thấy ít nhất một peer phù hợp. | `200 <count>`, theo sau là `count` dòng kết quả. |
| Client đã đăng nhập và không tìm thấy peer nào phù hợp. | Chỉ có dòng `200 0`. |
| Tên file không hợp lệ hoặc số đối số không đúng. | `400` |
| Client gửi yêu cầu hợp lệ khi chưa đăng nhập. | `401` |
| Server gặp lỗi nội bộ khi tạo danh sách kết quả. | `500` |

#### Định dạng kết quả

Ví dụ dưới đây là một phản hồi cho lệnh `SEARCH my%20notes.txt`.

```text
200 2
12 127.0.0.1 9001 7 3 ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
34 127.0.0.1 9002 8 0 e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
```

Sau dòng trạng thái là đúng `count` dòng theo định dạng
`<id> <IPv4> <port> <rev> <size> <sha256>`. Hai dòng ví dụ tương ứng
nội dung `abc` và file rỗng. Server chỉ trả các mục khớp tên đã nhận
`READY`, bỏ qua client đang tìm và sắp xếp theo ID tăng dần.
Nếu không có kết quả, server
chỉ trả `200 0`. Nếu tìm kiếm gặp lỗi, server chỉ gửi một dòng chứa
response code.

Khi tìm lần mới, client xóa lựa chọn cũ. Client chỉ hiển thị kết quả sau
khi nhận đủ và kiểm tra tất cả các dòng. Nếu phản hồi sai định dạng hoặc
bị thiếu, client đóng control connection. Kết quả phản ánh chỉ mục tại
thời điểm tìm kiếm. Đến lúc tải, peer có thể đã ngắt kết nối hoặc file
có thể đã bị gỡ.

## Tải file qua peer connection

### GET

Client tải file kết nối trực tiếp tới peer được chọn và gửi
`GET <owner-id> <rev> <filename>`. Mỗi kết nối xử lý một yêu cầu.
Peer đối chiếu ID với cấu hình của mình rồi tra tên và `rev` trong danh sách
đang chia sẻ. Ví dụ, chọn dòng đầu ở trên sẽ gửi `GET 12 7 my%20notes.txt`.

| Tình huống | Phản hồi |
| --- | --- |
| Peer mở được file đang chia sẻ. | `200`, theo sau là các frame dữ liệu. |
| Tên file, số đối số hoặc cú pháp dòng không hợp lệ. | `400` |
| Peer nhận lệnh khác `GET`. | `400` |
| Dòng yêu cầu vượt giới hạn của peer connection. | `400` |
| Tên file chưa từng chia sẻ, đang chờ đăng ký chia sẻ hoặc đã bị gỡ. | `404` |
| File đang được chia sẻ nhưng không còn trên đĩa hoặc không truy cập được. | `404` |
| ID đích khác, lần chia sẻ đã cũ hoặc file thay đổi trước khi gửi. | `409` |
| Peer gặp lỗi tạm thời khi mở file nguồn. | `503` |

Khi gặp lỗi, peer cố gửi response code rồi đóng kết nối. Nếu gặp EOF hoặc
timeout trong lúc vẫn đang chờ đọc dòng yêu cầu, peer đóng kết nối mà
không gửi phản hồi.

### Frame dữ liệu

Sau `200\r\n`, peer gửi một hoặc nhiều frame.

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

Peer giới hạn số byte đọc theo `size`. Trước `200` và trước khi gửi
`<end>`, peer so sánh thiết bị, inode, kích thước, mtime và ctime với
thông tin lúc tính hash. Nếu phát hiện thay đổi sau `200`, peer đóng kết
nối trước frame cuối. Bên nhận kiểm tra tổng số byte và tính SHA-256
trong lúc ghi. Cả hai phải khớp với dòng `SEARCH` đã chọn trước khi
`fsync` và `linkat`. Sai lệch khiến client hủy bản tạm. Hash kiểm tra
nội dung so với thông tin do server cung cấp. Kết nối TCP vẫn ở dạng
rõ và cần môi trường tin cậy.

Với file rỗng, peer gửi `200\r\n<end> 0\r\n`. Client ghi dữ liệu vào
file tạm. Khi đã nhận đủ frame cuối và đồng bộ dữ liệu xuống đĩa,
client mới lưu file vào đường dẫn đích. Nếu file đích đã tồn tại,
client báo lỗi và giữ nguyên file đó. Nếu kết nối đóng trước khi nhận
đủ frame cuối, lần tải thất bại.

## Dữ liệu lưu trữ

| Nơi lưu | Nội dung |
| --- | --- |
| Bộ nhớ server | ID client đang hoạt động, địa chỉ IPv4, cổng nhận yêu cầu tải file và các mục chia sẻ gồm tên, `rev`, số byte, SHA-256, cờ sẵn sàng và lỗi gần nhất. |
| Cơ sở dữ liệu tài khoản | Username và hash mật khẩu có salt. |
| Log dịch vụ | Thời điểm khởi động, dừng dịch vụ, các sự kiện kết nối và kết quả xử lý yêu cầu theo UTC. |
| `config.txt` | ID client lưu dưới dạng số thập phân. |
| `index.txt` | Mỗi dòng lưu tên file và đường dẫn tuyệt đối. Cả hai được mã hóa dạng hex và cách nhau bằng tab. |

Client tạo `index.txt` rỗng nếu thiếu ngay khi khởi động. Sau khi đăng nhập,
client đọc lại và tính hash cho từng file còn truy cập được trong catalog.
Các trường phiên bản chỉ lưu trong RAM.

## Tóm tắt response code

### Control connection

| Response code | Tình huống |
| --- | --- |
| `200` | Yêu cầu thành công, kể cả khi `SEARCH` không có kết quả, `SHARE` được gửi lại hoặc mục cần `UNSHARE` đã được gỡ. |
| `400` | Lệnh sai cú pháp, không được hỗ trợ, quá dài hoặc vi phạm quy tắc giao thức, chẳng hạn gửi lại `HELLO` hoặc dùng sai ID. |
| `401` | Lệnh yêu cầu đăng nhập hoặc thông tin đăng nhập không đúng. |
| `409` | Username đã được đăng ký, client gửi `REGISTER` hoặc `LOGIN` khi đã đăng nhập, hoặc một phiên khác đang dùng ID đã khai báo khi `LOGIN`, hoặc `READY` sai lần đăng ký. |
| `500` | Server gặp lỗi nội bộ khi xử lý tài khoản, `SHARE` hoặc `SEARCH`. |
| `503` | Server không tạo được phiên điều khiển mới và đóng kết nối. |

### Peer connection

| Response code | Tình huống |
| --- | --- |
| `200` | Peer mở được file chia sẻ và bắt đầu gửi các frame. |
| `400` | Peer nhận `GET` không hợp lệ, lệnh không được hỗ trợ hoặc dòng yêu cầu quá dài. |
| `404` | File hiện không được chia sẻ, không còn trên đĩa hoặc không truy cập được. |
| `409` | Sai ID, sai phiên bản đang chia sẻ hoặc nguồn đã đổi. Tìm lại trước khi tải. |
| `503` | Peer gặp lỗi tạm thời khi mở file nguồn. |
