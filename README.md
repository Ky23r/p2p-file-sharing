# P2P file sharing

The server manages accounts, sessions, and file discovery. Clients publish
local files and transfer them directly over IPv4 TCP. The project uses C11,
POSIX sockets, pthreads, and OpenSSL. Ubuntu 20.04 is the project target.

## Build and run

Install `build-essential`, `libssl-dev`, and `python3`, then run `make`.
Run `make test` for the C checks and Python TCP integration tests.

Build and restart the server and **all** peers together. Wire protocol v2
requires `HELLO <id> <port> 2`. A v1 binary cannot join a v2 session.
Keep existing accounts, ID files, catalogs and downloads. The terminal
commands are unchanged.

Start the server in its own terminal and wait for `READY`.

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

## Client commands

| Command | Action |
| --- | --- |
| `register USER` | Create an account. |
| `login USER` | Log in and publish readable saved shares. |
| `logout` | Release the active client ID and its advertisements. |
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

Register and log in on each client. Share a readable file with `share PATH`
on one client. On the other, use `search NAME` with the file's basename,
then `download NUMBER` with the number shown for the desired peer. Search
displays `Found <count>` before the numbered results. A completed download
is saved under the requested filename in the download directory.

After login the client reads each saved source to compute SHA-256. Sharing
a new file or publishing it again also reads it once. A file becomes
discoverable after the owner enables uploads for the assigned revision
and sends `READY`. The downloader verifies the selected owner, revision,
length and digest before publishing a file. Existing destinations are
preserved. The client reserves its catalog path at startup.

If the owner detects a missing or changed source on a download request,
it reports that revision for withdrawal. The local entry becomes `pending`.
Restore the source and run `share PATH` to publish it again, or use
`unshare NAME` to remove it. Search again after a stale result. A downloader
report alone records the error and leaves the owner's listing available.
Local disk errors and cancellation do not trigger peer reports.

## Project structure

| Path | Contents |
| --- | --- |
| `src/client/` | Command-line client, local files, and peer transfers |
| `src/server/` | Control server, accounts, session index, and service log |
| `src/common/`, `include/` | Shared protocol parsing and buffered TCP I/O |
| `data/server/` | Default account and log location |
| `docs/` | Protocol, error handling, and task assignments |
| `Makefile` | Builds `server` and `client` |

## Documentation

- [Protocol specification](docs/PROTOCOL.md) defines the wire commands,
  reply codes, and session and transfer flows.
- [Error handling](docs/ERROR_HANDLING.md) covers failures and recovery.
- [Task assignments](docs/TASK_ASSIGNMENTS.md) lists team responsibilities and
  completion status.
