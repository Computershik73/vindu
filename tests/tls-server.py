#!/usr/bin/env python3
"""A server at https://localhost:8443/ with a certificate of its own making, that nobody is to trust: for tests/win/http.cpp (http9.exe)."""
import http.server, os, ssl, subprocess, tempfile
with tempfile.TemporaryDirectory() as d:
    key, cert = os.path.join(d, "k"), os.path.join(d, "c")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", key, "-out", cert, "-days", "30", "-subj", "/CN=localhost",
                    "-addext", "subjectAltName=DNS:localhost"], check=True, capture_output=True)
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.load_cert_chain(cert, key)


class Server(http.server.ThreadingHTTPServer):
    def finish_request(self, request, address):  # (the handshake on the caller's thread)
        super().finish_request(c.wrap_socket(request, server_side=True), address)


s = Server(("127.0.0.1", 8443), http.server.SimpleHTTPRequestHandler)
print("listening", flush=True)
s.serve_forever()
