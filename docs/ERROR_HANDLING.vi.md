# Xử lý lỗi

[English](ERROR_HANDLING.md)

[Giao thức P2P](PROTOCOL.vi.md) mô tả cú pháp lệnh, response code và định dạng
frame khi truyền file.

## Khởi động và lưu dữ liệu

| Tình huống | Cách xử lý |
| --- | --- |
| Địa chỉ, cổng hoặc tùy chọn không hợp lệ | Chương trình in thông báo lỗi rồi thoát. |
| Không mở được cổng lắng nghe hoặc không tạo được control connection | Chương trình báo lỗi socket rồi thoát. Nếu chỉ kết nối tới peer thất bại, client báo lỗi cho lần tải đó. |
| Chưa có `config.txt` | Client tạo và lưu một ID ngẫu nhiên 32 bit. |
| Không đọc được `config.txt` hoặc ID sai định dạng | Client báo lỗi, giữ nguyên file rồi thoát. |
| Chưa có `index.txt` | Client tạo và giữ chỗ cho catalog rỗng ngay khi khởi động. Nếu đích tải trùng đường dẫn này, hãy dùng `--downloads` riêng. |
| `index.txt` sai định dạng, không mở được an toàn hoặc đang bị tiến trình khác khóa | Client giữ nguyên file rồi thoát. |
| Cơ sở dữ liệu tài khoản không đọc được, sai định dạng, không mở được an toàn hoặc đang bị khóa | Server giữ nguyên cơ sở dữ liệu và báo lỗi khi khởi động. |
| Không mở được file log an toàn hoặc đường dẫn log trỏ tới cơ sở dữ liệu tài khoản | Server báo lỗi khi khởi động. Nếu lỗi ghi log xảy ra khi server đang chạy, server vẫn xử lý yêu cầu. |

## Control connection và tài khoản

| Tình huống | Cách xử lý |
| --- | --- |
| Một lần đọc từ socket chỉ nhận được một phần lệnh hoặc nhận nhiều lệnh cùng lúc | Bên nhận dùng bộ đệm để tách từng dòng kết thúc bằng CRLF. Server xử lý lệnh theo thứ tự nhận. |
| Lệnh sai cú pháp hoặc không được hỗ trợ | Server trả `400` rồi tiếp tục nhận lệnh trên cùng kết nối. |
| Dòng lệnh dài hơn 65.537 byte tính cả CRLF | Server ghi `command=UNKNOWN result=400 reason=LINE_TOO_LONG`, cố gửi `400` rồi đóng kết nối. |
| Server gặp EOF hoặc timeout sau 30 giây không nhận thêm dữ liệu khi đang đọc dở lệnh | Server bỏ lệnh đang đọc và đóng kết nối mà không gửi response code. Server giải phóng ID và gỡ các mục chia sẻ của phiên. |
| Phản hồi bị ngắt giữa chừng hoặc thao tác đọc/ghi bị lỗi | Bên phát hiện lỗi đóng kết nối. Server giải phóng ID và gỡ các mục chia sẻ của phiên. Client xóa kết quả tìm kiếm và ngừng nhận yêu cầu tải mới khi mất kết nối với server. |
| Client chưa gửi lệnh mới hoặc mất mạng | Server giữ kết nối mở khi client không gửi lệnh. Nếu TCP keepalive phát hiện mất kết nối, server giải phóng ID và xóa các mục chia sẻ. |
| Không tạo được phiên mới | Server cố gửi `503` rồi đóng kết nối vừa mở. |
| Thiếu phiên bản hoặc dùng phiên bản khác trong `HELLO` | Server trả `400`. Client báo kiểm tra phiên bản và dừng khởi động. Build lại cả hai đầu từ cùng nguồn. |
| Gửi lại `HELLO`, đăng nhập bằng thông tin hợp lệ khi chưa gửi `HELLO`, hoặc gửi `SHARE` với ID không khớp sau khi đăng nhập | Server trả `400` và giữ nguyên trạng thái phiên. |
| Username không tồn tại, sai mật khẩu hoặc dùng lệnh yêu cầu đăng nhập khi chưa đăng nhập | Server trả `401`. Client có thể sửa thông tin đăng nhập hoặc đăng nhập rồi gửi lại lệnh. |
| Đăng ký username đã tồn tại, hoặc gửi `REGISTER` hay `LOGIN` khi đã đăng nhập | Server trả `409` và giữ kết nối mở. |
| Thông tin đăng nhập đúng nhưng phiên khác đang dùng ID đã khai báo | Server trả `409` và giữ kết nối mở. Client đang ở trạng thái chưa đăng nhập sẽ báo trùng ID và có thể thử lại sau khi phiên kia giải phóng ID. |
| Lỗi nội bộ khi xử lý tài khoản, chia sẻ hoặc tìm kiếm | Server trả `500` và giữ kết nối mở. Đăng ký chỉ thành công sau khi dữ liệu tài khoản mới được đồng bộ xuống đĩa. |
| Phản hồi từ server sai định dạng, bị thiếu hoặc không phù hợp với lệnh đã gửi | Client bỏ phản hồi, xóa lựa chọn tìm kiếm và đóng control connection. |

## Chia sẻ và tìm kiếm

