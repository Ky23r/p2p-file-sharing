# Error handling

[Tiếng Việt](ERROR_HANDLING.vi.md)

The [protocol specification](PROTOCOL.md) defines request syntax, reply codes,
and file transfer framing.

## Startup and local storage

| Situation | Handling |
| --- | --- |
| Invalid address, port, or option | The affected program prints an error and exits. |
| Listening port unavailable, or the client cannot connect to the server or complete `HELLO` | The affected program prints an error and exits. |
| `config.txt` is missing | The client generates and saves a random 32-bit ID. |
| `config.txt` is unreadable or contains an invalid ID | The client reports an error, preserves the file, and exits. |
| `index.txt` is missing | The client creates an empty catalog to reserve its pathname. Choose a separate `--downloads` directory if the requested name collides. |
| `index.txt` is invalid, unsafe to open, or its `.lock` file is locked by another process | The client preserves the catalog and exits. Keep both files in place while the client runs. The client loads the catalog at startup and reuses the in-memory entries on login. |
| The account database is unreadable, invalid, unsafe to open, or locked | The server preserves the database and fails startup. |
| The service log cannot be opened safely for reading and appending, or points to the account database | The server fails startup. An existing log must allow the server user to read and write it so the server can check the last byte. |
| A log write fails during operation | The server continues processing requests and warns once per run of failed writes. It separates a partial line from the next record when writes resume or the server restarts. Lost record contents are not recovered. |

## Control connection and accounts

| Situation | Handling |
| --- | --- |
| A TCP read contains part of a command or multiple commands | The receiver buffers bytes and reads one complete CRLF line at a time. The server processes commands in order. |
| Malformed or unsupported command within the line limit | The server replies `400` and continues on the same connection. |
| Control line exceeds 65,536 bytes before LF, counting any CR | The server logs `command=UNKNOWN result=400 reason=LINE_TOO_LONG`, attempts to send `400` and closes that connection. This applies even if LF has yet to arrive. |
| EOF, a 30-second read timeout, or another read error before a complete command | The server discards the partial command and closes the connection without a reply. It releases the ID and removes the session's shares. |
| A reply is interrupted or active socket I/O fails | The affected connection ends. The server releases the ID and removes the session's shares. The client clears its search results and stops serving new uploads after control failure. |
| Client is idle or its network disappears | Healthy idle connections stay open. When TCP keepalive detects a dead connection, the server releases the ID and removes the session's shares. |
| TCP connection accepted, but control session setup fails | The server attempts to send `503` and closes the connection. |
| Repeated `HELLO`, valid login credentials before `HELLO`, or a logged-in `SHARE` with a mismatched ID | The server replies `400` and preserves the existing session state. |
| Unknown account, wrong password, or a protected command sent while logged out | The server replies `401`. The client can correct the credentials or log in and retry. |
| Duplicate username on registration, or `REGISTER` or `LOGIN` while logged in | The server replies `409` and keeps the connection open. |
| Valid login credentials with an ID already active on another session | The server replies `409` and keeps the connection open. A logged-out client recognizes this as an ID conflict and can retry after the other session releases the ID. |
| Internal account, share, or search error | The server replies `500` and keeps the connection open. Account creation succeeds only after the new record is synced to disk. |
| Unexpected or incomplete server reply | The client discards the reply, clears its search selection, and closes the control connection. |
| Server shuts down | The server closes active connections and discards the in-memory index. Accounts persist across restart. |

## Sharing and discovery

