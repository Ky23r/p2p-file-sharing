# P2P file-sharing protocol v2

[Tiếng Việt](PROTOCOL.vi.md)

**Upgrade the server and all clients together.** The old and new binaries
reject each other's `HELLO`. Accounts, `config.txt`, `index.txt` and existing
downloads keep their formats. Reconnect and log in to publish saved files.

## Architecture

The server manages accounts, sessions, and an in-memory index of shared
files. Each active index entry associates a client ID, the IPv4 address of
its control connection, its peer listening port, and the files it shares.
Each file has a name, revision, size, SHA-256, readiness flag and last failure.

The system uses IPv4 TCP for two kinds of connections.

- A **control connection** carries requests between a client and the server.
- A **peer connection** carries a download request and file data directly
  between the downloading client and the uploading client.

## Framing and values

- End each protocol line with CRLF (`\r\n`). Separate the command and its
  arguments with a single ASCII space. Command names are case-insensitive.
- The control server processes requests in receive order. The maximum line
  length, including CRLF, is 65,537 bytes on the control connection and 803 bytes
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
- `size` is the byte count from 0 to 2⁶⁴−1. `rev` is a revision from
  1 to 2⁶⁴−1. Both use unsigned decimal. `sha256` is the lowercase
  64-digit hexadecimal SHA-256 of all file bytes in order, excluding
  frame headers. Revisions distinguish publications even for identical files.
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
successful `SHARE` adds a revision and a successful `SEARCH` adds a
result count on the same line.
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

`HELLO <id> <port> 2` announces the client's ID, listening port and
protocol version. The last argument must be the literal `2`. A missing or
different version receives `400`. The server accepts `REGISTER` before `HELLO`.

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

`SHARE <id> <filename> <size> <sha256>` stages a revision hidden from
`SEARCH`. Different clients can share the same name with different contents.

| Scenario | Reply |
| --- | --- |
| The logged-in client supplies its own ID and the server creates or replaces its entry for this name. | `200 <rev>` |
| Invalid syntax, size, digest, name or session ID. | `400` |
| Valid request while logged out. | `401` |
| Allocation failure or revision exhaustion. The old listing stays intact. | `500` |

The client saves the name and path locally first. It rejects a directory
or a different local path with the same basename. To publish a file, it
streams the source through SHA-256 and checks the byte count and file
metadata before and after reading. The server increments a process-wide
revision on every successful registration. Republishing replaces the
previous entry with a pending one and clears the last failure. A server
restart discards all sessions and their index entries.

### READY

`READY <filename> <rev>` makes the owner's entry discoverable. After
`200 <rev>` the client enables `GET` for that revision before sending `READY`.
The CLI prints `Shared` after the `200` reply. Other peers can already find
and retrieve the file while that reply is in flight.

| Scenario | Reply |
| --- | --- |
| Matching session, filename and revision, including repeats. | `200` |
| Invalid syntax. | `400` |
| Logged out. | `401` |
| Missing entry or stale revision. | `409` |

### REPORT

`REPORT <owner-id> <rev> <filename> <reason>` reports a problem over
the sender's control connection. The server matches owner, name and
revision under one lock. Reason strings are case-sensitive.

| Sender | Reasons | Effect on a matching entry |
| --- | --- | --- |
| Owner | `SOURCE_MISSING` for a missing or inaccessible source, `SOURCE_CHANGED` for a detected change | Withdraw only this revision. The local catalog retains the file as `pending`. |
| Downloader | `NOT_FOUND` for 404, `STALE` for 409, `UNAVAILABLE` for 503 | Record the latest reason and keep the entry discoverable. |
| Downloader | `CONNECT`, `TIMEOUT`, `TRANSFER` or `INTEGRITY` for connection, inactivity, framing/stream or digest failure | Same effect. Cancellation and local storage failures stay local. |

The server returns `200` even for a missing or superseded entry. The
log distinguishes `effect=recorded`, `unchanged`, `ignored` and `withdrawn`.
Invalid syntax, unknown reasons and role violations receive `400`.
A valid request while logged out receives `401`. Upload workers mark
invalidated entries and wake the control monitor through `eventfd`.
The monitor serializes exchanges with CLI commands. Session loss clears
that session's entries and discards pending notifications.

