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
Register once per demo database. If you are repeating the demo, move the old
files out of `.demo/b/downloads` before starting the download steps. In both
clients, run `login demo` and enter the same password. Wait for `Logged in`
and for the `p2p>` prompt to return. Type the following commands inside the
indicated client.

| Step | Client command | Expected |
| --- | --- | --- |
| 1 | A: `share .demo/source/hello.txt` | `Shared` |
| 2 | B: `search hello.txt`, then `download 1` | `Found 1`, row for client 20, then `Downloaded hello.txt` |
| 3 | B: `download 1` again | Existing destination is preserved |
| 4 | A: `share .demo/source/empty.bin`; B: `search empty.bin`, then `download 1` | Empty file is downloaded |
| 5 | A: `share .demo/source/sample +%.bin`; B: `search sample +%.bin`, then `download 1` | Binary file is downloaded |
| 6 | A: `unshare hello.txt`; B: `search hello.txt` | `Unshared`, then `Found 0` |
| 7 | A: `logout`; B: `search empty.bin` | `Found 0` |
| 8 | A: `login demo`; wait for `Shared` and the `p2p>` prompt; B: `search empty.bin` | `Found 1` after A republishes the saved share |

If you also run the [TCP tests](#test-over-tcp), run the successful `GET`
and the wrong-ID check after step 1 and before step 6. Run the `404` check
immediately after step 6, with A still logged in.

Compare the downloaded bytes from a shell.

```sh
cmp .demo/source/hello.txt .demo/b/downloads/hello.txt
cmp .demo/source/empty.bin .demo/b/downloads/empty.bin
cmp '.demo/source/sample +%.bin' '.demo/b/downloads/sample +%.bin'
```

Use `quit` to exit the clients and Ctrl+C to stop the server when the checks
are complete.

### Verify automatic client IDs

With the demo server running, open another Ubuntu shell in the project
directory. Run the commands below in order. Record the client ID printed
at startup and enter `quit` after each launch.

```sh
id_dir=$(mktemp -d)
./client --config "$id_dir/a.id" --index "$id_dir/a.index" --peer-port 9011
./client --config "$id_dir/b.id" --index "$id_dir/b.index" --peer-port 9012
./client --config "$id_dir/a.id" --index "$id_dir/a.index" --peer-port 9011
```

The first two launches generate and save an ID in each new config file.
Compare those IDs and check that the third launch reuses the first ID.

## Test over TCP

Leave the demo server and A running. Each platform has one block to run
while `hello.txt` is shared and a second block to run after A unshares it.

### From the Ubuntu VM

Run this block after A shares `hello.txt` and prints `Shared`.

```sh
python3 tools/protocol_test.py server --host 127.0.0.1 --port 9000
python3 tools/protocol_test.py peer --host 127.0.0.1 --port 9001 \
  --id 20 --file hello.txt --expected .demo/source/hello.txt
python3 tools/protocol_test.py peer --host 127.0.0.1 --port 9001 \
  --id 21 --file hello.txt --expect-status 409
```

In A, run `unshare hello.txt` and wait for `Unshared`. With A still logged in,
run this block.

```sh
python3 tools/protocol_test.py peer --host 127.0.0.1 --port 9001 \
  --id 20 --file hello.txt --expect-status 404
```

### From the Windows host or another LAN machine

In Ubuntu, run `ip -4 addr` and use the VM's IPv4 address on the network
reachable from the test machine. For VMware NAT, the Windows host needs a
working connection to the VM's virtual network, normally VMnet8. For a
separate LAN machine, use Bridged if the LAN permits it and check that the
VM is reachable. With NAT port forwarding, a direct TCP probe can use the
mapped host address and port. A full `SEARCH` and `GET` test also requires
the peer endpoint returned by `SEARCH` to be reachable from the downloader.

`SEARCH` returns the IPv4 source address of the uploader's control
connection. The default demo A connects over `127.0.0.1`, so its `SEARCH`
entry contains `127.0.0.1` even when the downloader is outside the VM. For
an external test that uses the returned endpoint, start A in Ubuntu with
the VM address before logging in and sharing. Quit any existing A first.

```sh
read -r -p 'VM IPv4 address: ' vm_ip
SERVER_IP="$vm_ip" bash scripts/demo.sh a
```

On Windows, open PowerShell in the extracted source directory. With the
server and A running and `hello.txt` shared, run this block. Both ports should
show `TcpTestSucceeded : True`.

```powershell
$vmIp = Read-Host 'VM IPv4 address'
Test-NetConnection -ComputerName $vmIp -Port 9000
Test-NetConnection -ComputerName $vmIp -Port 9001
python tools/protocol_test.py server --host $vmIp --port 9000
python tools/protocol_test.py peer --host $vmIp --port 9001 --id 20 --file hello.txt
python tools/protocol_test.py peer --host $vmIp --port 9001 --id 21 --file hello.txt --expect-status 409
```

In A, run `unshare hello.txt` and wait for `Unshared`. With A still logged in,
run this block in the same PowerShell window.

```powershell
python tools/protocol_test.py peer --host $vmIp --port 9001 --id 20 --file hello.txt --expect-status 404
```

The server probe creates one randomly named application account in the
server's database. The peer probe validates frames and reports size and
SHA-256. Add `--expected` with a local copy of the source file to compare
the received content. Each running client needs a distinct ID file and
peer port. Use `./server --help` and `./client --help` for options.

For an instructor-written harness, use [PROTOCOL.md](PROTOCOL.md). Keep the
owner's control socket open after SHARE, read the advertised number of SEARCH
rows, then open a separate socket to the selected peer. Read binary payloads
by length. `READY` is printed on the server console. TCP sends no greeting.
