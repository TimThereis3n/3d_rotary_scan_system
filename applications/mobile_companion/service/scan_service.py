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
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit
import uuid

from ai_assistant import AiAssistant, AiError
from geometry import inspect_model, model_parameters

# The desktop bundle ships pure-Python QR/PNG modules beside this service, so
# pairing does not depend on optional packages in the selected interpreter.
_qr_vendor = Path(__file__).resolve().parent / "qr_vendor"
if _qr_vendor.is_dir():
    sys.path.insert(0, str(_qr_vendor))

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


def initialize(store, openssl="openssl", name="Jetson 扫描工作站"):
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
    config = {"device_id": str(uuid.uuid4()), "name": name,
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
        from qrcode.image.pure import PyPNGImage
        image = qrcode.make(json.dumps(value, ensure_ascii=False, separators=(",", ":")), image_factory=PyPNGImage)
        # PyPNGImage.save accepts a writable stream or str, not pathlib.Path.
        # Owning the stream here also guarantees it is closed before Qt loads it.
        with (store/"pairing.png").open("wb") as output:
            image.save(output)
    except ImportError:
        (store/"pairing.png").unlink(missing_ok=True)
    return store/"device.scanpair"


def publish(store, source, name, result_type, completed=False, expected_kind=None):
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
        existing = json.loads((destination/"model.json").read_text(encoding="utf-8"))
        if expected_kind and existing["kind"] != expected_kind:
            raise ValueError("Selected file does not match the chosen point cloud/mesh category")
        return existing
    staging = Path(tempfile.mkdtemp(prefix=".publish-", dir=store/"models"))
    try:
        filename = "original" + source.suffix.lower()
        snapshot = staging/filename
        shutil.copyfile(source, snapshot)
        after = source.stat()
        if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns) or digest(snapshot) != revision:
            raise ValueError("Source changed during publication; snapshot not published")
        geometry = inspect_model(snapshot, staging/"preview.scn")
        if expected_kind and geometry["kind"] != expected_kind:
            raise ValueError("Selected file does not match the chosen point cloud/mesh category")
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


