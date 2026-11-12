"""Explicit immutable model publication and authenticated TLS downloads.

No camera, reconstruction, ICP, printer control or filesystem browsing endpoints.
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import ssl
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit
import uuid

from geometry import inspect_model

MAX_FILE_BYTES = 512 * 1024 * 1024


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1024*1024), b""):
            h.update(block)
    return h.hexdigest()


def write_json(path, value):
    temporary = path.with_name(path.name + ".tmp-" + secrets.token_hex(5))
    try:
        with temporary.open("x", encoding="utf-8") as stream:
            json.dump(value, stream, ensure_ascii=False, indent=2, allow_nan=False)
        os.chmod(temporary, 0o600)
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def initialize(store, openssl="openssl"):
    store = Path(store).resolve()
    store.mkdir(parents=True, exist_ok=True)
    os.chmod(store, 0o700)
    if (store / "config.json").exists():
        raise ValueError("Store already initialized; use pairing or rotate-token")
    (store / "models").mkdir(exist_ok=True)
    # OpenSSL receives no credentials. Private material remains in the local store.
    subprocess.run([openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                    "-keyout", str(store/"key.pem"), "-out", str(store/"cert.pem"),
                    "-days", "3650", "-subj", "/CN=ScanCompanion"],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    os.chmod(store/"key.pem", 0o600)
    config = {"device_id": str(uuid.uuid4()), "name": "Jetson 扫描工作站",
              "token": secrets.token_urlsafe(32)}
    write_json(store/"config.json", config)
    return config


def pairing(store, address):
    store = Path(store)
    parsed = urlsplit(address)
    if parsed.scheme != "https" or not parsed.hostname or parsed.username or parsed.password or parsed.path not in ("", "/") or parsed.query or parsed.fragment:
        raise ValueError("Pairing address must be an HTTPS origin without credentials/path")
    config = json.loads((store/"config.json").read_text(encoding="utf-8"))
    der = ssl.PEM_cert_to_DER_cert((store/"cert.pem").read_text(encoding="ascii"))
    value = {"version": 1, "address": address.rstrip("/"), "device_id": config["device_id"],
             "name": config["name"], "fingerprint": hashlib.sha256(der).hexdigest(), "token": config["token"]}
    write_json(store/"device.scanpair", value)
    # Optional, generated entirely locally; no credentials sent to a QR website.
    try:
        import qrcode
        qrcode.make(json.dumps(value, ensure_ascii=False, separators=(",", ":"))).save(store/"pairing.png")
    except ImportError:
        pass
    return store/"device.scanpair"


def publish(store, source, name, result_type, completed=False):
    if not completed:
        raise ValueError("Publish requires explicit --completed acknowledgement")
    store, source = Path(store).resolve(), Path(source).resolve(strict=True)
    if not (store/"config.json").is_file():
        raise ValueError("Initialize the store first")
    if source.suffix.lower() not in (".ply", ".stl") or not source.is_file():
        raise ValueError("Publish supports regular PLY/STL files")
    if source.stat().st_size > MAX_FILE_BYTES:
        raise ValueError("File exceeds 512 MiB limit")
    before = source.stat()
    revision = digest(source)
    model_id = hashlib.sha256((revision+result_type).encode()).hexdigest()[:24]
    destination = store/"models"/model_id
    if destination.exists():
        return json.loads((destination/"model.json").read_text(encoding="utf-8"))
    staging = Path(tempfile.mkdtemp(prefix=".publish-", dir=store/"models"))
    try:
        filename = "original" + source.suffix.lower()
        snapshot = staging/filename
        shutil.copyfile(source, snapshot)
        after = source.stat()
        if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns) or digest(snapshot) != revision:
            raise ValueError("Source changed during publication; snapshot not published")
        geometry = inspect_model(snapshot, staging/"preview.scn")
        data = {"id": model_id, "revision": revision, "name": name or source.stem,
                "created": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                "status": "published", "result_type": result_type,
                **geometry, "files": {}}
        for role, file in (("original", snapshot), ("preview", staging/"preview.scn")):
            data["files"][role] = {"name": file.name, "size": file.stat().st_size,
                                   "sha256": digest(file), "path": f"/v1/models/{model_id}/files/{role}"}
        write_json(staging/"model.json", data)
        try:
            staging.rename(destination)
        except FileExistsError:
            return json.loads((destination/"model.json").read_text(encoding="utf-8"))
        return data
    finally:
        if staging.exists() and staging.parent.resolve() == (store/"models").resolve() and staging.name.startswith(".publish-"):
            shutil.rmtree(staging)


class ModelServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, address, store):
        self.store = Path(store).resolve()
        self.slots = threading.BoundedSemaphore(8)
        super().__init__(address, Handler)

    def config(self):
        return json.loads((self.store/"config.json").read_text(encoding="utf-8"))


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "ScanCompanion/1"

    def log_message(self, *_):
        # Never log URL/query/header content: pairing credentials must stay local.
        pass

    def setup(self):
        super().setup()
        self.connection.settimeout(20)

    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        if not self.server.slots.acquire(blocking=False):
            return self.json_response(503, {"error": "busy"})
        try:
            config = self.server.config()
            authorization = self.headers.get("Authorization", "")
            if not hmac.compare_digest(authorization.encode(), ("Bearer "+config["token"]).encode()):
                return self.json_response(401, {"error": "pairing_required"})
            path = urlsplit(self.path).path
            if path == "/v1/device":
                return self.json_response(200, {"version": 1, "device_id": config["device_id"], "name": config["name"]})
            if path == "/v1/models":
                models = [json.loads(p.read_text(encoding="utf-8")) for p in self.server.store.glob("models/[0-9a-f]*/model.json")]
                models.sort(key=lambda item: item["created"], reverse=True)
                return self.json_response(200, {"version": 1, "models": models})
            match = re.fullmatch(r"/v1/models/([a-f0-9]{24})/files/(original|preview)", path)
            if not match:
                return self.json_response(404, {"error": "not_found"})
            folder = self.server.store/"models"/match[1]
            if not (folder/"model.json").is_file():
                return self.json_response(404, {"error": "not_found"})
            metadata = json.loads((folder/"model.json").read_text(encoding="utf-8"))["files"][match[2]]
            self.send_file(folder/metadata["name"], metadata)
        except (BrokenPipeError, ConnectionResetError, TimeoutError):
            self.close_connection = True
        except (OSError, ValueError, KeyError):
            self.close_connection = True
            self.json_response(500, {"error": "store_unavailable"})
        finally:
            self.server.slots.release()

    def json_response(self, status, value):
        body = json.dumps(value, ensure_ascii=False, allow_nan=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def send_file(self, path, metadata):
        length = metadata["size"]
        etag = '"'+metadata["sha256"]+'"'
        start, end = 0, length-1
        requested = self.headers.get("Range")
        if requested and self.headers.get("If-Range", etag) == etag:
            match = re.fullmatch(r"bytes=(\d+)-(\d*)", requested)
            if not match:
                return self.range_error(length)
            start = int(match[1])
            end = min(int(match[2]) if match[2] else length-1, length-1)
            if start > end or start >= length:
                return self.range_error(length)
        else:
            requested = None
        with path.open("rb") as stream:
            if os.fstat(stream.fileno()).st_size != length:
                return self.json_response(409, {"error": "snapshot_changed"})
            self.send_response(206 if requested else 200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(end-start+1))
            self.send_header("ETag", etag)
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Cache-Control", "private, no-cache")
            if requested:
                self.send_header("Content-Range", f"bytes {start}-{end}/{length}")
            self.end_headers()
            if self.command != "HEAD":
                stream.seek(start)
                remaining = end-start+1
                while remaining:
                    block = stream.read(min(128*1024, remaining))
                    if not block:
                        break
                    self.wfile.write(block)
                    remaining -= len(block)

    def range_error(self, length):
        self.send_response(416)
        self.send_header("Content-Range", f"bytes */{length}")
        self.send_header("Content-Length", "0")
        self.end_headers()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--store", type=Path, required=True, help="Private local state directory")
    sub = parser.add_subparsers(dest="command", required=True)
    init = sub.add_parser("init")
    init.add_argument("--openssl", default="openssl")
    pair = sub.add_parser("pairing")
    pair.add_argument("--address", required=True, help="HTTPS address reachable from phone")
    pub = sub.add_parser("publish")
    pub.add_argument("source", type=Path)
    pub.add_argument("--name", default="")
    pub.add_argument("--result-type", choices=("merged", "cleaned", "supported", "mesh", "other"), default="other")
    pub.add_argument("--completed", action="store_true", help="Acknowledge source is a completed result")
    serve = sub.add_parser("serve")
    serve.add_argument("--bind", default="127.0.0.1")
    serve.add_argument("--port", type=int, default=8443)
    sub.add_parser("rotate-token")
    args = parser.parse_args()
    if args.command == "init":
        initialize(args.store, args.openssl)
        print("Initialized private model store; create a pairing file next.")
    elif args.command == "pairing":
        print("Pairing file saved locally:", pairing(args.store, args.address))
    elif args.command == "publish":
        model = publish(args.store, args.source, args.name, args.result_type, args.completed)
        print("Published:", model["id"], model["vertices"], "vertices")
    elif args.command == "rotate-token":
        config = json.loads((args.store/"config.json").read_text(encoding="utf-8"))
        config["token"] = secrets.token_urlsafe(32)
        write_json(args.store/"config.json", config)
        for name in ("device.scanpair", "pairing.png"):
            (args.store/name).unlink(missing_ok=True)
        print("Revoked all previous pairings. Generate a new pairing file.")
    else:
        server = ModelServer((args.bind, args.port), args.store)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(args.store/"cert.pem", args.store/"key.pem")
        server.socket = context.wrap_socket(server.socket, server_side=True)
        print(f"Model service listening on {args.bind}:{args.port}; authorized HTTPS only.", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            server.server_close()


if __name__ == "__main__":
    main()
