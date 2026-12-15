"""Exercise the complete CLI/discovery/P2P flow against the production server."""

import hashlib
import os
from pathlib import Path
import socket
import sys
import tempfile
import unittest
from unittest.mock import patch

from test_client import Client

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "server"))
from test_server import PASSWORD, Server, eventually


class ClientServerIntegrationTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="p2p-integration-")
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        self.server = Server(self.directory)
        self.addCleanup(self.server.stop)
        self.owner = self.client("owner", 20)
        self.owner.send(f"register alice\n{PASSWORD}")
        self.owner.expect("Registered")
        self.owner.login()
        self.viewer = self.client("viewer", 10)
        self.viewer.login()

    def client(self, name, identity):
        client = Client(self.directory / name, self.server.port, identity)
        self.addCleanup(client.close)
        return client

    def search(self, client, name):
        client.send("search " + name)
        return client.search_results()

    def expected_row(self, name, identity=20, port=None, number=1):
        port = self.owner.peer_port if port is None else port
        return f"{number}: {name} (client {identity}, 127.0.0.1:{port})"

    def share(self, name, contents):
        (self.owner.directory / name).write_bytes(contents)
        self.owner.send("share " + name)
        self.owner.expect("Shared")

    def publish_empty_file(self, connection, identity, token):
        digest = hashlib.sha256(b"").hexdigest()
        response = connection.command(f"SHARE {identity} {token} 0 {digest}")
        self.assertRegex(response, rb"^200 [1-9][0-9]*$")
        revision = int(response.split()[1])
        self.assertLess(revision, 2**64)
        self.assertEqual(connection.command(f"READY {token} {revision}"), b"200")

    def owner_revision(self, name, contents):
        # Query separately so the CLI viewer keeps its original selection.
        with self.server.connect() as observer:
            self.assertEqual(observer.command("HELLO 91 9091 2"), b"200")
            self.assertEqual(observer.command(f"LOGIN alice {PASSWORD}"), b"200")
            self.assertEqual(observer.command(f"SEARCH {name}"), b"200 1")
            identity, ip, port, revision, size, digest = observer.line().decode().split()
            self.assertEqual(observer.command("LOGOUT"), b"200")
        self.assertEqual((identity, ip, port), ("20", "127.0.0.1", str(self.owner.peer_port)))
        self.assertEqual((size, digest), (str(len(contents)), hashlib.sha256(contents).hexdigest()))
        self.assertRegex(revision, r"^[1-9][0-9]*$")
        self.assertLess(int(revision), 2**64)
        return revision

    def assert_report(self, identity, reason, count=1):
        def logged():
            # HELLO identifies the sender. REPORT names the affected owner.
            lines = self.server.accounts.with_suffix(".db.log").read_text().splitlines()
            senders = {}
            matches = 0
            for line in lines:
                fields = dict(item.split("=", 1) for item in line.split() if "=" in item)
                if fields.get("result") != "200":
                    continue
                if fields.get("command") == "HELLO":
                    senders[fields["fd"]] = fields["client_id"]
                elif (fields.get("command") == "REPORT" and fields.get("reason") == reason
                      and senders.get(fields["fd"]) == str(identity)):
                    matches += 1
            return matches >= count

        eventually(logged)

    def assert_stale_download(self, name, current_rows):
        self.viewer.send("download 1")
        eventually(lambda: self.search(self.viewer, name) == current_rows)
        self.assertIn(f"Download {name}: stale search result", self.viewer.errors())
        self.assertFalse((self.viewer.directory / name).exists())
        self.assertEqual(list(self.viewer.directory.glob(".p2p-download-*")), [])
        self.assert_report(10, "STALE")

    def download_current(self, name, contents):
        self.viewer.send("download 1")
        self.viewer.expect("Downloaded " + name)
        self.assertEqual((self.viewer.directory / name).read_bytes(), contents)

    def test_two_clients_transfer_encoded_binary_and_empty_files(self):
        binary = bytes(range(256)) * 4097
        for name, contents in (("sample % +.bin", binary), ("empty +%.bin", b""),
                               ("two chunks.bin", binary[:2 * 65536])):
            with self.subTest(name=name):
                self.share(name, contents)
                self.assertEqual(self.search(self.owner, name), [])
                self.assertEqual(self.search(self.viewer, name.split()[0]), [])
                self.assertEqual(self.search(self.viewer, name),
                                 [self.expected_row(name)])
                self.viewer.send("download 1")
                self.viewer.expect("Downloaded " + name)
                self.assertEqual((self.viewer.directory / name).read_bytes(), contents)
                self.assertEqual(list(self.viewer.directory.glob(".p2p-download-*")), [])

                self.owner.send("unshare " + name)
                self.owner.expect("Unshared")
                self.assertEqual(self.search(self.viewer, name), [])

    def test_download_cannot_claim_catalog_path_before_first_share(self):
        source = self.owner.directory / "public" / "index.txt"
        source.parent.mkdir()
        source.write_bytes(b"important user document\n")
        self.owner.send("share public/index.txt")
        self.owner.expect("Shared")
        self.assertEqual(self.search(self.viewer, source.name), [self.expected_row(source.name)])

        # This client has never saved a share. Its catalog path is still reserved.
        self.viewer.send("download 1\nlogout")
        self.viewer.expect("Logged out")
        self.assertIn("index.txt", self.viewer.errors())
        self.assertNotIn("command=REPORT", self.server.accounts.with_suffix(".db.log").read_text())
        catalog = self.viewer.directory / "index.txt"
        self.assertEqual(catalog.read_bytes(), b"")
        self.assertEqual(list(self.viewer.directory.glob(".p2p-download-*")), [])

        self.viewer.close()
        self.viewer = self.client("viewer", None)
        self.viewer.login()
        local = self.viewer.directory / "local.txt"
        local.write_bytes(b"local data")
        self.viewer.send("share local.txt")
        self.viewer.expect("Shared")
        self.assertEqual(catalog.read_text(), f"{local.name.encode().hex()}\t{str(local).encode().hex()}\n")
        self.assertEqual(source.read_bytes(), b"important user document\n")

    def test_logout_disconnect_and_restart_republish_catalog(self):
        name, contents = "lifecycle.bin", b"persistent local share\x00\n"
        self.share(name, contents)
        self.assertEqual(self.search(self.viewer, name),
                         [self.expected_row(name)])

        self.owner.send("logout")
        self.owner.expect("Logged out")
        self.assertEqual(self.search(self.viewer, name), [])
        self.owner.login()
        self.owner.expect("Shared")
        self.assertEqual(self.search(self.viewer, name),
                         [self.expected_row(name)])
        log = self.server.accounts.with_suffix(".db.log").read_text()
        self.assertEqual(log.count("command=HELLO result=200 client_id=20 "), 1)

        self.owner.close()
        self.assertEqual(self.owner.process.returncode, 0)
        eventually(lambda: self.search(self.viewer, name) == [])
        self.owner = self.client("owner", None)
        self.owner.login()
        self.owner.expect("Shared")
        self.assertEqual(self.search(self.viewer, name),
                         [self.expected_row(name)])
        self.viewer.send("download 1")
        self.viewer.expect("Downloaded " + name)
        self.assertEqual((self.viewer.directory / name).read_bytes(), contents)

    def test_id_conflict_reports_error_and_allows_retry_after_logout(self):
        duplicate = self.client("duplicate", 20)
        duplicate.send(f"login alice\n{PASSWORD}")
        duplicate.expect("Client ID 20 is already in use. Retry later or use a different --config file.")
        self.owner.send(f"login alice\n{PASSWORD}")
        self.owner.expect("Account or session conflict")
        self.share("owner.bin", b"data")
        self.assertEqual(self.search(self.viewer, "owner.bin"), [self.expected_row("owner.bin")])

        self.owner.send("logout")
        self.owner.expect("Logged out")
        duplicate.login()
        self.assertEqual((duplicate.directory / "config.txt").read_bytes(), b"20\n")

    def test_idle_connections_survive_while_partial_request_times_out(self):
        self.share("idle.bin", b"data")
        with self.server.connect() as stalled:
            self.assertEqual(stalled.command("HELLO 90 9090 2"), b"200")
            self.assertEqual(stalled.command(f"LOGIN alice {PASSWORD}"), b"200")
            self.publish_empty_file(stalled, 90, "stalled.bin")
            self.assertEqual(self.search(self.viewer, "stalled.bin"),
                             [self.expected_row("stalled.bin", identity=90, port=9090)])
            stalled.socket.settimeout(40)
            stalled.socket.sendall(b"SEARCH unfinished")
            self.assertEqual(stalled.line(), b"")

        self.assertEqual(self.search(self.viewer, "stalled.bin"), [])
        self.assertEqual(self.search(self.viewer, "idle.bin"), [self.expected_row("idle.bin")])
        self.viewer.send("download 1")
        self.viewer.expect("Downloaded idle.bin")
        self.assertEqual((self.viewer.directory / "idle.bin").read_bytes(), b"data")
        log = self.server.accounts.with_suffix(".db.log").read_text()
        self.assertEqual(log.count("command=HELLO result=200 "), 3)

    def advertised_peer(self, filename, identity=90):
        peer = self.server.connect()
        self.addCleanup(peer.close)
        unavailable = socket.socket()
        self.addCleanup(unavailable.close)
        unavailable.bind(("127.0.0.1", 0))
        port = unavailable.getsockname()[1]  # Reserved without listening: connections are refused.
        self.assertEqual(peer.command(f"HELLO {identity} {port} 2"), b"200")
        self.assertEqual(peer.command(f"LOGIN alice {PASSWORD}"), b"200")
        self.publish_empty_file(peer, identity, filename)
        return peer, port

    def test_refused_download_keeps_advertisement(self):
        name, token = "missing peer %.bin", "missing%20peer%20%25.bin"
        _, port = self.advertised_peer(token)
        self.assertEqual(self.search(self.viewer, name),
                         [self.expected_row(name, identity=90, port=port)])
        self.viewer.send("download 1")
        self.assertEqual(self.search(self.viewer, name),
                         [self.expected_row(name, identity=90, port=port)])
        self.assertIn("could not connect", self.viewer.errors())
        self.assert_report(10, "CONNECT")
        self.assertFalse((self.viewer.directory / name).exists())
        self.assertEqual(list(self.viewer.directory.glob(".p2p-download-*")), [])

    def test_missing_source_withdraws_only_owner_and_keeps_backup(self):
        backup = self.client("backup", 30)
        backup.login()
        for count, name in enumerate(("missing.bin", "symlink.bin"), start=1):
            with self.subTest(name=name):
                self.share(name, b"data")
                (backup.directory / name).write_bytes(b"backup")
                backup.send("share " + name)
                backup.expect("Shared")
                backup_row = self.expected_row(name, identity=30, port=backup.peer_port)
                initial_rows = [self.expected_row(name),
                                self.expected_row(name, identity=30, port=backup.peer_port, number=2)]
                self.assertEqual(self.search(self.viewer, name), initial_rows)

                source = self.owner.directory / name
                source.unlink()
                if name == "symlink.bin":
                    source.symlink_to(backup.directory / name)
                self.viewer.send("download 1")
                eventually(lambda: self.search(self.viewer, name) == [backup_row])
                self.assertIn(f"Download {name}: file unavailable", self.viewer.errors())
                self.assertFalse((self.viewer.directory / name).exists())
                self.assertEqual(list(self.viewer.directory.glob(".p2p-download-*")), [])
                self.assert_report(10, "NOT_FOUND", count)
                self.assert_report(20, "SOURCE_MISSING", count)
                self.owner.send("shares")
                self.owner.expect(f"{name} (pending)")
                self.download_current(name, b"backup")
                if source.is_symlink():
                    source.unlink()
                self.share(name, b"restored")
                self.assertEqual(self.search(self.viewer, name), initial_rows)
                self.owner.send("unshare " + name)
                self.owner.expect("Unshared")
                self.assertEqual(self.search(self.viewer, name), [backup_row])

    def test_missing_source_withdraws_even_without_downloader_control_session(self):
        name = "missing.bin"
        self.share(name, b"data")
        revision = self.owner_revision(name, b"data")
        (self.owner.directory / name).unlink()
        with socket.create_connection(("127.0.0.1", self.owner.peer_port), timeout=4) as peer:
            peer.sendall(f"GET 20 {revision} {name}\r\n".encode())
            with peer.makefile("rb") as reply:
                self.assertEqual(reply.read(), b"404\r\n")
        eventually(lambda: self.search(self.viewer, name) == [])
        self.assert_report(20, "SOURCE_MISSING")
        self.owner.send("shares")
        self.owner.expect(f"{name} (pending)")

    def test_source_read_failure_prevents_publication(self):
        # Linux exposes this as a regular file, but offset zero is unmapped.
        self.owner.send("share /proc/self/mem")
        self.assertEqual(self.search(self.owner, "mem"), [])  # Wait for share to finish.
        self.assertTrue(self.owner.errors())
        self.assertEqual(self.search(self.viewer, "mem"), [])
        self.assertNotIn("command=SHARE", self.server.accounts.with_suffix(".db.log").read_text())

    def test_cached_result_rejects_different_owner_reusing_same_port(self):
        name = "reused.bin"
        self.share(name, b"first")
        self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        port = self.owner.peer_port
        self.owner.close()
        with patch("test_client.free_port", return_value=port):
            replacement = self.client("replacement", 30)
        replacement.login()
        (replacement.directory / name).write_bytes(b"other")
        replacement.send("share " + name)
        replacement.expect("Shared")
        self.assert_stale_download(name, [self.expected_row(name, identity=30, port=port)])
        self.download_current(name, b"other")

    def test_cached_result_rejects_same_owner_republishing_identical_file(self):
        name, contents = "reissued.bin", b"identical"
        self.share(name, contents)
        previous = self.owner_revision(name, contents)
        self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        self.owner.send("share " + name)
        self.owner.expect("Shared")
        self.assertNotEqual(self.owner_revision(name, contents), previous)
        self.assert_stale_download(name, [self.expected_row(name)])
        self.download_current(name, contents)

    def test_source_changed_before_get_requires_republication(self):
        name = "changed.bin"
        self.share(name, b"before")
        self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        source = self.owner.directory / name
        previous = source.stat()
        source.write_bytes(b"after!")
        # Keep size constant and distinguish versions even on coarse file systems.
        os.utime(source, ns=(previous.st_atime_ns, previous.st_mtime_ns + 2_000_000_000))
        self.assert_stale_download(name, [])
        self.assert_report(20, "SOURCE_CHANGED")
        self.owner.send("shares")
        self.owner.expect(f"{name} (pending)")
        self.owner.send("share " + name)
        self.owner.expect("Shared")
        self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        self.download_current(name, b"after!")

    def test_search_accepts_maximum_client_id(self):
        maximum = 4294967295
        _, port = self.advertised_peer("huge.bin", maximum)
        self.assertEqual(self.search(self.viewer, "huge.bin"),
                         [self.expected_row("huge.bin", identity=maximum, port=port)])
        self.assertIsNone(self.viewer.process.poll())
        self.assertEqual(self.search(self.viewer, "absent.bin"), [])

    def test_existing_non_ascii_catalog_entry_can_be_downloaded_and_removed(self):
        directory = self.directory / "legacy"
        directory.mkdir()
        name = "báo cáo.bin"
        source = directory / name
        contents = b"file saved before the protocol was integrated"
        source.write_bytes(contents)
        original = f"{name.encode().hex()}\t{str(source).encode().hex()}\n".encode()
        catalog = directory / "index.txt"
        catalog.write_bytes(original)

        client = self.client("legacy", 30)
        client.login()
        client.expect("Shared")
        client.send("shares")
        client.expect(f"{name} (shared)")
        self.assertEqual(catalog.read_bytes(), original)
        self.assertEqual(self.search(self.viewer, name),
                         [self.expected_row(name, identity=30, port=client.peer_port)])
        self.viewer.send("download 1")
        self.viewer.expect("Downloaded " + name)
        self.assertEqual((self.viewer.directory / name).read_bytes(), contents)
        client.send("unshare " + name)
        client.expect("Unshared")
        self.assertEqual(catalog.read_bytes(), b"")
        self.assertTrue(source.is_file())


if __name__ == "__main__":
    unittest.main(verbosity=2)
