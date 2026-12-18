# P2P file sharing

[Tiếng Việt](README.vi.md)

The server manages accounts, sessions and file discovery. Clients share local
files and transfer them directly over IPv4 TCP. The project uses C11, POSIX
sockets, pthreads and OpenSSL, and targets Ubuntu 20.04 x86-64.

Build and run the automated tests from the repository root.

```sh
make
make test
python3 tools/protocol_test.py selftest
```

Install `build-essential`, `libssl-dev` and `python3` on a fresh Ubuntu machine.
The submission VM has the build dependencies installed.

- [Application manual](docs/MANUAL.md) covers VMware, the two-client demo and external tests.
- [Protocol specification](docs/PROTOCOL.md) defines the wire format, state and responses.
- [Team assignments](docs/TASK_ASSIGNMENTS.md) maps responsibilities to the project rubric.

The Makefile builds `server` from `src/server` and `client` from `src/client`.
Shared protocol and TCP I/O code lives in `src/common` and `include`. The
`tests` directory contains C and Python suites. `tools/protocol_test.py` is an
independent TCP test program.
