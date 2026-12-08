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

### HELLO

`HELLO <id> <port>` announces the client's ID and listening port.

| Scenario | Reply |
| --- | --- |
| The first valid announcement on this connection is recorded. | `200` |
| An argument is missing, extra, invalid, or outside its allowed range. | `400` |
| The connection already has an announcement. The server keeps the original one. | `400` |

### REGISTER

`REGISTER <username> <password>` creates an account. The client remains logged out after registration.

| Scenario | Reply |
| --- | --- |
| The client is logged out and the server creates the account. | `200` |
| The username or password does not meet the format rules, or the number of arguments is wrong. | `400` |
| The client sends a valid request while logged in. | `409` |
| The client is logged out and the username is already registered. | `409` |
| The server encounters an internal error while creating the account. | `500` |

### LOGIN

`LOGIN <username> <password>` authenticates the user and activates the announced endpoint.

| Scenario | Reply |
| --- | --- |
| The client is logged out, the credentials are correct, and the announced ID is available. | `200` |
| The username or password does not meet the format rules, or the number of arguments is wrong. | `400` |
| The client sends a valid request while already logged in. | `409` |
| The client is logged out and the username is unknown or the password is incorrect. | `401` |
| The credentials are correct, but the client has not completed `HELLO` on this connection. | `400` |
| The credentials are correct, but another session is using the announced ID. | `400` |
| The server encounters an internal error while checking the credentials. | `500` |

### LOGOUT

`LOGOUT` ends the login session and keeps the control connection open.

| Scenario | Reply |
| --- | --- |
| The client is logged in. The server releases its ID and removes its shares, keeping the announcement for a later login. | `200` |
| The request includes arguments. | `400` |
| The client sends `LOGOUT` while already logged out. | `401` |

### SHARE

`SHARE <id> <filename>` registers a filename in the current session's shares.

| Scenario | Reply |
| --- | --- |
| The client is logged in, the ID matches, and the filename is added to the index. | `200` |
| The same session already advertises the filename under the same ID. The server keeps a single listing. | `200` |
| The ID or filename is invalid, or the number of arguments is wrong. | `400` |
| The client sends a valid request while logged out. | `401` |
| The client is logged in and the supplied ID differs from the session's ID. | `400` |
| The server encounters an internal error while adding the listing. | `500` |

The client saves readable regular files in its local catalog and advertises
them when logged in. A directory or a different local file with the same
basename is rejected locally, so the operation produces no server reply.
Different clients may share the same filename.

### UNSHARE

`UNSHARE <filename>` removes a filename from the current session's shares.

| Scenario | Reply |
| --- | --- |
| The client is logged in and the server removes the listing from that session. | `200` |
| The client is logged in and that session already has no listing for the filename. | `200` |
| The filename is invalid or the number of arguments is wrong. | `400` |
| The client sends a valid request while logged out. | `401` |

### SEARCH

`SEARCH <filename>` finds other clients sharing the exact filename.

| Scenario | Reply |
| --- | --- |
| The logged-in client finds one or more matching peers. | `200 <count>` followed by `count` rows. |
| The logged-in client finds zero matching peers. | `200 0` with no following rows. |
| The filename is invalid or the number of arguments is wrong. | `400` |
| The client sends a valid request while logged out. | `401` |
| The server encounters an internal error while building the result list. | `500` |

#### Response format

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

### GET

The downloader connects to the selected peer and sends `GET <filename>`.
Each connection serves one request. The uploader looks up the filename in
its active shares.

| Scenario | Reply |
| --- | --- |
| The uploader opens the shared file. | `200` followed by file frames. |
| The filename, argument count, or line syntax is invalid. | `400` |
| The peer receives a command other than `GET`. | `400` |
| The request line exceeds the peer connection's limit. | `400` |
| The filename is no longer shared. | `404` |
| The shared file is missing or inaccessible. | `404` |
| A temporary error prevents the uploader from opening the source. | `503` |

For an error reply, the uploader attempts to send the status line and
closes the peer connection. If the uploader reaches EOF or times out
while still waiting for a request line, it closes the connection without
a reply.

### Transfer frames

After `200\r\n`, the uploader sends one or more frames.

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

## Response code summary

### Control connection

| Code | When the server uses it | Why these cases share a code |
| --- | --- | --- |
| `200` | The request succeeds. This includes an empty `SEARCH`, a repeated `SHARE`, and an `UNSHARE` for an absent listing. | The request achieved the intended result. The command determines what follows the code, such as a count and result rows for `SEARCH`. |
| `400` | The request is malformed, unsupported, or too long, or it violates a protocol rule such as sending a second `HELLO` or using the wrong ID. | The server cannot process the request as sent. The client needs to correct the input or satisfy the protocol rule before retrying. An oversized line also closes the connection. |
| `401` | The command requires login, or the supplied login credentials are incorrect. | Authentication is required or failed. An unknown username and a wrong password share the same reply, so the login response does not reveal which value was wrong. |
| `409` | The username is already registered, or a logged-in client sends `REGISTER` or `LOGIN`. | A well-formed request conflicts with an existing account or session state. The client can choose another username or log out, depending on the request. |
| `500` | An internal error occurs while processing an account, `SHARE`, or `SEARCH` request. | The failure happens on the server during processing. The client can report a server error using one code while the control connection stays open. |
| `503` | The server cannot set up a new control session and closes the connection. | Session setup fails before requests can be served. The client needs a new connection to try again. |

### Peer connection

| Code | When the uploader uses it | Why these cases share a code |
| --- | --- | --- |
| `200` | The uploader opens the shared file and starts sending frames. | Empty and non-empty files follow the same transfer format. The downloader reads frames until it receives the complete final frame. |
| `400` | The peer receives an invalid `GET`, an unsupported command, or an oversized request line. | The peer cannot start a transfer from that request. It attempts to send the same error before closing the connection. |
| `404` | The file has been unshared, is missing, or is inaccessible. | The downloader reports that the file is unavailable from this peer. The user can choose another peer from the search results. |
| `503` | A temporary error prevents the uploader from opening the source. | The uploader is temporarily unable to serve the request. The downloader can try again later or select another peer. |
