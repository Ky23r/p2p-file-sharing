"""Control protocol and file-index tests against the real TCP server."""

import concurrent.futures
import hashlib
from pathlib import Path
import re
import socket
import stat
import struct
import subprocess
import tempfile
import threading
import unittest

from test_server import BINARY, PASSWORD, Server, available_port, eventually


DIGEST = hashlib.sha256(b"data").hexdigest()
UINT64_MAX = (1 << 64) - 1


def share_request(client_id, name="notes.txt", size=4, digest=DIGEST):
    return f"SHARE {client_id} {name} {size} {digest}"


def owner_row(revision, size=4, digest=DIGEST):
    return f"20 127.0.0.1 9020 {revision} {size} {digest}".encode()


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
        self.assertEqual(client.command(f"HELLO {client_id} {port} 2"), b"200")
        self.assertEqual(client.command(f"LOGIN alice {PASSWORD}"), b"200")
        return client

    def stage(self, client, identity, name="notes.txt", size=4, digest=DIGEST):
        reply = client.command(share_request(identity, name, size, digest))
        self.assertRegex(reply, rb"^200 [1-9][0-9]*$")
        revision = int(reply.split()[1])
        self.assertLessEqual(revision, UINT64_MAX)
        return revision

    def publish(self, client, identity, name="notes.txt"):
        revision = self.stage(client, identity, name)
        self.assertEqual(client.command(f"READY {name} {revision}"), b"200")
        return revision

    def search(self, client, filename="notes.txt"):
        header = client.command(f"SEARCH {filename}")
        self.assertRegex(header, rb"^200 [0-9]+$")
        results = [client.line().split() for _ in range(int(header.split()[1]))]
        for record in results:
            self.assertEqual(len(record), 6)
            self.assertEqual(record[1], b"127.0.0.1")
            self.assertTrue(0 < int(record[3]) <= UINT64_MAX)
            self.assertTrue(0 <= int(record[4]) <= UINT64_MAX)
            self.assertRegex(record[5], rb"^[a-f0-9]{64}$")
        ids = [int(record[0]) for record in results]
        self.assertEqual(ids, sorted(set(ids)))
        return results

    def test_authentication_hello_and_validation_precedence(self):
        with self.server.connect() as client:
            commands = [share_request(21), "UNSHARE notes.txt", "SEARCH notes.txt",
                        "READY notes.txt 1", "REPORT 20 1 notes.txt NOT_FOUND"]
            for command in (share_request("x"), "UNSHARE", "SEARCH ../bad",
                            "READY notes.txt -1", "REPORT 20 1 notes.txt UNKNOWN"):
                self.assertEqual(client.command(command), b"400")
            for command in commands:
                self.assertEqual(client.command(command), b"401")
            self.assertEqual(client.command(f"LOGIN alice {PASSWORD}"), b"400")
            self.assertEqual(client.command("HELLO 21 9021 2"), b"200")
            self.assertEqual(client.command(f"LOGIN alice {PASSWORD}"), b"200")
            self.assertEqual(client.command(share_request(20, "../bad")), b"400")

    def test_startup_hello_stages_identity_until_login(self):
        with self.server.connect() as first, self.server.connect() as second:
            self.assertEqual(first.command("HELLO 30 9030 2"), b"200")
            self.assertEqual(first.command(share_request(30)), b"401")
            self.assertEqual(first.command("LOGIN alice WrongPass!"), b"401")
            self.assertEqual(second.command("HELLO 30 9031 2"), b"200")
            self.assertEqual(second.command(f"LOGIN alice {PASSWORD}"), b"200")
            self.assertEqual(first.command(f"LOGIN alice {PASSWORD}"), b"409")
            self.assertEqual(first.command("SEARCH notes.txt"), b"401")
            self.assertEqual(second.command(share_request(31)), b"400")
            self.publish(second, 30)
            self.assertEqual(self.search(self.viewer)[0][2], b"9031")
            self.assertEqual(second.command("LOGOUT"), b"200")
            self.assertEqual(first.command(f"LOGIN alice {PASSWORD}"), b"200")
            self.publish(first, 30)
            self.assertEqual(self.search(self.viewer)[0][2], b"9030")

    def test_share_update_search_and_owner_only_removal(self):
        revision = self.publish(self.owner, 20)
        self.assertEqual(self.search(self.owner), [])
        row, = self.search(self.viewer)
        self.assertEqual(row, owner_row(revision).split())
        self.assertEqual(self.viewer.command("UNSHARE notes.txt"), b"200")
        self.assertEqual(self.search(self.viewer), [row])
        updated = self.publish(self.owner, 20)
        self.assertGreater(updated, revision)
        self.assertEqual(self.search(self.viewer), [owner_row(updated).split()])
        self.assertEqual(self.owner.command("UNSHARE notes.txt"), b"200")
        self.assertEqual(self.search(self.viewer), [])
        self.assertEqual(self.owner.command("UNSHARE notes.txt"), b"200")

    def test_only_ready_revision_is_discoverable(self):
        first = self.stage(self.owner, 20)
        self.assertEqual(self.search(self.viewer), [])
        self.assertEqual(self.viewer.command(f"READY notes.txt {first}"), b"409")
        self.assertEqual(self.search(self.viewer), [])
        for _ in range(2):
            self.assertEqual(self.owner.command(f"READY notes.txt {first}"), b"200")
            self.assertEqual(self.search(self.viewer), [owner_row(first).split()])

        digest = hashlib.sha256(b"").hexdigest()
        second = self.stage(self.owner, 20, size=0, digest=digest)
        self.assertGreater(second, first)
        self.assertEqual(self.owner.command(f"READY notes.txt {first}"), b"409")
        self.assertEqual(self.search(self.viewer), [])
        self.assertEqual(self.owner.command(f"READY notes.txt {second}"), b"200")
        self.assertEqual(self.search(self.viewer), [owner_row(second, 0, digest).split()])
        self.assertEqual(self.owner.command("UNSHARE notes.txt"), b"200")
        self.assertEqual(self.owner.command(f"READY notes.txt {second}"), b"409")
        self.assertEqual(self.search(self.viewer), [])

    def test_download_reports_cannot_withdraw_another_peers_file(self):
        revision = self.publish(self.owner, 20)
        for reason in ("NOT_FOUND", "STALE", "CONNECT", "TIMEOUT", "TRANSFER", "INTEGRITY", "UNAVAILABLE"):
            with self.subTest(reason=reason):
                request = f"REPORT 20 {revision} notes.txt {reason}"
                self.assertEqual(self.viewer.command(request), b"200")
                self.assertEqual(self.search(self.viewer), [owner_row(revision).split()])
        for reason in ("SOURCE_MISSING", "SOURCE_CHANGED", "UNKNOWN"):
            with self.subTest(reason=reason):
                self.assertEqual(self.viewer.command(f"REPORT 20 {revision} notes.txt {reason}"), b"400")
                self.assertEqual(self.search(self.viewer), [owner_row(revision).split()])
        log = self.server.accounts.with_suffix(".db.log").read_text()
        self.assertIn("command=REPORT result=200", log)
        self.assertIn("command=REPORT result=400", log)

    def test_reports_log_the_effect_on_the_exact_index_entry(self):
        revision = self.publish(self.owner, 20)
        report = f"REPORT 20 {revision} notes.txt "
        for client, reason, effect in ((self.viewer, "TIMEOUT", "recorded"),
                                       (self.viewer, "TIMEOUT", "unchanged"),
                                       (self.viewer, "CONNECT", "recorded"),
                                       (self.owner, "SOURCE_MISSING", "withdrawn"),
                                       (self.viewer, "CONNECT", "ignored")):
            self.assertEqual(client.command(report + reason), b"200")
            log = self.server.accounts.with_suffix(".db.log").read_text()
            line = [line for line in log.splitlines() if "command=REPORT" in line][-1]
            self.assertIn(f"effect={effect}", line)
            self.assertIn(f"reason={reason}", line)
        self.assertEqual(self.search(self.viewer), [])

    def test_source_report_withdraws_only_the_matching_owner_and_revision(self):
        backup = self.peer(30, 9030)
        self.publish(backup, 30)
        backup_rows = self.search(self.viewer)
        self.assertEqual([int(row[0]) for row in backup_rows], [30])
        for reason in ("SOURCE_MISSING", "SOURCE_CHANGED"):
            with self.subTest(reason=reason):
                revision = self.publish(self.owner, 20)
                report = f"REPORT 20 {revision} notes.txt {reason}"
                self.assertEqual(self.owner.command(report), b"200")
                self.assertEqual(self.owner.command(report), b"200")
                self.assertEqual(self.search(self.viewer), backup_rows)

                replacement = self.publish(self.owner, 20)
                self.assertGreater(replacement, revision)
                self.assertEqual(self.owner.command(report), b"200")
                self.assertEqual(self.search(self.viewer), [owner_row(replacement).split()] + backup_rows)

    def test_reused_id_cannot_reactivate_a_previous_sessions_revision(self):
        old_revision = self.publish(self.owner, 20)
        self.assertEqual(self.owner.command("LOGOUT"), b"200")
        new_owner = self.peer(20, 9020)
        current = self.publish(new_owner, 20)
        self.assertGreater(current, old_revision)
        self.assertEqual(new_owner.command(f"READY notes.txt {old_revision}"), b"409")
        self.assertEqual(new_owner.command(f"REPORT 20 {old_revision} notes.txt SOURCE_MISSING"), b"200")
        self.assertEqual(self.search(self.viewer), [owner_row(current).split()])

    def test_file_metadata_and_revision_boundaries(self):
        revision = self.stage(self.owner, 20, size=UINT64_MAX)
        self.assertEqual(self.owner.command(f"READY notes.txt {revision}"), b"200")
        invalid = [share_request(20, size=size) for size in (-1, "+1", "1B", UINT64_MAX + 1)]
        invalid.extend(share_request(20, digest=digest)
                       for digest in (DIGEST.upper(), DIGEST[:-1], DIGEST + "0", "g" * 64))
        for bad in (0, -1, "+1", UINT64_MAX + 1):
            invalid.extend((f"READY notes.txt {bad}", f"REPORT 20 {bad} notes.txt NOT_FOUND"))
        invalid.extend(("READY", "READY notes.txt", "READY notes.txt 1 extra", "READY ../bad 1",
                        "REPORT", "REPORT 20 1 notes.txt", "REPORT 20 1 notes.txt NOT_FOUND extra",
                        "REPORT 4294967296 1 notes.txt NOT_FOUND", "REPORT 20 1 ../bad NOT_FOUND",
                        f"GET 20 {revision} notes.txt"))
        for request in invalid:
            with self.subTest(request=request):
                self.assertEqual(self.owner.command(request), b"400")
        self.assertEqual(self.search(self.viewer), [owner_row(revision, UINT64_MAX).split()])

    def test_multiple_peers_numeric_order_and_exact_matching(self):
        maximum = self.peer(4294967295)
        zero = self.peer(0)
        for client, identity in ((maximum, 4294967295), (self.owner, 20), (zero, 0), (self.viewer, 10)):
            self.publish(client, identity)
        self.assertEqual([int(row[0]) for row in self.search(self.viewer)], [0, 20, 4294967295])
        self.assertEqual(self.search(self.viewer, "Notes.txt"), [])
        self.assertEqual(self.search(self.viewer, "notes"), [])
        self.assertEqual(self.search(self.viewer, "%2A"), [])

    def test_unknown_request_is_rejected_without_withdrawing_share(self):
        self.publish(self.owner, 20)
        self.assertEqual(self.owner.command("NOPE notes.txt"), b"400")
        self.assertEqual([int(row[0]) for row in self.search(self.viewer)], [20])

    def test_encoded_filename_and_maximum_length(self):
        for name in ("my%20notes.txt", "100%25.txt", "a%2Bb.txt", "b%C3%A1o%20c%C3%A1o.txt", "%20" * 255):
            self.publish(self.owner, 20, name)
            self.assertEqual(self.search(self.viewer, name)[0][0], b"20")
            self.assertEqual(self.owner.command(f"UNSHARE {name}"), b"200")

    def test_malformed_file_requests_and_connection_recovery(self):
        names = [".", "..", "../file", "a/b", "a\\b", "%2F", "%5C", "%00", "%0A", "%7F",
                 "%41", "%2E", "%2e", "%2b", "%", "%2", "%GG", "a+b", "x" * 256, "%20" * 256]
        cases = [share_request(20, name) for name in names]
        cases += [share_request(identity) for identity in ("-1", "+20", "4294967296")]
        cases += ["SHARE", "SHARE notes.txt", "SHARE notes.txt 1", "SHARE 20 notes.txt 1 extra",
                  "SEARCH", "SEARCH a b",
                  "UNSHARE", "UNSHARE a b",
                  f"SHARE  20 notes.txt 1 {DIGEST}", f"SHARE 20 notes.txt 1 {DIGEST} ",
                  "SHARE 20 notes.txt", share_request(20) + " extra"]
        for request in cases:
            with self.subTest(request=request[:80]):
                self.assertEqual(self.owner.command(request), b"400")
        for request in ("NOPE", "NOPE a b", "NOPE a b c d e"):
            self.assertEqual(self.owner.command(request), b"400")
        self.publish(self.owner, 20, "valid.txt")

    def test_over_128_shares_support_updates_and_removal(self):
        for i in range(140):
            self.publish(self.owner, 20, f"file{i}")
        revision = self.publish(self.owner, 20, "file0")
        self.assertEqual(self.search(self.viewer, "file0"), [owner_row(revision).split()])
        self.assertEqual(self.owner.command("UNSHARE file0"), b"200")
        self.publish(self.owner, 20, "extra")

    def test_repeated_hello_preserves_endpoint_and_shares(self):
        revision = self.publish(self.owner, 20)
        for request in ("HELLO 20 9999 2", "HELLO 10 8000 2", "HELLO 30 8000 2"):
            self.assertEqual(self.owner.command(request), b"400")
            self.assertEqual(self.search(self.viewer), [owner_row(revision).split()])

    def test_logout_clears_shares_and_retains_announcement_for_relogin(self):
        self.publish(self.owner, 20)
        self.assertEqual(self.owner.command("LOGOUT"), b"200")
        self.assertEqual(self.search(self.viewer), [])
        self.assertEqual(self.owner.command(f"LOGIN alice {PASSWORD}"), b"200")
        self.assertEqual(self.search(self.viewer), [])
        revision = self.publish(self.owner, 20)
        row, = self.search(self.viewer)
        self.assertEqual(row, owner_row(revision).split())

    def test_abrupt_disconnect_cleans_index_before_id_reuse(self):
        self.publish(self.owner, 20)
        self.owner.socket.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
        self.owner.close()
        eventually(lambda: self.search(self.viewer) == [])
        self.peer(20)
        self.assertEqual(self.search(self.viewer), [])

    def test_restart_keeps_accounts_and_discards_shares(self):
        self.publish(self.owner, 20)
        self.server.stop()
        self.server = Server(self.directory)
        self.addCleanup(self.server.stop)
        self.peer(20)
        self.assertEqual(self.search(self.peer(10)), [])

    def test_counted_search_with_fragmented_and_pipelined_requests(self):
        revision = self.publish(self.owner, 20)
        self.viewer.socket.sendall(b"SEARCH notes.txt\r")
        self.viewer.socket.sendall(b"\nSEARCH absent\r\nLOGOUT\r\n")
        self.assertEqual([self.viewer.line() for _ in range(4)],
                         [b"200 1", owner_row(revision), b"200 0", b"200"])

    def test_pipelined_searches_span_multiple_network_reads(self):
        revision = self.publish(self.owner, 20)
        self.viewer.socket.sendall(b"SEARCH notes.txt\r\nSEARCH missing\r\n" * 160)
        for _ in range(160):
            self.assertEqual(self.viewer.line(), b"200 1")
            self.assertEqual(self.viewer.line(), owner_row(revision))
            self.assertEqual(self.viewer.line(), b"200 0")

    def test_search_snapshot_survives_concurrent_registration_and_cleanup(self):
        self.publish(self.owner, 20)
        peers = [self.peer(i + 100, i + 9100) for i in range(6)]
        barrier = threading.Barrier(len(peers))

        def worker(pair):
            index, client = pair
            barrier.wait(timeout=10)
            for _ in range(30):
                self.publish(client, index + 100)
                ids = [int(row[0]) for row in self.search(client)]
                self.assertIn(20, ids)
                self.assertNotIn(index + 100, ids)
                self.assertEqual(client.command("UNSHARE notes.txt"), b"200")
            self.publish(client, index + 100)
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
