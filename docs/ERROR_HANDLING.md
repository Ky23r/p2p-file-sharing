# Error handling

[Tiếng Việt](ERROR_HANDLING.vi.md)

The [protocol specification](PROTOCOL.md) defines request syntax, reply codes,
and file transfer framing.

## Startup and local storage

| Situation | Handling |
| --- | --- |
| Invalid address, port, or option | The affected program prints an error and exits. |
| Listening port unavailable, or control connection cannot be established | The affected program reports the socket error and exits. A connection failure to a selected peer instead fails that download. |
| `config.txt` is missing | The client generates and saves a random 32-bit ID. |
| `config.txt` is unreadable or contains an invalid ID | The client reports an error, preserves the file, and exits. |
| `index.txt` is missing | The client creates an empty catalog to reserve its pathname. Choose a separate `--downloads` directory if the requested name collides. |
| `index.txt` is invalid, unsafe to open, or locked by another process | The client preserves the catalog and exits. |
| The account database is unreadable, invalid, unsafe to open, or locked | The server preserves the database and fails startup. |
| The service log cannot be opened safely or points to the account database | The server fails startup. If a log write fails during operation, request processing continues. |

## Control connection and accounts

| Situation | Handling |
| --- | --- |
| A TCP read contains part of a command or multiple commands | The receiver buffers bytes and reads one complete CRLF line at a time. The server processes commands in order. |
| Malformed or unsupported command | The server replies `400` and continues on the same connection. |
| Control line exceeds 65,537 bytes including CRLF | The server logs `command=UNKNOWN result=400 reason=LINE_TOO_LONG`, attempts to send `400` and closes that connection. |
| The server reaches EOF or the 30-second inactivity timeout while reading a partial command | The server discards the partial command and closes the connection without a reply. It releases the ID and removes the session's shares. |
| A reply is interrupted or active socket I/O fails | The affected connection ends. The server releases the ID and removes the session's shares. The client clears its search results and stops serving new uploads after control failure. |
| Client is idle or its network disappears | Healthy idle connections stay open. TCP keepalive detects a lost connection, after which the server releases the ID and shares. |
| The server cannot create a control session | The server attempts to send `503` and closes the incoming connection. |
| Missing or different `HELLO` version | The server replies `400`. The client suggests checking the version and exits. Rebuild both sides together. |
| Repeated `HELLO`, valid login credentials before `HELLO`, or a logged-in `SHARE` with a mismatched ID | The server replies `400` and preserves the existing session state. |
| Unknown account, wrong password, or a protected command sent while logged out | The server replies `401`. The client can correct the credentials or log in and retry. |
| Duplicate username on registration, or `REGISTER` or `LOGIN` while logged in | The server replies `409` and keeps the connection open. |
| Valid login credentials with an ID already active on another session | The server replies `409` and keeps the connection open. A logged-out client recognizes this as an ID conflict and can retry after the other session releases the ID. |
| Internal account, share, or search error | The server replies `500` and keeps the connection open. Account creation succeeds only after the new record is synced to disk. |
| Unexpected or incomplete server reply | The client discards the reply, clears its search selection, and closes the control connection. |

## Sharing and discovery

| Situation | Handling |
| --- | --- |
| User shares a directory, a file the client cannot read, or another local file with the same basename | The client rejects the operation before sending `SHARE` and keeps the existing catalog entry, if any. |
| Saving `index.txt` fails during share or unshare | The client reports a local error and preserves the previous catalog and its serving state. |
| Share is saved while logged out, or its first registration is rejected | The catalog entry stays pending. The next successful login or another `share PATH` can publish it. |
| The source cannot be read consistently for SHA-256 | The client keeps the local entry and skips this registration. Fix the source and retry `share PATH`. |
| `SHARE` succeeds but `READY` is rejected | The client disables this revision. Retry `share PATH`. A lost control response ends the session and clears its entries. |
| Another `SHARE` is rejected for a readable file already advertised | The existing listing and upload access are preserved. |
| The server rejects `UNSHARE` after local removal | The client stops serving new requests for the file and reports the rejection. Repeat `unshare NAME` to withdraw the listing. The withdrawal also occurs on logout or disconnect. |
| The `UNSHARE` reply is lost after local removal | The client ends the failed control connection. The saved catalog keeps the file removed on the next login. |
| No matches or the user selects an invalid result number | The client displays `Found 0` for an empty search and rejects an invalid selection. Starting a new search or ending the session clears the previous selection. |
| Search result list is incomplete or contains an invalid, duplicate, out-of-order, or self-referencing row | The client rejects the whole list and closes the control connection. |

## Download failures

| Situation | Handling |
| --- | --- |
| Invalid peer request | The uploader attempts to send `400` and closes the peer connection. |
| The filename has no active share (never shared, pending publication, or withdrawn), or the shared file is missing or inaccessible | The uploader attempts to send `404` and closes the peer connection. |
| A temporary error prevents opening the source | The uploader attempts to send `503` and closes the peer connection. |
| Peer connection is refused or times out, the reply is malformed, or the stream ends before a complete final frame | The downloader reports a failed transfer and removes its temporary file when possible. |
| Another ID uses the port, the revision is stale or the source changed before `GET` | The peer returns `409`. The downloader reports `STALE` and discards its temporary file. Search again. |
| The uploader detects a source change after `200` | It closes the connection before `<end>` and reports `SOURCE_CHANGED`. The incomplete transfer is discarded. |
| Wrong byte count or a digest mismatch despite correct length | The downloader reports `TRANSFER` or `INTEGRITY`, removes its temporary file and preserves the destination. |
| Temporary file cleanup fails | The client warns on stderr and retains the primary result. Check directory permissions and any leftover file. |
| Destination exists, or local creation, write, sync, or publication fails | The downloader reports a local file error, preserves any existing destination, and removes its temporary file when possible. |
| Client is interrupted or exits | The client closes its sockets, restores terminal echo if needed, and discards incomplete downloads when possible. Completed downloads are retained. |
| Server shuts down | The server closes active connections and discards the in-memory index. Accounts persist across restart. |

Under the [REPORT rules](PROTOCOL.md#report), the downloader reports
peer and network failures while its session is active. The server records
the last failure for the exact listing. Only the owner's `SOURCE_MISSING`
or `SOURCE_CHANGED` withdraws that revision. Detection occurs on open or
during upload. The owner can republish with `share PATH`, remove the entry
with `unshare NAME` or log in again to republish readable files. The
downloader can select another peer. Logout or disconnect removes all
listings for that session.
