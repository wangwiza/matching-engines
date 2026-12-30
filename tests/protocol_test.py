#!/usr/bin/env python3
"""Socket-level protocol and lifecycle tests for both engine binaries."""

from __future__ import annotations

import argparse
import os
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

REQUEST = struct.Struct("<4sBBHIIII8s")
ACK = struct.Struct("<4sBBHI")

OK = 0
CANCELLED = 1
NOT_FOUND = 2
NOT_OWNER = 3
DUPLICATE_ID = 4
INVALID = 5


def request(
    kind: str,
    seq: int,
    order_id: int = 0,
    price: int = 0,
    quantity: int = 0,
    instrument: str = "",
    *,
    magic: bytes = b"MENG",
    version: int = 1,
    reserved: int = 0,
) -> bytes:
    encoded = instrument.encode("ascii")
    if len(encoded) > 8:
        raise ValueError("instrument is too long")
    return REQUEST.pack(
        magic, version, ord(kind), reserved, seq, order_id, price, quantity,
        encoded.ljust(8, b"\0"),
    )


def recv_exact(sock: socket.socket, size: int) -> bytes:
    chunks = bytearray()
    while len(chunks) < size:
        chunk = sock.recv(size - len(chunks))
        if not chunk:
            raise EOFError(f"connection closed after {len(chunks)}/{size} bytes")
        chunks.extend(chunk)
    return bytes(chunks)


def recv_ack(sock: socket.socket) -> tuple[int, int]:
    raw = recv_exact(sock, ACK.size)
    magic, version, status, reserved, sequence = ACK.unpack(raw)
    assert magic == b"MACK", f"ACK magic {magic!r}"
    assert version == 1, f"ACK version {version}"
    assert reserved == 0, f"ACK reserved {reserved}"
    return status, sequence


def call(sock: socket.socket, payload: bytes) -> tuple[int, int]:
    sock.sendall(payload)
    return recv_ack(sock)


