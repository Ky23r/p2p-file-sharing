#!/usr/bin/env python3
"""Independent TCP checks using Python 3.8+; see docs/MANUAL.md."""

import argparse
from contextlib import ExitStack
import hashlib
from pathlib import Path
import queue
import secrets
import socket
import subprocess
import sys
import tempfile
import threading
from urllib.parse import quote_from_bytes


def check(condition, description):
    if not condition:
        raise AssertionError(description)
    print("PASS " + description, flush=True)


def encode_filename(name):
    """Return the canonical wire token for a decoded basename."""
    raw = name.encode("utf-8")
    if not 1 <= len(raw) <= 255 or name in (".", ".."):
        raise ValueError("filename must be a basename of 1..255 UTF-8 bytes")
    if any(byte < 32 or byte == 127 or byte in (47, 92) for byte in raw):
        raise ValueError("invalid filename byte")
    return quote_from_bytes(raw, safe="-._~")


class ProtocolConnection:
    """Read CRLF lines and binary payloads from the same TCP stream."""

    def __init__(self, host, port, timeout=10):
        self.socket = socket.create_connection((host, port), timeout=timeout)
        self.stream = self.socket.makefile("rb")

    def __enter__(self):
        return self

    def __exit__(self, *unused):
        self.stream.close()
        self.socket.close()

    def read_line(self):
        line = self.stream.readline(65538)
        if not line.endswith(b"\r\n") or len(line) > 65537:
            raise AssertionError("missing, oversized or non-CRLF reply: %r" % line[:100])
        return line[:-2]

    def expect(self, command, expected):
        self.socket.sendall(command.encode("ascii") + b"\r\n")
        actual = self.read_line()
        # Avoid displaying passwords in transcripts.
        verb = command.split(" ", 1)[0]
        check(actual == expected, "%s -> %r (expected %r)" % (verb, actual, expected))
        return actual

    def search(self, name):
        self.socket.sendall(("SEARCH " + name + "\r\n").encode("ascii"))
        header = self.read_line().split(b" ")
        if len(header) != 2 or header[0] != b"200" or not header[1].isdigit():
            raise AssertionError("invalid SEARCH header: %r" % header)
        count = int(header[1])
        if count > 100000:
            raise AssertionError("probe refuses more than 100000 search rows")
        rows = []
        for _ in range(count):
            fields = self.read_line().split(b" ")
            if len(fields) != 3 or not fields[0].isdigit() or not fields[2].isdigit():
                raise AssertionError("invalid search row: %r" % fields)
            identity, address, port = int(fields[0]), fields[1].decode("ascii"), int(fields[2])
            canonical = socket.inet_ntop(socket.AF_INET, socket.inet_pton(socket.AF_INET, address))
            if canonical != address or not 0 <= identity <= 4294967295 or not 1 <= port <= 65535:
                raise AssertionError("invalid endpoint")
            if rows and identity <= rows[-1][0]:
                raise AssertionError("search IDs must increase strictly")
            rows.append((identity, address, port))
        return rows


