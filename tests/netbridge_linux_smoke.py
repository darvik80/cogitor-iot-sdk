#!/usr/bin/env python3
"""Rootless netbridge TAP smoke test for the Linux HAL port.

Builds a fake bridge over a PTY, runs netbridge-linkd on the other end, brings
the TAP up through an EVT_UP report, verifies an ARP exchange through the link
and runs cogitor_tests_linux inside the isolated network namespace with
COGITOR_TEST_NETBRIDGE_IP set. The test re-execs itself under `unshare -Urn`.
"""
import argparse
import os
import pty
import select
import shutil
import socket
import struct
import subprocess
import sys
import time

NS_ENV = "COGITOR_NETBRIDGE_IN_NS"


def crc32c(data):
    crc = 0xFFFFFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0x82F63B78 & -(crc & 1))
    return crc ^ 0xFFFFFFFF


def cobs_encode(data):
    out = bytearray([0])
    code_idx = 0
    for byte in data:
        if byte == 0:
            out[code_idx] = len(out) - code_idx
            code_idx = len(out)
            out.append(0)
        else:
            out.append(byte)
        if len(out) - code_idx == 255:
            out[code_idx] = 255
            code_idx = len(out)
            out.append(0)
    out[code_idx] = len(out) - code_idx
    return bytes(out)


def cobs_decode(data):
    out = bytearray()
    i = 0
    while i < len(data):
        code = data[i]
        i += 1
        if code == 0:
            raise ValueError("zero COBS code")
        for _ in range(code - 1):
            if i >= len(data):
                raise ValueError("truncated COBS frame")
            out.append(data[i])
            i += 1
        if code != 255 and i < len(data):
            out.append(0)
    return bytes(out)


def encode_frame(ftype, chan, flags, req_id, payload):
    header = bytes([(1 << 6) | (ftype & 0x3F), chan, flags]) + struct.pack(
        "<HH", req_id, len(payload)
    )
    body = header + payload
    return cobs_encode(body + struct.pack("<I", crc32c(body))) + b"\x00"


class Link:
    def __init__(self, fd):
        self.fd = fd
        self.rx = b""

    def send(self, ftype, chan, payload, req_id=0, flags=0):
        os.write(self.fd, encode_frame(ftype, chan, flags, req_id, payload))

    def pump(self, timeout):
        ready, _, _ = select.select([self.fd], [], [], timeout)
        if not ready:
            return []
        try:
            data = os.read(self.fd, 4096)
        except OSError:
            return []
        if not data:
            return []
        self.rx += data
        frames = []
        while b"\x00" in self.rx:
            raw, _, self.rx = self.rx.partition(b"\x00")
            if not raw:
                continue
            try:
                decoded = cobs_decode(raw)
            except ValueError:
                continue
            if len(decoded) < 11 or (decoded[0] >> 6) != 1:
                continue
            ftype, chan, flags = decoded[0] & 0x3F, decoded[1], decoded[2]
            req_id, length = struct.unpack_from("<HH", decoded, 3)
            if len(decoded) != 7 + length + 4:
                continue
            body = decoded[: 7 + length]
            crc = struct.unpack_from("<I", decoded, 7 + length)[0]
            if crc32c(body) != crc:
                continue
            frames.append((ftype, chan, flags, req_id, decoded[7 : 7 + length]))
        return frames


def ensure_namespace():
    if os.environ.get(NS_ENV) == "1":
        return
    if shutil.which("unshare") is None:
        raise SystemExit("unshare not found; run as root or install util-linux")
    env = dict(os.environ)
    env[NS_ENV] = "1"
    os.execvpe(
        "unshare",
        ["unshare", "-Urn", sys.executable, os.path.abspath(__file__), *sys.argv[1:]],
        env,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--linkd", required=True, help="path to netbridge-linkd")
    parser.add_argument("--tests", required=True, help="path to cogitor_tests_linux")
    parser.add_argument("--tap", default="nb0")
    parser.add_argument("--ip", default="10.99.0.2")
    parser.add_argument("--peer-ip", default="10.99.0.3")
    args = parser.parse_args()

    ensure_namespace()

    master, slave = pty.openpty()
    os.set_blocking(master, False)
    proc = subprocess.Popen(
        [args.linkd, "--uart", os.ttyname(slave), "--tap", args.tap, "--no-upgrade", "-v"],
        stdout=sys.stderr,
        stderr=sys.stderr,
    )
    link = Link(master)
    try:
        deadline = time.monotonic() + 8
        ready = False
        while time.monotonic() < deadline and proc.poll() is None:
            for ftype, chan, flags, req_id, payload in link.pump(0.1):
                if ftype == 1 and len(payload) >= 5:
                    ack = struct.pack("<BHHBBBBB", 1, 1520, 0x06, 1, 2, 3, 0, 0)
                    link.send(2, 0, ack)
                elif ftype == 6:
                    ready = True
                elif ftype == 8:
                    link.send(9, 0, payload, req_id=req_id)
            if ready:
                break
        if not ready:
            raise RuntimeError("netbridge handshake did not complete")

        evt_up = struct.pack(
            "<bB6sB32s6s",
            -40,
            6,
            b"\x00" * 6,
            4,
            b"Test" + b"\x00" * 28,
            bytes.fromhex("020000000001"),
        )
        link.send(7, 0, b"\x01" + evt_up)

        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            show = subprocess.run(
                ["ip", "link", "show", "dev", args.tap],
                capture_output=True,
                text=True,
            )
            if show.returncode == 0 and ("LOWER_UP" in show.stdout or ",UP" in show.stdout):
                break
            time.sleep(0.05)
        else:
            raise RuntimeError(f"TAP {args.tap} did not come up")
        subprocess.run(
            ["ip", "addr", "add", f"{args.ip}/24", "dev", args.tap], check=True
        )

        fake_mac = bytes.fromhex("020000000099")
        tap_mac = bytes.fromhex("020000000001")
        arp = struct.pack(
            "!HHBBH6s4s6s4s",
            1,
            0x0800,
            6,
            4,
            1,
            fake_mac,
            socket.inet_aton(args.peer_ip),
            b"\x00" * 6,
            socket.inet_aton(args.ip),
        )
        frame = b"\xff" * 6 + fake_mac + struct.pack("!H", 0x0806) + arp
        frame += b"\x00" * (60 - len(frame))
        link.send(5, 1, frame)

        got_reply = False
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            for ftype, chan, flags, req_id, payload in link.pump(0.1):
                if ftype == 8:
                    link.send(9, 0, payload, req_id=req_id)
                elif ftype == 5 and chan == 1 and len(payload) >= 42:
                    if struct.unpack_from("!H", payload, 12)[0] != 0x0806:
                        continue
                    op = struct.unpack_from("!H", payload, 20)[0]
                    sender_mac = payload[22:28]
                    sender_ip = socket.inet_ntoa(payload[28:32])
                    if op == 2 and sender_mac == tap_mac and sender_ip == args.ip:
                        got_reply = True
            if got_reply:
                break
        if not got_reply:
            raise RuntimeError("no ARP reply through netbridge")

        subprocess.run(["ip", "link", "set", "lo", "up"], check=True)
        env = dict(os.environ)
        env["COGITOR_TEST_NETBRIDGE_IP"] = args.ip
        result = subprocess.run([args.tests], env=env)
        if result.returncode != 0:
            raise RuntimeError(f"cogitor_tests_linux failed: {result.returncode}")
        print("PASS")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
        os.close(master)
        os.close(slave)


if __name__ == "__main__":
    main()
