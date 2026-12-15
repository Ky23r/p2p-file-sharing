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
  length, including CRLF, is 65,537 bytes on the control connection and 782 bytes
  on the peer connection. A read or write during an exchange has a 30-second
  inactivity timeout. The server waits for the start of an idle client's next
  command using TCP keepalive. Probes start after 60 idle seconds, run 10 seconds
  apart, and allow up to three unanswered probes. EOF discards an incomplete line.
- A username is case-sensitive, has at least one character, and uses only
  ASCII letters, digits, and underscores. A password has at least eight
  printable ASCII characters and excludes spaces. Credentials travel in
  plaintext on the control connection. Use the application on a trusted network.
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

Control replies use `<code>\r\n` with a three-digit response code. A
successful `SEARCH` adds a result count on the same line.
The server validates request syntax before checking session state. It
replies `400` to a malformed or unsupported command and continues reading
requests. If a line exceeds the limit, the server attempts to send `400`
and closes the connection. If the server cannot start a session, it
attempts to send `503` and closes the connection.

The server waits for the first byte of a command on an idle connection.
Once a command starts, if the server reaches EOF or times out while waiting
for the rest of the line, it discards the partial request and closes the
connection without a reply.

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
| The credentials are correct, but another session is using the announced ID. | `409` |
| The server encounters an internal error while checking the credentials. | `500` |

Multiple clients can use the same account at the same time with distinct
client IDs. If a logged-out client receives `409` on `LOGIN`, it can retry
on the same connection after the ID is released. To run both clients at
the same time, restart one with a separate `--config` file for a different ID.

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

The client probes one byte before sending `SHARE`. Immediate EOF is valid
for an empty file. A `GET` arriving while a `SHARE` for that name is in
flight waits on a condition variable, then checks the share again. The
index mutex is released while waiting. Rejection keeps the previous state,
so a rejected first share cannot expose the source.

### REPORT

`REPORT <owner-id> <filename>` reports a download failure on the control
connection. The downloader uses the owner ID from its search result.
The uploader uses its own ID. The server knows the sender from the session.

| Scenario | Handling and reply |
| --- | --- |
| Invalid syntax, ID or filename | `400` |
| Logged out | `401` |
| The downloader observes a connection failure, timeout, peer error or incomplete transfer | Log the observation, keep all sources and reply `200`. A failed request alone cannot establish that the file is gone. |
| The owner detects a missing or unreadable file or a change during upload | Remove that name from the owner's session, log the report and reply `200` even if already removed. |

For example, if client 10 downloads from 20, both might send
`REPORT 20 my%20notes.txt`. Only the message from session 20 removes the
listing. Either ordering works. The upload worker marks the local entry
pending and wakes the control monitor via `eventfd`. A local counter keeps
old workers from revoking later shares. The monitor serializes reports with
CLI requests on the same connection. A successful new share clears any
unsent failure for the old share. Local storage failures and cancellation
do not trigger reports. Losing a session clears its listings.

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

The downloader connects to the selected peer and sends
`GET <owner-id> <filename>`, for example `GET 12 my%20notes.txt`.
Each connection serves one request. The uploader checks the target ID
before opening an active share. This catches a different peer reusing
the port. A search selects an owner and a name. Changes made before
the file is opened are reflected in the downloaded contents.

| Scenario | Reply |
| --- | --- |
| The uploader opens the shared file. | `200` followed by file frames. |
| The ID, filename, argument count, or line syntax is invalid. | `400` |
| The peer receives a command other than `GET`. | `400` |
| The request line exceeds the peer connection's limit. | `400` |
| The filename has no active share. This includes files never shared, rejected, or withdrawn. | `404` |
| The shared file is missing or inaccessible. | `404` |
| The target ID differs from the listening peer. Search again. | `409` |
| Opening or inspecting the source or starting an `inotify` watch fails temporarily. | `503` |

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

The uploader bounds reads by the initial size. During a transfer, Linux
`inotify` watches the open file via `/proc/self/fd` to catch writes with the
same timestamp. Before sending `<end>` the uploader checks for events and
rechecks size, mtime and ctime on the open file. A source change
or a read failure ends the stream without a final frame. The downloader
requires every declared payload and the final frame. Without a content
checksum the protocol cannot detect all same-length substitutions.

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

| Response code | Condition |
| --- | --- |
| `200` | The request succeeds. This includes an empty `SEARCH`, a repeated `SHARE`, and an `UNSHARE` for an absent listing. |
| `400` | The request is malformed, unsupported, or too long, or it violates a protocol rule such as sending a second `HELLO` or using the wrong ID. |
| `401` | The command requires login, or the supplied login credentials are incorrect. |
| `409` | The username is already registered, a logged-in client sends `REGISTER` or `LOGIN`, or another session already uses the ID announced for `LOGIN`. |
| `500` | An internal error occurs while processing an account, `SHARE`, or `SEARCH` request. |
| `503` | The server cannot set up a new control session and closes the connection. |

### Peer connection

| Response code | Condition |
| --- | --- |
| `200` | The uploader opens the shared file and starts sending frames. |
| `400` | The peer receives an invalid `GET`, an unsupported command, or an oversized request line. |
| `404` | The file has no active share, is missing, or is inaccessible. |
| `409` | The peer ID differs from the requested owner. |
| `503` | Opening or inspecting the source or starting an `inotify` watch fails temporarily. |