def test_server(host, port):
    """Creates one random persistent account; all advertisements are withdrawn."""
    username = "probe_" + secrets.token_hex(8)
    password = "ProbeTest!42"
    owner_id = secrets.randbelow(4294967294)
    viewer_id = owner_id + 1
    name = encode_filename(username + " +%.bin")
    with ExitStack() as stack:
        owner, viewer, duplicate = [
            stack.enter_context(ProtocolConnection(host, port)) for _ in range(3)
        ]
        viewer.expect("SEARCH " + name, b"401")
        owner.expect("REGISTER " + username + " " + password, b"200")
        owner.expect("REGISTER " + username + " " + password, b"409")
        owner.expect("LOGIN " + username + " " + password, b"400")
        owner.expect("HELLO %d 19001" % owner_id, b"200")
        owner.expect("HELLO %d 19001" % owner_id, b"400")
        owner.expect("LOGIN " + username + " WrongPass42", b"401")
        owner.expect("LOGIN " + username + " " + password, b"200")
        owner.expect("REGISTER another_user " + password, b"409")
        viewer.expect("HELLO %d 19002" % viewer_id, b"200")
        viewer.expect("LOGIN " + username + " " + password, b"200")
        duplicate.expect("HELLO %d 19003" % owner_id, b"200")
        duplicate.expect("LOGIN " + username + " " + password, b"409")
        owner.expect("SHARE %d %s" % (viewer_id, name), b"400")
        owner.expect("SHARE %d bad%%2f.bin" % owner_id, b"400")
        owner.expect("SHARE %d %s" % (owner_id, name), b"200")
        owner.expect("SHARE %d %s" % (owner_id, name), b"200")
        check(owner.search(name) == [], "SEARCH excludes the requester")
        rows = viewer.search(name)
        check(len(rows) == 1 and rows[0][0] == owner_id and rows[0][2] == 19001,
              "SEARCH returns one endpoint with correct ID and port")
        owner.socket.sendall(b"LOGOUT extra\r\nUNKNOWN\r\n")
        check([owner.read_line(), owner.read_line()] == [b"400", b"400"],
              "pipelined invalid requests preserve framing")
        owner.socket.sendall(b"SEAR")
        owner.socket.sendall(("CH " + name + "\r\n").encode("ascii"))
        check(owner.read_line() == b"200 0", "request split across sends is accepted")
        viewer.expect("UNSHARE " + name, b"200")
        viewer.expect("REPORT %d %s" % (owner_id, name), b"200")
        check(viewer.search(name) == rows, "other peer's UNSHARE/REPORT preserves owner's listing")
        owner.expect("REPORT %d %s" % (owner_id, name), b"200")
        check(viewer.search(name) == [], "owner REPORT withdraws listing")
        owner.expect("SHARE %d %s" % (owner_id, name), b"200")
        owner.expect("UNSHARE " + name, b"200")
        check(viewer.search(name) == [], "UNSHARE withdraws listing")
        owner.expect("SHARE %d %s" % (owner_id, name), b"200")
        owner.expect("LOGOUT", b"200")
        check(viewer.search(name) == [], "LOGOUT removes owner's listings")
        owner.expect("SEARCH " + name, b"401")
        duplicate.expect("LOGIN " + username + " " + password, b"200")
        duplicate.expect("LOGOUT", b"200")
        owner.expect("LOGIN " + username + " " + password, b"200")
        owner.expect("LOGOUT", b"200")
        viewer.expect("LOGOUT", b"200")
    print("Server protocol checks passed; created account: " + username)


def test_peer(host, port, identity, filename, expected=None, expected_status=200):
    with ProtocolConnection(host, port, timeout=35) as peer:
        peer.expect("GET %d %s" % (identity, encode_filename(filename)), str(expected_status).encode("ascii"))
        if expected_status != 200:
            check(peer.stream.read(1) == b"", "peer closes after error status")
            return
        digest, size = hashlib.sha256(), 0
        while True:
            fields = peer.read_line().split(b" ")
            if len(fields) != 2 or fields[0] not in (b"<data>", b"<end>") or not fields[1].isdigit():
                raise AssertionError("invalid transfer frame: %r" % fields)
            length = int(fields[1])
            if length > 65536 or (length == 0 and fields[0] == b"<data>"):
                raise AssertionError("invalid frame length")
            remaining = length
            while remaining:
                payload = peer.stream.read(remaining)
                if not payload:
                    raise AssertionError("EOF before complete final payload")
                digest.update(payload)
                size += len(payload)
                remaining -= len(payload)
            if fields[0] == b"<end>":
                break
        check(peer.stream.read(1) == b"", "uploader closes after final payload")
        if expected is not None:
            expected_digest, expected_size = hashlib.sha256(), 0
            with Path(expected).open("rb") as source:
                for payload in iter(lambda: source.read(65536), b""):
                    expected_digest.update(payload)
                    expected_size += len(payload)
            check(size == expected_size and digest.digest() == expected_digest.digest(),
                  "received bytes equal reference file")
        print("Received %d bytes; SHA256=%s" % (size, digest.hexdigest()))


class Process:
    def __init__(self, command, directory):
        self.errors = tempfile.TemporaryFile()
        self.process = subprocess.Popen(command, cwd=str(directory), stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, stderr=self.errors,
                                        text=True, bufsize=1)
        self.lines = queue.Queue()
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        for line in self.process.stdout:
            self.lines.put(line.rstrip("\n"))
        self.lines.put(None)

    def __enter__(self):
        return self

    def __exit__(self, *unused):
        if self.process.poll() is None:
            self.process.terminate()
        try:
            self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait(timeout=5)
        self.process.stdin.close()
        self.reader.join(timeout=2)
        self.process.stdout.close()
        self.errors.close()

    def send(self, text):
        self.process.stdin.write(text + "\n")
        self.process.stdin.flush()

    def expect(self, text):
        try:
            actual = self.lines.get(timeout=40)
        except queue.Empty:
            actual = "<timeout>"
        if actual != text:
            self.errors.seek(0)
            raise AssertionError("expected %r, got %r; stderr=%r" % (text, actual, self.errors.read()))
        print("PASS application output: " + text, flush=True)


