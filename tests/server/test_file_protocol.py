"""Control protocol and file-index tests against the real TCP server."""

import concurrent.futures
from pathlib import Path
import re
import resource
import signal
import socket
import stat
import struct
import subprocess
import tempfile
import threading
import unittest

from test_server import BINARY, PASSWORD, Server, available_port, eventually


class FileProtocolTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="p2p-file-protocol-")
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        self.server = Server(self.directory)
        self.addCleanup(self.server.stop)
        with self.server.connect() as client:
            self.assertEqual(client.command(f"REGISTER alice {PASSWORD}"), b"200")
        self.owner = self.peer(20, 9020)
        self.viewer = self.peer(10, 9010)

    def peer(self, client_id, port=9001):
        client = self.server.connect()
        self.addCleanup(client.close)
        self.assertEqual(client.command(f"HELLO {client_id} {port}"), b"200")
        self.assertEqual(client.command(f"LOGIN alice {PASSWORD}"), b"200")
        return client

    def search(self, client, filename="notes.txt"):
        header = client.command(f"SEARCH {filename}")
        self.assertRegex(header, rb"^200 [0-9]+$")
        results = []
        for _ in range(int(header.split()[1])):
            row = client.line()
            self.assertRegex(row, rb"^[0-9]+ 127\.0\.0\.1 [0-9]+$")
            record = row.split(b" ")
            self.assertLessEqual(int(record[0]), 4294967295)
            self.assertIn(int(record[2]), range(1, 65536))
            results.append(record)
        ids = [int(record[0]) for record in results]
        self.assertEqual(ids, sorted(set(ids)))
        return results

    def test_authentication_hello_and_validation_precedence(self):
        with self.server.connect() as client:
            commands = ["SHARE 21 notes.txt", "UNSHARE notes.txt", "SEARCH notes.txt"]
            for command in ("SHARE x notes.txt", "UNSHARE", "SEARCH ../bad"):
                self.assertEqual(client.command(command), b"400")
            for command in commands:
                self.assertEqual(client.command(command), b"401")
            self.assertEqual(client.command(f"LOGIN alice {PASSWORD}"), b"400")
            self.assertEqual(client.command("HELLO 21 9021"), b"200")
            self.assertEqual(client.command(f"LOGIN alice {PASSWORD}"), b"200")
            self.assertEqual(client.command("SHARE 20 ../bad"), b"400")

    def test_startup_hello_stages_identity_until_login(self):
        with self.server.connect() as first, self.server.connect() as second:
            self.assertEqual(first.command("HELLO 30 9030"), b"200")
            self.assertEqual(first.command("SHARE 30 notes.txt"), b"401")
            self.assertEqual(first.command("LOGIN alice WrongPass!"), b"401")
            self.assertEqual(second.command("HELLO 30 9031"), b"200")
            self.assertEqual(second.command(f"LOGIN alice {PASSWORD}"), b"200")
            self.assertEqual(first.command(f"LOGIN alice {PASSWORD}"), b"409")
            self.assertEqual(first.command("SEARCH notes.txt"), b"401")
            self.assertEqual(second.command("SHARE 31 notes.txt"), b"400")
            self.assertEqual(second.command("SHARE 30 notes.txt"), b"200")
            self.assertEqual(self.search(self.viewer)[0][2], b"9031")
            self.assertEqual(second.command("LOGOUT"), b"200")
            self.assertEqual(first.command(f"LOGIN alice {PASSWORD}"), b"200")
            self.assertEqual(first.command("SHARE 30 notes.txt"), b"200")
            self.assertEqual(self.search(self.viewer)[0][2], b"9030")

    def test_source_reports_withdraw_only_the_senders_share(self):
        backup = self.peer(30, 9030)
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.assertEqual(backup.command("SHARE 30 notes.txt"), b"200")
        both = self.search(self.viewer)
        self.assertEqual(len(both), 2)
        self.assertEqual(self.viewer.command("REPORT 99 missing.txt"), b"200")
        self.assertEqual(self.search(self.viewer), both)
        for _ in range(2):
            self.assertEqual(self.viewer.command("REPORT 20 notes.txt"), b"200")
            self.assertEqual(self.search(self.viewer), both)
        for _ in range(2):
            self.assertEqual(self.owner.command("REPORT 20 notes.txt"), b"200")
            self.assertEqual(self.search(self.viewer), [both[1]])
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.assertEqual(self.viewer.command("REPORT 20 notes.txt"), b"200")
        self.assertEqual(self.search(self.viewer), both)
        log = self.server.accounts.with_suffix(".db.log").read_text()
        for sender in (10, 20):
            self.assertIn(f"command=REPORT result=200 client_id={sender} owner=20 filename=notes.txt", log)

    def test_report_validation_and_original_file_command_shapes(self):
        with self.server.connect() as guest:
            self.assertEqual(guest.command("REPORT 20 notes.txt"), b"401")
        for command in ("REPORT", "REPORT 20", "REPORT x notes.txt", "REPORT 20 ../path",
                        "REPORT 4294967296 x", "REPORT 20 1 notes.txt STALE",
                        "SHARE 20 x 0 " + "0" * 64, "READY x 1", "GET 20 x"):
            with self.subTest(command=command):
                self.assertEqual(self.owner.command(command), b"400")
        self.assertEqual(self.owner.command("SHARE 20 a%20b"), b"200")
        self.assertEqual(self.owner.command("REPORT 20 a%20b"), b"200")
        self.assertEqual(self.search(self.viewer, "a%20b"), [])

    def test_share_update_search_and_owner_only_removal(self):
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.assertEqual(self.search(self.owner), [])
        row, = self.search(self.viewer)
        self.assertEqual(row, [b"20", b"127.0.0.1", b"9020"])
        self.assertEqual(self.viewer.command("UNSHARE notes.txt"), b"200")
        self.assertEqual(self.search(self.viewer), [row])
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.assertEqual(self.search(self.viewer), [row])
        self.assertEqual(self.owner.command("UNSHARE notes.txt"), b"200")
        self.assertEqual(self.search(self.viewer), [])
        self.assertEqual(self.owner.command("UNSHARE notes.txt"), b"200")

    def test_multiple_peers_numeric_order_and_exact_matching(self):
        maximum = self.peer(4294967295)
        zero = self.peer(0)
        for client, identity in ((maximum, 4294967295), (self.owner, 20), (zero, 0), (self.viewer, 10)):
            self.assertEqual(client.command(f"SHARE {identity} notes.txt"), b"200")
        self.assertEqual([int(row[0]) for row in self.search(self.viewer)], [0, 20, 4294967295])
        self.assertEqual(self.search(self.viewer, "Notes.txt"), [])
        self.assertEqual(self.search(self.viewer, "notes"), [])
        self.assertEqual(self.search(self.viewer, "%2A"), [])

    def test_unknown_request_is_rejected_without_withdrawing_share(self):
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.assertEqual(self.owner.command("NOPE notes.txt"), b"400")
        self.assertEqual([int(row[0]) for row in self.search(self.viewer)], [20])

    def test_encoded_filename_and_maximum_length(self):
        for name in ("my%20notes.txt", "100%25.txt", "a%2Bb.txt", "b%C3%A1o%20c%C3%A1o.txt",
                     "%FF", "%252F", "%20" * 255):
            self.assertEqual(self.owner.command(f"SHARE 20 {name}"), b"200")
            self.assertEqual(self.search(self.viewer, name)[0][0], b"20")
            self.assertEqual(self.owner.command(f"UNSHARE {name}"), b"200")

    def test_malformed_file_requests_and_connection_recovery(self):
        names = [".", "..", "../file", "a/b", "a\\b", "%2F", "%5C", "%00", "%0A", "%7F",
                 "%41", "%2E", "%2e", "%2b", "%", "%2", "%GG", "a+b", "x" * 256, "%20" * 256]
        cases = [f"SHARE 20 {name}" for name in names]
        cases += [f"SHARE {identity} notes.txt" for identity in ("-1", "+20", "4294967296")]
        cases += ["SHARE", "SHARE notes.txt", "SHARE notes.txt 1", "SHARE 20 notes.txt 1 extra",
                  "SEARCH", "SEARCH a b",
                  "UNSHARE", "UNSHARE a b",
                  "SHARE  20 notes.txt 1", "SHARE 20 notes.txt 1 "]
        for request in cases:
            with self.subTest(request=request[:80]):
                self.assertEqual(self.owner.command(request), b"400")
        for request in ("NOPE", "NOPE a b", "NOPE a b c d e"):
            self.assertEqual(self.owner.command(request), b"400")
        self.assertEqual(self.owner.command("SHARE 20 valid.txt"), b"200")

    def test_over_128_shares_support_updates_and_removal(self):
        for i in range(140):
            self.assertEqual(self.owner.command(f"SHARE 20 file{i}"), b"200")
        self.assertEqual(self.owner.command("SHARE 20 file0"), b"200")
        self.assertEqual(self.search(self.viewer, "file0"), [[b"20", b"127.0.0.1", b"9020"]])
        self.assertEqual(self.owner.command("UNSHARE file0"), b"200")
        self.assertEqual(self.owner.command("SHARE 20 extra"), b"200")

    def test_repeated_hello_preserves_endpoint_and_shares(self):
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        for request in ("HELLO 20 9999", "HELLO 10 8000", "HELLO 30 8000"):
            self.assertEqual(self.owner.command(request), b"400")
            self.assertEqual(self.search(self.viewer), [[b"20", b"127.0.0.1", b"9020"]])

    def test_logout_clears_shares_and_retains_announcement_for_relogin(self):
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.assertEqual(self.owner.command("LOGOUT"), b"200")
        self.assertEqual(self.search(self.viewer), [])
        self.assertEqual(self.owner.command(f"LOGIN alice {PASSWORD}"), b"200")
        self.assertEqual(self.search(self.viewer), [])
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        row, = self.search(self.viewer)
        self.assertEqual(row, [b"20", b"127.0.0.1", b"9020"])

    def test_abrupt_disconnect_cleans_index_before_id_reuse(self):
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.owner.socket.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
        self.owner.close()
        eventually(lambda: self.search(self.viewer) == [])
        self.peer(20)
        self.assertEqual(self.search(self.viewer), [])

    def test_restart_keeps_accounts_and_discards_shares(self):
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.server.stop()
        self.server = Server(self.directory)
        self.addCleanup(self.server.stop)
        self.peer(20)
        self.assertEqual(self.search(self.peer(10)), [])

    def test_counted_search_with_fragmented_and_pipelined_requests(self):
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.viewer.socket.sendall(b"SEARCH notes.txt\r")
        self.viewer.socket.sendall(b"\nSEARCH absent\r\nLOGOUT\r\n")
        self.assertEqual([self.viewer.line() for _ in range(4)],
                         [b"200 1", b"20 127.0.0.1 9020", b"200 0", b"200"])

    def test_pipelined_searches_span_multiple_network_reads(self):
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        self.viewer.socket.sendall(b"SEARCH notes.txt\r\nSEARCH missing\r\n" * 160)
        for _ in range(160):
            self.assertEqual(self.viewer.line(), b"200 1")
            self.assertEqual(self.viewer.line(), b"20 127.0.0.1 9020")
            self.assertEqual(self.viewer.line(), b"200 0")

    def test_search_snapshot_survives_concurrent_registration_and_cleanup(self):
        self.assertEqual(self.owner.command("SHARE 20 notes.txt"), b"200")
        peers = [self.peer(i + 100, i + 9100) for i in range(6)]
        barrier = threading.Barrier(len(peers))

        def worker(pair):
            index, client = pair
            barrier.wait(timeout=10)
            for _ in range(30):
                self.assertEqual(client.command(f"SHARE {index + 100} notes.txt"), b"200")
                ids = [int(row[0]) for row in self.search(client)]
                self.assertIn(20, ids)
                self.assertNotIn(index + 100, ids)
                self.assertEqual(client.command("UNSHARE notes.txt"), b"200")
            self.assertEqual(client.command(f"SHARE {index + 100} notes.txt"), b"200")
            if index % 2:
                self.assertEqual(client.command("LOGOUT"), b"200")
            else:
                client.close()

        with concurrent.futures.ThreadPoolExecutor(max_workers=len(peers)) as pool:
            list(pool.map(worker, enumerate(peers)))
        eventually(lambda: [int(row[0]) for row in self.search(self.viewer)] == [20])

    def test_log_is_private_append_only_and_excludes_credentials_and_raw_input(self):
        marker = "NeverLogThis!"
        self.assertEqual(self.owner.command("LOGOUT"), b"200")
        self.assertEqual(self.owner.command(f"LOGIN alice {marker}"), b"401")
        self.assertEqual(self.owner.command(f"LOGIN alice {marker} extra"), b"400")
        self.assertEqual(self.owner.command(marker), b"400")
        self.server.stop()
        path = self.directory / "accounts.db.log"
        original = path.read_bytes()
        self.assertNotIn(PASSWORD.encode(), original)
        self.assertNotIn(marker.encode(), original)
        self.assertIn(b"command=LOGIN result=401", original)
        self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
        self.assertTrue(all(re.match(rb"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ ", line)
                            for line in original.splitlines()))
        self.server = Server(self.directory)
        self.addCleanup(self.server.stop)
        self.server.stop()
        self.assertTrue(path.read_bytes().startswith(original))

    def test_log_recovers_after_partial_write(self):
        def ignore_file_limit_signal():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)

        self.server.stop()
        self.server = Server(self.directory, preexec_fn=ignore_file_limit_signal)
        self.addCleanup(self.server.stop)
        owner = self.peer(20, 9020)
        viewer = self.peer(10, 9010)
        log = self.directory / "accounts.db.log"
        pid = self.server.process.pid
        limits = resource.prlimit(pid, resource.RLIMIT_FSIZE)
        # Allow only the first seven bytes of the next request's timestamp.
        limit = log.stat().st_size + 7
        resource.prlimit(pid, resource.RLIMIT_FSIZE, (limit, limits[1]))
        try:
            self.assertEqual(owner.command("SHARE 20 during.bin"), b"200")
            self.assertEqual(self.search(viewer, "during.bin"), [[b"20", b"127.0.0.1", b"9020"]])
            self.assertEqual(log.stat().st_size, limit)
            self.assertFalse(log.read_bytes().endswith(b"\n"))
        finally:
            resource.prlimit(pid, resource.RLIMIT_FSIZE, limits)

        self.assertEqual(owner.command("SHARE 20 after.bin"), b"200")
        self.assertRegex(log.read_text().splitlines()[-1],
                         r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ REQUEST .* "
                         r"command=SHARE result=200 client_id=20 filename=after\.bin$")
        self.server.assert_log_warning()

    def test_restart_separates_incomplete_log_from_start_record(self):
        self.server.stop()
        log = self.directory / "accounts.db.log"
        with log.open("ab") as output:
            output.write(b"2026-12")
        before = log.read_bytes()
        restarted = Server(self.directory)
        self.addCleanup(restarted.stop)
        restarted.stop()
        self.assertTrue(log.read_bytes().startswith(before + b"\n"))
        self.assertRegex(log.read_text().splitlines()[-2],
                         r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ START ")

    def test_running_server_reopens_rotated_log(self):
        log = self.directory / "accounts.db.log"
        rotated = self.directory / "rotated.log"
        with self.server.connect() as client:
            self.assertEqual(client.command("LOGOUT"), b"401")
            log.rename(rotated)
            before = rotated.read_bytes()
            log.write_bytes(b"partial old record")
            self.assertEqual(client.command("SEARCH missing.bin"), b"401")
            self.assertEqual(rotated.read_bytes(), before)
            self.assertTrue(log.read_bytes().startswith(b"partial old record\n"))
            self.assertIn(b"command=SEARCH result=401\n", log.read_bytes())

    def test_custom_log_and_unsafe_log_paths(self):
        custom = self.directory / "custom.log"
        custom_server = Server(self.directory, accounts=self.directory / "custom.db", log=custom)
        self.addCleanup(custom_server.stop)
        with custom_server.connect() as client:
            self.assertEqual(client.command("LOGOUT"), b"401")
        custom_server.stop()
        self.assertIn("command=LOGOUT result=401", custom.read_text())
        self.assertFalse(self.directory.joinpath("custom.db.log").exists())

        def run(log_path):
            return subprocess.run([str(BINARY), "--port", str(available_port()), "--accounts",
                                   str(self.directory / "other.db"), "--log", str(log_path)],
                                  cwd=self.directory, capture_output=True, timeout=10)

        account_copy = self.directory / "other.db"
        account_copy.write_bytes(self.server.accounts.read_bytes())
        before = account_copy.read_bytes()
        result = run(account_copy)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"service log", result.stderr)
        self.assertEqual(account_copy.read_bytes(), before)
        symlink = self.directory / "linked.log"
        symlink.symlink_to(self.server.accounts)
        for path in (symlink, self.directory, self.directory / "missing" / "log"):
            result = run(path)
            self.assertEqual(result.returncode, 1)
            self.assertIn(b"service log", result.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
