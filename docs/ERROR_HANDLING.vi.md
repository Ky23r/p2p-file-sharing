# Xử lý lỗi

[English](ERROR_HANDLING.md)

[Giao thức P2P](PROTOCOL.vi.md) mô tả cú pháp lệnh, mã phản hồi và định dạng
frame khi truyền file.

## Khởi động và lưu dữ liệu

| Tình huống | Cách xử lý |
| --- | --- |
| Địa chỉ, cổng hoặc tùy chọn không hợp lệ | Chương trình in thông báo lỗi rồi thoát. |
| Không mở được cổng lắng nghe, hoặc client không kết nối được với server hay không hoàn tất được `HELLO` | Chương trình báo lỗi rồi thoát. |
| Chưa có `config.txt` | Client tạo và lưu một ID ngẫu nhiên 32 bit. |
| Không đọc được `config.txt` hoặc ID sai định dạng | Client báo lỗi, giữ nguyên file rồi thoát. |
| Chưa có `index.txt` | Client tạo và giữ chỗ cho danh mục rỗng ngay khi khởi động. Nếu đích tải trùng đường dẫn này, hãy dùng `--downloads` riêng. |
| `index.txt` sai định dạng, không mở được an toàn hoặc đang bị tiến trình khác khóa | Client giữ nguyên file rồi thoát. |
| Cơ sở dữ liệu tài khoản không đọc được, sai định dạng, không mở được an toàn hoặc đang bị khóa | Server giữ nguyên cơ sở dữ liệu và báo lỗi khi khởi động. |
| Không mở được file log an toàn hoặc đường dẫn log trỏ tới cơ sở dữ liệu tài khoản | Server báo lỗi khi khởi động. Nếu lỗi ghi log xảy ra khi server đang chạy, server vẫn xử lý yêu cầu. |

## Kết nối control và tài khoản

| Tình huống | Cách xử lý |
| --- | --- |
| Một lần đọc từ socket chỉ nhận được một phần lệnh hoặc nhận nhiều lệnh cùng lúc | Bên nhận dùng bộ đệm để tách từng dòng kết thúc bằng CRLF. Server xử lý lệnh theo thứ tự nhận. |
| Lệnh trong giới hạn dòng nhưng sai cú pháp hoặc không được hỗ trợ | Server trả `400` rồi tiếp tục nhận lệnh trên cùng kết nối. |
| Dòng control vượt 65.536 byte trước LF, tính cả CR nếu có | Server ghi `command=UNKNOWN result=400 reason=LINE_TOO_LONG`, cố gửi `400` rồi đóng kết nối. Quy tắc này áp dụng cả khi LF chưa tới. |
| EOF, timeout đọc 30 giây hoặc lỗi đọc khác trước khi nhận đủ lệnh | Server bỏ lệnh đang đọc và đóng kết nối mà không gửi mã phản hồi. Server giải phóng ID và gỡ các mục chia sẻ của phiên. |
| Phản hồi bị ngắt giữa chừng hoặc thao tác đọc/ghi bị lỗi | Bên phát hiện lỗi đóng kết nối. Server giải phóng ID và gỡ các mục chia sẻ của phiên. Client xóa kết quả tìm kiếm và ngừng nhận yêu cầu tải mới khi mất kết nối với server. |
| Client chưa gửi lệnh mới hoặc mất mạng | Server giữ kết nối mở khi client không gửi lệnh. Nếu TCP keepalive phát hiện mất kết nối, server giải phóng ID và xóa các mục chia sẻ. |
| Đã chấp nhận kết nối TCP nhưng không tạo được phiên control | Server cố gửi `503` rồi đóng kết nối. |
| Gửi lại `HELLO`, đăng nhập bằng thông tin hợp lệ khi chưa gửi `HELLO`, hoặc gửi `SHARE` với ID không khớp sau khi đăng nhập | Server trả `400` và giữ nguyên trạng thái phiên. |
| Username không tồn tại, sai mật khẩu hoặc dùng lệnh yêu cầu đăng nhập khi chưa đăng nhập | Server trả `401`. Client có thể sửa thông tin đăng nhập hoặc đăng nhập rồi gửi lại lệnh. |
| Đăng ký username đã tồn tại, hoặc gửi `REGISTER` hay `LOGIN` khi đã đăng nhập | Server trả `409` và giữ kết nối mở. |
| Thông tin đăng nhập đúng nhưng phiên khác đang dùng ID đã khai báo | Server trả `409` và giữ kết nối mở. Client đang ở trạng thái chưa đăng nhập sẽ báo trùng ID và có thể thử lại sau khi phiên kia giải phóng ID. |
| Lỗi nội bộ khi xử lý tài khoản, chia sẻ hoặc tìm kiếm | Server trả `500` và giữ kết nối mở. Đăng ký chỉ thành công sau khi dữ liệu tài khoản mới được đồng bộ xuống đĩa. |
| Phản hồi từ server sai định dạng, bị thiếu hoặc không phù hợp với lệnh đã gửi | Client bỏ phản hồi, xóa lựa chọn tìm kiếm và đóng kết nối control. |
| Server dừng | Server đóng các kết nối đang hoạt động và xóa chỉ mục trong bộ nhớ. Các tài khoản đã lưu vẫn dùng được sau khi server khởi động lại. |

