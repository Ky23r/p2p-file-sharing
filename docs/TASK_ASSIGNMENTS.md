# Task assignments

[Tiếng Việt](TASK_ASSIGNMENTS.vi.md)

## Cao Trường Xuân (20236016)

Owns the project setup, Makefile, control server, and shared TCP I/O.

| Responsibility | Status | Implementation |
| --- | --- | --- |
| Stream handling | Complete | Buffered TCP reads reassemble CRLF lines and preserve unread bytes for the next read. |
| Server socket I/O | Complete | The server handles concurrent control connections and processes commands in receive order. |
| Account registration and management | Complete | The server creates accounts and stores salted PBKDF2-HMAC-SHA256 password hashes. |
| Login and session management | Complete | Login activates the announced endpoint. Logout and disconnect release the active ID and remove the session's shares. |
| Client activity storage | Complete | The server keeps active endpoints and shares in memory and records connection and request activity on disk. |
| Search by filename | Complete | The server looks up the exact filename and returns the ID, IPv4 address, and port of each matching peer other than the requester. |
| Service logging | Complete | The service logs startup, shutdown, connections, and request outcomes in UTC. |

## Nguyễn Đức Thắng (20235998)

Owns the command-line client, its local files, and direct peer transfers.

| Responsibility | Status | Implementation |
| --- | --- | --- |
| Client socket I/O | Complete | The client uses a control socket, opens connections to selected peers, and listens for incoming download requests. |
| Send client ID and listening port | Complete | The client stores a random unsigned 32-bit ID in `config.txt` and sends it with the listening port in `HELLO` at startup. |
| Register filenames for sharing | Complete | The client stores filenames and paths in `index.txt` and sends `SHARE <id> <filename>` to register a share. Saved readable files are registered again after login. |
| Unregister filenames from sharing | Complete | The client removes the file from its local catalog and sends `UNSHARE` when logged in. |
| Direct file transfer | Complete | The client serves and downloads files over peer connections, preserves existing destination files, and cleans up failed downloads. |

## Shared responsibilities

Both members completed the wire protocol and client–server integration.

See the [protocol specification](PROTOCOL.md) and the [error handling guide](ERROR_HANDLING.md).