| Situation | Handling |
| --- | --- |
| User shares a directory, a file the client cannot open for reading, or another local file with the same basename | The client rejects the operation before sending `SHARE` and keeps the existing catalog entry, if any. |
| Saving `index.txt` fails during share or unshare | Before replacement, the client checks the old records and file metadata. If it detects an external edit or cannot save, it preserves the file on disk and keeps its previous in-memory state. Stop the client and check the catalog before restarting. |
| A repeat `share PATH` finds that the advertised file is missing but can still resolve its parent directory | For the exact saved path the client marks the entry `pending` and sends `UNSHARE` while online. Restore the file and repeat `share PATH`. If the parent directory has moved, the listing may remain until a failed `GET` or explicit `unshare NAME`. |
| Share is saved while logged out, or its first registration is rejected | The catalog entry stays pending. The next successful login or another `share PATH` can publish it. |
| The first read fails, returns data for a zero-byte source or returns EOF for a nonempty source | The client keeps the saved entry and skips publication. Fix the source and retry `share PATH`. An empty regular file that returns EOF is valid. |
| A `GET` arrives before the `SHARE` reply for that name | The worker waits for the reply and rechecks the listing. Losing control wakes waiting workers and disables service. |
| Another `SHARE` is rejected for a readable file already advertised | The existing listing and upload access are preserved. |
| The server rejects `UNSHARE` after local removal | The client stops serving new requests for the file and reports the rejection. Repeat `unshare NAME` to withdraw the listing. The withdrawal also occurs on logout or disconnect. |
| The `UNSHARE` reply is lost after local removal | The client ends the failed control connection. The saved catalog keeps the file removed on the next login. |
| No other logged-in client shares the exact filename | The server returns `200 0`. The client displays `Found 0`. Starting any search clears the previous results. |
| The user selects an invalid download result number | The client rejects the selection before opening a peer connection. |
| Search result list is incomplete or contains an invalid, duplicate, out-of-order, or self-referencing row | The client rejects the whole list and closes the control connection. |

## Download failures

| Situation | Handling |
| --- | --- |
| Malformed, unsupported or oversized peer request | The uploader attempts to send `400` and closes the peer connection. |
| The peer cannot read a complete request because of EOF, a timeout or a read error | The uploader closes the connection without sending a status. |
| No active local share, including a pending or withdrawn share | The uploader attempts to send `404` and closes the peer connection. Share state stays unchanged. |
| The active source is missing, inaccessible or otherwise fails a source check classified as `404` | If the failing share still matches the current publication, the uploader marks it pending and queues an owner `REPORT`. The uploader attempts to send `404` and closes the peer connection. |
| A different source-open error occurs, or the uploader cannot obtain the initial file size, start its `inotify` watch or initialize SHA-256 | The uploader attempts to send `503` and closes the peer connection. The failure does not withdraw the share. |
| A peer connection or transfer fails, the reply is malformed, or the stream ends before the complete final frame | The downloader indicates failure and attempts to remove its temporary file. It attempts `REPORT` when the control session is usable, except for the local errors listed below. |
| The selected endpoint belongs to a peer with a different owner ID | The uploader returns `409`. The downloader treats the search result as stale and handles the download failure as above. It does not search again automatically. |
| The file changed before it was opened and is still readable at the saved path | The uploader serves the current contents. |
| A source read fails, the size disagrees with EOF or the final source checks detect a change, including a mismatch between the two local SHA-256 digests | The uploader applies the same pending and owner `REPORT` rules as for a failing source check and closes before `<end>`. The downloader handles the incomplete stream as a transfer failure. |
| After `200`, computing a digest, reading final metadata, checking the file watch or writing to the peer socket fails | The uploader aborts the transfer and keeps the share active. |
| Temporary file cleanup fails | The client warns on stderr and retains the primary result. Check directory permissions and any leftover file. |
| Destination matches the configured ID, catalog or catalog lock path | The client refuses the download before connecting, even when the file is missing. Use a separate `--downloads` directory for the same name. |
| Destination exists, or local creation, write, sync, or publication fails | The downloader reports a local file error, preserves any existing destination, and removes its temporary file when possible. |
| Client is interrupted or exits | The client closes its sockets, restores terminal echo if needed, and discards incomplete downloads when possible. Completed downloads are retained. |

Under the [REPORT rules](PROTOCOL.md#report), the server logs downloader
reports. An owner report withdraws that name from its session. Restore the
source and run `share PATH` or log in again to republish. Use `unshare NAME`
to remove the saved entry. Local file errors, cancellation and peer-connect
errors `EMFILE`, `ENFILE`, `ENOMEM` and `ENOBUFS` do not trigger a downloader
report. A rejected report or a lost reply ends the control session. The
server clears that session's listings, and unsent reports do not carry over.
