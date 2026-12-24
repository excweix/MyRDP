"""Exercise the actual native adapter with a loopback-only TCP peer."""
import socket
import os
from pathlib import Path
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading


def check_handshake(executable, hostname, mode="transport"):
    received = []
    stop = threading.Event()
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen(4)
        listener.settimeout(0.1)
        port = listener.getsockname()[1]

        def serve():
            while not stop.is_set():
                try:
                    connection, _ = listener.accept()
                except socket.timeout:
                    continue
                with connection:
                    connection.settimeout(2)
                    try:
                        received.append(connection.recv(4096))
                    except (socket.timeout, ConnectionResetError):
                        pass

        thread = threading.Thread(target=serve)
        thread.start()
        try:
            result = subprocess.run(
                [executable, hostname, str(port), mode],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15,
            )
        finally:
            stop.set()
            thread.join(timeout=3)
    if result.returncode != 0:
        raise AssertionError(result.stdout.decode("utf-8", errors="replace"))
    if not any(packet.startswith(b"\x03\x00") for packet in received):
        raise AssertionError(
            f"{hostname}: native client sent no RDP negotiation request\n"
            + result.stdout.decode("utf-8", errors="replace")
        )
    print(f"PASS {hostname} {mode}: native RDP negotiation request received")


def check_certificate(executable, certificate, private_key, mode):
    application_data = []
    requests = []
    stop = threading.Event()
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(certificate, private_key)
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen(4)
        listener.settimeout(0.1)
        port = listener.getsockname()[1]

        def serve():
            while not stop.is_set():
                try:
                    connection, _ = listener.accept()
                except socket.timeout:
                    continue
                with connection:
                    connection.settimeout(2)
                    try:
                        # Consume one TPKT connection request, then select TLS.
                        packet = b""
                        size = 4
                        while len(packet) < size:
                            chunk = connection.recv(size - len(packet))
                            if not chunk:
                                break
                            packet += chunk
                            if len(packet) >= 4:
                                size = int.from_bytes(packet[2:4], "big")
                        if len(packet) != size or not packet.startswith(b"\x03\x00"):
                            continue
                        requests.append(int.from_bytes(packet[-4:], "little"))
                        connection.sendall(bytes.fromhex("030000130ed000001234000200080001000000"))
                        with context.wrap_socket(connection, server_side=True) as secured:
                            data = secured.recv(4096)
                            if data:
                                application_data.append(data)
                    except (OSError, ssl.SSLError):
                        pass

        thread = threading.Thread(target=serve)
        thread.start()
        try:
            result = subprocess.run(
                [executable, "127.0.0.1", str(port), mode],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15,
            )
        finally:
            stop.set()
            thread.join(timeout=3)
    if result.returncode != 0:
        raise AssertionError(f"{mode}: probe failed ({result.returncode})\n" +
                             result.stdout.decode("utf-8", errors="replace"))
    assert requests, f"{mode}: no negotiation observed"
    if mode == "ui-require-nla":
        assert all(flags & 2 for flags in requests), "NLA required on every attempt"
    elif mode.startswith("ui-certificate-"):
        assert all(flags == 1 for flags in requests), "TLS-only requested"
    if mode in ("certificate-accept", "certificate-auto", "ui-certificate-auto"):
        assert application_data, "Explicit session trust did not continue the RDP handshake"
        assert all(b"mysnap\x00\x00" not in packet for packet in application_data), "Unexpected screenshot host channel"
    else:
        assert not application_data, "RDP application data was sent without certificate approval"
    print(f"PASS {mode}: certificate decision applied")


def check_cancel(executable, multi=False):
    """A peer that accepts the socket but never answers keeps FreeRDP blocked."""
    mode = "ui-multi" if multi else "ui-cancel-connecting"
    held = []
    stop = threading.Event()
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen(4)
        listener.settimeout(0.1)
        port = listener.getsockname()[1]

        def serve():
            while not stop.is_set():
                try:
                    connection, _ = listener.accept()
                except socket.timeout:
                    continue
                held.append(connection)

        thread = threading.Thread(target=serve)
        thread.start()
        try:
            result = subprocess.run(
                [executable, "127.0.0.1", str(port), mode],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15,
            )
        finally:
            stop.set()
            thread.join(timeout=3)
            for connection in held:
                connection.close()
    if multi and result.returncode == 77:
        print("SKIP isolated desktop unavailable")
        sys.exit(77)
    if result.returncode != 0:
        raise AssertionError(f"{mode} failed ({result.returncode})\n" +
                             result.stdout.decode("utf-8", errors="replace"))
    if multi and len(held) != 2:
        raise AssertionError(f"expected two independent connections, got {len(held)}")
    print(f"PASS {mode}")


if __name__ == "__main__":
    # The embedded runtime must work even if a developer's machine has an
    # unrelated OpenSSL module directory configured.
    os.environ["OPENSSL_MODULES"] = str(Path.cwd() / "nonexistent-openssl-module-directory")
    if len(sys.argv) == 2:
        for host in ("127.0.0.1", "localhost"):
            check_handshake(sys.argv[1], host)
        check_handshake(sys.argv[1], "127.0.0.1", "ui-transport")
    elif sys.argv[2] in ("cancel", "multi"):
        check_cancel(sys.argv[1], sys.argv[2] == "multi")
    else:
        openssl = shutil.which("openssl")
        if not openssl:
            print("SKIP TLS fixture requires the OpenSSL command line tool")
            sys.exit(77)
        # Generate a disposable test certificate outside all user trust stores.
        with tempfile.TemporaryDirectory(dir=os.getcwd()) as directory:
            folder = Path(directory)
            certificate = folder / "test-certificate.pem"
            private_key = folder / "test-only-key.pem"
            config = folder / "openssl.cnf"
            config.write_text("[req]\ndistinguished_name=dn\n[dn]\n", encoding="utf-8")
            subprocess.run([
                openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-sha256",
                "-days", "2", "-subj", "/CN=localhost", "-config", str(config),
                "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
                "-keyout", str(private_key), "-out", str(certificate),
            ], check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            for decision in ("certificate-default", "certificate-reject", "certificate-accept",
                             "certificate-auto", "ui-certificate-auto", "ui-certificate-reject",
                             "ui-certificate-cancel", "ui-require-nla"):
                check_certificate(sys.argv[1], certificate, private_key, decision)