class EngineProcess:
    def __init__(self, executable: Path, socket_path: Path) -> None:
        self.executable = executable
        self.socket_path = socket_path
        self.process: subprocess.Popen[bytes] | None = None

    def start(self) -> None:
        if self.socket_path.exists():
            self.socket_path.unlink()
        self.process = subprocess.Popen(
            [str(self.executable), "--socket", str(self.socket_path)],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                stdout, stderr = self.process.communicate()
                raise RuntimeError(
                    f"engine exited early ({self.process.returncode})\n"
                    f"stdout={stdout!r}\nstderr={stderr!r}"
                )
            if self.socket_path.exists():
                probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                try:
                    probe.connect(str(self.socket_path))
                    probe.close()
                    return
                except OSError:
                    probe.close()
            time.sleep(0.01)
        raise RuntimeError("engine did not become ready")

    def connect(self) -> socket.socket:
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        sock.settimeout(3.0)
        sock.connect(str(self.socket_path))
        return sock

    def stop(self) -> tuple[bytes, bytes]:
        assert self.process is not None
        self.process.send_signal(signal.SIGTERM)
        try:
            stdout, stderr = self.process.communicate(timeout=5.0)
        except subprocess.TimeoutExpired:
            self.process.kill()
            stdout, stderr = self.process.communicate()
            raise AssertionError("engine did not stop on SIGTERM")
        assert self.process.returncode == 0, (
            f"exit code {self.process.returncode}, stderr={stderr!r}"
        )
        deadline = time.monotonic() + 1.0
        while self.socket_path.exists() and time.monotonic() < deadline:
            time.sleep(0.01)
        assert not self.socket_path.exists(), "socket path was not removed"
        return stdout, stderr

    def kill(self) -> None:
        if self.process is not None and self.process.poll() is None:
            self.process.kill()
            self.process.wait()


def test_basic_matching_and_ownership(engine: EngineProcess) -> None:
    first = engine.connect()
    second = engine.connect()
    try:
        assert call(first, request("B", 1, 10, 100, 5, "TEST")) == (OK, 1)
        assert call(first, request("B", 2, 10, 99, 5, "TEST")) == (DUPLICATE_ID, 2)
        assert call(second, request("C", 3, 10, instrument="TEST")) == (NOT_OWNER, 3)
        assert call(first, request("S", 4, 11, 100, 5, "TEST")) == (OK, 4)
        # The buy filled at the resting price, so it is no longer cancellable.
        assert call(first, request("C", 5, 10, instrument="TEST")) == (NOT_FOUND, 5)
        assert call(first, request("C", 6, 11, instrument="TEST")) == (NOT_FOUND, 6)

        assert call(first, request("B", 7, 20, 90, 3, "TEST")) == (OK, 7)
        assert call(second, request("C", 8, 20, instrument="TEST")) == (NOT_OWNER, 8)
        assert call(first, request("C", 9, 20, instrument="TEST")) == (CANCELLED, 9)
        assert call(first, request("C", 10, 20, instrument="TEST")) == (NOT_FOUND, 10)
        assert call(first, request("C", 11, 99, instrument="NONE")) == (NOT_FOUND, 11)
        assert call(first, request("B", 12, 1, 90, 2, "OTHER")) == (OK, 12)
        assert call(first, request("C", 13, 1, instrument="OTHER")) == (CANCELLED, 13)
    finally:
        first.close()
        second.close()


def test_partial_reads_and_pipelining(engine: EngineProcess) -> None:
    sock = engine.connect()
    try:
        first = request("B", 100, 1, 50, 10, "PIPE")
        sock.sendall(first[:9])
        time.sleep(0.02)
        sock.sendall(first[9:])
        assert recv_ack(sock) == (OK, 100)

        second = request("S", 101, 2, 50, 4, "PIPE")
        third = request("C", 102, 1, instrument="PIPE")
        sock.sendall(second + third)
        assert recv_ack(sock) == (OK, 101)
        assert recv_ack(sock) == (CANCELLED, 102)

        # A truncated frame from another client must not disturb this one.
        broken = engine.connect()
        broken.sendall(request("B", 200, 3, 10, 1, "PIPE")[:5])
        broken.close()
        assert call(sock, request("B", 103, 4, 50, 1, "PIPE")) == (OK, 103)
    finally:
        sock.close()


def test_invalid_frames(engine: EngineProcess) -> None:
    sock = engine.connect()
    try:
        invalid_frames = [
            request("X", 1, 1, 100, 1, "BAD"),
            request("B", 2, 1, 100, 0, "BAD"),
            request("C", 3, 1, 1, 0, "BAD"),
            request("C", 4, 1, 0, 1, "BAD"),
            request("B", 5, 1, 100, 1, "BAD", reserved=1),
            request("B", 6, 1, 100, 1, ""),
            request("B", 7, 1, 100, 1, "A\x01"),
            request("B", 8, 1, 100, 1, "A"),
        ]
        # Corrupt the last frame after the first NUL byte.
        last = bytearray(invalid_frames[-1])
        last[26] = ord("B")
        invalid_frames[-1] = bytes(last)
        for index, frame in enumerate(invalid_frames, start=1):
            status, sequence = call(sock, frame)
            assert status == INVALID, (index, status)
            assert sequence == index, (index, sequence)
        # The connection remains usable after field-level errors.
        assert call(sock, request("B", 99, 1, 100, 1, "GOOD")) == (OK, 99)
    finally:
        sock.close()

    for bad in (
        request("B", 1, 1, 100, 1, "BAD", magic=b"XXXX"),
        request("B", 1, 1, 100, 1, "BAD", version=2),
    ):
        sock = engine.connect()
        try:
            sock.sendall(bad)
            assert sock.recv(64) == b"", "bad header should close without an ACK"
        finally:
            sock.close()


def test_concurrent_connections(engine: EngineProcess) -> None:
    errors: list[BaseException] = []

    def worker(index: int) -> None:
        sock = engine.connect()
        try:
            order_id = index + 1
            price = 1000 + index
            assert call(sock, request("B", 1, order_id, price, 1, "CONC")) == (OK, 1)
            assert call(sock, request("C", 2, order_id, instrument="CONC")) == (
                CANCELLED,
                2,
            )
        except BaseException as error:  # noqa: BLE001 - collected for main thread
            errors.append(error)
        finally:
            sock.close()

    threads = [threading.Thread(target=worker, args=(i,)) for i in range(8)]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    if errors:
        raise errors[0]


def run_suite(executable: Path) -> None:
    with tempfile.TemporaryDirectory(prefix="matching-protocol-") as directory:
        engine = EngineProcess(executable, Path(directory) / "engine.sock")
        engine.start()
        try:
            for test in (
                test_basic_matching_and_ownership,
                test_partial_reads_and_pipelining,
                test_invalid_frames,
                test_concurrent_connections,
            ):
                test(engine)
                print(f"PASS {executable.name} {test.__name__}")
            stdout, stderr = engine.stop()
            assert stdout == b"", f"unexpected stdout: {stdout!r}"
            assert stderr == b"", f"unexpected stderr: {stderr!r}"
            print(f"PASS {executable.name} graceful_shutdown")
        except BaseException:
            engine.kill()
            raise


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("engines", nargs="+", type=Path)
    args = parser.parse_args()
    for executable in args.engines:
        if not executable.exists():
            print(f"missing engine binary: {executable}", file=sys.stderr)
            return 2
        run_suite(executable)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
