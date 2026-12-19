"""Exercise the complete CLI/discovery/P2P flow against the production server."""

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

    def client(self, name, identity, *options):
        client = Client(self.directory / name, self.server.port, identity, *options)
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

    def publish_file(self, connection, identity, token):
        self.assertEqual(connection.command(f"SHARE {identity} {token}"), b"200")

    def assert_report(self, sender, owner, token):
        expected = f"command=REPORT result=200 client_id={sender} owner={owner} filename={token}\n"
        eventually(lambda: expected in self.server.accounts.with_suffix(".db.log").read_text())

    def assert_stale_download(self, name, current_rows):
        self.viewer.send("download 1")
        eventually(lambda: self.search(self.viewer, name) == current_rows)
        self.assertIn(f"Download {name}: stale search result", self.viewer.errors())
        self.assertFalse((self.viewer.directory / name).exists())
        self.assertEqual(list(self.viewer.directory.glob(".p2p-download-*")), [])
        self.assert_report(10, 20, name)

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

    def test_download_cannot_claim_missing_client_state(self):
        (self.owner.directory / "public").mkdir()
        defaults = ("index.txt", "config.txt", "index.txt.lock")
        for identity, name in enumerate(defaults + ("files.db", "device.id", "files.db.lock"), 30):
            with self.subTest(name=name):
                directory = self.directory / f"viewer-{identity}"
                if name in defaults:
                    viewer = self.client(directory.name, identity)
                else:
                    directory.mkdir()
                    (directory / "device.id").write_text(f"{identity}\n")
                    viewer = self.client(directory.name, None, "--config", "./device.id", "--index", "./files.db")
                viewer.login()
                self.share("public/" + name, b"77\n")
                self.assertEqual(self.search(viewer, name), [self.expected_row(name)])
                target = directory / name
                target.unlink()  # The client already loaded its config and catalog.
                viewer.send("download 1\nlogout")
                viewer.expect("Logged out")
                self.assertIn(f"Download {name}: local file error", viewer.errors())
                self.assertFalse(target.exists())
                self.assertEqual(list(directory.glob(".p2p-download-*")), [])
        self.assertNotIn("command=REPORT", self.server.accounts.with_suffix(".db.log").read_text())

    def test_download_allows_client_state_names_in_another_directory(self):
        (self.owner.directory / "public").mkdir()
        inbox = self.directory / "separate" / "inbox"
        inbox.mkdir(parents=True)
        viewer = self.client("separate", 30, "--downloads", "inbox")
        viewer.login()
        for name in ("index.txt", "config.txt", "index.txt.lock"):
            with self.subTest(name=name):
                state = viewer.directory / name
                before = state.read_bytes()
                self.share("public/" + name, b"team document\n")
                self.assertEqual(self.search(viewer, name), [self.expected_row(name)])
                viewer.send("download 1")
                viewer.expect("Downloaded " + name)
                self.assertEqual((inbox / name).read_bytes(), b"team document\n")
                self.assertEqual(state.read_bytes(), before)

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
            self.assertEqual(stalled.command("HELLO 90 9090"), b"200")
            self.assertEqual(stalled.command(f"LOGIN alice {PASSWORD}"), b"200")
            self.publish_file(stalled, 90, "stalled.bin")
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
        self.assertEqual(peer.command(f"HELLO {identity} {port}"), b"200")
        self.assertEqual(peer.command(f"LOGIN alice {PASSWORD}"), b"200")
        self.publish_file(peer, identity, filename)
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
        self.assert_report(10, 90, token)
        self.assertFalse((self.viewer.directory / name).exists())
        self.assertEqual(list(self.viewer.directory.glob(".p2p-download-*")), [])

    def test_missing_source_withdraws_only_owner_and_keeps_backup(self):
        backup = self.client("backup", 30)
        backup.login()
        for name in ("missing.bin", "symlink.bin"):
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
                self.assert_report(10, 20, name)
                self.assert_report(20, 20, name)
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
        (self.owner.directory / name).unlink()
        with socket.create_connection(("127.0.0.1", self.owner.peer_port), timeout=4) as peer:
            peer.sendall(f"GET 20 {name}\r\n".encode())
            with peer.makefile("rb") as reply:
                self.assertEqual(reply.read(), b"404\r\n")
        eventually(lambda: self.search(self.viewer, name) == [])
        self.assert_report(20, 20, name)
        self.owner.send("shares")
        self.owner.expect(f"{name} (pending)")

    def test_unavailable_sources_are_withdrawn_without_a_download(self):
        directory = self.owner.directory / "public"
        directory.mkdir()
        source = directory / "parent.bin"
        source.write_bytes(b"parent")
        self.owner.send("share public/parent.bin")
        self.owner.expect("Shared")
        self.share("directory.bin", b"file")
        replaced = self.owner.directory / "directory.bin"
        cases = ["parent.bin", "directory.bin"]
        if os.geteuid() != 0:
            self.share("private.bin", b"private")
            cases.append("private.bin")
        for name in cases:
            self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        directory.rename(directory.with_name("moved"))
        replaced.unlink()
        replaced.mkdir()
        if "private.bin" in cases:
            (self.owner.directory / "private.bin").chmod(0)
        for name in cases:
            with self.subTest(name=name):
                eventually(lambda: self.search(self.viewer, name) == [])
                self.assert_report(20, 20, name)

    def test_reshare_missing_source_withdraws_only_its_announcement(self):
        name = "old data.bin"
        self.share(name, b"original")
        catalog = self.owner.directory / "index.txt"
        saved = catalog.read_bytes()
        rows = [self.expected_row(name)]
        self.assertEqual(self.search(self.viewer, name), rows)

        # A typo must not withdraw a healthy share, even if its parent is missing.
        (self.owner.directory / "other").mkdir()
        for folder in ("other", "missing"):
            self.owner.send(f"share {folder}/{name}\nshares")
            self.owner.expect(name + " (shared)")
            self.assertEqual(self.search(self.viewer, name), rows)
        self.download_current(name, b"original")

        (self.owner.directory / name).unlink()
        self.owner.send("share ./" + name + "\nshares")
        self.owner.expect(name + " (pending)")
        self.assertEqual(self.search(self.viewer, name), [])
        self.assertEqual(catalog.read_bytes(), saved)
        log = self.server.accounts.with_suffix(".db.log").read_text()
        withdrawals = ("command=UNSHARE result=200 filename=old%20data.bin",
                       "command=REPORT result=200 client_id=20 owner=20 filename=old%20data.bin")
        self.assertEqual(sum(log.count(event) for event in withdrawals), 1)
        self.share(name, b"restored")
        self.assertEqual(self.search(self.viewer, name), rows)
        (self.viewer.directory / name).unlink()
        self.download_current(name, b"restored")

    def assert_reshare_withdraws_before_download(self, path):
        name = Path(path).name
        catalog = self.owner.directory / "index.txt"
        saved = catalog.read_bytes()
        self.owner.send(f"share {path}\nshares")
        self.owner.expect(name + " (pending)")
        self.assertEqual(self.search(self.viewer, name), [])
        self.assertEqual(catalog.read_bytes(), saved)

    def test_reshare_after_parent_directory_move(self):
        folder = self.owner.directory / "source"
        folder.mkdir()
        self.share("source/notes.txt", b"original")
        folder.rename(self.owner.directory / "moved")
        self.assert_reshare_withdraws_before_download("source/notes.txt")

    def test_reshare_after_source_becomes_directory(self):
        self.share("notes.txt", b"original")
        source = self.owner.directory / "notes.txt"
        source.unlink()
        source.mkdir()
        self.assert_reshare_withdraws_before_download("notes.txt")

    def test_reshare_after_losing_read_access(self):
        self.share("notes.txt", b"original")
        source = self.owner.directory / "notes.txt"
        source.chmod(0)
        if os.access(source, os.R_OK):
            self.skipTest("current user can still read a mode 000 file")
        self.assert_reshare_withdraws_before_download("notes.txt")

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

    def test_same_owner_and_name_select_current_contents_after_reshare(self):
        name = "reissued.bin"
        self.share(name, b"first")
        self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        self.share(name, b"second")
        self.download_current(name, b"second")

    def test_metadata_only_change_does_not_withdraw_source(self):
        name = "changed.bin"
        self.share(name, b"before")
        self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        source = self.owner.directory / name
        previous = source.stat()
        os.utime(source, ns=(previous.st_atime_ns, previous.st_mtime_ns + 2_000_000_000))
        self.download_current(name, b"before")
        self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        self.assertNotIn("command=REPORT", self.server.accounts.with_suffix(".db.log").read_text())

    def test_late_upload_failure_cannot_withdraw_a_replacement(self):
        name = "replaced.bin"
        source = self.owner.directory / name
        with source.open("wb") as output:
            output.truncate(16 * 1024 * 1024)
        self.owner.send("share " + name)
        self.owner.expect("Shared")
        self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        with socket.socket() as peer, peer.makefile("rb") as stream:
            peer.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
            peer.settimeout(5)
            peer.connect(("127.0.0.1", self.owner.peer_port))
            peer.sendall(f"GET 20 {name}\r\n".encode())
            self.assertEqual(stream.readline(), b"200\r\n")
            # The original fd is still in use. Finish a new SHARE before the
            # stalled worker notices that its source changed.
            stamp = source.stat()
            os.utime(source, ns=(stamp.st_atime_ns, stamp.st_mtime_ns + 2_000_000_000))
            replacement = self.owner.directory / "replacement"
            replacement.write_bytes(b"new contents")
            replacement.replace(source)
            self.owner.send("share " + name)
            self.owner.expect("Shared")
            while line := stream.readline():
                tag, length = line.split()
                self.assertEqual(tag, b"<data>")
                self.assertEqual(len(stream.read(int(length))), int(length))
        self.owner.send("shares")
        self.owner.expect(name + " (shared)")
        self.download_current(name, b"new contents")
        self.assertEqual(self.search(self.viewer, name), [self.expected_row(name)])
        self.assertNotIn("command=REPORT", self.server.accounts.with_suffix(".db.log").read_text())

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
