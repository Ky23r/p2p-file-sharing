# P2P file-sharing protocol

[Tiếng Việt](PROTOCOL.vi.md)

## Architecture

The server manages accounts, sessions, and an in-memory index of shared
files. Each active index entry associates a client ID, the IPv4 address of
its control connection, its peer listening port, and the filenames it shares.

The system uses IPv4 TCP for two kinds of connections.

- A **control connection** carries requests between a client and the server.
- A **peer connection** carries a download request and file data directly
  between the downloading client and the uploading client.

## Framing and values

- End each protocol line with CRLF (`\r\n`). Separate the command and its
  arguments with a single ASCII space. Command names are case-insensitive.
- The control server processes requests in receive order. The maximum line
  length, including CRLF, is 65,537 bytes on the control connection and 771 bytes
  on the peer connection. A read or write during an exchange has a 30-second
  inactivity timeout. The server waits for the start of an idle client's next
  command using TCP keepalive. Probes start after 60 idle seconds, run 10 seconds
  apart, and allow up to three unanswered probes. EOF discards an incomplete line.
- A username has at least one character and uses only ASCII letters, digits,
  and underscores. A password has at least eight printable ASCII characters
  and excludes spaces. Credentials travel in plaintext on the control
  connection. Use the application on a trusted network.
- Client IDs and ports are unsigned decimal values. An ID ranges from 0 to
  4,294,967,295 and a port from 1 to 65,535.
- A filename is a case-sensitive basename of 1–255 bytes. The names `.` and
  `..`, slashes, backslashes, and ASCII control bytes are invalid. Send ASCII
  letters, digits, and `-`, `.`, `_`, and `~` literally. Encode other
  permitted bytes as `%HH` using uppercase hexadecimal digits. For example,
  `my notes.txt` becomes `my%20notes.txt`. Each filename has one valid encoding.

## Control connection

On first startup, the client generates and persists a random unsigned 32-bit
ID in `config.txt`. Once its peer listener is ready, it connects to the server
and sends `HELLO`. The server records the ID, the announced port, and the
connection's source IPv4 address. A successful login activates that endpoint
and reserves the ID for the session. Logout releases the ID and removes the
session's shares while retaining the announcement for a later login on the
same connection. Disconnect releases the ID, shares, and announcement.

Ordinary replies use `<code>\r\n`. The server validates request syntax before
checking session state. It replies `400` to a malformed or unsupported
command and continues reading requests. If a line exceeds the limit, the
server attempts to send `400` and closes the connection. If the server
cannot start a session, it attempts to send `503` and closes the connection.

| Request | Success | Other replies for a well-formed request |
| --- | --- | --- |
| `HELLO <id> <port>` | `200` records the announcement for this connection. | `400` if the connection already has an announcement. |
| `REGISTER <username> <password>` | `200` creates the account and leaves the session logged out. | `409` if the name is taken or the session is logged in. `500` on an internal account error. |
| `LOGIN <username> <password>` | `200` authenticates the user and activates the announced endpoint. | `401` for unknown user or wrong password. With valid credentials, `400` if there is no announcement or the ID is already active elsewhere. `409` if already logged in. `500` on an internal account error. |
| `LOGOUT` | `200` releases the active ID and shares. | `401` if logged out. |
| `SHARE <id> <filename>` | `200` ensures this session has one listing for the filename. | `401` if logged out. `400` if the ID differs from the session's active ID. `500` if the server cannot add the listing. |
| `UNSHARE <filename>` | `200` ensures the filename is absent from this session's shares. A repeated request also succeeds. | `401` if logged out. |
| `SEARCH <filename>` | `200 <count>` starts a list of matching peers. | `401` if logged out. `500` if the server cannot build the result list. |

The client saves readable regular files in its local catalog and advertises
them when logged in. A directory or a different local file with the same
basename is rejected locally, so the operation produces no server reply.
Sharing the same file again while logged in sends another `SHARE` and keeps
a single listing. Different clients may share the same filename.

## Search response

For a successful `SEARCH my%20notes.txt`, the server could reply with the
following lines.

```text
200 2
12 127.0.0.1 9001
34 127.0.0.1 9002
```

Exactly `count` rows of `<id> <IPv4> <port>` follow the status line. The
server matches the exact filename, excludes the requester, and sorts rows
by ascending ID. `200 0` completes an empty result. A search error consists
of a single status line.

The client clears its previous selection when it starts a search. It
displays the new list after receiving and validating all rows. A malformed
or incomplete reply ends the control session. Search results describe the
index at the time of the request. A listed peer or file may become
unavailable before download.

## Peer download

The downloader connects to the selected peer and sends `GET <filename>`.
Each connection serves one request. The uploader looks up the filename in
its active shares and responds as follows.

| Reply | Meaning |
| --- | --- |
| `200` | The uploader opened the shared file. Binary data follows. |
| `400` | The request is malformed, unsupported, or too long. |
| `404` | The file is unshared, missing, or inaccessible. |
| `503` | A temporary error prevented the uploader from opening the source. |

For an error reply, the uploader attempts to send the status line and
closes the peer connection. After `200\r\n`, the uploader sends one or
more frames.

| Frame header | Payload and meaning |
| --- | --- |
| `<data> <length>\r\n` | 1–65,536 bytes, followed by another frame. |
| `<end> <length>\r\n` | 0–65,536 bytes, completing the file. |

The angle brackets around `data` and `end` are literal. The decimal length
counts exactly the binary bytes immediately following the header. For
example, the following stream carries `abcde`.

```text
200\r\n<data> 3\r\nabc<end> 2\r\nde
```

An empty file uses `200\r\n<end> 0\r\n`. The downloader writes to a temporary
file, receives the final frame in full, and syncs the data before publishing
the file. If the destination already exists, it is preserved and the download
fails. EOF before the complete final frame is a failed download.

## Stored data

| Location | Contents |
| --- | --- |
| Server memory | Active client IDs, IPv4 addresses, listening ports, and shared filenames. |
| Account database | Usernames and salted password hashes. |
| Service log | UTC records of startup, shutdown, connections, and request outcomes. |
| `config.txt` | The client's persistent decimal ID. |
| `index.txt` | Shared basenames and absolute paths, encoded as hexadecimal fields separated by a tab, one record per line. |

After login, the client republishes readable files saved in its catalog.
