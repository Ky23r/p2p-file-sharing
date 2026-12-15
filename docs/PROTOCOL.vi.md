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
  65.537 byte trên control connection và 782 byte trên peer connection.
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
gồm ba chữ số. Riêng `SEARCH` thành công có thêm số lượng kết quả trên cùng
dòng. Server kiểm tra cú pháp trước khi kiểm tra
trạng thái đăng nhập. Nếu lệnh sai cú pháp hoặc không được hỗ trợ,
server trả `400` rồi tiếp tục nhận lệnh. Nếu dòng quá dài, server cố gửi
`400` rồi đóng kết nối. Nếu không tạo được phiên, server cố gửi `503`
rồi đóng kết nối.

Khi kết nối chưa có lệnh mới, server chờ byte đầu tiên của lệnh. Nếu gặp
EOF hoặc timeout trước khi đọc hết dòng lệnh đã bắt đầu, server bỏ phần
đã nhận và đóng kết nối mà không gửi response code.

### HELLO

`HELLO <id> <port>` khai báo ID và cổng lắng nghe của client.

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

`SHARE <id> <filename>` đăng ký chia sẻ tên file cho phiên hiện tại.

| Tình huống | Phản hồi |
| --- | --- |
| Client đã đăng nhập, ID khớp và server thêm tên file vào chỉ mục. | `200` |
| Phiên này đã chia sẻ tên file với cùng ID. Server giữ đúng một mục trong chỉ mục. | `200` |
| ID hoặc tên file không hợp lệ, hoặc số đối số không đúng. | `400` |
| Client gửi yêu cầu hợp lệ khi chưa đăng nhập. | `401` |
| Client đã đăng nhập nhưng ID trong yêu cầu không khớp ID của phiên. | `400` |
| Server gặp lỗi nội bộ khi thêm mục chia sẻ. | `500` |

Client lưu tên và đường dẫn của các file thông thường mà nó đọc được.
Khi đã đăng nhập, client gửi `SHARE` để đăng ký với server. Nếu người dùng
chọn một thư mục hoặc một file ở đường dẫn khác nhưng trùng tên với file
đã lưu trong danh sách, client từ chối ngay trên máy trước khi gửi
`SHARE`. Các client khác nhau có thể chia sẻ file cùng tên.

Client thử đọc một byte trước khi gửi `SHARE`. EOF ngay là hợp lệ với file
rỗng. Nếu `GET` đến trong lúc đang chờ phản hồi `SHARE` cho cùng tên, luồng
gửi chờ bằng biến điều kiện rồi kiểm tra lại trạng thái. Client không giữ
khóa chỉ mục trong lúc chờ mạng. Lần đăng ký đầu bị từ chối sẽ không mở
nguồn cho peer khác. Đăng ký lại bị từ chối vẫn giữ chia sẻ đã được chấp nhận.

### REPORT

`REPORT <owner-id> <filename>` báo một lần tải lỗi qua kết nối điều khiển.
`owner-id` lấy từ dòng tìm kiếm đã chọn hoặc từ ID của chính chủ file.
Server biết ID bên gửi qua phiên đăng nhập.

| Tình huống | Xử lý và phản hồi |
| --- | --- |
| Sai cú pháp, ID hoặc tên file | `400` |
| Chưa đăng nhập | `401` |
| Bên tải báo không kết nối được, hết hạn, peer trả lỗi hoặc luồng truyền dở | Ghi log, giữ danh sách nguồn và trả `200`. Một máy gặp lỗi chưa chứng minh nguồn đã mất. |
| Chủ file xác nhận nguồn mất, không đọc được hoặc đổi trong lúc truyền | Gỡ đúng tên của phiên chủ, ghi log và trả `200` kể cả khi mục đã được gỡ. |

Ví dụ, khi client 10 tải từ 20, cả hai có thể gửi `REPORT 20 a%20b.txt`.
Chỉ báo cáo từ phiên 20 rút mục. Thứ tự hai báo cáo không ảnh hưởng kết quả.
Trên máy chủ file, worker đánh dấu `pending` và báo cho luồng giám sát qua
`eventfd`. Một bộ đếm cục bộ giúp bỏ qua lỗi của worker từ lần chia sẻ cũ.
Luồng giám sát gửi báo cáo theo thứ tự với các lệnh của CLI trên cùng kết nối.
Đăng lại thành công xóa báo cáo cũ chưa gửi. Lỗi lưu trên máy tải hoặc thao
tác hủy không gây báo cáo. Mất phiên thì server dọn các mục của phiên.

