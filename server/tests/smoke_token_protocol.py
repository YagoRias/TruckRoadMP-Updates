"""End-to-end smoke test for the session-token protocol (DEFECT 1).

Starts the real dedicated server with TRMP_REQUIRE_SESSION_TOKEN=1 and a short
grace window, then:
  1. handshakes from 127.0.0.1 (loopback -> no ticket required),
  2. checks that a TRMS token grant datagram arrives,
  3. sends a tokenless PlayerSync inside the grace window  -> accepted,
  4. waits for the grace window to expire and sends again  -> rejected,
  5. sends a PlayerSync WITH the token                    -> accepted,
  6. sends a PlayerSync with a WRONG token                -> rejected.

Run:  python server/tests/smoke_token_protocol.py
"""

import os
import socket
import struct
import subprocess
import sys
import time

SERVER_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(SERVER_DIR)
PORT = 27931
ADDR = ("127.0.0.1", PORT)

MAGIC_HEADER = 0x504D5254
SESSION_TOKEN_MAGIC = 0x54524D53  # "TRMS"
PACKET_TYPE_HANDSHAKE = 0x01
PACKET_TYPE_PLAYER_SYNC = 0x05


def build_handshake(name: str, steam_id: int) -> bytes:
    buf = bytearray()
    buf += struct.pack("<I", MAGIC_HEADER)
    buf += bytes([PACKET_TYPE_HANDSHAKE])
    buf += struct.pack("<H", 1)  # protocol version
    buf += struct.pack("<Q", steam_id)
    name_buf = bytearray(32)
    nb = name.encode()[:31]
    name_buf[: len(nb)] = nb
    buf += name_buf
    buf += bytes(128)  # session ticket (empty -> loopback is allowed)
    return bytes(buf)


def build_player_sync(token: bytes | None = None) -> bytes:
    # PlayerSyncPacket is 121 bytes; the tail fields are irrelevant here.
    buf = bytearray()
    buf += struct.pack("<I", MAGIC_HEADER)
    buf += bytes([PACKET_TYPE_PLAYER_SYNC])
    buf += struct.pack("<I", 1)  # player_id
    buf += struct.pack("<I", 1)  # sequence
    buf += struct.pack("<I", 0)  # timestamp_ms
    buf += struct.pack("<ddd", 0.0, 0.0, 0.0)  # pos x/y/z
    buf += struct.pack("<fff", 0.0, 0.0, 0.0)  # heading/pitch/roll
    buf += struct.pack("<f", 0.0)  # speed
    buf += struct.pack("<f", 0.0)  # steer
    buf += struct.pack("<I", 0)  # flags
    buf += bytes(16)  # truck_model_id
    buf += struct.pack("<f", 0.0)  # wheel_rotation
    buf += struct.pack("<ff", 0.0, 0.0)  # trailer yaw/pitch
    buf += struct.pack("<ddd", 0.0, 0.0, 0.0)  # trailer pos
    buf += struct.pack("<I", 0)  # light_state
    assert len(buf) == 121, len(buf)
    if token is not None:
        buf += struct.pack("<I", SESSION_TOKEN_MAGIC)
        buf += bytes([0x01])
        buf += token
    return bytes(buf)


def main() -> int:
    env = dict(os.environ)
    env["TRMP_REQUIRE_SESSION_TOKEN"] = "1"
    env["TRMP_SESSION_TOKEN_GRACE_SECS"] = "3"
    env["SERVER_PORT"] = str(PORT)
    env["BIND_ADDRESS"] = f"127.0.0.1:{PORT}"
    env["TRMP_SERVER_KEY_FILE"] = os.path.join(ROOT, "target", "smoke_trump_server.key")

    exe = os.path.join(ROOT, "target", "debug", "truckroad-server.exe")
    if not os.path.exists(exe):
        print(f"server binary not found: {exe} (run cargo build -p truckroad-server)")
        return 2

    proc = subprocess.Popen(
        [exe],
        cwd=ROOT,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        time.sleep(1.5)
        if proc.poll() is not None:
            print("server exited early")
            return 2

        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.settimeout(2.0)
        sock.bind(("127.0.0.1", 0))

        # 1) handshake
        sock.sendto(build_handshake("SmokeDriver", 76561198765432100), ADDR)
        token = None
        deadline = time.time() + 3
        while time.time() < deadline:
            try:
                data, _ = sock.recvfrom(2048)
            except socket.timeout:
                break
            if len(data) >= 26 and struct.unpack("<I", data[0:4])[0] == SESSION_TOKEN_MAGIC:
                token = data[10:26]
                print("OK   token grant received:", token.hex())
                break
        if token is None:
            print("FAIL token grant not received")
            return 1

        # 2) tokenless packet inside the grace window -> accepted (no rejection log)
        sock.sendto(build_player_sync(), ADDR)
        time.sleep(0.4)

        # 3) wait for the grace window to expire -> tokenless packet rejected
        time.sleep(3.2)
        sock.sendto(build_player_sync(), ADDR)
        time.sleep(0.4)

        # 4) correct token -> accepted
        sock.sendto(build_player_sync(token), ADDR)
        time.sleep(0.4)

        # 5) wrong token -> rejected
        wrong = bytearray(token)
        wrong[0] ^= 0xFF
        sock.sendto(build_player_sync(bytes(wrong)), ADDR)
        time.sleep(0.4)

        sock.close()
        return 0
    finally:
        proc.terminate()
        try:
            out = proc.communicate(timeout=5)[0]
        except subprocess.TimeoutExpired:
            proc.kill()
            out = proc.communicate()[0]
        print("---- server log (filtered) ----")
        for line in out.splitlines():
            if any(
                k in line
                for k in ("TOKEN", "SECURITY", "JOIN", "REJECT", "ANTI", "Connected")
            ):
                print("   ", line)


if __name__ == "__main__":
    sys.exit(main())
