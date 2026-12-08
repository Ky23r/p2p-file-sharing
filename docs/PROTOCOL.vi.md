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
| Thông tin đăng nhập đúng nhưng phiên khác đang dùng ID đã khai báo. | `400` |
| Server gặp lỗi nội bộ khi xác thực. | `500` |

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
chỉ trả `200 0`. Nếu gặp lỗi khi tìm, server chỉ trả một dòng mã phản hồi.

Khi tìm lần mới, client xóa lựa chọn cũ. Client chỉ hiển thị kết quả sau
khi nhận đủ và kiểm tra tất cả các dòng. Nếu phản hồi sai định dạng hoặc
bị thiếu, client đóng control connection. Kết quả phản ánh chỉ mục tại
thời điểm tìm kiếm. Đến lúc tải, peer có thể đã ngắt kết nối hoặc file
có thể đã bị gỡ.

## Tải file qua peer connection

### GET

Client tải file kết nối trực tiếp tới peer được chọn và gửi
`GET <filename>`. Mỗi kết nối xử lý một yêu cầu. Peer gửi file chỉ tìm
trong danh sách các file đang chia sẻ.

| Tình huống | Phản hồi |
| --- | --- |
| Peer mở được file đang chia sẻ. | `200`, theo sau là các frame dữ liệu. |
| Tên file, số đối số hoặc cú pháp dòng không hợp lệ. | `400` |
| Peer nhận lệnh khác `GET`. | `400` |
| Dòng yêu cầu vượt giới hạn của peer connection. | `400` |
| Tên file đã bị gỡ khỏi danh sách chia sẻ. | `404` |
| File đang được chia sẻ nhưng không còn trên đĩa hoặc không truy cập được. | `404` |
| Peer gặp lỗi tạm thời khi mở file nguồn. | `503` |

Khi gặp lỗi, peer cố gửi mã phản hồi rồi đóng kết nối. Nếu gặp EOF hoặc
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

## Tóm tắt mã phản hồi

### Control connection

| Mã | Khi nào server trả mã này | Vì sao dùng chung mã |
| --- | --- | --- |
| `200` | Yêu cầu thành công, kể cả khi `SEARCH` không có kết quả, `SHARE` được gửi lại hoặc mục cần `UNSHARE` đã được gỡ. | Yêu cầu đã đạt kết quả mong muốn. Dữ liệu theo sau tùy vào lệnh, chẳng hạn `SEARCH` trả số lượng và các dòng kết quả tương ứng. |
| `400` | Lệnh sai cú pháp, không được hỗ trợ, quá dài hoặc vi phạm quy tắc giao thức, chẳng hạn gửi lại `HELLO` hoặc dùng sai ID. | Server không thể xử lý yêu cầu như đã gửi. Client cần sửa đầu vào hoặc đáp ứng điều kiện của lệnh trước khi thử lại. Nếu dòng quá dài, server đóng kết nối sau khi cố gửi mã. |
| `401` | Lệnh yêu cầu đăng nhập hoặc thông tin đăng nhập không đúng. | Client cần đăng nhập hoặc sửa thông tin đăng nhập. Login dùng cùng một mã khi username không tồn tại hoặc mật khẩu sai, để phản hồi không chỉ ra thông tin nào sai. |
| `409` | Username đã được đăng ký, hoặc client gửi `REGISTER` hay `LOGIN` khi đã đăng nhập. | Yêu cầu đúng cú pháp nhưng xung đột với trạng thái tài khoản hoặc phiên hiện tại. Tùy lệnh, client có thể chọn username khác hoặc đăng xuất trước khi thử lại. |
| `500` | Server gặp lỗi nội bộ khi xử lý tài khoản, `SHARE` hoặc `SEARCH`. | Lỗi phát sinh trong quá trình server xử lý yêu cầu. Client có thể báo lỗi server bằng cùng một mã và tiếp tục dùng control connection. |
| `503` | Server không tạo được phiên điều khiển mới và đóng kết nối. | Lỗi xảy ra trước khi server có thể phục vụ yêu cầu trên phiên mới. Client cần mở kết nối khác nếu muốn thử lại. |

### Peer connection

| Mã | Khi nào peer trả mã này | Vì sao dùng chung mã |
| --- | --- | --- |
| `200` | Peer mở được file chia sẻ và bắt đầu gửi các frame. | File rỗng và file có dữ liệu dùng cùng định dạng truyền. Client tải file đọc các frame cho đến khi nhận đủ frame cuối. |
| `400` | Peer nhận `GET` không hợp lệ, lệnh không được hỗ trợ hoặc dòng yêu cầu quá dài. | Peer không thể bắt đầu truyền file từ yêu cầu đó. Trong cả ba trường hợp, peer cố gửi cùng một mã lỗi rồi đóng kết nối. |
| `404` | File đã bị hủy chia sẻ, không còn trên đĩa hoặc không truy cập được. | Client báo file không tải được từ peer này. Người dùng có thể chọn peer khác trong kết quả tìm kiếm. |
| `503` | Peer gặp lỗi tạm thời khi mở file nguồn. | Peer tạm thời không phục vụ được yêu cầu. Client có thể thử lại sau hoặc chọn peer khác. |
