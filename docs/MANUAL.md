# Run and test the project

[Tiếng Việt](MANUAL.vi.md)

## Open the VMware VM

Extract the VM archive in one directory and open `p2p-file-sharing.vmx` in
VMware Workstation. Choose **I copied it** if prompted. Start the VM. The
Ubuntu 20.04 console signs in as `p2p-file-sharing` automatically. This user
has an empty console password and can run `sudo` without a password. See
`VM_CREDENTIALS.txt` beside the VMX. Application accounts are created in the
client and have their own passwords.

The project is installed on the VM disk with its dependencies and binaries.
The VM uses NAT. Its guest firewall is disabled for grading. Show its status
with `sudo ufw status verbose`.

```sh
cd ~/p2p-file-sharing
make
make test
python3 tools/protocol_test.py selftest
```

`make test` runs the C checks, TCP tests, downloader fixtures and client/server
integration tests. Allow a few minutes for timeout cases. One server test
requires root to drop privileges and is skipped in the normal-user suite.
`selftest` launches fresh instances in temporary directories, checks the
control protocol and verifies empty and binary transfers. It prints
`ALL SUBMISSION PROTOCOL CHECKS PASSED` on success. Both commands use
temporary data and ports.

## Manual demo

Run `bash scripts/demo.sh init` in the project directory, then use three
consoles. In VMware you can switch between `tty1`, `tty2` and `tty3` with
Ctrl+Alt+F1/F2/F3. If VMware intercepts the combination, press and release
Space while holding Ctrl+Alt, then press the function key. On extra consoles,
enter username `p2p-file-sharing` and press Enter if asked for a password.

| Console | Command from `~/p2p-file-sharing` | Expected |
| --- | --- | --- |
| 1 | `bash scripts/demo.sh server` | `READY` on TCP port 9000 |
| 2 | `bash scripts/demo.sh a` | Client A, ID 20, peer port 9001 |
| 3 | `bash scripts/demo.sh b` | Client B, ID 10, peer port 9002 |

In A, run `register demo`, then enter `DemoPass123!` at the password prompt.
Register once per demo database. In both clients, run `login demo` and enter
the same password. Each must print `Logged in`. Type the following commands
inside the indicated client.

| Step | Client command | Expected |
| --- | --- | --- |
| 1 | A: `share .demo/source/hello.txt` | `Shared` |
| 2 | B: `search hello.txt`, then `download 1` | `Found 1`, row for client 20, then `Downloaded hello.txt` |
| 3 | B: `download 1` again | Existing destination is preserved |
| 4 | A: `share .demo/source/empty.bin`; B: `search empty.bin`, then `download 1` | Empty file is downloaded |
| 5 | A: `share .demo/source/sample +%.bin`; B: `search sample +%.bin`, then `download 1` | Binary file is downloaded |
| 6 | A: `unshare hello.txt`; B: `search hello.txt` | `Unshared`, then `Found 0` |
| 7 | A: `logout`; B: `search empty.bin` | `Found 0`. Log A in again to republish the saved share |

Compare the downloaded bytes from a shell.

```sh
cmp .demo/source/hello.txt .demo/b/downloads/hello.txt
cmp .demo/source/empty.bin .demo/b/downloads/empty.bin
cmp '.demo/source/sample +%.bin' '.demo/b/downloads/sample +%.bin'
```

Use `quit` to exit the clients and Ctrl+C to stop the server. Keep old
downloads in another directory if repeating the demo with the same filenames.

## Test over TCP

Keep the demo server running, and keep A logged in with `hello.txt` shared.

```sh
python3 tools/protocol_test.py server --host 127.0.0.1 --port 9000
python3 tools/protocol_test.py peer --host 127.0.0.1 --port 9001 \
  --id 20 --file hello.txt --expected .demo/source/hello.txt
```

For host tests, run `ip -4 addr` in Ubuntu and use the VM IPv4 address instead
of `127.0.0.1`. Run the Python script from the source package on the host. On
Windows, use `python` and omit `--expected` if the reference file is unavailable.
The server probe creates one randomly named application account in the
server's database. The peer probe validates file frames and reports size and
SHA-256. With `--expected`, it compares the received file to the reference.
Try `--id 21 --expect-status 409` for the wrong owner or
`--id 20 --expect-status 404` after A unshares the file.

The demo server listens on all guest IPv4 interfaces. NAT allows the VMware
host to reach the VM. For a separate physical LAN machine, use a reachable
bridged network or map the required ports. The server records the IPv4 source
of each peer's control connection. The requested uploader's peer port must
also be reachable from the downloader. Each running client needs a distinct
ID file and peer port. Use `./server --help` and `./client --help` for options.

For an instructor-written harness, use [PROTOCOL.md](PROTOCOL.md). Keep the
owner's control socket open after SHARE, read the advertised number of SEARCH
rows, then open a separate socket to the selected peer. Read binary payloads
by length. `READY` is printed on the server console. TCP sends no greeting.
