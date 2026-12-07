#!/usr/bin/env python3
"""PC client for GR2port Switch 2 Wi-Fi Debug (TCP :2828, UDP discovery :2829)."""

from __future__ import annotations

import argparse
import json
import os
import socket
import struct
import sys
import tempfile
from pathlib import Path
from typing import Optional

PNG_MAGIC = b"\x89PNG\r\n\x1a\n"


class ProtocolError(RuntimeError):
    """Raised when the Switch 2 debug protocol returns an error or invalid stream."""


class SockReader:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.buf = bytearray()

    def read_line(self, max_len: int = 16384) -> str:
        while True:
            idx = self.buf.find(b"\n")
            if idx != -1:
                raw = bytes(self.buf[: idx + 1])
                del self.buf[: idx + 1]
                return raw.decode("utf-8", errors="replace").rstrip("\r\n")
            if len(self.buf) > max_len:
                raise ProtocolError("header line exceeded maximum length")
            chunk = self.sock.recv(4096)
            if not chunk:
                if self.buf:
                    rem = bytes(self.buf).decode("utf-8", errors="replace")
                    self.buf.clear()
                    return rem
                raise ProtocolError("unexpected EOF while reading response line")
            self.buf.extend(chunk)

    def read_exact(self, n: int) -> bytes:
        out = bytearray()
        if self.buf:
            take = min(n, len(self.buf))
            out.extend(self.buf[:take])
            del self.buf[:take]
        while len(out) < n:
            chunk = self.sock.recv(min(65536, n - len(out)))
            if not chunk:
                raise ProtocolError(
                    f"truncated payload: expected {n} bytes, received {len(out)} bytes"
                )
            out.extend(chunk)
        return bytes(out)


def validate_png(data: bytes) -> None:
    if len(data) < len(PNG_MAGIC) + 12:
        raise ProtocolError(f"PNG payload too small ({len(data)} bytes)")
    if not data.startswith(PNG_MAGIC):
        raise ProtocolError("invalid PNG signature")
    pos = len(PNG_MAGIC)
    saw_ihdr = False
    saw_iend = False
    while pos < len(data):
        if pos + 8 > len(data):
            raise ProtocolError("truncated PNG chunk header")
        length, ctype = struct.unpack(">I4s", data[pos : pos + 8])
        pos += 8
        if pos + length + 4 > len(data):
            raise ProtocolError(f"truncated PNG chunk {ctype!r}")
        if ctype == b"IHDR":
            saw_ihdr = True
        pos += length + 4  # payload + CRC32
        if ctype == b"IEND":
            saw_iend = True
            break
    if not saw_ihdr or not saw_iend or pos != len(data):
        raise ProtocolError("PNG missing valid IHDR/IEND framing")


def atomic_write_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=f".{path.name}.", suffix=".tmp", dir=str(path.parent))
    tmp_path = Path(tmp_name)
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp_path, path)
    except Exception:
        try:
            tmp_path.unlink(missing_ok=True)
        except OSError:
            pass
        raise


def capture_screenshot(
    ip: str, out_path: Path, port: int = 2828, timeout: float = 15.0
) -> dict:
    with socket.create_connection((ip, port), timeout=timeout) as sock:
        sock.settimeout(timeout)
        reader = SockReader(sock)
        sock.sendall(b"screenshot\n")

        header_line: Optional[str] = None
        while True:
            line = reader.read_line()
            if line.startswith("GR2port "):
                continue
            header_line = line
            break

        if header_line.startswith("ERR "):
            raise ProtocolError(header_line)
        if not header_line.startswith("OK "):
            raise ProtocolError(f"unexpected response header: {header_line!r}")

        try:
            meta = json.loads(header_line[3:])
        except json.JSONDecodeError as exc:
            raise ProtocolError(f"invalid metadata JSON: {exc}") from exc

        expected_bytes = meta.get("bytes")
        if not isinstance(expected_bytes, int) or expected_bytes <= 0:
            raise ProtocolError(f"invalid PNG byte count in metadata: {expected_bytes!r}")

        png_data = reader.read_exact(expected_bytes)
        validate_png(png_data)

    json_path = out_path.with_suffix(".json")
    meta_bytes = (json.dumps(meta, indent=2, sort_keys=True) + "\n").encode("utf-8")
    atomic_write_bytes(out_path, png_data)
    atomic_write_bytes(json_path, meta_bytes)
    return meta


