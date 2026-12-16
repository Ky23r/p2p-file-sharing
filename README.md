# P2P file sharing

The server manages accounts, sessions, and file discovery. Clients publish
local files and transfer them directly over IPv4 TCP. The project uses C11,
POSIX sockets, pthreads, and OpenSSL. Ubuntu 20.04 is the project target.

## Build and run

Install `build-essential`, `libssl-dev`, and `python3`, then run `make`.
Run `make test` for the C checks and Python TCP integration tests.

Build and restart the server and all peers together. You can keep existing
accounts, ID files, catalogs and downloads. The server prints `READY` in
its terminal once it is listening. This is a local startup message.
On Ubuntu the uploader uses `inotify` and `/proc/self/fd` to watch an open
file. If it cannot start the watch for a `GET`, it returns `503` and closes
the peer connection.

Start the server in its own terminal.

```sh
./server
```

To run two clients on the same machine, give them separate ports, catalogs,
ID files, and download directories. Run each client in a separate terminal.

```sh
mkdir -p downloads-a downloads-b
./client --peer-port 9001 --config client-a.txt --index shares-a.txt --downloads downloads-a
./client --peer-port 9002 --config client-b.txt --index shares-b.txt --downloads downloads-b
```

If a login reports that the client ID is already in use, retry after the other
client logs out or disconnects. To keep both clients running, restart one
with a separate, unused `--config` path so it generates its own ID.

On a LAN, start the server with `--bind <server-LAN-IPv4>` and start each
workstation's client with `--server <server-LAN-IPv4>`. Allow TCP access to
the server's control port and to each peer's listener port. Use a trusted
network. Control traffic, including login credentials, is sent in plaintext.

### Options and defaults

| Program | Option | Default |
| --- | --- | --- |
| Server | `--bind IPv4` | `127.0.0.1` |
| Server | `--port PORT` | `9000` |
| Server | `--accounts PATH` | `data/server/accounts.db` |
| Server | `--log PATH` | `<accounts-path>.log` |
| Client | `--server IPv4` | `127.0.0.1` |
| Client | `--port PORT` | `9000` |
| Client | `--peer-port PORT` | `9001` |
| Client | `--config PATH` | `config.txt` |
| Client | `--index PATH` | `index.txt` |
| Client | `--downloads DIRECTORY` | Current directory |

Both programs accept `--help`. Create download directories and the parent
directories for custom storage paths before starting the programs.
The server needs read and write access to an existing service log so it
can check the last line before appending. Keep the client's catalog and
its `.lock` file in place while the client runs. The client loads the
catalog at startup and uses its in-memory list on subsequent logins.

## Client commands

| Command | Action |
| --- | --- |
| `register USER` | Create an account. |
| `login USER` | Log in and publish readable saved shares. |
| `logout` | Release the active client ID and remove its shared-file listings from the server. |
| `share PATH` | Save a local file in the catalog and advertise it when logged in. |
| `unshare NAME` | Remove a filename from the catalog and withdraw its advertisement. |
| `shares` | List catalog entries as `shared` or `pending`. |
| `search NAME` | Find other peers advertising the exact filename. |
| `download NUMBER` | Download a numbered result from the latest search. |
| `help` | Show the command list. |
| `quit` | Close the control connection and exit. |

Commands use lowercase. `register` and `login` prompt for a password with
terminal echo disabled. In a script, put the password on the next line.
File arguments can contain spaces and use the remainder of the command line.

Register an account, then log in on each client. Clients with different IDs
can use the same account. Share a readable file with `share PATH` on one
client. On the other, use `search NAME` with the file's exact basename,
then `download NUMBER` with the number shown for the desired peer. Search
excludes the requesting client and displays `Found <count>` before the
numbered results. A completed download is saved under the requested
filename in the download directory if that name is still available.

The client sends `HELLO <id> <port>` at startup and reannounces readable
files after login with `SHARE <id> <filename>`. A search returns the ID,
IPv4 address and port of each matching peer. The selected peer checks its
ID against `<owner-id>` in `GET <owner-id> <filename>` and opens the file
currently at the shared path. An interrupted transfer leaves the destination
untouched.

Share stable regular files. Before the final frame, the uploader reads
the open file a second time and compares SHA-256 digests locally. This
adds a full read per successful transfer. No digest travels over TCP.

When the peer connection or transfer fails, the downloader attempts
`REPORT <owner-id> <filename>` if its control session is usable. The server
attempts to log accepted reports. A report about another peer leaves its
listing in place. A report from the owner removes the owner's listing for
that filename. If the uploader detects that its source has become
unavailable or changed during an upload, it can mark the entry `pending`
and report the failure. The owner can restore the file and run `share PATH`
again. `unshare NAME` removes the saved entry.
Cancellation, local file errors and peer-connect errors `EMFILE`, `ENFILE`,
`ENOMEM` and `ENOBUFS` do not trigger downloader reports.
Downloads cannot use the paths of the ID file, catalog or catalog lock,
even if one disappears. A separate download directory allows those names.

## Project structure

| Path | Contents |
| --- | --- |
| `src/client/` | Command-line client, local files, and peer transfers |
| `src/server/` | Control server, accounts, session index, and service log |
| `src/common/`, `include/` | Shared protocol parsing and buffered TCP I/O |
| `data/server/` | Default account and log location |
| `docs/` | Protocol specification and task assignments in English and Vietnamese |
| `tests/` | Client and server test suites |
| `Makefile` | Builds `server` and `client` |

## Documentation

- [Protocol specification](docs/PROTOCOL.md) defines the wire commands,
  reply codes, and session and transfer flows.
- [Task assignments](docs/TASK_ASSIGNMENTS.md) lists team responsibilities and
  completion status.
