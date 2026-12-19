# Giao thức chia sẻ file P2P

[English](PROTOCOL.md)

Server quản lý tài khoản, phiên đăng nhập và chỉ mục file chia sẻ qua
kết nối control dùng TCP/IPv4. Hai client truyền file trực tiếp qua một
kết nối peer riêng. Địa chỉ control mặc định là `127.0.0.1:9000` và cổng
peer mặc định là `9001`. Server và peer không gửi lời chào khi kết nối
thành công. Dữ liệu control được gửi dưới dạng plaintext.

Mỗi endpoint trong chỉ mục của server gồm ID client, địa chỉ IPv4 mà
server thấy trên kết nối control và cổng peer mà client khai báo.

```mermaid
sequenceDiagram
    participant A as Client chia sẻ file
    participant S as Server
    participant B as Client tải file
    A->>S: HELLO, REGISTER nếu cần, LOGIN
    B->>S: HELLO, LOGIN
    A->>S: SHARE id filename
    B->>S: SEARCH filename
    S-->>B: 200 count và các dòng endpoint
    B->>A: GET owner-id filename qua kết nối TCP riêng
    A-->>B: 200 và các frame đến frame cuối
```

Sơ đồ viết gọn các request và phản hồi. Các bảng và ví dụ cuối tài liệu
ghi cú pháp chính xác trên TCP.

## Định dạng thông điệp

- Request, mã phản hồi, dòng kết quả tìm kiếm và header của frame kết
  thúc bằng CRLF (`\r\n`). Các trường có nội dung, cách nhau đúng một
  dấu cách ASCII. Cấm dấu cách đầu hoặc cuối dòng, tab, CR giữa dòng,
  NUL và các byte ngoài `0x20–0x7E`. Tên lệnh không phân biệt hoa thường.
- TCP có thể tách hoặc gộp thông điệp. Giữ các byte chưa đọc và đọc dữ
  liệu nhị phân theo đúng độ dài đã khai báo.
- Dòng control dài tối đa **65.536 byte trước LF**, tính cả CR. Giới
  hạn trên kết nối peer là **781 byte trước LF**. Tính cả CRLF, hai giới hạn
  lần lượt là 65.537 và 782 byte. Giới hạn chỉ áp dụng cho dòng văn bản.
  LF đứng một mình trong giới hạn vẫn sai định dạng.
- Mỗi thao tác đọc hoặc ghi đang diễn ra có thời gian chờ 30 giây.
  Server không đặt timeout khi chờ byte đầu tiên của request tiếp theo.
  Kết nối control dùng TCP keepalive (rảnh 60 giây, cách 10 giây giữa
  các lần thăm dò, 3 lần thăm dò). Kết nối peer có timeout ngay khi
  chờ request đầu tiên. Client cũng chờ tối đa 30 giây cho thao tác mở
  kết nối TCP đang chờ trên cả hai kênh.

Thay mỗi trường trong dấu ngoặc góc bằng giá trị tương ứng. Riêng hai
thẻ frame `<data>` và `<end>` được gửi cả dấu ngoặc.

