# Task assignments

[Tiếng Việt](TASK_ASSIGNMENTS.vi.md)

## Cao Trường Xuân (20236016)

Owns the project setup, Makefile, control server, and shared TCP I/O.

| Responsibility | Points | Status | Implementation |
| --- | ---: | --- | --- |
| Stream handling | 1 | Complete | Buffered TCP reads reassemble CRLF lines and preserve unread bytes for the next read. |
| Server socket I/O | 2 | Complete | The server handles concurrent control connections and processes commands in receive order. |
| Account registration and management | 2 | Complete | The server creates accounts and stores salted PBKDF2-HMAC-SHA256 password hashes. |
| Login and session management | 2 | Complete | Login activates the announced endpoint. Logout releases the ID and removes the session's shares while retaining the endpoint. Disconnect also discards the endpoint. |
| Client activity storage | 1 | Complete | The server keeps active endpoints and shares in memory and records connection and request activity on disk. |
| Search by filename | 1 | Complete | The server matches the exact filename and returns the ID, IPv4 address, and port of each other logged-in peer sharing it. |
| Service logging | 1 | Complete | The service logs startup, shutdown, connections, and request outcomes in UTC. The log entry for an accepted `REPORT` includes the sender ID, owner ID, and filename. |
| **Total** | **10** | | |

## Nguyễn Đức Thắng (20235998)

Owns the command-line client, its local files, and direct peer transfers.

| Responsibility | Points | Status | Implementation |
| --- | ---: | --- | --- |
| Client socket I/O | 2 | Complete | The client uses a control socket, opens connections to selected peers, and listens for incoming download requests. |
| Send client ID and listening port | 1 | Complete | The client generates and saves an unsigned 32-bit ID when `config.txt` is missing. At startup, `HELLO` sends the saved ID and listening port. |
| Register filenames for sharing | 2 | Complete | The client stores filenames and paths in `index.txt`. When logged in, it sends `SHARE <id> <filename>` to register a share. After login, it registers saved files that are still readable. |
| Unregister filenames from sharing | 2 | Complete | The client removes the entry from its local catalog and sends `UNSHARE` when logged in. The source file stays on disk. |
| Direct file transfer | 3 | Complete | The uploader checks the requested owner ID and sends file frames. The downloader preserves existing files, attempts to clean up incomplete downloads and reports peer failures when the control session is usable. An owner report withdraws the owner's affected listing. |
| **Total** | **10** | | |

## Shared responsibilities

Both members completed the wire protocol and client–server integration.

See the [protocol specification](PROTOCOL.md).