def free_port():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


def selftest(root):
    root = Path(root).resolve()
    with tempfile.TemporaryDirectory(prefix="p2p-submission-") as temporary, ExitStack() as stack:
        work = Path(temporary)
        control_port = free_port()
        server = stack.enter_context(Process([str(root / "server"), "--port", str(control_port),
                                              "--accounts", str(work / "accounts.db")], work))
        server.expect("Listening on 127.0.0.1:%d" % control_port)
        server.expect("READY")
        test_server("127.0.0.1", control_port)
        clients = []
        used_ports = {control_port}
        for label, identity in (("owner", 20), ("viewer", 10)):
            directory = work / label
            directory.mkdir()
            (directory / "id.txt").write_text(str(identity) + "\n")
            peer_port = free_port()
            while peer_port in used_ports:
                peer_port = free_port()
            used_ports.add(peer_port)
            client = stack.enter_context(Process([str(root / "client"), "--port", str(control_port),
                                                  "--peer-port", str(peer_port), "--config", "id.txt"], directory))
            clients.append((client, directory, peer_port))
        owner, source_dir, peer_port = clients[0]
        viewer, download_dir, _ = clients[1]
        owner.send("register wire_demo\nDemoPass123!")
        owner.expect("Registered")
        for client, _, _ in clients:
            client.send("login wire_demo\nDemoPass123!")
            client.expect("Logged in")
        for name, contents in (("empty.bin", b""),
                               ("sample +%.bin", bytes(range(256)) * 1025 + b"<end> 0\r\n\x00")):
            source = source_dir / name
            source.write_bytes(contents)
            owner.send("share " + str(source))
            owner.expect("Shared")
            test_peer("127.0.0.1", peer_port, 20, name, source)
            test_peer("127.0.0.1", peer_port, 21, name, expected_status=409)
            viewer.send("search " + name)
            viewer.expect("Found 1")
            viewer.expect("1: %s (client 20, 127.0.0.1:%d)" % (name, peer_port))
            viewer.send("download 1")
            viewer.expect("Downloaded " + name)
            check((download_dir / name).read_bytes() == contents, "real client download matches source")
            owner.send("unshare " + name)
            owner.expect("Unshared")
            test_peer("127.0.0.1", peer_port, 20, name, expected_status=404)
        for client, _, _ in clients:
            client.send("quit")
            check(client.process.wait(timeout=10) == 0, "client exits cleanly")
    print("ALL SUBMISSION PROTOCOL CHECKS PASSED")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="mode", required=True)
    server = commands.add_parser("server", help="check a running directory server; creates a random account")
    server.add_argument("--host", default="127.0.0.1")
    server.add_argument("--port", type=int, default=9000)
    peer = commands.add_parser("peer", help="GET from a running, logged-in uploader")
    peer.add_argument("--host", default="127.0.0.1")
    peer.add_argument("--port", type=int, default=9001)
    peer.add_argument("--id", type=int, required=True)
    peer.add_argument("--file", required=True, help="decoded filename, not a path or percent-encoded token")
    peer.add_argument("--expected", type=Path, help="reference file used to compare size and SHA-256")
    peer.add_argument("--expect-status", type=int, choices=(200, 400, 404, 409, 503), default=200)
    selftest_parser = commands.add_parser(
        "selftest", help="launch both applications in temporary directories on Linux"
    )
    selftest_parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    if args.mode == "server":
        test_server(args.host, args.port)
    elif args.mode == "peer":
        test_peer(args.host, args.port, args.id, args.file, args.expected, args.expect_status)
    else:
        selftest(args.root)


if __name__ == "__main__":
    try:
        main()
    except (AssertionError, OSError, ValueError, subprocess.SubprocessError) as error:
        print("FAIL: " + str(error), file=sys.stderr)
        sys.exit(1)