| Tình huống | Cách xử lý |
| --- | --- |
| Người dùng chọn một thư mục, một file không đọc được hoặc một file khác trùng tên đã lưu | Client từ chối trước khi gửi `SHARE` và giữ nguyên mục đã lưu, nếu có. |
| Ghi `index.txt` thất bại khi chia sẻ hoặc hủy chia sẻ | Client báo lỗi và giữ nguyên danh sách cùng trạng thái chia sẻ trước đó. |
| Lưu file để chia sẻ khi chưa đăng nhập hoặc server từ chối đăng ký lần đầu | Client giữ file trong danh sách chờ chia sẻ. Client có thể đăng ký lại ở lần đăng nhập tiếp theo hoặc khi người dùng chạy `share PATH` lần nữa. |
| Không thể đọc ổn định toàn bộ nguồn để tính SHA-256 | Client giữ mục trong catalog, báo lỗi và bỏ qua lần đăng ký. Sửa nguồn rồi chạy lại `share PATH`. |
| `SHARE` thành công nhưng `READY` bị từ chối | Client ngừng phục vụ phiên bản này. Thử lại `share PATH`. Mất phản hồi control sẽ đóng phiên và dọn chỉ mục. |
| Server từ chối `SHARE` lại cho một file vẫn đọc được và đang chia sẻ | Client giữ mục chia sẻ hiện có và tiếp tục phục vụ yêu cầu tải file đó. |
| Server từ chối `UNSHARE` sau khi client đã xóa file khỏi danh sách | Client báo lỗi và ngừng phục vụ yêu cầu tải mới cho file đó. Người dùng có thể chạy lại `unshare NAME` để gỡ mục trên server. Đăng xuất hoặc ngắt kết nối cũng gỡ mục. |
| Phản hồi `UNSHARE` bị mất sau khi client đã lưu thay đổi | Client đóng control connection bị lỗi. Khi đăng nhập lại, client đọc danh sách đã lưu, trong đó file này đã được gỡ. |
| Không có kết quả hoặc người dùng chọn sai số thứ tự | Client hiện `Found 0` nếu không tìm thấy file và từ chối số thứ tự không hợp lệ. Khi tìm lần mới hoặc kết thúc phiên, client xóa lựa chọn cũ. |
| Danh sách kết quả bị thiếu, có dòng sai định dạng, trùng lặp, sai thứ tự hoặc chứa chính client đang tìm | Client bỏ toàn bộ danh sách và đóng control connection. |

## Lỗi tải file

| Tình huống | Cách xử lý |
| --- | --- |
| Yêu cầu `GET` không hợp lệ | Peer gửi file cố trả `400` rồi đóng peer connection. |
| File chưa từng chia sẻ, đang chờ đăng ký, đã hủy chia sẻ, không còn trên đĩa hoặc không truy cập được | Peer cố trả `404` rồi đóng peer connection. |
| Gặp lỗi tạm thời khi mở file nguồn | Peer cố trả `503` rồi đóng peer connection. |
| Peer từ chối kết nối, xảy ra timeout, phản hồi sai định dạng hoặc kết nối đóng trước khi nhận đủ frame cuối | Client báo tải thất bại và xóa file tạm nếu có thể. |
| Cổng đang do ID khác dùng, `rev` cũ hoặc nguồn đã thay đổi trước `GET` | Peer trả `409`. Máy tải báo `STALE`, bỏ bản tạm và cần tìm lại. |
| Phát hiện nguồn thay đổi sau `200` | Peer đóng kết nối trước `<end>` và báo `SOURCE_CHANGED`. Máy tải bỏ bản tạm khi luồng thiếu frame cuối. |
| Số byte khác kết quả tìm hoặc SHA-256 sai dù đủ byte | Máy tải báo `TRANSFER` hoặc `INTEGRITY`, dọn bản tạm và giữ nguyên đích. |
| Không xóa được file tạm | Client ghi cảnh báo ra stderr, giữ kết quả chính. Kiểm tra quyền và file còn sót trong thư mục tương ứng. |
| File đích đã có hoặc gặp lỗi khi tạo, ghi, đồng bộ hay lưu file | Client báo lỗi, giữ nguyên file đích nếu đã có và xóa file tạm nếu có thể. |
| Người dùng ngắt hoặc thoát client | Client đóng socket, bật lại chế độ hiện ký tự khi gõ trên terminal nếu cần và dọn file tải dở nếu có thể. Các file đã tải xong được giữ lại. |
| Server dừng | Server đóng các kết nối đang hoạt động và xóa chỉ mục trong bộ nhớ. Các tài khoản đã lưu vẫn dùng được sau khi server khởi động lại. |

Theo [quy tắc REPORT](PROTOCOL.vi.md#report), bên tải chỉ báo lỗi từ
peer hoặc đường truyền khi phiên còn hoạt động. Server ghi nhận lỗi
của đúng mục. Chỉ chủ file báo `SOURCE_MISSING` hoặc `SOURCE_CHANGED`
mới làm server rút đúng lần chia sẻ đó. Việc phát hiện thực hiện khi mở
hoặc truyền file. Chủ file có thể dùng `share PATH` để công bố lại,
`unshare NAME` để gỡ hoặc đăng nhập lại để đăng lại file đọc được.
Người tải có thể chọn nguồn khác. Server tự gỡ toàn bộ mục của phiên khi
đăng xuất hoặc ngắt kết nối.
