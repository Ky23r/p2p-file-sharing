# P2P file-sharing protocol

[Tiếng Việt](PROTOCOL.vi.md)

The directory server manages accounts, sessions and file discovery over
IPv4 TCP. Files travel over a separate IPv4 TCP connection from the
uploader to the downloader. The default control endpoint is
`127.0.0.1:9000` and the default peer listening port is `9001`. A
successful connection sends no greeting. Control traffic is plaintext.

An endpoint in the server's directory consists of the client ID, the
IPv4 address seen on its control connection, and the announced peer port.

```mermaid
sequenceDiagram
    participant A as Uploader
    participant S as Directory server
    participant B as Downloader
    A->>S: HELLO, REGISTER if needed, LOGIN
    B->>S: HELLO, LOGIN
    A->>S: SHARE id filename
    B->>S: SEARCH filename
    S-->>B: 200 count and endpoint rows
    B->>A: GET owner-id filename on a separate TCP socket
    A-->>B: 200 and frames through the final frame
```

The diagram abbreviates requests and replies. The tables and the
[example exchange](#example-exchange) give the exact wire syntax.

## Message format

- Requests, status lines, search rows and frame headers end with CRLF
  (`\r\n`). Separate nonempty fields by one ASCII space. Leading or
  trailing spaces, tabs, embedded CR, NUL and other bytes outside
  `0x20–0x7E` are invalid. Request verbs are case-insensitive.
- TCP may split or combine messages. Retain unread bytes and consume
  binary payloads by their declared lengths.
- The control limit is **65,536 bytes before LF**, including CR. The
  peer limit is **781 bytes before LF**. Including CRLF, the maximum
  line sizes are 65,537 and 782 bytes respectively. These limits apply
  to text lines only. A bare LF within the limit is malformed.
- Active socket reads and writes have a 30-second timeout per operation.
  The control server waits for the start of the next command without a
  request deadline. Control sockets use TCP keepalive (60 seconds idle,
  10 seconds between probes, 3 probes). A peer socket times out while
  waiting for its first request as well. The client also allows 30 seconds
  for a pending TCP connection attempt on either channel.

Replace each field in angle brackets with its value. The frame tags
`<data>` and `<end>` include their brackets on the wire.

| Field | Validation |
| --- | --- |
| `id`, `owner-id` | Unsigned decimal, 0–4,294,967,295. `owner-id` identifies the uploader. |
| `port` | Unsigned decimal, 1–65,535. |
| `username` | One or more ASCII letters, digits or underscores. Case-sensitive. |
| `password` | At least eight bytes in `0x21–0x7E`. Case-sensitive. The combined username and password lengths are limited to 65,525 bytes for `REGISTER` and 65,528 bytes for `LOGIN`. |
| `filename` | Case-sensitive basename, 1–255 bytes after decoding. No path, `.`, `..`, `/`, `\`, ASCII control byte or DEL. |

Decimal fields accept leading zeros, with no sign. For filenames, transmit
ASCII letters, digits and `-._~` literally. Encode every other permitted
byte as `%HH` with uppercase hex. Reject lowercase or incomplete escapes,
escaping a byte that must be literal, unescaped reserved bytes and decoded
bytes forbidden in a basename. Decode once, without Unicode normalization
or validation. The encoded token can be at most 765 bytes.

## Control connection

The server processes one connection's requests in receive order, including
pipelined requests, and sends each complete response before the next one.
Once the session is ready, the server sends only replies to requests.
Replies use `<code>\r\n`, except for a successful `SEARCH`. The shipped
client waits for each complete response before sending another request,
including background reports. If TCP never connects, there is no
protocol reply.

| Response | When it is sent |
| --- | --- |
| `400` | The line exceeds 65,536 bytes before LF, even if LF has yet to arrive. The server attempts to send the code and closes the connection. |
| `400` | The line is within the limit but is empty, ends in bare LF, has invalid characters or spacing, or uses an unsupported control command, including `GET`. The server keeps the connection open. |
| No response | The server reaches EOF, times out or encounters a read error before receiving a complete request. It closes the connection. A line-buffer allocation failure also closes the connection. |
| `503` | The server accepted the TCP connection but could not set up the socket, allocate a session or start its worker. It attempts to send the code and closes the connection. The code may arrive before the client sends a request. |
| Reply may be incomplete | The server encounters a write error while sending a reply and closes the connection. |

A new connection starts logged out, with no endpoint. Successful `HELLO`
records the endpoint, and successful `LOGIN` activates it and reserves its
ID. Successful `LOGOUT` releases the ID and removes the connection's shares
while retaining its endpoint. When the server detects a disconnect, it
also discards the endpoint. Accounts persist. Successful mutations occur
before replies, so registration can persist even if its reply is lost.

Use the **first matching row** in each request table after applying the
common framing rules. The receiver checks the number and format of
arguments before checking login state or comparing IDs. A rejected
control request leaves the session and shares as they were while the
connection stays open. In the response column, the code or message
pattern in monospace describes the bytes before CRLF. Text in the
table explains when the receiver sends that response and what it does.

### HELLO — Announce the client ID and listening port

**Request** `HELLO <id> <port>`

`id` is the client ID. `port` is the TCP port on which the client
accepts file download requests. The server takes the IPv4 address from
the control connection. Announcing an endpoint neither reserves the ID
nor tests whether the port is reachable.

| Response | When it is sent |
| --- | --- |
| `400` | The request has a missing or extra argument, or either value is invalid. Both must be unsigned decimals. The ID range is 0 to 4,294,967,295 and the port range is 1 to 65,535. |
| `400` | A `HELLO` already succeeded on this connection. The server keeps the original endpoint, even after logout or if the request repeats the same values. |
| `200` | The first valid `HELLO` on this connection succeeds. The server saves the address, ID and port. The client remains logged out. |

### REGISTER — Create an account

**Request** `REGISTER <username> <password>`

`username` and `password` are the credentials for the new account.
Registration is allowed before `HELLO`.

| Response | When it is sent |
| --- | --- |
| `400` | The request has a missing or extra argument, the username contains a forbidden character, or the password fails the length or character rules. |
| `409` | The client is already logged in on this connection. The server does not check whether the requested username is available. |
| `500` | The server cannot use the account store at the first check. |
| `409` | The username is already registered at the first check. |
| `500` | The server cannot allocate the account record, generate a salt or hash the password. |
| `500` | The account store is unusable when the server checks again before saving the record. |
| `409` | Another request registered the same username while the server was preparing this record. |
| `500` | The server could not append or sync the new record. If writing or syncing fails, it attempts to undo the write. If that also fails, later account requests that reach the store return `500`. |
| `200` | The account was created and synced to disk. The client remains logged out. |

The server checks that the account file still matches the database it loaded.
If it detects an external edit or replacement, account operations that reach
the store return `500` until restart. Stop the server before editing or
replacing the database.

### LOGIN — Sign in

**Request** `LOGIN <username> <password>`

`username` and `password` are the credentials of an existing account.
The client needs a successful `HELLO` on the same connection before
it can log in. The server checks credentials before checking that
requirement.

| Response | When it is sent |
| --- | --- |
| `400` | The request has a missing or extra argument, the username contains a forbidden character, or the password fails the length or character rules. |
| `409` | This connection is already logged in, regardless of the credentials supplied. |
| `500` | The server cannot use the account store or cannot hash the password for verification. |
| `401` | The username is unknown or the password is incorrect. |
| `400` | The credentials are correct, but the client has yet to complete `HELLO` on this connection. |
| `409` | The credentials are correct, but a different logged-in connection is using the ID announced by the client. The client can retry when the ID is released. |
| `200` | The credentials are correct, an endpoint has been announced and its ID is available. The server activates the endpoint and reserves the ID. |

Several connections can use the same account as long as their active IDs
differ. Before requesting login, the shipped client reloads its saved catalog.
If it cannot load the catalog, it reports a local error and stays logged out.
After receiving `200`, it sends `SHARE` again for each readable file. The
server starts the session with an empty share list.

### LOGOUT — Sign out

**Request** `LOGOUT`

The command takes no arguments. It ends the login session on this
connection.

| Response | When it is sent |
| --- | --- |
| `400` | The client sent an argument with `LOGOUT`. |
| `401` | The client is already logged out on this connection. |
| `200` | The client was logged in. The server releases its ID and removes its shares. It keeps the socket and the endpoint recorded by `HELLO` so the client can log in again. |

After `200` the client clears its search results and marks its saved
shares pending. Other connections keep their sessions and shares.

### SHARE — Register a file for sharing

**Request** `SHARE <id> <filename>`

`id` must be the ID this client activated at login. `filename` is the
encoded basename of the file. The server adds the name to the list for
this connection's endpoint. Different clients can share the same name.

| Response | When it is sent |
| --- | --- |
| `400` | The request has a missing or extra argument, an invalid ID, or an invalid encoded filename. |
| `401` | The arguments are valid, but the client is logged out. The server checks this before comparing IDs. |
| `400` | The client is logged in, but the supplied ID differs from this connection's active ID. |
| `200` | This connection already shares the exact name. The server keeps one listing. |
| `500` | The server cannot allocate a new listing. |
| `200` | The server adds the filename to this connection's shares. |

The CLI saves the resolved file path and uses its basename. When logged in,
the client reads one byte from that path before sending `SHARE`.
The read must return EOF for a zero-byte file and one byte otherwise.
The client serves a new share after receiving `200`. Rejecting a repeat
`SHARE` leaves any earlier publication in place while the control connection
remains usable.
The server does not check the file on the client's disk.

<a name="report"></a>

### REPORT — Report a file transfer failure

**Request** `REPORT <owner-id> <filename>`

`owner-id` is the ID of the client expected to serve the file.
`filename` is the encoded basename involved. The server identifies the
sender from the control connection.

| Response | When it is sent |
| --- | --- |
| `400` | The request has a missing or extra argument, an invalid owner ID, or an invalid encoded filename. |
| `401` | The arguments are valid, but the sender is logged out. |
| `200` | The supplied owner ID differs from the sender's own ID. The server leaves all listings intact, whether or not it can find that owner or filename. |
| `200` | The sender uses its own ID. The server removes that filename from the sender's shares if present. It still returns `200` if the listing was already absent. |

The server accepts a report without requiring a prior `SEARCH` or `GET`.
It attempts to log accepted reports. A log write failure has no effect
on the reply or the share list.

### UNSHARE — Remove a file from sharing

**Request** `UNSHARE <filename>`

`filename` is the encoded basename to remove from this connection's
shares.

| Response | When it is sent |
| --- | --- |
| `400` | The request has a missing or extra argument, or the filename encoding is invalid. |
| `401` | The filename is valid, but the client is logged out. |
| `200` | This connection shares the filename. The server removes its listing. |
| `200` | The client is logged in but this connection does not share the filename. There is nothing to remove from this connection. Other clients' listings stay available. |

The CLI command `unshare NAME` removes the saved entry first. The client
sends `UNSHARE` over TCP only while logged in. A failed retry of `share PATH`
can also trigger `UNSHARE` when the saved source for that basename is no longer
a readable regular file. The client keeps that entry as `pending` for recovery.
It also checks announced sources in the background and queues an owner `REPORT`
for any source it finds unavailable. The client stops serving new requests for
withdrawn files. If the server rejects `UNSHARE`, its listing may remain until
a successful withdrawal, logout or disconnect.

### SEARCH — Find peers sharing a file

**Request** `SEARCH <filename>`

`filename` is the encoded basename to find. The server looks for an
exact match among files registered by **other clients that are currently
logged in**. It excludes the control connection that sent the request.

| Response | When it is sent |
| --- | --- |
| `400` | The request has a missing or extra argument, or the filename encoding is invalid. |
| `401` | The filename is valid, but the client is logged out. |
| `500` | The server found at least one matching peer but could not allocate the result list. |
| `200 0` | No other logged-in client shares the exact filename. This also applies if only the requesting client shares it. |
| `200 <count>` followed by `count` rows | The server found one or more matching peers and built their result list. |

In `200 <count>\r\n`, `200` means the search succeeded and `count`
tells the client how many rows to read. A count of 0 ends the response.
Errors return only their numeric code followed by CRLF.

Each result row has the format `<id> <IPv4> <port>\r\n`. `id` is the
peer's ID, `IPv4` is the source address of its control connection, and
`port` is its announced listening port. Write `IPv4` as four decimal
octets from 0 to 255 separated by dots, with no leading zeros in an octet.
The count is an unsigned decimal from 0 to 4,294,967,295.
The server captures all results together
and lists them by increasing numeric ID, once per matching peer. A peer
may stop sharing after the server has built the list.

The client clears old results before each search. It ends the control
session if it receives a bare `200`, an invalid count, a list it cannot
store, or a missing or invalid row. It checks the IP address and port
and rejects its own ID, repeated IDs or IDs out of order. It numbers
accepted results from 1.

## Peer connection

### GET — Download a file from a peer

**Request** `GET <owner-id> <filename>`

`owner-id` is the uploader ID from the selected search row.
`filename` is the encoded basename to download. The downloader sends
the request to the row's address and port. The uploader processes one
request per peer connection.

Names such as `ENODATA` are Linux error values the uploader uses to
choose a response. The downloader receives the numeric status shown
in the response column.

| Response | When it is sent |
| --- | --- |
| No response | Setting up the accepted peer socket fails. The peer closes it. |
| `400` | The request exceeds 781 bytes before LF, even if LF has yet to arrive. The peer attempts to send the code, then closes. |
| No response | The peer reaches EOF, times out or encounters a read error before receiving a complete request. It closes the socket. A line-buffer allocation failure also closes the socket. |
| `400` | The request ends in bare LF, is otherwise malformed, uses a command other than `GET`, has a missing or extra argument, or has an invalid owner ID or encoded filename. |
| `409` | The request is valid, but the supplied ID differs from the uploader's ID. The peer checks this before looking up the file, even when it is logged out. |
| `404` | There is no active local share for that name. This includes a pending or withdrawn share and a logged-out uploader. An open error of `ENODATA` also returns this code without changing share state. |
| `404` | The uploader cannot open the shared file as a readable regular file. Missing files, invalid paths, final symlinks, access denials and non-regular files fall here when the source check returns `ENOENT`, `ENOTDIR`, `ELOOP`, `EINVAL`, `EACCES` or `EPERM`. If the failing share still matches the current publication, the uploader marks it pending and queues an owner `REPORT`. |
| `503` | The source cannot be opened or checked for another reason, or the uploader cannot prepare the opened file for streaming. Preparation includes starting the file watch, initializing the local digest and reading metadata again to obtain a nonnegative initial size. The share stays active. |
| `200` followed by file frames | The uploader opened the file, started the watch, initialized the digest and obtained the initial size. It starts streaming the file. |

For any error code, the uploader attempts to send the code and closes
the socket. When a source failure invalidates a share, the owner sends
`REPORT` separately over the control connection. The `404` reply does
not wait for the report.

The uploader opens the file currently at the saved path. While a `SHARE`
for that filename is awaiting a response, `GET` waits and then checks
whether the file is shared. Logout, unshare or control loss prevents new
opens. An already open file can continue transferring while the client
is running.

### Transfer frames

After `200\r\n`, read zero or more data frames followed by one final frame.
The tags `<data>` and `<end>` are literal and case-sensitive.

| Header | Binary payload immediately after CRLF |
| --- | --- |
| `<data> <length>\r\n` | 1–65,536 bytes. Another frame follows. |
| `<end> <length>\r\n` | 0–65,536 bytes. Completes the transfer. A zero-byte file has only this frame with length 0. |

`length` is unsigned decimal. Payload can contain any byte. There is no
separator after a payload, total size field, checksum or acknowledgment.
A test peer can put all file bytes in data frames and finish with
`<end> 0\r\n`. The shipped uploader sends at most the initial file size
and puts its last block in the final frame. Frame boundaries can vary
with short reads. A source with an initial size of zero must return EOF
on a one-byte read. The uploader closes the socket after the final payload.

Before `<end>` the uploader compares the SHA-256 digest of the payload
bytes, including the buffered last block, with a second pass over the
same open file. Both digests stay local. A slow second pass can exceed
the receiver's 30-second read timeout. Keep the source stable during
the transfer. These checks do not provide an atomic snapshot.

After `200`, failures close the stream without a second status. A source
read error, early EOF or data from an apparently empty source invalidates
the local share. A digest mismatch, pending `inotify` event or change in
size, mtime or ctime detected during final checks also invalidates it.
Failure to compute a digest, read final metadata, check the watch or
write to the socket aborts the transfer without invalidating the share.
An invalidated share stays in the local catalog
as pending. The uploader queues an owner `REPORT` while connected. An
older transfer cannot invalidate a newer publication of the same name.

### Client completion and errors

- For a peer response, `404` means the file is unavailable, `409` means
  the selected endpoint has a different owner ID, and `400` or `503` is
  a transfer failure. An unexpected status, invalid frame, or EOF or
  timeout before the entire final payload also fails the download.
- Before connecting, the downloader rejects destinations matching its
  configuration, catalog or catalog lock path, even if the file is missing.
  The same basename in a different directory is allowed.
- The client writes to a temporary file and publishes it under the requested
  name after receiving the complete final payload and syncing the file. It does
  not wait for EOF. An existing destination is preserved. On Linux filesystems
  supporting `O_TMPFILE`, unfinished downloads have no directory entry, so the
  operating system reclaims them when the client exits. Other filesystems use a
  named temporary file which the client attempts to remove on failure or
  graceful cancellation. A forced stop may leave that fallback file behind.
- The downloader attempts a `REPORT` for connection, timeout and remote
  transfer failures while its control session is usable. Cancellation,
  local file errors, and peer-connect errors `EMFILE`, `ENFILE`, `ENOMEM`
  and `ENOBUFS` do not trigger a report. There is no automatic retry.
- A malformed, incomplete or unexpected control reply ends the control
  connection, clears results and disables new uploads. Startup requires
  `HELLO` to receive `200`, and `REPORT` accepts only bare `200`. Failed
  startup or control loss requires restarting the client to reconnect.

## Example exchange

The uploader has a readable file named `my notes.txt` containing the
five bytes `hello`. Both clients connect to the server from `127.0.0.1`
and use the same account with different IDs. Each row shows the complete
request and response bytes. The peer connection opens only for `GET`.

| Connection | Request | Response |
| --- | --- | --- |
| Uploader → server | `HELLO 20 9020\r\n` | `200\r\n` |
| Uploader → server | `REGISTER alice Pass1234\r\n` | `200\r\n` |
| Uploader → server | `LOGIN alice Pass1234\r\n` | `200\r\n` |
| Uploader → server | `SHARE 20 my%20notes.txt\r\n` | `200\r\n` |
| Downloader → server | `HELLO 10 9010\r\n` | `200\r\n` |
| Downloader → server | `LOGIN alice Pass1234\r\n` | `200\r\n` |
| Downloader → server | `SEARCH my%20notes.txt\r\n` | `200 1\r\n20 127.0.0.1 9020\r\n` |
| Downloader → `127.0.0.1:9020` | `GET 20 my%20notes.txt\r\n` | `200\r\n<end> 5\r\nhello` |