def host_status(store, now_ms=None):
    """Only a bounded, fresh GUI summary; no arbitrary logs or filesystem paths."""
    unavailable = {"version": 1, "available": False, "state": "unavailable"}
    path = Path(store)/"host_status.json"
    try:
        with path.open("rb") as stream:
            raw = stream.read(8193)
        if len(raw) > 8192:
            return {**unavailable, "reason": "invalid"}
        value = json.loads(raw)
        if not isinstance(value, dict):
            raise ValueError("status object")
        now = int(time.time()*1000) if now_ms is None else now_ms
        updated = value["updated_at_ms"]
        states = {"idle", "running", "stopping", "completed", "stopped", "failed"}
        stages = {"idle", "capturing", "reconstructing", "registering", "fusing", "cleaning"}
        if value.get("version") != 1 or value["state"] not in states or value["stage"] not in stages:
            raise ValueError("status schema")
        for key, limit in (("task_id", 64), ("task_name", 96), ("detail", 240)):
            if not isinstance(value[key], str) or len(value[key]) > limit:
                raise ValueError("status text")
        counts = [value[key] for key in ("completed_groups", "total_groups", "current_group")]
        if any(type(n) is not int or not 0 <= n <= 1_000_000 for n in counts) or counts[0] > counts[1] or counts[2] > counts[1]:
            raise ValueError("status counts")
        elapsed = value["elapsed_seconds"]
        percent = value["progress_percent"]
        if type(elapsed) is not int or not 0 <= elapsed <= 31_536_000 or (percent is not None and (type(percent) is not int or not 0 <= percent <= 100)):
            raise ValueError("status progress")
        if type(updated) is not int or not 0 <= updated <= 10**15 or type(value.get("warning")) is not bool:
            raise ValueError("status clock")
        age = now-updated
        if age < -5000 or age > 10000:
            return {**unavailable, "reason": "stale"}
        extra = {}
        if "stages" in value:
            raw_stages = value["stages"]
            stage_names = ("capturing", "reconstructing", "registering")
            stage_statuses = {"idle", "waiting", "running", "completed", "stopped", "failed", "not_applicable"}
            if not isinstance(raw_stages, dict) or set(raw_stages.keys()) != set(stage_names):
                raise ValueError("status stages")
            cleaned_stages = {}
            for stage_name in stage_names:
                item = raw_stages[stage_name]
                if not isinstance(item, dict) or item["status"] not in stage_statuses:
                    raise ValueError("status stage")
                s_counts = [item[key] for key in ("completed", "total", "current")]
                if any(type(n) is not int or not 0 <= n <= 1_000_000 for n in s_counts) or s_counts[0] > s_counts[1] or s_counts[2] > s_counts[1]:
                    raise ValueError("status stage counts")
                s_percent = item["percent"]
                if s_percent is not None and (type(s_percent) is not int or not 0 <= s_percent <= 100):
                    raise ValueError("status stage percent")
                cleaned_stages[stage_name] = {
                    "status": item["status"],
                    "completed": s_counts[0],
                    "total": s_counts[1],
                    "current": s_counts[2],
                    "percent": s_percent,
                }
            extra["stages"] = cleaned_stages
        keys = ("task_id", "task_name", "state", "stage", "completed_groups", "total_groups", "current_group", "progress_percent", "elapsed_seconds", "detail", "warning")
        return {"version": 1, "available": True, "age_ms": max(0, age), **{key: value[key] for key in keys}, **extra}
    except FileNotFoundError:
        return {**unavailable, "reason": "not_ready"}
    except (OSError, ValueError, KeyError, TypeError):
        return {**unavailable, "reason": "invalid"}


class ModelServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, address, store, ai=None):
        self.store = Path(store).resolve()
        self.slots = threading.BoundedSemaphore(8)
        self.topology_cache = {}
        self.ai = ai if ai is not None else AiAssistant(self.store, host_status, self.topology_cache)
        super().__init__(address, Handler)

    def config(self):
        return json.loads((self.store/"config.json").read_text(encoding="utf-8"))

    def server_close(self):
        if hasattr(self, "ai") and self.ai is not None:
            self.ai.shutdown()
        super().server_close()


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
                capabilities = ["host_progress", "host_progress_stages", "model_parameters"]
                if self.server.ai.is_configured():
                    capabilities.append("ai_assistant")
                return self.json_response(200, {"version": 1, "device_id": config["device_id"], "name": config["name"], "capabilities": capabilities})
            if path == "/v1/host-status":
                return self.json_response(200, {**host_status(self.server.store), "device_id": config["device_id"]})
            if path == "/v1/ai/status":
                return self.json_response(200, {**self.server.ai.status(), "device_id": config["device_id"]})
            job_match = re.fullmatch(r"/v1/ai/jobs/([a-f0-9]{24})", path)
            if job_match:
                job = self.server.ai.get_job(job_match[1])
                if job is None:
                    return self.json_response(404, {"error": "not_found"})
                return self.json_response(200, {**job, "device_id": config["device_id"]})
            if path == "/v1/models":
                models = [json.loads(p.read_text(encoding="utf-8")) for p in self.server.store.glob("models/[0-9a-f]*/model.json")]
                models.sort(key=lambda item: item["created"], reverse=True)
                return self.json_response(200, {"version": 1, "models": models})
            param_match = re.fullmatch(r"/v1/models/([a-f0-9]{24})/parameters", path)
            if param_match:
                try:
                    params = model_parameters(
                        self.server.store,
                        param_match[1],
                        include_topology=True,
                        topology_cache=self.server.topology_cache,
                    )
                    return self.json_response(200, params)
                except FileNotFoundError:
                    return self.json_response(404, {"error": "not_found"})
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

    def do_POST(self):
        path = urlsplit(self.path).path
        if path not in ("/v1/ai/jobs", "/v1/ai/unload"):
            self.close_connection = True
            self.send_error(501, "Unsupported method ('POST')")
            return
        if not self.server.slots.acquire(blocking=False):
            self.close_connection = True
            return self.json_response(503, {"error": "busy"})
        try:
            config = self.server.config()
            authorization = self.headers.get("Authorization", "")
            if not hmac.compare_digest(authorization.encode(), ("Bearer "+config["token"]).encode()):
                self.close_connection = True
                return self.json_response(401, {"error": "pairing_required"})
            raw_len = self.headers.get("Content-Length")
            if raw_len is None or raw_len == "":
                if path == "/v1/ai/unload":
                    body = {}
                else:
                    self.close_connection = True
                    return self.json_response(400, {"error": "invalid_request", "message": "缺少请求内容长度"})
            else:
                if not raw_len.isdigit():
                    self.close_connection = True
                    return self.json_response(400, {"error": "invalid_request", "message": "无效的请求长度"})
                length = int(raw_len)
                if length > 16384:
                    self.close_connection = True
                    return self.json_response(400, {"error": "invalid_request", "message": "请求体超过 16 KiB 限制"})
                if length == 0 and path == "/v1/ai/unload":
                    body = {}
                else:
                    chunks = []
                    remaining = length
                    while remaining > 0:
                        chunk = self.rfile.read(remaining)
                        if not chunk:
                            break
                        chunks.append(chunk)
                        remaining -= len(chunk)
                    raw_body = b"".join(chunks)
                    if len(raw_body) != length:
                        self.close_connection = True
                        return self.json_response(400, {"error": "invalid_request", "message": "请求体不完整"})
                    try:
                        body = json.loads(raw_body.decode("utf-8"))
                    except (UnicodeDecodeError, ValueError):
                        return self.json_response(400, {"error": "invalid_json", "message": "请求 JSON 格式无效"})
                    if not isinstance(body, dict):
                        return self.json_response(400, {"error": "invalid_json", "message": "请求体必须是 JSON 对象"})
            try:
                if path == "/v1/ai/jobs":
                    job = self.server.ai.submit_job(body.get("prompt"), body.get("model_id"), body.get("history"))
                    return self.json_response(202, {**job, "device_id": config["device_id"]})
                result = self.server.ai.unload()
                return self.json_response(200, {**result, "device_id": config["device_id"]})
            except AiError as exc:
                return self.json_response(exc.status, {"error": exc.code, "message": exc.message})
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
        if self.close_connection:
            self.send_header("Connection", "close")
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
    init.add_argument("--name", default="Jetson 扫描工作站")
    pair = sub.add_parser("pairing")
    pair.add_argument("--address", required=True, help="HTTPS address reachable from phone")
    pub = sub.add_parser("publish")
    pub.add_argument("source", type=Path)
    pub.add_argument("--name", default="")
    pub.add_argument("--result-type", choices=("merged", "cleaned", "supported", "mesh", "other"), default="other")
    pub.add_argument("--completed", action="store_true", help="Acknowledge source is a completed result")
    pub.add_argument("--expected-kind", choices=("point_cloud", "mesh"))
    serve = sub.add_parser("serve")
    serve.add_argument("--bind", default="127.0.0.1")
    serve.add_argument("--port", type=int, default=8443)
    sub.add_parser("rotate-token")
    args = parser.parse_args()
    if args.command == "init":
        initialize(args.store, args.openssl, args.name)
        print("Initialized private model store; create a pairing file next.")
    elif args.command == "pairing":
        print("Pairing file saved locally:", pairing(args.store, args.address))
    elif args.command == "publish":
        model = publish(args.store, args.source, args.name, args.result_type, args.completed, args.expected_kind)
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
