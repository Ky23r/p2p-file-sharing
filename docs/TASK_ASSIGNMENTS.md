# Task assignments

[Tiếng Việt](TASK_ASSIGNMENTS.vi.md)

## Cao Trường Xuân (20236016)

Owns the project setup, Makefile, control server, and shared TCP I/O.

| Responsibility | Points | Status | Implementation |
| --- | ---: | --- | --- |
| Stream handling | 1 | Complete | Buffered TCP reads reassemble CRLF lines and preserve unread bytes for the next read. |
| Server socket I/O | 2 | Complete | The server handles concurrent control connections and processes commands in receive order. |
| Account registration and management | 2 | Complete | The server creates accounts and stores salted PBKDF2-HMAC-SHA256 password hashes. |
| Login and session management | 2 | Complete | Login activates the announced endpoint. Logout and disconnect release the active ID and remove the session's shares. |
| Client activity storage | 1 | Complete | The server keeps active endpoints, pending and ready revisions and last reported failures in memory. Only the owner can withdraw a revision. |
| Search by filename | 1 | Complete | The server looks up ready entries for the exact name. Rows include ID, IPv4, port, revision, size and SHA-256. The requester is excluded. |
| Service logging | 1 | Complete | The service logs startup, shutdown, connections and request outcomes in UTC, including oversized lines and the effect of each valid `REPORT`. |
| **Total** | **10** | | |

## Nguyễn Đức Thắng (20235998)

Owns the command-line client, its local files, and direct peer transfers.

| Responsibility | Points | Status | Implementation |
| --- | ---: | --- | --- |
| Client socket I/O | 2 | Complete | The client uses a control socket, opens connections to selected peers, and listens for incoming download requests. |
| Send client ID and listening port | 1 | Complete | The client stores a random unsigned 32-bit ID in `config.txt` and sends it in `HELLO <id> <port> 2` at startup. |
| Register filenames for sharing | 2 | Complete | The client stores filenames and paths in `index.txt` and sends `SHARE <id> <filename> <size> <sha256>` followed by `READY`. Login republishes readable entries. |
| Unregister filenames from sharing | 2 | Complete | The client removes the file from its local catalog and sends `UNSHARE` when logged in. |
| Direct file transfer | 3 | Complete | The client checks the owner and revision on `GET` and the byte count and SHA-256 before publishing. Both peers report failures according to their roles. |
| **Total** | **10** | | |

## Shared responsibilities

Both members share responsibility for wire protocol v2, coordinated upgrades and client–server integration tests.

See the [protocol specification](PROTOCOL.md) and the [error handling guide](ERROR_HANDLING.md).
