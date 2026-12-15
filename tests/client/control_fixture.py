"""Controllable replies for client discovery and error-handling tests."""

import socketserver
import threading
from urllib.parse import quote


def filename_token(name):
    return quote(name, safe="")


def search_row(identity, port):
    return f"{identity} 127.0.0.1 {port}\r\n".encode()


class ControlFixture:
    def __init__(self):
        self.lock = threading.Condition()
        self.peers = {}
        self.requests = []
        self.search_response = None
        self.share_response = None
        self.hold_reply = {}
        self.logout_response = b"200\r\n"
        self.close_after_search = False
        self.close_after_share = False
        self.hello_responses = []
        self.unshare_response = b"200\r\n"
        self.close_after_unshare = False
        fixture = self

        class Handler(socketserver.StreamRequestHandler):
            def handle(self):
                announcement = None
                logged_in = False
                shares = set()
                try:
                    while True:
                        line = self.rfile.readline()
                        if not line:
                            break
                        if not line.endswith(b"\r\n"):
                            self.wfile.write(b"400\r\n")
                            continue
                        fields = line[:-2].split(b" ")
                        command, args = fields[0].upper(), fields[1:]
                        response = b"400\r\n"
                        with fixture.lock:
                            fixture.requests.append(line)
                            fixture.lock.notify_all()
                            if command == b"REGISTER" and len(args) == 2:
                                response = b"409\r\n" if logged_in else b"200\r\n"
                            elif command == b"LOGIN" and len(args) == 2:
                                if logged_in:
                                    response = b"409\r\n"
                                elif announcement is not None and announcement[0] not in fixture.peers:
                                    logged_in = True
                                    fixture.peers[announcement[0]] = (self, announcement, shares)
                                    response = b"200\r\n"
                            elif (command == b"HELLO" and len(args) == 2
                                  and announcement is None):
                                response = fixture.hello_responses.pop(0) if fixture.hello_responses else b"200\r\n"
                                if response == b"200\r\n":
                                    announcement = (int(args[0]), self.client_address[0], int(args[1]))
                            elif command == b"LOGOUT" and not args:
                                response = fixture.logout_response if logged_in else b"401\r\n"
                                if response == b"200\r\n":
                                    fixture.peers.pop(announcement[0])
                                    logged_in = False
                                    shares.clear()
                            elif command == b"SHARE" and len(args) == 2:
                                if not logged_in:
                                    response = b"401\r\n"
                                elif fixture.share_response is not None:
                                    response = fixture.share_response
                                elif args[0] == str(announcement[0]).encode():
                                    shares.add(args[1])
                                    response = b"200\r\n"
                            elif command == b"UNSHARE" and len(args) == 1:
                                response = fixture.unshare_response if logged_in else b"401\r\n"
                                if response == b"200\r\n" and not fixture.close_after_unshare:
                                    shares.discard(args[0])
                            elif command == b"REPORT" and len(args) == 2:
                                response = b"200\r\n" if logged_in else b"401\r\n"
                                if logged_in and args[0] == str(announcement[0]).encode():
                                    shares.discard(args[1])
                            elif command == b"SEARCH" and len(args) == 1:
                                if not logged_in:
                                    response = b"401\r\n"
                                elif fixture.search_response is not None:
                                    response = fixture.search_response
                                else:
                                    name = args[0]
                                    rows = []
                                    for handler, peer, files in fixture.peers.values():
                                        if handler is not self and name in files:
                                            rows.append(peer)
                                    rows.sort()
                                    response = (f"200 {len(rows)}\r\n" +
                                                "".join(" ".join(map(str, row)) + "\r\n"
                                                        for row in rows)).encode()
                        if command == b"UNSHARE" and fixture.close_after_unshare:
                            return
                        gate = fixture.hold_reply.get(command)
                        if gate is not None and not gate.wait(timeout=8):
                            return
                        if command == b"SHARE" and fixture.close_after_share:
                            return
                        self.wfile.write(response)
                        self.wfile.flush()
                        if response == b"503\r\n" or (command == b"SEARCH" and fixture.close_after_search):
                            return
                finally:
                    with fixture.lock:
                        if logged_in:
                            fixture.peers.pop(announcement[0], None)

        class Server(socketserver.ThreadingTCPServer):
            allow_reuse_address = True
            daemon_threads = True

        self.server = Server(("127.0.0.1", 0), Handler)
        self.port = self.server.server_address[1]
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def wait_for_request(self, request, timeout=5):
        with self.lock:
            if not self.lock.wait_for(lambda: request in self.requests, timeout=timeout):
                raise AssertionError(f"Missing request {request!r} in {self.requests!r}")

    def close(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()
