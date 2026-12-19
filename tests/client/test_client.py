"""Exercise client behavior with controlled discovery replies and TCP peers."""

import concurrent.futures
import io
import mmap
import os
from pathlib import Path
import queue
import socket
import subprocess
import tempfile
import threading
import time
import unittest

from control_fixture import ControlFixture, filename_token, search_row

BINARY = Path(__file__).resolve().parents[2] / "client"


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


class Client:
    def __init__(self, directory, server_port, identity=1, *options):
        self.directory = Path(directory)
        self.directory.mkdir(exist_ok=True)
        if identity is not None:
            (self.directory / "config.txt").write_text(f"{identity}\n")
        self.peer_port = free_port()
        self.lines = queue.Queue()
        self.stderr = tempfile.TemporaryFile()
        self.process = subprocess.Popen(
            [str(BINARY), "--port", str(server_port), "--peer-port", str(self.peer_port), *options],
            cwd=self.directory, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=self.stderr, text=True, bufsize=1)
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def _read(self):
        for line in self.process.stdout:
            self.lines.put(line.rstrip("\n"))
        self.lines.put(None)

    def send(self, text):
        self.process.stdin.write(text + "\n")
        self.process.stdin.flush()

    def expect(self, expected, timeout=8):
        line = self.lines.get(timeout=timeout)
        if line != expected:
            raise AssertionError(f"Expected {expected!r}, got {line!r}; stderr={self.errors()!r}")

    def search_results(self):
        header = self.lines.get(timeout=8)
        if header is None or not header.startswith("Found "):
            raise AssertionError(f"Unexpected search output {header!r}; stderr={self.errors()!r}")
        rows = [self.lines.get(timeout=8) for _ in range(int(header.split()[1]))]
        if None in rows:
            raise AssertionError(self.errors())
        return rows

    def errors(self):
        self.stderr.seek(0)
        return self.stderr.read().decode(errors="replace")

    def login(self):
        self.send("login alice\nLocalTest!42")
        self.expect("Logged in")

    def close(self):
        if self.stderr.closed:
            return
        if self.process.poll() is None:
            try:
                self.send("quit")
            except (BrokenPipeError, ValueError):
                pass
        try:
            self.process.wait(timeout=8)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
            raise AssertionError("client did not stop its workers")
        finally:
            try:
                self.process.stdin.close()
            except BrokenPipeError:
                pass
            self.thread.join(timeout=2)
            self.process.stdout.close()
            self.stderr.close()


def single_frame_reply(contents):
    return f"200\r\n<end> {len(contents)}\r\n".encode() + contents


class PeerFixture:
    """A one-shot real TCP peer for adversarial transfer framing."""

    def __init__(self, response, fragments=False, wait_for_client=False):
        self.response = response
        self.fragments = fragments
        self.wait_for_client = wait_for_client
        self.client_closed = threading.Event()
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(1)
        self.listener.settimeout(5)
        self.port = self.listener.getsockname()[1]
        self.request = None
        self.error = None
        self.thread = threading.Thread(target=self._serve, daemon=True)
        self.thread.start()

    def _serve(self):
        try:
            connection, _ = self.listener.accept()
            with connection, connection.makefile("rb") as requests:
                connection.settimeout(5)
                self.request = requests.readline()
                if self.fragments:
                    for position in range(0, len(self.response), 7):
                        connection.sendall(self.response[position:position + 7])
                        time.sleep(0.001)
                else:
                    connection.sendall(self.response)
                if self.wait_for_client and connection.recv(1) == b"":
                    self.client_closed.set()
        except (ConnectionResetError, BrokenPipeError):
            pass  # Rejecting a bad header may close before the fixture finishes.
        except Exception as error:
            self.error = error

    def close(self):
        self.thread.join(timeout=6)
        self.listener.close()
        if self.thread.is_alive():
            raise AssertionError("peer fixture did not finish")
        if self.error is not None:
            raise self.error


class ClientFileTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="p2p-transfer-")
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.server = ControlFixture()
        self.addCleanup(self.server.close)
        self.next_id = 0

    def client(self):
        self.next_id += 1
        client = Client(self.directory / str(self.next_id), self.server.port, self.next_id)
        self.addCleanup(client.close)
        return client

    def share(self, client, name, contents):
        (client.directory / name).write_bytes(contents)
        client.send("share " + name)
        client.expect("Shared")

    def get_request(self, client, name):
        owner = int((client.directory / "config.txt").read_text())
        return f"GET {owner} {filename_token(name)}\r\n".encode()

    def peer_get(self, client, name, request=None):
        with socket.create_connection(("127.0.0.1", client.peer_port), timeout=4) as peer:
            peer.settimeout(4)
            peer.sendall(request if request is not None else self.get_request(client, name))
            response = bytearray()
            while True:
                block = peer.recv(65536)
                if not block:
                    return bytes(response)
                response.extend(block)

    def test_startup_announcement_and_local_commands(self):
        client = self.client()
        process_help = subprocess.check_output([str(BINARY), "--help"], text=True).splitlines()
        start = next(i for i, line in enumerate(process_help) if line.startswith("register USER"))
        commands = process_help[start:]
        self.assertEqual([line.split()[0] for line in commands],
                         ["register", "login", "logout", "share", "unshare",
                          "shares", "search", "download", "help", "quit"])
        client.send("hello\nhelp")
        for line in commands:
            client.expect(line)
        client.login()
        self.share(client, "file.bin", b"data")
        client.send("quit")
        self.assertEqual(client.process.wait(timeout=5), 0)
        self.assertIn("Unknown command", client.errors())
        with self.server.lock:
            self.assertEqual(self.server.requests,
                             [f"HELLO 1 {client.peer_port}\r\n".encode(),
                              b"LOGIN alice LocalTest!42\r\n",
                              b"SHARE 1 file.bin\r\n"])

    def test_peer_upload_binary_empty_and_parallel_requests(self):
        uploader = self.client()
        uploader.login()
        contents = bytes(range(256)) * 4097 + b"<end> 0\r\n"
        self.share(uploader, "sample +%.bin", contents)
        self.share(uploader, "empty", b"")
        self.assertEqual(self.peer_get(uploader, "empty"), single_frame_reply(b""))
        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            responses = list(pool.map(lambda _: self.peer_get(uploader, "sample +%.bin"), range(8)))
        for response in responses:
            stream = io.BytesIO(response)
            self.assertEqual(stream.readline(), b"200\r\n")
            position = 0
            while position < len(contents):
                tag, length = stream.readline().split()
                length = int(length)
                self.assertGreater(length, 0)
                self.assertLessEqual(length, 65536)
                end = position + length
                self.assertLessEqual(end, len(contents))
                self.assertEqual(tag, b"<end>" if end == len(contents) else b"<data>")
                self.assertEqual(stream.read(length), contents[position:end])
                position = end
            self.assertEqual(stream.read(), b"")

    def test_zero_size_virtual_source_is_not_published(self):
        client = self.client()
        client.login()
        source = Path("/proc/version")
        self.assertEqual(source.stat().st_size, 0)
        self.assertTrue(source.read_bytes())
        client.send("share /proc/version\nsearch absent")
        self.assertEqual(client.search_results(), [])
        self.assertNotIn(b"SHARE 1 version\r\n", self.server.requests)
        self.assertIn("Cannot share", client.errors())

    def test_virtual_source_replacing_an_empty_file_invalidates_the_share(self):
        client = self.client()
        client.login()
        public = client.directory / "public"
        public.mkdir()
        self.share(client, "public/version", b"")
        self.assertEqual(self.peer_get(client, "version"), single_frame_reply(b""))
        public.rename(client.directory / "old")
        public.symlink_to("/proc", target_is_directory=True)
        self.assertNotIn(b"<end>", self.peer_get(client, "version"))
        self.server.wait_for_request(b"REPORT 1 version\r\n")
        self.assertEqual(self.peer_get(client, "version"), b"404\r\n")

    def test_mutation_mid_upload_aborts_without_end_and_withdraws_share(self):
        uploader = self.client()
        uploader.login()
        size = 16 * 1024 * 1024
        changes = (("grown.bin", 4096), ("truncated.bin", -4096), ("edited.bin", 0))
        for name, size_change in changes:
            with self.subTest(name=name):
                source = uploader.directory / name
                with source.open("wb") as output:
                    output.truncate(size)
                uploader.send("share " + name)
                uploader.expect("Shared")
                with socket.socket() as peer, peer.makefile("rb") as stream:
                    # The small receive window stalls this upload until we read its payload.
                    peer.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
                    peer.settimeout(5)
                    peer.connect(("127.0.0.1", uploader.peer_port))
                    peer.sendall(self.get_request(uploader, name))
                    self.assertEqual(stream.readline(), b"200\r\n")
                    with source.open("r+b") as output:
                        if size_change < 0:
                            output.truncate(size + size_change)
                        else:
                            output.seek(size if size_change else size - 4096)
                            output.write(b"x" * 4096)
                    received = 0
                    while line := stream.readline():
                        tag, length = line.split()
                        self.assertEqual(tag, b"<data>", "Changed file must never finish successfully")
                        length = int(length)
                        self.assertGreater(length, 0)
                        self.assertLessEqual(length, 65536)
                        self.assertEqual(len(stream.read(length)), length)
                        received += length
                        self.assertLessEqual(received, size)
                self.server.wait_for_request(f"REPORT 1 {name}\r\n".encode())
                self.assertEqual(self.peer_get(uploader, name), b"404\r\n")

    def test_mapped_edit_during_upload_cannot_finish_with_mixed_bytes(self):
        uploader = self.client()
        uploader.login()
        name = "mapped.bin"
        source = uploader.directory / name
        with source.open("w+b") as output:
            output.truncate(16 * 1024 * 1024)
            with mmap.mmap(output.fileno(), 0, access=mmap.ACCESS_WRITE) as data:
                # Both pages are already dirty when GET starts. Further mapped
                # writes need not change timestamps or trigger inotify.
                data[0] = data[-1] = ord("A")
                uploader.send("share " + name)
                uploader.expect("Shared")
                with socket.socket() as peer, peer.makefile("rb") as stream:
                    peer.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
                    peer.settimeout(5)
                    peer.connect(("127.0.0.1", uploader.peer_port))
                    peer.sendall(self.get_request(uploader, name))
                    self.assertEqual(stream.readline(), b"200\r\n")
                    tag, size = stream.readline().split()
                    self.assertEqual(tag, b"<data>")
                    self.assertEqual(stream.read(int(size))[:1], b"A")
                    # AA -> BA -> BB. A completed AB would never have existed.
                    data[0] = ord("B")
                    data[-1] = ord("B")
                    while line := stream.readline():
                        tag, size = line.split()
                        self.assertEqual(tag, b"<data>")
                        self.assertEqual(len(stream.read(int(size))), int(size))
        self.server.wait_for_request(b"REPORT 1 mapped.bin\r\n")
        uploader.send("shares")
        uploader.expect("mapped.bin (pending)")
        self.assertEqual(self.peer_get(uploader, name), b"404\r\n")

    def test_discovery_download_unshare_and_logout(self):
        uploader, downloader = self.client(), self.client()
        uploader.login()
        downloader.login()
        contents = b"hello\0world\n" * 10000
        self.share(uploader, "sample.bin", contents)
        downloader.send("search sample.bin")
        row, = downloader.search_results()
        self.assertIn("sample.bin", row)
        downloader.send("download 1")
        downloader.expect("Downloaded sample.bin")
        self.assertEqual((downloader.directory / "sample.bin").read_bytes(), contents)
        uploader.send("unshare sample.bin")
        uploader.expect("Unshared")
        downloader.send("search sample.bin")
        self.assertEqual(downloader.search_results(), [])
        self.assertEqual(self.peer_get(uploader, "sample.bin"), b"404\r\n")
        uploader.send("logout")
        uploader.expect("Logged out")

    def test_background_control_failure_exits_without_terminal_input(self):
        client = self.client()
        client.login()
        self.share(client, "file.bin", b"data")
        with self.server.lock:
            handler = self.server.peers[1][0]
            handler.request.shutdown(socket.SHUT_RDWR)
        self.assertEqual(client.process.wait(timeout=5), 1)
        errors = client.errors()
        self.assertIn("control connection failed", errors)
        self.assertNotIn("Reading command", errors)

    def result(self, peer_port, identity=90):
        self.server.search_response = b"200 1\r\n" + search_row(identity, peer_port)

    def search(self, client, query="file.bin"):
        client.send("search " + query)
        row, = client.search_results()
        self.assertIn("1:", row)

    def test_download_coalesced_frames(self):
        client = self.client()
        client.login()
        for contents, name in ((b"a\0\nb\xff\r\n<end> 0\r\n", "file.bin"), (b"", "file.empty")):
            peer = PeerFixture(single_frame_reply(contents), wait_for_client=True)
            self.addCleanup(peer.close)
            self.result(peer.port)
            self.search(client, name)
            client.send("download 1")
            client.expect("Downloaded " + name)
            self.assertTrue(peer.client_closed.wait(1))
            self.assertEqual(peer.request, f"GET 90 {name}\r\n".encode())
            self.assertEqual((client.directory / name).read_bytes(), contents)
        self.assertEqual(list(client.directory.glob(".p2p-download-*")), [])

    def test_download_fragmented_header_and_body(self):
        client = self.client()
        client.login()
        contents = bytes(range(256)) * 8
        response = (b"200\r\n<data> 3\r\n" + contents[:3] +
                    f"<end> {len(contents) - 3}\r\n".encode() + contents[3:])
        peer = PeerFixture(response, fragments=True)
        self.addCleanup(peer.close)
        self.result(peer.port)
        self.search(client)
        client.send("download 1")
        client.expect("Downloaded file.bin")
        self.assertEqual((client.directory / "file.bin").read_bytes(), contents)

    def test_download_accepts_maximum_frame_sizes_and_empty_final_payload(self):
        client = self.client()
        client.login()
        block = bytes(range(256)) * 256
        for name, final_header, final_payload in (
                ("full-final.bin", b"<end> 65536\r\n", block),
                ("empty-final.bin", b"<end> 000\r\n", b"")):
            with self.subTest(name=name):
                response = b"200\r\n<data> 065536\r\n" + block + final_header + final_payload
                peer = PeerFixture(response, wait_for_client=True)
                self.addCleanup(peer.close)
                self.server.search_response = f"200 0001\r\n090 127.0.0.1 0{peer.port}\r\n".encode()
                self.search(client, name)
                client.send("download 1")
                client.expect("Downloaded " + name)
                self.assertTrue(peer.client_closed.wait(1))
                self.assertEqual((client.directory / name).read_bytes(), block + final_payload)

    def test_short_final_block_not_published_even_for_encoded_name(self):
        client = self.client()
        client.login()
        peer = PeerFixture(b"200\r\n<end> 4\r\nabc")
        self.addCleanup(peer.close)
        self.result(peer.port)
        self.search(client, "two words.bin")
        client.send("download 1\nlogout")
        client.expect("Logged out")
        self.assertIn("transfer failed", client.errors())
        self.assertEqual(peer.request, b"GET 90 two%20words.bin\r\n")
        self.server.wait_for_request(b"REPORT 90 two%20words.bin\r\n")
        self.assertFalse((client.directory / "two words.bin").exists())
        self.assertEqual(list(client.directory.glob(".p2p-download-*")), [])

    def test_remote_failures_remove_partial_downloads(self):
        client = self.client()
        client.login()
        header = b"200\r\n"
        cases = [
            (header + b"<data> 2\r\nab", "transfer failed"),
            (header + b"<data> 2\r\nab<end> 2\r\nc", "transfer failed"),
            (header + b"<data> 2\r\nab<end> 2\r", "transfer failed"),
            (header + b"<data> 4\r\nabcd", "transfer failed"),
            (header + b"<data> 0\r\n", "transfer failed"),
            (header + b"<data> 65537\r\n", "transfer failed"),
            (header + b"<end> 65537\r\n", "transfer failed"),
            (header + b"<data> 3\r\nab", "transfer failed"),
            (header + b"<end> 4\nabcd", "transfer failed"),
            (header + b"<end> 4\x00\r\nabcd", "transfer failed"),
            (header + b"<unknown> 4\r\nabcd", "transfer failed"),
            (header + b"<END> 4\r\nabcd", "transfer failed"),
            (header + b"x" * 4097, "transfer failed"),
            (b"200 3 CHUNKED\r\n<end> 3\r\nabc", "transfer failed"),
            (b"200 4\r\nabcd", "transfer failed"),
            (b"200 CHUNKED extra\r\n", "transfer failed"),
            (header + b"<end> -4\r\n", "transfer failed"),
            (header + b"<end> 18446744073709551616\r\n", "transfer failed"),
            (b"400\r\n", "transfer failed"),
            (b"404\r\n", "file unavailable"),
            (b"409\r\n", "stale search result"),
            (b"503\r\n", "transfer failed"),
            (b"550 Other rejection\r\n", "transfer failed"),
            (b"550\r\n", "transfer failed"),
            (b"x" * 4097 + b"\r\n", "transfer failed"),
        ]
        for response, reason in cases:
            with self.subTest(reason=reason, response=response[:40]):
                peer = PeerFixture(response)
                self.addCleanup(peer.close)
                self.result(peer.port)
                self.search(client)
                offset = len(client.errors())
                client.send("download 1\nsearch file.bin")
                self.assertEqual(len(client.search_results()), 1)
                self.assertIn(reason, client.errors()[offset:])
                self.server.wait_for_request(b"REPORT 90 file.bin\r\n")
                self.assertFalse((client.directory / "file.bin").exists())
                self.assertEqual(list(client.directory.glob(".p2p-download-*")), [])
        with self.server.lock:
            commands = [line.split()[0] for line in self.server.requests]
            self.assertEqual(commands.count(b"SEARCH"), 2 * len(cases))
            self.assertEqual(commands.count(b"REPORT"), len(cases))

    def test_refused_peer_connection_keeps_control_usable(self):
        client = self.client()
        client.login()
        self.result(free_port())
        self.search(client)
        client.send("download 1\nlogout")
        client.expect("Logged out")
        self.assertIn("could not connect", client.errors())
        self.server.wait_for_request(b"REPORT 90 file.bin\r\n")

    def test_download_never_overwrites_existing_file_or_symlink(self):
        client = self.client()
        client.login()
        destination = client.directory / "file.bin"
        destination.write_bytes(b"keep me")
        self.result(free_port())
        self.search(client)
        client.send("download 1\nlogout")
        client.expect("Logged out")
        self.assertEqual(destination.read_bytes(), b"keep me")
        destination.unlink()
        target = client.directory / "target"
        target.write_bytes(b"keep target")
        destination.symlink_to(target)
        client.login()
        self.search(client)
        client.send("download 1\nlogout")
        client.expect("Logged out")
        self.assertTrue(destination.is_symlink())
        self.assertEqual(target.read_bytes(), b"keep target")
        self.assertEqual(list(client.directory.glob(".p2p-download-*")), [])
        with self.server.lock:
            commands = [line.split()[0] for line in self.server.requests]
            self.assertEqual(commands, [b"HELLO"] + [b"LOGIN", b"SEARCH", b"LOGOUT"] * 2)

    def test_logout_relogin_and_restart_republish_local_catalog(self):
        client = self.client()
        client.login()
        self.share(client, "file.bin", b"data")
        saved_id = (client.directory / "config.txt").read_bytes()
        client.send("logout")
        client.expect("Logged out")
        self.assertEqual(self.peer_get(client, "file.bin"), b"404\r\n")
        client.login()
        client.expect("Shared")
        self.assertEqual(self.peer_get(client, "file.bin"), single_frame_reply(b"data"))
        client.close()
        deadline = time.monotonic() + 3
        while 1 in self.server.peers and time.monotonic() < deadline:
            time.sleep(0.01)
        restarted = Client(client.directory, self.server.port, identity=None)
        self.addCleanup(restarted.close)
        restarted.login()
        restarted.expect("Shared")
        self.assertEqual((client.directory / "config.txt").read_bytes(), saved_id)
        self.assertEqual(self.peer_get(restarted, "file.bin"), single_frame_reply(b"data"))

    def test_get_during_share_waits_only_for_matching_name(self):
        owner, viewer = self.client(), self.client()
        owner.login()
        viewer.login()
        self.share(owner, "other", b"still available")
        (owner.directory / "file.bin").write_bytes(b"data")
        ack = threading.Event()
        self.addCleanup(ack.set)
        self.server.hold_reply[b"SHARE"] = ack
        owner.send("share file.bin")
        self.server.wait_for_request(b"SHARE 1 file.bin\r\n")
        viewer.send("search file.bin")
        self.assertEqual(len(viewer.search_results()), 1)
        with socket.create_connection(("127.0.0.1", owner.peer_port), timeout=4) as peer:
            peer.sendall(b"GET 1 file.bin\r\n")
            peer.settimeout(0.25)
            with self.assertRaises(socket.timeout):
                peer.recv(1)
            self.assertEqual(self.peer_get(owner, "other"), single_frame_reply(b"still available"))
            ack.set()
            owner.expect("Shared")
            peer.settimeout(4)
            with peer.makefile("rb") as stream:
                self.assertEqual(stream.read(), single_frame_reply(b"data"))
        viewer.send("download 1")
        viewer.expect("Downloaded file.bin")
        self.assertEqual((viewer.directory / "file.bin").read_bytes(), b"data")

    def test_share_rejection_releases_waiting_get_without_sending_source(self):
        client = self.client()
        client.login()
        (client.directory / "file.bin").write_bytes(b"data")
        ack = threading.Event()
        self.addCleanup(ack.set)
        self.server.share_response = b"500\r\n"
        self.server.hold_reply[b"SHARE"] = ack
        client.send("share file.bin\nshares")
        self.server.wait_for_request(b"SHARE 1 file.bin\r\n")
        with socket.create_connection(("127.0.0.1", client.peer_port), timeout=4) as peer:
            peer.sendall(b"GET 1 file.bin\r\n")
            peer.settimeout(0.25)
            with self.assertRaises(socket.timeout):
                peer.recv(1)
            ack.set()
            client.expect("Server error")
            client.expect("file.bin (pending)")
            peer.settimeout(4)
            with peer.makefile("rb") as stream:
                self.assertEqual(stream.read(), b"404\r\n")
        self.assertNotIn(b"REPORT 1 file.bin\r\n", self.server.requests)

    def test_control_loss_releases_get_waiting_for_share(self):
        client = self.client()
        client.login()
        (client.directory / "file.bin").write_bytes(b"data")
        ack = threading.Event()
        self.addCleanup(ack.set)
        self.server.hold_reply[b"SHARE"] = ack
        self.server.close_after_share = True
        client.send("share file.bin")
        self.server.wait_for_request(b"SHARE 1 file.bin\r\n")
        with socket.create_connection(("127.0.0.1", client.peer_port), timeout=4) as peer:
            peer.sendall(b"GET 1 file.bin\r\n")
            peer.settimeout(0.25)
            with self.assertRaises(socket.timeout):
                peer.recv(1)
            ack.set()
            self.assertEqual(client.process.wait(timeout=5), 1)
            peer.settimeout(4)
            try:
                with peer.makefile("rb") as stream:
                    self.assertIn(stream.read(), (b"", b"404\r\n"))
            except ConnectionResetError:
                pass  # Shutdown can cancel the pending upload before its 404.

    def test_rejected_hello_stops_startup(self):
        self.server.hello_responses = [b"400\r\n"]
        client = self.client()
        self.assertNotEqual(client.process.wait(timeout=5), 0)
        self.assertEqual(len(self.server.requests), 1)

    def test_pending_share_is_not_served_and_share_retries(self):
        client = self.client()
        (client.directory / "file.bin").write_bytes(b"data")
        client.send("share file.bin")
        client.expect("Saved file.bin")
        self.assertEqual(self.peer_get(client, "file.bin"), b"404\r\n")
        self.server.share_response = b"500\r\n"
        client.login()
        client.expect("Server error")
        self.assertEqual(self.peer_get(client, "file.bin"), b"404\r\n")
        self.server.share_response = None
        client.send("share file.bin")
        client.expect("Shared")
        self.assertEqual(self.peer_get(client, "file.bin"), single_frame_reply(b"data"))

    def test_upload_validates_get_owner_name_and_framing(self):
        client = self.client()
        self.server.wait_for_request(f"HELLO 1 {client.peer_port}\r\n".encode())
        self.assertEqual(self.peer_get(client, "file.bin"), b"404\r\n")
        self.assertEqual(self.peer_get(client, "file.bin", b"GET 2 file.bin\r\n"), b"409\r\n")
        self.assertEqual(self.peer_get(client, "file.bin", b"GET 2 %2F\r\n"), b"400\r\n")
        client.login()
        self.share(client, "file.bin", b"data")
        self.assertEqual(self.peer_get(client, "file.bin", b"GET 2 file.bin\r\n"), b"409\r\n")
        self.assertEqual(self.peer_get(client, "file.bin", b"gEt 1 file.bin\r\n"), single_frame_reply(b"data"))
        for request in (b"GET 1 ..\r\n", b"GET 1 a%2Fb\r\n", b"GET 1 %00\r\n",
                        b"GET 1 %66ile.bin\r\n", b"GET 1  file.bin\r\n", b"GET\r\n",
                        b"GET file.bin\r\n", b"GET 4294967296 file.bin\r\n",
                        b"GET -1 file.bin\r\n", b"GET 1 1 file.bin\r\n",
                        b"GET 1 file.bin\n", b"GET\x00 1 x\r\n", b"PUT 1 file.bin\r\n",
                        b"PUT a b c d e\r\n", b"SEARCH 1 file.bin\r\n"):
            with self.subTest(request=request):
                self.assertEqual(self.peer_get(client, "file.bin", request), b"400\r\n")
        with socket.create_connection(("127.0.0.1", client.peer_port), timeout=4) as peer:
            peer.sendall(b"GET 1 file.bin\r")
            peer.shutdown(socket.SHUT_WR)
            self.assertEqual(peer.recv(4096), b"")

    def test_maximum_get_header(self):
        client = Client(self.directory / "max", self.server.port, identity=2**32 - 1)
        self.addCleanup(client.close)
        client.login()
        longest = "%" * 255
        self.share(client, longest, b"data")
        request = b"GET 4294967295 " + b"%25" * 255
        self.assertEqual(len(request + b"\r\n"), 782)
        self.assertEqual(self.peer_get(client, longest, request + b"\r\n"), single_frame_reply(b"data"))
        self.assertEqual(self.peer_get(client, longest, request + b"a\r\n"), b"400\r\n")
        self.assertEqual(self.peer_get(client, longest, request + b"aa"), b"400\r\n")

    def test_get_opens_current_contents_without_requiring_another_share(self):
        client = self.client()
        client.login()
        self.share(client, "file.bin", b"data")
        for contents in (b"edit", b"changed size", b""):
            (client.directory / "file.bin").write_bytes(contents)
            self.assertEqual(self.peer_get(client, "file.bin"), single_frame_reply(contents))
        self.assertFalse(any(line.startswith(b"REPORT ") for line in self.server.requests))

    def test_upload_does_not_follow_replaced_symlink(self):
        client = self.client()
        client.login()
        self.share(client, "file.bin", b"data")
        source = client.directory / "file.bin"
        source.unlink()
        outside = self.directory / "outside"
        outside.write_bytes(b"secret")
        source.symlink_to(outside)
        self.assertEqual(self.peer_get(client, "file.bin"), b"404\r\n")

    def test_invalid_search_results_close_control_and_disable_serving(self):
        row = search_row(90, 9001)
        one = b"200 1\r\n"
        two = b"200 2\r\n"
        responses = [b"200\r\n", b"200 0\n", b"200 0\x00bad\r\n", b"200 -1\r\n",
                     b"200 18446744073709551616\r\n", b"200 0 extra\r\n", b"250 0\r\n",
                     b"404\r\n", b"409\r\n", b"503\r\n", b"599\r\n",
                     two + row + row, two + row + search_row(9, 9001),
                     one + b"90 127.0.0.1\r\n",
                     one + row.replace(b"127.0.0.1", b"999.1.1.1"),
                     one + row.replace(b"127.0.0.1", b"127.00.0.1"),
                     one + row.replace(b"9001", b"0"), one + row.replace(b"9001", b"9001 extra"),
                     one + row.replace(b"90 ", b"4294967296 "),
                     one + row.replace(b"9001", b"65536"),
                     one + row[:-3] + b"z\r\n",
                     None, two + row + b"500\r\n"]
        for response in responses:
            with self.subTest(response=response):
                client = self.client()
                client.login()
                self.share(client, "file.bin", b"data")
                self.server.search_response = (response if response is not None else
                                               one + search_row(self.next_id, 9001))
                client.send("search file.bin")
                client.expect(None)
                self.assertEqual(client.process.wait(timeout=5), 1)

    def test_truncated_search_result_is_not_available_for_download(self):
        client = self.client()
        client.login()
        self.server.search_response = b"200 2\r\n" + search_row(90, 9001)
        self.server.close_after_search = True
        client.send("search file.bin")
        client.expect(None)
        self.assertEqual(client.process.wait(timeout=5), 1)

    def test_search_rejects_out_of_range_count_before_reading_rows(self):
        client = self.client()
        client.login()
        self.server.search_response = b"200 4294967296\r\n"
        client.send("search file.bin")
        client.expect(None, timeout=3)
        self.assertEqual(client.process.wait(timeout=5), 1)

    def test_search_server_error_preserves_control_session(self):
        client = self.client()
        client.login()
        self.server.search_response = b"500\r\n"
        client.send("search file.bin")
        client.expect("Server error")
        self.server.search_response = b"200 0\r\n"
        client.send("search file.bin")
        self.assertEqual(client.search_results(), [])

    def test_service_unavailable_is_terminal(self):
        self.server.hello_responses = [b"503\r\n"]
        client = self.client()
        client.expect("Service unavailable")
        client.expect(None)
        self.assertEqual(client.process.wait(timeout=5), 1)
        self.assertNotIn("Invalid response", client.errors())

    def test_zero_results_clear_the_previous_download_selection(self):
        client = self.client()
        client.login()
        self.result(free_port())
        self.search(client)
        self.server.search_response = b"200 0\r\n"
        client.send("search missing")
        self.assertEqual(client.search_results(), [])
        client.send("download 1\nlogout")
        client.expect("Logged out")
        self.assertIn("valid result number", client.errors())

    def test_quit_joins_workers_with_partial_requests(self):
        client = self.client()
        client.login()
        peers = [socket.create_connection(("127.0.0.1", client.peer_port), timeout=4) for _ in range(4)]
        for peer in peers:
            self.addCleanup(peer.close)
            peer.sendall(b"GET partial")
        client.send("quit")
        self.assertEqual(client.process.wait(timeout=5), 0)

    def test_missing_source_reply_does_not_depend_on_control(self):
        client = self.client()
        client.login()
        self.share(client, "file.bin", b"data")
        (client.directory / "file.bin").unlink()

        with self.server.lock:
            self.assertEqual(self.peer_get(client, "file.bin"), b"404\r\n")
            commands = [line.split()[0] for line in self.server.requests]
            self.assertEqual(commands, [b"HELLO", b"LOGIN", b"SHARE"])
        self.server.wait_for_request(b"REPORT 1 file.bin\r\n")
        with self.server.lock:
            self.assertNotIn(b"file.bin", self.server.peers[1][2])
        client.send("shares")
        client.expect("file.bin (pending)")
        client.send("logout")
        client.expect("Logged out")

    def test_rejected_logout_keeps_announced_files_available(self):
        client = self.client()
        client.login()
        self.share(client, "file.bin", b"data")
        self.server.logout_response = b"400\r\n"
        client.send("logout")
        client.expect("Invalid request")
        self.assertEqual(self.peer_get(client, "file.bin"), single_frame_reply(b"data"))

    def test_selects_between_peers_with_same_filename(self):
        first, second, downloader = self.client(), self.client(), self.client()
        for client in (first, second, downloader):
            client.login()
        self.share(first, "file with spaces.bin", b"first")
        self.share(second, "file with spaces.bin", b"second")
        downloader.send("search file with spaces.bin")
        first_row, second_row = downloader.search_results()
        self.assertIn("client 1,", first_row)
        self.assertIn("client 2,", second_row)
        downloader.send("download 2")
        downloader.expect("Downloaded file with spaces.bin")
        self.assertEqual((downloader.directory / "file with spaces.bin").read_bytes(), b"second")

    def test_search_accepts_more_than_128_results(self):
        client = self.client()
        client.login()
        rows = b"".join(search_row(identity, 9001) for identity in range(2, 262))
        self.server.search_response = b"200 260\r\n" + rows
        client.send("search file.bin")
        results = client.search_results()
        self.assertEqual(len(results), 260)
        self.assertTrue(results[-1].startswith("260: file.bin (client 261,"))

    def test_catalog_loads_and_updates_more_than_256_entries(self):
        directory = self.directory / "large-catalog"
        directory.mkdir()
        entries = [directory / f"file-{number}.bin" for number in range(260)]
        catalog = directory / "index.txt"
        catalog.write_text("".join(f"{path.name.encode().hex()}\t{str(path).encode().hex()}\n" for path in entries))
        added = directory / "new.bin"
        added.write_bytes(b"data")
        client = Client(directory, self.server.port)
        self.addCleanup(client.close)
        client.send("share new.bin")
        client.expect("Saved new.bin")
        self.assertEqual(len(catalog.read_bytes().splitlines()), 261)

    def test_catalog_records_larger_than_wire_header_survive_restart(self):
        client = self.client()
        nested = client.directory
        for _ in range(45):
            nested /= "long-directory-name-" + "x" * 32
            nested.mkdir()
        source = nested / "file.bin"
        source.write_bytes(b"data")
        client.send("share " + str(source))
        client.expect("Saved file.bin")
        self.assertGreater((client.directory / "index.txt").stat().st_size, 4096)
        client.close()
        restarted = Client(client.directory, self.server.port, identity=None)
        self.addCleanup(restarted.close)
        restarted.login()
        restarted.expect("Shared")
        self.assertEqual(self.peer_get(restarted, "file.bin"), single_frame_reply(b"data"))

    def test_external_catalog_edit_blocks_the_next_save(self):
        client = self.client()
        client.login()
        self.share(client, "one.bin", b"one")
        catalog = client.directory / "index.txt"
        catalog.write_bytes(b"")  # Same inode, but the cached list is now stale.
        (client.directory / "two.bin").write_bytes(b"two")
        client.send("share two.bin\nshares\nlogout")
        client.expect("one.bin (shared)")
        client.expect("Logged out")
        self.assertIn("Cannot share file", client.errors())
        self.assertEqual(catalog.read_bytes(), b"")
        self.assertEqual(list(client.directory.glob("index.txt.tmp.*")), [])
        self.assertNotIn(b"SHARE 1 two.bin\r\n", self.server.requests)

    def test_relogin_reloads_a_replaced_catalog(self):
        client = self.client()
        client.login()
        self.share(client, "one.bin", b"one")
        client.send("logout")
        client.expect("Logged out")
        catalog = client.directory / "index.txt"
        other = client.directory / "two.bin"
        other.write_bytes(b"two")
        edited = client.directory / "edited"
        edited.write_text(f"{other.name.encode().hex()}\t{str(other).encode().hex()}\n")
        edited.replace(catalog)
        client.login()
        client.expect("Shared")
        self.assertEqual(self.peer_get(client, "one.bin"), b"404\r\n")
        self.assertEqual(self.peer_get(client, "two.bin"), single_frame_reply(b"two"))

    def test_relogin_does_not_republish_a_stale_catalog(self):
        client = self.client()
        client.login()
        self.share(client, "one.bin", b"one")
        client.send("logout")
        client.expect("Logged out")
        catalog = client.directory / "index.txt"
        catalog.write_bytes(b"")

        client.login()
        client.send("search one.bin")
        self.assertEqual(client.search_results(), [])
        with self.server.lock:
            self.assertEqual(self.server.requests.count(b"SHARE 1 one.bin\r\n"), 1)
        self.assertEqual(self.peer_get(client, "one.bin"), b"404\r\n")
        self.assertEqual(catalog.read_bytes(), b"")

    def test_deleted_lock_does_not_allow_a_second_catalog_writer(self):
        client = self.client()
        client.login()
        self.share(client, "one.bin", b"one")
        (client.directory / "index.txt.lock").unlink()
        second = subprocess.run(
            [str(BINARY), "--port", str(self.server.port), "--peer-port", str(free_port())],
            cwd=client.directory, input="quit\n", text=True, capture_output=True, timeout=5)
        self.assertEqual(second.returncode, 1)
        self.assertIn("index.txt", second.stderr)
        self.assertEqual(self.peer_get(client, "one.bin"), single_frame_reply(b"one"))

    def test_same_size_catalog_edit_does_not_get_overwritten_by_unshare(self):
        client = self.client()
        client.login()
        self.share(client, "one.bin", b"one")
        catalog = client.directory / "index.txt"
        saved = catalog.stat()
        other = client.directory / "two.bin"
        edited = f"{other.name.encode().hex()}\t{str(other).encode().hex()}\n".encode()
        self.assertEqual(len(edited), saved.st_size)
        catalog.write_bytes(edited)
        os.utime(catalog, ns=(saved.st_atime_ns, saved.st_mtime_ns))
        client.send("unshare one.bin\nshares\nlogout")
        client.expect("one.bin (shared)")
        client.expect("Logged out")
        self.assertIn("Cannot save share removal", client.errors())
        self.assertEqual(catalog.read_bytes(), edited)
        self.assertEqual(list(client.directory.glob("index.txt.tmp.*")), [])
        self.assertNotIn(b"UNSHARE one.bin\r\n", self.server.requests)

    def test_replaced_catalog_is_never_overwritten_by_share(self):
        client = self.client()
        client.login()  # The process has opened and reserved its catalog.
        catalog = client.directory / "index.txt"
        catalog.rename(client.directory / "index.saved")
        catalog.write_bytes(b"unrelated file")
        (client.directory / "sample.bin").write_bytes(b"hello")
        client.send("share sample.bin\nlogout")
        client.expect("Logged out")
        self.assertIn("Cannot share file", client.errors())
        self.assertEqual(catalog.read_bytes(), b"unrelated file")
        self.assertEqual(list(client.directory.glob("index.txt.tmp.*")), [])

    def test_failed_catalog_removal_keeps_local_share_and_server_listing(self):
        client = self.client()
        client.login()
        self.share(client, "file.bin", b"data")
        catalog = client.directory / "index.txt"
        backup = client.directory / "index.saved"
        catalog.rename(backup)
        catalog.mkdir()  # Atomic replacement must fail instead of deleting this directory.
        client.send("unshare file.bin")
        client.send("shares")
        client.expect("file.bin (shared)")
        self.assertEqual(self.peer_get(client, "file.bin"), single_frame_reply(b"data"))
        self.assertIn("Cannot save share removal", client.errors())
        with self.server.lock:
            self.assertIn(b"file.bin", self.server.peers[1][2])
            self.assertNotIn(b"UNSHARE file.bin\r\n", self.server.requests)
        self.assertTrue(catalog.is_dir())
        catalog.rmdir()
        backup.rename(catalog)
        client.send("unshare file.bin")
        client.expect("Unshared")
        self.assertEqual(catalog.read_bytes(), b"")

    def test_unshare_can_be_repeated_after_a_rejection(self):
        client = self.client()
        client.login()
        self.share(client, "file.bin", b"data")
        self.server.unshare_response = b"400\r\n"
        client.send("unshare file.bin")
        client.expect("Invalid request")
        self.assertEqual((client.directory / "index.txt").read_bytes(), b"")
        self.assertEqual(self.peer_get(client, "file.bin"), b"404\r\n")

        self.server.unshare_response = b"200\r\n"
        client.send("unshare file.bin")
        client.expect("Unshared")
        with self.server.lock:
            self.assertEqual(self.server.requests.count(b"UNSHARE file.bin\r\n"), 2)
            self.assertNotIn(b"file.bin", self.server.peers[1][2])

    def test_lost_unshare_reply_does_not_republish_after_restart(self):
        client = self.client()
        viewer = self.client()
        client.login()
        viewer.login()
        self.share(client, "file.bin", b"data")
        self.server.close_after_unshare = True

        client.send("unshare file.bin")
        self.assertNotEqual(client.process.wait(timeout=5), 0)
        self.assertEqual((client.directory / "index.txt").read_bytes(), b"")
        self.assertTrue((client.directory / "file.bin").is_file())

        restarted = Client(client.directory, self.server.port, identity=None)
        self.addCleanup(restarted.close)
        restarted.login()
        viewer.send("search file.bin")
        self.assertEqual(viewer.search_results(), [])
        self.assertEqual(self.peer_get(restarted, "file.bin"), b"404\r\n")

    def test_failed_reannouncement_preserves_a_valid_share(self):
        client = self.client()
        viewer = self.client()
        client.login()
        viewer.login()
        self.share(client, "file.bin", b"data")
        self.server.share_response = b"500\r\n"
        client.send("share file.bin")
        client.expect("Server error")
        viewer.send("search file.bin")
        self.assertEqual(len(viewer.search_results()), 1)
        self.assertEqual(self.peer_get(client, "file.bin"), single_frame_reply(b"data"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