| Trường | Quy tắc kiểm tra |
| --- | --- |
| `id`, `owner-id` | Số thập phân không dấu, từ 0 đến 4.294.967.295. `owner-id` là ID bên gửi. |
| `port` | Số thập phân không dấu, từ 1 đến 65.535. |
| `username` | Một hoặc nhiều chữ cái ASCII, chữ số hoặc dấu gạch dưới. Phân biệt hoa thường. |
| `password` | Ít nhất tám byte trong khoảng `0x21–0x7E`. Phân biệt hoa thường. Tổng độ dài tên người dùng và mật khẩu tối đa 65.525 byte với `REGISTER` và 65.528 byte với `LOGIN`. |
| `filename` | Tên file không kèm đường dẫn (basename), dài 1–255 byte sau giải mã, phân biệt hoa thường. Cấm tên `.`, `..`, dấu `/`, dấu `\`, byte điều khiển ASCII và DEL. |

Trường số thập phân cho phép số 0 ở đầu và không có dấu. Với tên file,
gửi nguyên chữ cái ASCII, chữ số và `-._~`. Mã hóa mỗi byte hợp lệ còn
lại thành `%HH` bằng hex chữ hoa. Từ chối mã thoát còn thiếu, dùng hex
chữ thường, mã hóa byte phải giữ nguyên, để nguyên byte cần mã hóa,
hoặc giải mã thành byte bị cấm. Chỉ giải mã một lần. Không kiểm tra hay
chuẩn hóa Unicode. Tên đã mã hóa dài tối đa 765 byte.

## Kết nối control

Trên mỗi kết nối, server xử lý request theo thứ tự nhận, kể cả khi
client gửi nhiều lệnh liên tiếp. Server gửi hết response cho lệnh trước
rồi mới gửi response cho lệnh sau. Khi phiên đã sẵn sàng, server chỉ
gửi response cho request đã nhận. Response có dạng `<code>\r\n`,
ngoại trừ `SEARCH` thành công. Client chờ nhận đủ response trước khi
gửi request mới, kể cả khi gửi báo cáo nền. Nếu không mở được kết nối
TCP thì không có mã phản hồi giao thức.

| Response | Khi nào server trả về |
| --- | --- |
| `400` | Dòng vượt 65.536 byte trước LF, kể cả khi LF chưa tới. Server cố gửi mã rồi đóng kết nối. |
| `400` | Dòng trong giới hạn nhưng rỗng, chỉ kết thúc bằng LF, có ký tự hoặc dấu cách sai, hoặc dùng lệnh không hỗ trợ trên kết nối control, kể cả `GET`. Server giữ kết nối. |
| Không có response | Server gặp EOF, timeout hoặc lỗi đọc trước khi nhận đủ request. Server đóng kết nối. Lỗi cấp phát bộ đệm dòng cũng làm đóng kết nối. |
| `503` | Server đã chấp nhận kết nối TCP nhưng lỗi thiết lập socket, tạo phiên hoặc khởi động worker. Server cố gửi mã rồi đóng kết nối. Mã có thể đến trước request đầu tiên. |
| Có thể chỉ nhận được một phần response | Server gặp lỗi trong khi gửi response và đóng kết nối. |

Kết nối mới chưa đăng nhập và chưa đăng ký endpoint. `HELLO` thành
công lưu endpoint. `LOGIN` thành công kích hoạt endpoint và giữ riêng
ID. `LOGOUT` giải phóng ID, gỡ các mục chia sẻ của kết nối và giữ lại
endpoint. Khi phát hiện mất kết nối, server xóa cả endpoint. Server
thực hiện thay đổi trước khi trả lời, nên tài khoản có thể đã được tạo
dù client mất response đăng ký.

Sau khi áp dụng quy tắc định dạng dòng ở trên, đọc bảng của từng request
từ trên xuống và lấy **dòng đầu tiên khớp điều kiện**. Bên nhận kiểm
tra số lượng và định dạng đối số trước khi xét đăng nhập hoặc so sánh
ID. Nếu request trên kết nối control bị từ chối mà kết nối vẫn mở,
server giữ nguyên phiên và các mục chia sẻ. Trong cột **Response**, mã
hoặc mẫu thông điệp in kiểu chữ code là phần gửi qua TCP trước CRLF.
Phần chữ giải thích khi nào trả response đó và xử lý ra sao.

### HELLO — Khai báo ID và cổng lắng nghe

**Request** `HELLO <id> <port>`

`id` là ID của client. `port` là cổng TCP mà client mở để nhận request
tải file. Server lấy địa chỉ IPv4 từ kết nối control. Bước này chưa giữ
riêng ID và không kiểm tra cổng có truy cập được hay không.

| Response | Khi nào server trả về |
| --- | --- |
| `400` | Request thiếu hoặc thừa đối số, hoặc có giá trị sai. ID và cổng phải là số thập phân không dấu. ID từ 0 đến 4.294.967.295, cổng từ 1 đến 65.535. |
| `400` | Client đã gửi `HELLO` thành công trên kết nối này. Server giữ endpoint cũ, kể cả khi client đã đăng xuất hoặc gửi lại đúng ID và cổng cũ. |
| `200` | Đây là lần đầu client gửi `HELLO` hợp lệ trên kết nối này. Server lưu địa chỉ, ID và cổng. Client vẫn chưa đăng nhập. |

### REGISTER — Tạo tài khoản

**Request** `REGISTER <username> <password>`

`username` và `password` là tên đăng nhập và mật khẩu cho tài khoản
mới. Client có thể đăng ký trước khi gửi `HELLO`.

| Response | Khi nào server trả về |
| --- | --- |
| `400` | Request thiếu hoặc thừa đối số, username chứa ký tự không hợp lệ, hoặc password sai quy tắc về độ dài hay ký tự. |
| `409` | Client đã đăng nhập trên kết nối này. Server giữ phiên hiện tại và bỏ qua bước kiểm tra username gửi lên có còn trống hay không. |
| `500` | Server không dùng được kho tài khoản ngay ở lần kiểm tra đầu. |
| `409` | Username đã được đăng ký ở lần kiểm tra đầu. |
| `500` | Server không cấp phát được bản ghi tài khoản, không tạo được salt hoặc không hash được password. |
| `500` | Server kiểm tra lại trước khi lưu bản ghi và thấy kho tài khoản không dùng được. |
| `409` | Một request khác đã đăng ký cùng username trong lúc server chuẩn bị bản ghi này. |
| `500` | Server không thêm hoặc không đồng bộ được bản ghi mới. Nếu lỗi xảy ra khi ghi hoặc đồng bộ, server cố hoàn tác lần ghi. Nếu hoàn tác cũng lỗi, các request tài khoản sau đó truy cập kho trả `500`. |
| `200` | Server đã tạo tài khoản và đồng bộ xuống đĩa. Client vẫn chưa đăng nhập. |

Server kiểm tra file tài khoản còn khớp với database đã nạp. Khi phát hiện
file bị sửa hoặc bị thay từ bên ngoài, các thao tác tài khoản truy cập kho
trả `500` cho đến khi khởi động lại. Dừng server trước khi sửa hoặc thay database.

### LOGIN — Đăng nhập

**Request** `LOGIN <username> <password>`

`username` và `password` là thông tin đăng nhập của tài khoản đã có.
Client phải có một lần `HELLO` thành công trên cùng kết nối để đăng
nhập được. Server kiểm tra thông tin đăng nhập trước khi xét điều kiện
này.

| Response | Khi nào server trả về |
| --- | --- |
| `400` | Request thiếu hoặc thừa đối số, username chứa ký tự không hợp lệ, hoặc password sai quy tắc về độ dài hay ký tự. |
| `409` | Client đã đăng nhập trên kết nối này, bất kể thông tin đăng nhập vừa gửi là gì. |
| `500` | Server không dùng được kho tài khoản hoặc lỗi khi hash password để xác thực. |
| `401` | Username không tồn tại hoặc password không đúng. |
| `400` | Thông tin đăng nhập đúng nhưng client chưa gửi `HELLO` thành công trên kết nối này. |
| `409` | Thông tin đăng nhập đúng nhưng ID mà client đã khai báo đang được một kết nối khác dùng để đăng nhập. Client có thể thử lại khi ID đó được giải phóng. |
| `200` | Thông tin đăng nhập đúng, client đã khai báo endpoint và ID chưa được dùng. Server kích hoạt endpoint và giữ riêng ID. |

Cùng một tài khoản có thể đăng nhập trên nhiều kết nối nếu mỗi kết nối
dùng một ID khác nhau. Trước khi gửi yêu cầu đăng nhập, client đọc lại danh
mục đã lưu. Nếu không đọc được danh mục, client báo lỗi cục bộ và vẫn chưa
đăng nhập. Sau khi nhận `200`, client gửi lại `SHARE` cho từng file còn đọc
được. Danh sách chia sẻ của phiên trên server ban đầu rỗng.

### LOGOUT — Đăng xuất

**Request** `LOGOUT`

Lệnh không có đối số. Lệnh kết thúc phiên đăng nhập trên kết nối này.

| Response | Khi nào server trả về |
| --- | --- |
| `400` | Client gửi kèm đối số với `LOGOUT`. |
| `401` | Client chưa đăng nhập trên kết nối này. |
| `200` | Client đang đăng nhập. Server giải phóng ID và gỡ các mục chia sẻ của kết nối. Server giữ socket và endpoint đã khai báo qua `HELLO` để client có thể đăng nhập lại. |

Sau `200`, client xóa kết quả tìm kiếm và chuyển các file đã lưu về
trạng thái chờ chia sẻ. Phiên và file chia sẻ của các kết nối khác
được giữ nguyên.

### SHARE — Đăng ký chia sẻ file

**Request** `SHARE <id> <filename>`

`id` phải là ID của client đã được kích hoạt khi đăng nhập.
`filename` là tên file đã mã hóa, không kèm đường dẫn. Server đăng ký
tên file với endpoint của kết nối này. Nhiều client có thể chia sẻ
cùng tên.

| Response | Khi nào server trả về |
| --- | --- |
| `400` | Request thiếu hoặc thừa đối số, ID không hợp lệ, hoặc tên file mã hóa sai. |
| `401` | Các đối số hợp lệ nhưng client chưa đăng nhập. Server kiểm tra điều này trước khi so sánh ID. |
| `400` | Client đã đăng nhập nhưng ID gửi lên khác ID đang hoạt động của kết nối này. |
| `200` | Kết nối này đã chia sẻ đúng tên file đó. Server giữ một mục duy nhất. |
| `500` | Server không cấp phát được mục chia sẻ mới. |
| `200` | Server đã thêm tên file vào danh sách chia sẻ của kết nối này. |

CLI lưu đường dẫn sau khi phân giải và dùng tên file cuối đường dẫn.
Khi đã đăng nhập, client đọc thử một byte từ đường dẫn đó trước khi gửi
`SHARE`. File có kích thước 0 phải trả EOF ngay. Với kích thước lớn
hơn 0, client phải đọc được một byte. Mục mới chỉ phục vụ tải sau khi nhận
`200`. Khi kết nối control còn hoạt động, việc server từ chối gửi lại
`SHARE` không tự gỡ mục đã chia sẻ trước đó. Server không kiểm tra file
trên máy client.

<a name="report"></a>

### REPORT — Báo lỗi truyền file

**Request** `REPORT <owner-id> <filename>`

`owner-id` là ID của client dự kiến gửi file. `filename` là tên file
đã mã hóa liên quan đến lỗi. Server xác định ai gửi báo cáo dựa vào
phiên trên kết nối control.

| Response | Khi nào server trả về |
| --- | --- |
| `400` | Request thiếu hoặc thừa đối số, ID chủ file không hợp lệ, hoặc tên file mã hóa sai. |
| `401` | Các đối số hợp lệ nhưng client gửi báo cáo chưa đăng nhập. |
| `200` | ID chủ file trong request khác ID của client gửi báo cáo. Server giữ nguyên các mục chia sẻ, kể cả khi không tìm thấy chủ file hoặc tên file đó. |
| `200` | Client báo lỗi bằng ID của chính mình. Server gỡ mục chia sẻ khớp tên của client đó nếu có. Nếu mục đã được gỡ trước đó, server vẫn trả `200`. |

Server chấp nhận báo cáo dù trước đó client chưa gửi `SEARCH` hay `GET`.
Server cố ghi log cho báo cáo hợp lệ. Lỗi ghi log không ảnh hưởng đến
response hoặc danh sách chia sẻ.

### UNSHARE — Hủy chia sẻ file

**Request** `UNSHARE <filename>`

`filename` là tên file đã mã hóa cần gỡ khỏi danh sách chia sẻ của kết
nối gửi request.

| Response | Khi nào server trả về |
| --- | --- |
| `400` | Request thiếu hoặc thừa đối số, hoặc tên file mã hóa sai. |
| `401` | Tên file hợp lệ nhưng client chưa đăng nhập. |
| `200` | Kết nối này có chia sẻ đúng tên file. Server gỡ mục của kết nối này. |
| `200` | Client đã đăng nhập nhưng kết nối này không chia sẻ tên file đó. Server không có mục nào để gỡ trên kết nối này. Các mục chia sẻ của client khác được giữ nguyên. |

Lệnh `unshare NAME` trên CLI xóa mục đã lưu trước. Client chỉ gửi `UNSHARE`
qua TCP khi đang đăng nhập. Một lần chạy lại `share PATH` thất bại cũng có
thể dẫn đến `UNSHARE` nếu nguồn đã lưu của tên file đó không còn là file
thường có thể đọc. Client giữ mục này ở trạng thái `pending` để khôi phục.
Client cũng kiểm tra các nguồn đang chia sẻ trong nền và xếp `REPORT` của
chủ file khi phát hiện nguồn không khả dụng. Client ngừng phục vụ yêu cầu
tải mới cho file đã gỡ. Nếu server từ chối `UNSHARE`, mục trên server có thể
còn đến khi gỡ thành công, đăng xuất hoặc ngắt kết nối.

### SEARCH — Tìm client đang chia sẻ file

**Request** `SEARCH <filename>`

`filename` là tên file đã mã hóa cần tìm. Server chỉ xét các file do
**những client khác đang đăng nhập** đăng ký chia sẻ. Tên file phải
khớp chính xác, kể cả chữ hoa và chữ thường. Server bỏ qua kết nối
đã gửi request tìm kiếm.

| Response | Khi nào server trả về |
| --- | --- |
| `400` | Request thiếu hoặc thừa đối số, hoặc tên file mã hóa sai. |
| `401` | Tên file hợp lệ nhưng client chưa đăng nhập. |
| `500` | Server tìm thấy ít nhất một peer khớp tên nhưng không cấp phát được danh sách kết quả. |
| `200 0` | Không tìm thấy client nào khác đang đăng nhập và chia sẻ đúng tên file. Server cũng trả dòng này nếu chỉ chính client tìm kiếm chia sẻ file đó. |
| `200 <count>` và `count` dòng kết quả | Server tìm thấy ít nhất một peer khớp tên và đã tạo được danh sách kết quả. |

Trong dòng `200 <count>\r\n`, `200` cho biết tìm kiếm thành công và
`count` là số dòng kết quả theo sau. Nếu số lượng là 0 thì response
kết thúc ngay tại dòng đó. Khi lỗi, server chỉ gửi mã số kèm CRLF.

Mỗi dòng kết quả có dạng `<id> <IPv4> <port>\r\n`. `id` là ID của
peer, `IPv4` là địa chỉ nguồn của kết nối control của peer, và `port` là
cổng lắng nghe đã khai báo. Địa chỉ `IPv4` gồm bốn số thập phân từ 0 đến
255, ngăn cách bằng dấu chấm. Mỗi số không có chữ số 0 thừa ở đầu.
Số lượng là số thập phân không dấu từ 0 đến 4.294.967.295. Server lấy danh
sách tại một thời điểm, xếp
các dòng theo giá trị ID tăng dần và chỉ trả một dòng cho mỗi peer
khớp. Peer có thể ngừng chia sẻ sau khi server đã lập danh sách.

Client xóa danh sách cũ trước lần tìm kiếm mới. Client đóng kết nối
control nếu nhận `200` thiếu số đếm, số đếm không hợp lệ, danh sách
quá lớn để lưu, hoặc dòng kết quả sai hay thiếu. Client kiểm tra địa
chỉ IP và cổng, từ chối ID của chính mình, ID trùng hay sai thứ tự,
rồi đánh số các kết quả hợp lệ từ 1.

## Kết nối peer

### GET — Tải file từ một peer

**Request** `GET <owner-id> <filename>`

`owner-id` là ID của bên gửi lấy từ dòng kết quả tìm kiếm đã chọn.
`filename` là tên file đã mã hóa cần tải. Bên tải gửi request đến địa
chỉ và cổng trên dòng đó. Bên gửi xử lý một request trên mỗi kết nối
peer.

Các tên như `ENODATA` là lỗi nội bộ của Linux mà bên gửi dựa vào để
chọn mã phản hồi. Bên tải nhận mã số ghi trong cột **Response**.

| Response | Khi nào peer trả về |
| --- | --- |
| Không có response | Không thiết lập được socket peer đã chấp nhận. Peer đóng socket. |
| `400` | Request vượt 781 byte trước LF, kể cả khi LF chưa tới. Peer cố gửi mã rồi đóng socket. |
| Không có response | Peer gặp EOF, timeout hoặc lỗi đọc trước khi nhận đủ request. Peer đóng socket. Lỗi cấp phát bộ đệm dòng cũng làm đóng socket. |
| `400` | Dòng chỉ kết thúc bằng LF hoặc sai định dạng, dùng lệnh khác `GET`, thiếu hoặc thừa đối số, ID chủ file không hợp lệ, hoặc tên file mã hóa sai. |
| `409` | Request hợp lệ nhưng ID gửi lên khác ID của bên gửi file. Peer kiểm tra ID trước khi tra tên file, kể cả khi bên gửi chưa đăng nhập. |
| `404` | Tên file không có mục chia sẻ local đang hoạt động. Điều này bao gồm mục còn chờ chia sẻ, mục đã bị gỡ và trường hợp bên gửi chưa đăng nhập. Thao tác mở file trả `ENODATA` cũng trả mã này và giữ nguyên trạng thái chia sẻ. |
| `404` | Peer không mở được file đã chia sẻ dưới dạng file thường có thể đọc. File bị mất, đường dẫn sai, thành phần cuối là symlink, bị từ chối truy cập hoặc nguồn không phải file thường thuộc trường hợp này nếu bước mở hoặc kiểm tra trả `ENOENT`, `ENOTDIR`, `ELOOP`, `EINVAL`, `EACCES` hoặc `EPERM`. Nếu mục gặp lỗi vẫn khớp với lần chia sẻ hiện tại, peer chuyển mục về trạng thái chờ và xếp `REPORT` của chủ file để gửi. |
| `503` | Không mở hoặc kiểm tra được file vì lý do khác, hoặc lỗi khi chuẩn bị truyền file đã mở. Bước chuẩn bị gồm tạo bộ theo dõi file, khởi tạo phép băm cục bộ và đọc lại metadata để lấy kích thước ban đầu không âm. Mục chia sẻ vẫn hoạt động. |
| `200` rồi đến các frame dữ liệu | Bên gửi đã mở file, tạo bộ theo dõi, khởi tạo phép băm và lấy được kích thước ban đầu. Peer bắt đầu truyền file. |

Với các mã lỗi, bên gửi cố gửi mã rồi đóng socket. Khi lỗi nguồn làm
mục chia sẻ chuyển về trạng thái chờ, chủ file gửi `REPORT` riêng qua
kết nối control. Response `404` không chờ báo cáo hoàn tất.

Bên gửi mở file hiện tại ở đường dẫn đã lưu. Nếu `SHARE` cho tên file
đó đang chờ response, `GET` đợi rồi kiểm tra lại trạng thái chia sẻ.
Sau khi đăng xuất, hủy chia sẻ hoặc mất kết nối control, bên gửi
ngừng mở file cho request mới. Nếu file đã được mở, nó có thể tiếp
tục được truyền khi client còn chạy.

### Frame dữ liệu

Sau `200\r\n`, bên gửi có thể gửi ngay frame cuối hoặc gửi một hay
nhiều frame dữ liệu trước đó. Lượt truyền hoàn chỉnh luôn kết thúc
bằng đúng một frame cuối. Hai thẻ `<data>` và `<end>` được gửi nguyên
văn và phân biệt hoa thường.

| Header | Payload ngay sau CRLF |
| --- | --- |
| `<data> <length>\r\n` | Từ 1 đến 65.536 byte. Có frame tiếp theo. |
| `<end> <length>\r\n` | Từ 0 đến 65.536 byte. Kết thúc truyền. File rỗng chỉ có frame này với độ dài 0. |

`length` là số thập phân không dấu. Payload có thể chứa bất kỳ byte
nào. Không có ký tự phân cách sau payload, trường tổng kích thước,
checksum hay ACK. Peer kiểm thử có thể gửi toàn bộ nội dung trong các
frame dữ liệu rồi kết thúc bằng `<end> 0\r\n`. Client gửi tối đa kích
thước ban đầu của file và đặt khối byte cuối vào frame cuối. Kích thước
mỗi frame có thể thay đổi khi lần đọc trả về ít byte hơn số byte yêu cầu.
Với kích thước ban đầu bằng 0, thao tác đọc thử một byte phải trả EOF.
Bên gửi đóng socket sau payload cuối.

Trước `<end>`, bên gửi tính SHA-256 của dữ liệu truyền, kể cả khối cuối
đang giữ trong bộ đệm, rồi so với SHA-256 tính khi đọc lại cùng file
đang mở. Cả hai giá trị chỉ dùng cục bộ. Lượt đọc lại chậm có thể vượt
thời gian chờ đọc 30 giây của bên tải. Cần giữ nguồn ổn định trong lúc
truyền vì các bước này không tạo ảnh chụp nguyên tử của file.

Sau `200`, nếu lỗi thì đóng socket và không gửi thêm mã. Lỗi đọc nguồn,
EOF quá sớm hoặc đọc được dữ liệu từ file có kích thước 0 làm mục
chia sẻ trở về trạng thái chờ. Kết quả băm khác nhau, sự kiện `inotify`
đang chờ hoặc thay đổi kích thước, mtime hay ctime phát hiện ở bước
kiểm tra cuối cũng có kết quả đó. Nếu thao tác tính giá trị băm,
đọc metadata cuối, kiểm tra bộ theo dõi hoặc ghi socket thất bại,
bên gửi dừng truyền và giữ mục chia sẻ. Mục chuyển về trạng thái chờ
vẫn nằm trong danh mục local. Bên gửi xếp `REPORT` của chủ file để gửi
khi còn kết nối. Lượt truyền cũ không thể hủy lần chia sẻ mới hơn cho
cùng tên.

### Hoàn tất tải và xử lý lỗi ở client

- Với response từ peer, `404` cho biết file không tải được, `409` cho
  biết endpoint đã chọn có ID chủ khác, còn `400` hoặc `503` là lỗi
  truyền. Mã ngoài dự kiến, frame sai, EOF hoặc timeout trước khi đủ
  payload của frame cuối đều làm tải thất bại.
- Trước khi kết nối peer, bên tải từ chối đích trùng đường dẫn file
  cấu hình, danh mục hoặc file khóa của danh mục, kể cả khi file đã mất.
  Tên giống nhau trong thư mục khác vẫn được phép.
- Client ghi vào file tạm và lưu dưới tên yêu cầu sau khi nhận đủ payload
  của frame cuối và đồng bộ file. Client không chờ EOF và giữ nguyên file
  đích đã tồn tại. Trên hệ thống file Linux hỗ trợ `O_TMPFILE`, file tải dở
  không có tên trong thư mục nên hệ điều hành tự thu hồi khi client thoát.
  Hệ thống file khác dùng file tạm có tên. Client cố xóa file này khi gặp
  lỗi hoặc dừng bình thường. Dừng cưỡng bức có thể để lại file tạm loại này.
- Bên tải cố gửi `REPORT` khi lỗi kết nối peer, timeout hoặc lỗi
  truyền từ phía peer nếu phiên control còn dùng được. Hủy tải, lỗi
  file local và lỗi kết nối peer `EMFILE`, `ENFILE`,
  `ENOMEM` hay `ENOBUFS` không phát sinh báo cáo. Client không tự thử
  lại.
- Response trên kết nối control sai, thiếu hoặc ngoài dự kiến làm đóng kết nối,
  xóa kết quả tìm kiếm và ngừng lượt gửi mới. Khởi động cần `HELLO`
  nhận `200`. `REPORT` chỉ chấp nhận `200` đơn lẻ. Sau lỗi khởi động
  hoặc mất kết nối control, cần khởi động lại client để kết nối lại.

## Ví dụ trao đổi thông điệp

Bên gửi có file đọc được tên `my notes.txt` chứa đúng năm byte `hello`.
Hai client kết nối tới server từ `127.0.0.1`, dùng chung tài khoản và có
ID khác nhau. Mỗi dòng ghi đầy đủ các byte của request và response.
Kết nối peer chỉ mở khi thực hiện `GET`.

| Kết nối | Request | Response |
| --- | --- | --- |
| Bên gửi → server | `HELLO 20 9020\r\n` | `200\r\n` |
| Bên gửi → server | `REGISTER alice Pass1234\r\n` | `200\r\n` |
| Bên gửi → server | `LOGIN alice Pass1234\r\n` | `200\r\n` |
| Bên gửi → server | `SHARE 20 my%20notes.txt\r\n` | `200\r\n` |
| Bên tải → server | `HELLO 10 9010\r\n` | `200\r\n` |
| Bên tải → server | `LOGIN alice Pass1234\r\n` | `200\r\n` |
| Bên tải → server | `SEARCH my%20notes.txt\r\n` | `200 1\r\n20 127.0.0.1 9020\r\n` |
| Bên tải → `127.0.0.1:9020` | `GET 20 my%20notes.txt\r\n` | `200\r\n<end> 5\r\nhello` |
