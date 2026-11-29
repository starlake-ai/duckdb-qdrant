#!/usr/bin/env python3
"""A forward proxy for the transport's tests only: CONNECT tunnels (https) and absolute-form requests (http).

usage: proxy_stub.py --port-file F --log L [--deny-port P ...] [--credentials USER:PASSWORD]

Appends one line per request to the log: "<method> <target> headers=<header names, lowercased, sorted>", so a
test can check which requests went through it and that a CONNECT carries no api-key. A target whose port is a
--deny-port is answered 403 without being reached. With --credentials a request without that Basic
Proxy-Authorization is answered 407, and the header is never forwarded upstream.
"""
import argparse
import base64
import os
import socket
import socketserver
import threading

LOCK = threading.Lock()


def pipe(src, dst):
    try:
        while True:
            data = src.recv(65536)
            if not data:
                break
            dst.sendall(data)
    except OSError:
        pass
    finally:
        try:
            dst.shutdown(socket.SHUT_WR)
        except OSError:
            pass


class Handler(socketserver.BaseRequestHandler):
    def answer(self, status):
        extra = "Proxy-Authenticate: Basic realm=\"stub\"\r\n" if status.startswith("407") else ""
        self.request.sendall(f"HTTP/1.1 {status}\r\n{extra}Content-Length: 0\r\nConnection: close\r\n\r\n".encode())

    def handle(self):
        buf = b""
        while b"\r\n\r\n" not in buf:
            data = self.request.recv(65536)
            if not data:
                return
            buf += data
        head, rest = buf.split(b"\r\n\r\n", 1)
        lines = head.decode("latin-1").split("\r\n")
        method, target, version = lines[0].split(" ", 2)
        names = sorted({line.split(":", 1)[0].strip().lower() for line in lines[1:] if ":" in line})
        with LOCK, open(self.server.log, "a") as log:
            log.write(f"{method} {target} headers={','.join(names)}\n")
        if self.server.credentials is not None:
            given = [line.split(":", 1)[1].strip() for line in lines[1:]
                     if line.split(":", 1)[0].strip().lower() == "proxy-authorization"]
            if given != [self.server.credentials]:
                self.answer("407 Proxy Authentication Required")
                return
        forwarded = [line for line in lines[1:] if line.split(":", 1)[0].strip().lower() != "proxy-authorization"]
        if method == "CONNECT":
            host, port = target.rsplit(":", 1)
            path_line = None
        else:
            if not target.startswith("http://"):
                self.answer("400 Bad Request")
                return
            authority, _, path = target[len("http://"):].partition("/")
            host, _, port = authority.partition(":")
            port = port or "80"
            path_line = f"{method} /{path} {version}"
        if int(port) in self.server.deny:
            self.answer("403 Forbidden")
            return
        try:
            upstream = socket.create_connection((host, int(port)), timeout=5)
        except OSError:
            self.answer("502 Bad Gateway")
            return
        upstream.settimeout(None)
        if path_line is None:
            self.request.sendall(b"HTTP/1.1 200 Connection established\r\n\r\n")
            if rest:
                upstream.sendall(rest)
        else:
            upstream.sendall(("\r\n".join([path_line] + forwarded) + "\r\n\r\n").encode("latin-1") + rest)
        back = threading.Thread(target=pipe, args=(upstream, self.request), daemon=True)
        back.start()
        pipe(self.request, upstream)
        back.join()
        upstream.close()


class Server(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port-file", required=True)
    parser.add_argument("--log", required=True)
    parser.add_argument("--deny-port", type=int, action="append", default=[])
    parser.add_argument("--credentials")
    args = parser.parse_args()
    server = Server(("127.0.0.1", 0), Handler)
    server.log = args.log
    server.deny = set(args.deny_port)
    server.credentials = (None if args.credentials is None
                          else "Basic " + base64.b64encode(args.credentials.encode("latin-1")).decode())
    tmp = args.port_file + ".tmp"
    with open(tmp, "w") as f:
        f.write(str(server.server_address[1]))
    os.replace(tmp, args.port_file)
    server.serve_forever()


if __name__ == "__main__":
    main()