## Chia sẻ và tìm kiếm

| Tình huống | Cách xử lý |
| --- | --- |
| Người dùng chọn một thư mục, một file không mở được để đọc hoặc một file khác trùng tên đã lưu | Client từ chối trước khi gửi `SHARE` và giữ nguyên mục đã lưu, nếu có. |
| Ghi `index.txt` thất bại khi chia sẻ hoặc hủy chia sẻ | Client báo lỗi và giữ nguyên danh sách cùng trạng thái chia sẻ trước đó. |
| Lưu file để chia sẻ khi chưa đăng nhập hoặc server từ chối đăng ký lần đầu | Client giữ file trong danh sách chờ chia sẻ. Client có thể đăng ký lại ở lần đăng nhập tiếp theo hoặc khi người dùng chạy `share PATH` lần nữa. |
| Đọc thử byte đầu gặp lỗi | Client giữ mục đã lưu và bỏ qua lần đăng ký. Khắc phục nguồn rồi chạy `share PATH`. EOF ngay vẫn hợp lệ với file rỗng. |
| `GET` đến khi chưa có phản hồi `SHARE` cho cùng tên | Luồng gửi chờ phản hồi rồi kiểm tra lại mục. Khi mất kết nối control, client ngừng phục vụ và đánh thức luồng chờ. |
| Server từ chối `SHARE` lại cho một file vẫn đọc được và đang chia sẻ | Client giữ mục chia sẻ hiện có và tiếp tục phục vụ yêu cầu tải file đó. |
| Server từ chối `UNSHARE` sau khi client đã xóa file khỏi danh sách | Client báo lỗi và ngừng phục vụ yêu cầu tải mới cho file đó. Người dùng có thể chạy lại `unshare NAME` để gỡ mục trên server. Đăng xuất hoặc ngắt kết nối cũng gỡ mục. |
| Mất phản hồi `UNSHARE` sau khi client đã lưu thay đổi | Client đóng kết nối control bị lỗi. Khi đăng nhập lại, mục đã xóa vẫn không có trong danh mục local. |
| Không có client khác đang đăng nhập và chia sẻ đúng tên file | Server trả `200 0`. Client hiện `Found 0`. Client xóa kết quả cũ mỗi khi bắt đầu lần tìm mới. |
| Người dùng chọn số thứ tự tải không hợp lệ | Client từ chối lựa chọn trước khi mở kết nối peer. |
| Danh sách kết quả bị thiếu, có dòng sai định dạng, trùng lặp, sai thứ tự hoặc chứa chính client đang tìm | Client bỏ toàn bộ danh sách và đóng kết nối control. |

## Lỗi tải file