def run_cmd(ip: str, cmd_str: str, port: int = 2828, timeout: float = 5.0) -> str:
    with socket.create_connection((ip, port), timeout=timeout) as sock:
        sock.settimeout(timeout)
        sock.sendall((cmd_str.strip() + "\nquit\n").encode("utf-8"))
        chunks = []
        while True:
            try:
                data = sock.recv(4096)
            except socket.timeout:
                break
            if not data:
                break
            chunks.append(data)
    lines = b"".join(chunks).decode("utf-8", errors="replace").splitlines()
    filtered = [ln for ln in lines if not ln.startswith("GR2port ") and ln != "bye"]
    return "\n".join(filtered)


def discover(port: int = 2829, timeout: float = 2.0) -> list[str]:
    results: list[str] = []
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        sock.settimeout(timeout)
        sock.sendto(b"GR2DISCOVER\n", ("255.255.255.255", port))
        while True:
            try:
                data, addr = sock.recvfrom(512)
            except socket.timeout:
                break
            results.append(f"{addr[0]}: {data.decode('utf-8', errors='replace').strip()}")
    return results


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="GR2port Switch 2 Wi-Fi Debug client")
    sub = parser.add_subparsers(dest="subcmd", required=True)

    p_shot = sub.add_parser("screenshot", help="Capture lossless PNG frame + JSON metadata")
    p_shot.add_argument("ip", help="Switch 2 IP address")
    p_shot.add_argument("--out", required=True, type=Path, help="Output PNG path")
    p_shot.add_argument("--port", type=int, default=2828)
    p_shot.add_argument("--timeout", type=float, default=15.0)

    p_cmd = sub.add_parser("cmd", help="Send a raw debug console command")
    p_cmd.add_argument("ip", help="Switch 2 IP address")
    p_cmd.add_argument("args", nargs=argparse.REMAINDER)
    p_cmd.add_argument("--port", type=int, default=2828)
    p_cmd.add_argument("--timeout", type=float, default=5.0)

    p_up = sub.add_parser("upscaler", help="Get or set upscaler mode/quality")
    p_up.add_argument("ip", help="Switch 2 IP address")
    p_up.add_argument("mode", nargs="?")
    p_up.add_argument("quality", nargs="?")
    p_up.add_argument("--port", type=int, default=2828)
    p_up.add_argument("--timeout", type=float, default=5.0)

    p_disc = sub.add_parser("discover", help="Broadcast UDP discovery on local LAN")
    p_disc.add_argument("--port", type=int, default=2829)
    p_disc.add_argument("--timeout", type=float, default=2.0)

    ns = parser.parse_args(argv)
    try:
        if ns.subcmd == "screenshot":
            meta = capture_screenshot(ns.ip, ns.out, port=ns.port, timeout=ns.timeout)
            print(
                f"Saved {ns.out} + {ns.out.with_suffix('.json')} "
                f"({meta.get('bytes')} bytes, {meta.get('output_width')}x{meta.get('output_height')}, "
                f"upscaler={meta.get('upscaler')}, req={meta.get('requested_upscaler')})"
            )
            return 0
        if ns.subcmd == "cmd":
            if not ns.args:
                print("error: missing command text", file=sys.stderr)
                return 2
            print(run_cmd(ns.ip, " ".join(ns.args), port=ns.port, timeout=ns.timeout))
            return 0
        if ns.subcmd == "upscaler":
            parts = ["upscaler"]
            if ns.mode:
                parts.append(ns.mode)
            if ns.quality:
                parts.append(ns.quality)
            print(run_cmd(ns.ip, " ".join(parts), port=ns.port, timeout=ns.timeout))
            return 0
        if ns.subcmd == "discover":
            hits = discover(port=ns.port, timeout=ns.timeout)
            for h in hits:
                print(h)
            return 0 if hits else 1
    except (ProtocolError, OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
