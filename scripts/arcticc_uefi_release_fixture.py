"""Network endpoints for isolated ArcticC UEFI update tests."""

import argparse
from contextlib import contextmanager, ExitStack
from datetime import datetime, timedelta, timezone
from functools import partial
from hashlib import sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import re
import runpy
import select
import socket
import socketserver
import ssl
import threading


GITHUB = "github.com"
CDN = "release-assets.githubusercontent.com"
RELEASE = "/zannx/ArcticC-OS/releases/"
MANIFEST = RELEASE + "latest/download/ArcticC-OS.update?check="
CDN_ASSET = "/arcticc-test/ArcticC-OS.bin?fixture=update"
GUEST_IPS = ("10.0.2.100", "10.0.2.101", "10.0.2.102")
GITHUB_ROUTES = (
    ("10.0.2.100", GITHUB, "manifest-origin"),
    ("10.0.2.101", GITHUB, "binary-origin"),
    ("10.0.2.102", CDN, "manifest-asset"),
    ("10.0.2.103", CDN, "binary-asset"),
)


def prepare_tls(directory):
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import rsa
    from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

    anchor_tool = Path(__file__).resolve().parents[1] / "toolchain/ArcticC/scripts/Build-FreestandingTrustAnchors.py"
    build_header = runpy.run_path(str(anchor_tool))["build_header"]
    directory.mkdir(exist_ok=False, parents=True)
    root_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    server_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    root_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "ArcticC isolated release fixture CA")])
    server_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, GITHUB)])
    now = datetime.now(timezone.utc)

    def certificate(subject, public_key, ca):
        return (x509.CertificateBuilder().subject_name(subject).issuer_name(root_name).public_key(public_key)
                .serial_number(x509.random_serial_number()).not_valid_before(now - timedelta(days=1))
                .not_valid_after(now + timedelta(days=30))
                .add_extension(x509.BasicConstraints(ca=ca, path_length=0 if ca else None), critical=True))

    root = certificate(root_name, root_key.public_key(), True).sign(root_key, hashes.SHA256())
    server = (certificate(server_name, server_key.public_key(), False)
              .add_extension(x509.SubjectAlternativeName([x509.DNSName(GITHUB), x509.DNSName(CDN)]), critical=False)
              .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
              .sign(root_key, hashes.SHA256()))
    (directory / "trust.h").write_text(build_header([root], True), encoding="ascii", newline="\n")
    (directory / "server.pem").write_bytes(server.public_bytes(serialization.Encoding.PEM))
    (directory / "server-key.pem").write_bytes(server_key.private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))


class ReleaseHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def __init__(self, request, client_address, server, *, routes, log):
        self.routes = routes
        self.request_log = log
        super().__init__(request, client_address, server)

    def do_GET(self):
        host = self.headers.get("Host", "").removesuffix(":443")
        for expected_host, path, status, body, location in self.routes:
            if host == expected_host and re.fullmatch(path, self.path):
                break
        else:
            status, body, location = 404, b"", None
        self.request_log.append({"host": host, "target": self.path, "status": status, "bytes": len(body)})
        self.send_response(status)
        self.send_header("Connection", "close")
        self.send_header("Content-Length", str(len(body)))
        if location:
            self.send_header("Location", location)
        self.end_headers()
        if body:
            self.wfile.write(body)

    def log_message(self, format, *args):
        pass


@contextmanager
def serve_release(directory, version, candidate, log):
    digest = sha256(candidate).hexdigest()
    manifest = f"ArcticC-OS-Update-v1\nversion={version}\nsize={len(candidate)}\nsha256={digest}\n".encode("ascii")
    tag_path = RELEASE + f"download/v{version}/ArcticC-OS.bin"
    routes = (
        [(GITHUB, re.escape(MANIFEST) + "[0-9a-f]{16}", 200, manifest, None)],
        [(GITHUB, re.escape(tag_path), 302, b"", f"https://{CDN}{CDN_ASSET}")],
        [(CDN, re.escape(CDN_ASSET), 200, candidate, None)],
    )
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(directory / "server.pem", directory / "server-key.pem")
    with ExitStack() as stack:
        forwards = []
        for address, table in zip(GUEST_IPS, routes, strict=True):
            handler = partial(ReleaseHandler, routes=table, log=log)
            server = stack.enter_context(ThreadingHTTPServer(("127.0.0.1", 0), handler))
            server.socket = context.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            stack.callback(server.shutdown)
            forwards.append((address, server.server_port))
        yield forwards


def bridge_tls(client, upstream, entry, first):
    upstream.sendall(first)
    entry["bytes_to_origin"] = len(first)
    counters = {client: "bytes_to_origin", upstream: "bytes_from_origin"}
    destinations = {client: upstream, upstream: client}
    while destinations:
        readable, _, _ = select.select(list(destinations), [], [], 30)
        if not readable:
            return
        for source in readable:
            target = destinations[source]
            data = source.recv(65536)
            if not data:
                del destinations[source]
                try:
                    target.shutdown(socket.SHUT_WR)
                except OSError:
                    pass
                continue
            target.sendall(data)
            entry[counters[source]] += len(data)


class GitHubTlsRelay(socketserver.BaseRequestHandler):
    def __init__(self, request, client_address, server, *, host, channel, log):
        self.host = host
        self.channel = channel
        self.connection_log = log
        super().__init__(request, client_address, server)

    def handle(self):
        self.request.settimeout(180)
        # QEMU opens chardevs at launch. Open the public socket only after the
        # guest sends its ClientHello so the remote TLS handshake cannot go idle.
        try:
            first = self.request.recv(65536)
        except OSError:
            return
        if not first:
            return
        entry = {"channel": self.channel, "host": self.host, "port": 443,
                 "bytes_from_origin": 0, "bytes_to_origin": 0}
        self.connection_log.append(entry)
        try:
            with socket.create_connection((self.host, 443), timeout=12) as upstream:
                entry["peer"] = upstream.getpeername()[0]
                upstream.settimeout(30)
                self.request.settimeout(30)
                bridge_tls(self.request, upstream, entry, first)
        except OSError as error:
            entry["relay_error"] = str(error)


@contextmanager
def forward_github_release(log):
    """Forward encrypted bytes to fixed public hosts without changing guest TLS."""
    with ExitStack() as stack:
        forwards = []
        for address, host, channel in GITHUB_ROUTES:
            handler = partial(GitHubTlsRelay, host=host, channel=channel, log=log)
            server = stack.enter_context(socketserver.ThreadingTCPServer(("127.0.0.1", 0), handler))
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            stack.callback(server.shutdown)
            forwards.append((address, server.server_address[1]))
        yield forwards


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="write isolated test certificates and the BearSSL trust header")
    prepare_tls(parser.parse_args().output)


if __name__ == "__main__":
    main()
