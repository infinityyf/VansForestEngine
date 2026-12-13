"""Loopback only. Exercise the built plugin against an independent RFC 6455 peer."""
import base64
import contextlib
import hashlib
import socketserver
import struct
import subprocess
import sys
import threading

class Peer(socketserver.StreamRequestHandler):
    def frame(self, kind, data=b""):
        n = len(data)
        length = (bytes([n]) if n < 126 else
                  b"\x7e" + struct.pack("!H", n) if n < 65536 else
                  b"\x7f" + struct.pack("!Q", n))
        self.wfile.write(bytes([kind]) + length + data)

    def handle(self):
        with contextlib.suppress(ConnectionError, TimeoutError, EOFError):
            self.connection.settimeout(8)
            self.serve()

    def exact(self, n):
        data = self.rfile.read(n)
        if len(data) != n:
            raise EOFError
        return data

    def serve(self):
        request = self.rfile.readline(2048).split()
        if not request or request[0] != b"GET":
            return
        key = None
        for _ in range(64):
            line = self.rfile.readline(4096)
            if not line or line == b"\r\n":
                break
            if line.lower().startswith(b"sec-websocket-key:"):
                key = line.partition(b":")[2].strip()
        if not key:
            return
        if request[1] == b"/reject":
            self.wfile.write(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n")
            return
        accept = base64.b64encode(hashlib.sha1(key + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest())
        self.wfile.write(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                         b"Connection: Upgrade\r\nSec-WebSocket-Accept: " + accept + b"\r\n\r\n")
        if request[1] == b"/large":
            self.frame(0x82, b"x" * (1024 * 1024 + 1))
            return
        if request[1] != b"/echo?test=1":
            self.frame(0x88, b"\x03\xf0")
            return
        while True:
            op, size = self.exact(2)
            assert size & 128
            n = size & 127
            if n == 126:
                n, = struct.unpack("!H", self.exact(2))
            elif n == 127:
                n, = struct.unpack("!Q", self.exact(8))
            assert n <= 1024 * 1024
            mask = self.exact(4)
            data = bytes(b ^ mask[i % 4] for i, b in enumerate(self.exact(n)))
            if op == 0x88 or data == b"end-test":
                self.frame(0x88, b"\x03\xe8done")
                return
            if op == 0x89:
                self.frame(0x8a, data)
            elif op in (0x81, 0x82):
                if len(data) > 8:
                    self.frame(op & 15, data[:3])
                    self.frame(0x80, data[3:])
                else:
                    self.frame(op, data)

@contextlib.contextmanager
def loopback():
    with socketserver.ThreadingTCPServer(("127.0.0.1", 0), Peer) as server:
        server.daemon_threads = True
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield "ws://127.0.0.1:%d" % server.server_address[1]
        finally:
            server.shutdown()
            thread.join()

if __name__ == "__main__":
    with loopback() as url:
        subprocess.run([sys.argv[1], url], timeout=45, check=True)