### UNSHARE

`UNSHARE <filename>` gỡ tên file khỏi danh sách chia sẻ của phiên hiện tại.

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
12 127.0.0.1 9001
34 127.0.0.1 9002
```

Sau dòng trạng thái là đúng `count` dòng theo định dạng
`<id> <IPv4> <port>`. Server tìm theo tên file chính xác, bỏ qua client
đang tìm và sắp xếp kết quả theo ID tăng dần. Nếu không có kết quả, server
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
`GET <owner-id> <filename>`, ví dụ `GET 12 my%20notes.txt`. Mỗi kết nối
xử lý một yêu cầu. Peer đối chiếu ID đích trước khi mở tên trong danh sách
chia sẻ. ID giúp phát hiện cổng đã chuyển sang peer khác. Kết quả tìm kiếm
chọn chủ và tên. Nếu chủ cập nhật file trước khi mở, máy tải nhận bản hiện tại.

| Tình huống | Phản hồi |
| --- | --- |
| Peer mở được file đang chia sẻ. | `200`, theo sau là các frame dữ liệu. |
| ID đích, tên file, số đối số hoặc cú pháp dòng không hợp lệ. | `400` |
| Peer nhận lệnh khác `GET`. | `400` |
| Dòng yêu cầu vượt giới hạn của peer connection. | `400` |
| Tên chưa được chia sẻ, chưa được chấp nhận hoặc đã bị gỡ. | `404` |
| File đang được chia sẻ nhưng không còn trên đĩa hoặc không truy cập được. | `404` |
| ID đích khác ID của peer đang nghe cổng. Tìm lại để chọn đúng peer. | `409` |
| Lỗi tạm thời khi mở nguồn, đọc thông tin file hoặc tạo theo dõi `inotify`. | `503` |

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

Bên gửi giới hạn số byte đọc theo kích thước khi mở. Trong mỗi lượt tải,
Linux `inotify` theo dõi file qua `/proc/self/fd` để phát hiện cả lần ghi
cùng mốc thời gian. Trước khi phát `<end>`, peer kiểm tra sự kiện và đối
chiếu kích thước, mtime và ctime trên cùng file đang mở. Nếu nguồn
thay đổi hoặc đọc lỗi, peer đóng kết nối mà không báo hoàn tất. Bên nhận
đòi đủ từng payload và frame cuối. Giao thức không truyền checksum nên
không phát hiện được mọi trường hợp sai nội dung có cùng độ dài.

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

## Tóm tắt response code

### Control connection

| Response code | Tình huống |
| --- | --- |
| `200` | Yêu cầu thành công, kể cả khi `SEARCH` không có kết quả, `SHARE` được gửi lại hoặc mục cần `UNSHARE` đã được gỡ. |
| `400` | Lệnh sai cú pháp, không được hỗ trợ, quá dài hoặc vi phạm quy tắc giao thức, chẳng hạn gửi lại `HELLO` hoặc dùng sai ID. |
| `401` | Lệnh yêu cầu đăng nhập hoặc thông tin đăng nhập không đúng. |
| `409` | Username đã được đăng ký, client gửi `REGISTER` hoặc `LOGIN` khi đã đăng nhập, hoặc một phiên khác đang dùng ID đã khai báo khi `LOGIN`. |
| `500` | Server gặp lỗi nội bộ khi xử lý tài khoản, `SHARE` hoặc `SEARCH`. |
| `503` | Server không tạo được phiên điều khiển mới và đóng kết nối. |

### Peer connection

| Response code | Tình huống |
| --- | --- |
| `200` | Peer mở được file chia sẻ và bắt đầu gửi các frame. |
| `400` | Peer nhận `GET` không hợp lệ, lệnh không được hỗ trợ hoặc dòng yêu cầu quá dài. |
| `404` | File hiện không được chia sẻ, không còn trên đĩa hoặc không truy cập được. |
| `409` | ID peer khác ID đích trong yêu cầu. |
| `503` | Lỗi tạm thời khi mở nguồn, đọc thông tin file hoặc tạo theo dõi `inotify`. |