| Tình huống | Cách xử lý |
| --- | --- |
| Request trên kết nối peer sai cú pháp, không được hỗ trợ hoặc quá dài | Bên gửi cố trả `400` rồi đóng kết nối peer. |
| Peer gặp EOF, timeout hoặc lỗi đọc trước khi nhận đủ request | Bên gửi đóng kết nối mà không trả mã. |
| Không có mục chia sẻ local đang hoạt động, kể cả mục đang chờ hoặc đã gỡ | Bên gửi cố trả `404` rồi đóng kết nối peer. Trạng thái chia sẻ giữ nguyên. |
| Nguồn đang chia sẻ bị mất, không truy cập được hoặc lỗi kiểm tra nguồn thuộc nhóm `404` | Nếu mục gặp lỗi vẫn khớp với lần chia sẻ hiện tại, bên gửi chuyển mục về trạng thái chờ và xếp `REPORT` của chủ file. Bên gửi cố trả `404` rồi đóng kết nối peer. |
| Lỗi khác khi mở nguồn, không lấy được kích thước ban đầu hoặc không tạo được bộ theo dõi `inotify` | Bên gửi cố trả `503` rồi đóng kết nối peer. Lỗi này không gỡ mục chia sẻ. |
| Kết nối peer hoặc lượt truyền bị lỗi, phản hồi sai định dạng, hoặc luồng kết thúc trước khi nhận đủ frame cuối | Bên tải báo thất bại và cố xóa file tạm. Client cố gửi `REPORT` khi phiên control còn dùng được, trừ các lỗi local nêu bên dưới. |
| Endpoint đã chọn thuộc về peer có ID chủ khác | Bên gửi trả `409`. Bên tải coi kết quả tìm kiếm đã cũ và xử lý lượt tải thất bại như ở dòng trên. Client không tự tìm lại. |
| File đã thay đổi trước khi mở và vẫn đọc được ở đường dẫn đã lưu | Bên gửi truyền nội dung hiện tại của file. |
| Lỗi đọc nguồn, hoặc bước kiểm tra cuối phát hiện nguồn thay đổi hay EOF quá sớm | Bên gửi áp dụng quy tắc chuyển mục về trạng thái chờ và xếp `REPORT` của chủ file như khi kiểm tra nguồn thất bại, rồi đóng luồng trước `<end>`. Bên tải xử lý luồng chưa hoàn tất như lỗi truyền. |
| Sau `200`, lỗi đọc metadata cuối, kiểm tra bộ theo dõi hoặc ghi socket peer | Bên gửi dừng truyền và giữ mục chia sẻ. |
| Không xóa được file tạm | Client ghi cảnh báo ra stderr, giữ kết quả chính. Kiểm tra quyền và file còn sót trong thư mục tương ứng. |
| File đích đã có hoặc gặp lỗi khi tạo, ghi, đồng bộ hay lưu file | Client báo lỗi, giữ nguyên file đích nếu đã có và xóa file tạm nếu có thể. |
| Người dùng ngắt hoặc thoát client | Client đóng socket, bật lại chế độ hiện ký tự khi gõ trên terminal nếu cần và dọn file tải dở nếu có thể. Các file đã tải xong được giữ lại. |

Theo [quy tắc REPORT](PROTOCOL.vi.md#report), báo cáo từ bên tải được
ghi log. Báo cáo của chủ file gỡ tên đó khỏi phiên của chính chủ file.
Để chia sẻ lại, khôi phục nguồn rồi chạy `share PATH` hoặc đăng nhập lại.
`unshare NAME` xóa mục đã lưu trong danh mục local. Bên tải không gửi báo
cáo khi lỗi file local, khi hủy tải hoặc khi kết nối peer lỗi với
`EMFILE`, `ENFILE`, `ENOMEM` hay `ENOBUFS`. Nếu mất phản hồi hoặc báo cáo
bị từ chối, client đóng phiên control. Server gỡ các mục của phiên đó.
Các báo cáo chưa gửi không chuyển sang phiên mới.