### UNSHARE

`UNSHARE <filename>` removes a pending or ready entry from the current session.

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
12 127.0.0.1 9001 7 3 ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
34 127.0.0.1 9002 8 0 e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
```

Exactly `count` rows of `<id> <IPv4> <port> <rev> <size> <sha256>` follow
the status line. The example rows describe `abc` and an empty file.
The server selects ready entries with the exact filename, excludes the
requester, and sorts rows by ascending ID. `200 0` completes an empty
result. A search error consists
of a single status line.

The client clears its previous selection when it starts a search. It
displays the new list after receiving and validating all rows. A malformed
or incomplete reply ends the control session. Search results describe the
index at the time of the request. A listed peer or file may become
unavailable before download.

## Peer download

### GET

The downloader connects to the selected peer and sends
`GET <owner-id> <rev> <filename>`. Each connection serves one request.
The uploader checks its own ID and the active filename and revision. The
first result above would produce `GET 12 7 my%20notes.txt`.

| Scenario | Reply |
| --- | --- |
| The uploader opens the shared file. | `200` followed by file frames. |
| The filename, argument count, or line syntax is invalid. | `400` |
| The peer receives a command other than `GET`. | `400` |
| The request line exceeds the peer connection's limit. | `400` |
| The filename has no active share. This includes files never shared, pending publication, or withdrawn. | `404` |
| The shared file is missing or inaccessible. | `404` |
| Wrong owner, stale revision or change detected before transmission. | `409` |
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

The uploader bounds reads by `size`. Before `200` and before `<end>` it
compares device, inode, size, mtime and ctime with the values observed
when hashing. A change detected after `200` closes the stream before the
final frame. The downloader counts bytes and hashes the payload while
writing. Both must match the selected `SEARCH` row before `fsync` and
`linkat`. A mismatch discards the temporary file. The digest checks the
content against the server's metadata. The plaintext transport still
requires a trusted network.

An empty file uses `200\r\n<end> 0\r\n`. The downloader writes to a temporary
file, receives the final frame in full, and syncs the data before publishing
the file. If the destination already exists, it is preserved and the download
fails. EOF before the complete final frame is a failed download.

## Stored data

| Location | Contents |
| --- | --- |
| Server memory | Active client IDs, IPv4 addresses, listening ports, names, revisions, sizes, hashes, readiness and latest failures. |
| Account database | Usernames and salted password hashes. |
| Service log | UTC records of startup, shutdown, connections, and request outcomes. |
| `config.txt` | The client's persistent decimal ID. |
| `index.txt` | Shared basenames and absolute paths, encoded as hexadecimal fields separated by a tab, one record per line. |

The client reserves an empty `index.txt` on startup if missing. After login,
it rehashes and republishes readable catalog entries. Revisions and hashes
live in memory only.

## Response code summary

### Control connection

| Response code | Condition |
| --- | --- |
| `200` | The request succeeds. This includes an empty `SEARCH`, a repeated `SHARE`, and an `UNSHARE` for an absent listing. |
| `400` | The request is malformed, unsupported, or too long, or it violates a protocol rule such as sending a second `HELLO` or using the wrong ID. |
| `401` | The command requires login, or the supplied login credentials are incorrect. |
| `409` | The username is already registered, a logged-in client sends `REGISTER` or `LOGIN`, or another session already uses the ID for `LOGIN`, or `READY` refers to a missing revision. |
| `500` | An internal error occurs while processing an account, `SHARE`, or `SEARCH` request. |
| `503` | The server cannot set up a new control session and closes the connection. |

### Peer connection

| Response code | Condition |
| --- | --- |
| `200` | The uploader opens the shared file and starts sending frames. |
| `400` | The peer receives an invalid `GET`, an unsupported command, or an oversized request line. |
| `404` | The file has no active share, is missing, or is inaccessible. |
| `409` | Wrong owner ID, revision or changed source. Search again before retrying. |
| `503` | A temporary error prevents the uploader from opening the source. |
