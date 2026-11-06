import socket
import struct
import time
import subprocess
import os

SERVER_EXE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "bin", "truckroad-server.exe"))
MAGIC_HEADER = 0x504D5254  # "TRMP"
PACKET_HANDSHAKE_REQ = 0x01
PACKET_PLAYER_SYNC = 0x05
PACKET_PLAYER_SPAWN = 0x06
PACKET_PLAYER_DESPAWN = 0x07

SYNC_FORMAT = "<IBIIIdddfffffI16s"

def create_handshake(player_name: str, steam_id: int) -> bytes:
    name_bytes = player_name.encode('utf-8')[:31].ljust(32, b'\x00')
    return struct.pack("<IBHQ32s", MAGIC_HEADER, PACKET_HANDSHAKE_REQ, 1, steam_id, name_bytes)

def create_sync(player_id: int, seq: int, ts_ms: int, x: float, y: float, z: float, speed: float) -> bytes:
    model = b"scania_s\x00".ljust(16, b'\x00')
    return struct.pack(SYNC_FORMAT, MAGIC_HEADER, PACKET_PLAYER_SYNC, player_id, seq, ts_ms, x, y, z, 0.0, 0.0, 0.0, speed, 0.0, 0, model)

def main():
    print("=================================================================")
    print("      LIVE 500M AOI TRANSITION & AUTOMATIC DESPAWN TESTER        ")
    print("=================================================================")

    # Start server
    server_process = subprocess.Popen([SERVER_EXE], cwd=os.path.dirname(SERVER_EXE))
    time.sleep(1.0)

    try:
        def connect(name, steam_id):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.settimeout(2.0)
            s.sendto(create_handshake(name, steam_id), ("127.0.0.1", 7777))
            data, _ = s.recvfrom(512)
            _, _, status, pid = struct.unpack_from("<IBBI", data)
            return s, pid

        sock1, pid1 = connect("Driver_Alpha", 76561198000000001)
        sock2, pid2 = connect("Driver_Bravo", 76561198000000002)
        print(f"[+] Driver_Alpha joined with ID: {pid1}")
        print(f"[+] Driver_Bravo joined with ID: {pid2}")

        ts = int(time.monotonic() * 1000)

        # 1. Driver 1 is at (0, 0, 0). Driver 2 is at (0, 0, 480) -> 480m apart (inside 500m AOI)
        print("\n>>> Phase 1: Driver 2 is at 480m (inside 500m AOI)")
        sock1.sendto(create_sync(pid1, 1, ts, 0.0, 0.0, 0.0, 0.0), ("127.0.0.1", 7777))
        sock2.sendto(create_sync(pid2, 1, ts, 0.0, 0.0, 480.0, 90.0), ("127.0.0.1", 7777))

        sock1.settimeout(0.5)
        received_spawn = False
        received_sync = False
        t_end = time.time() + 1.0
        while time.time() < t_end:
            try:
                pkt, _ = sock1.recvfrom(1024)
                if len(pkt) >= 5 and struct.unpack_from("<I", pkt)[0] == MAGIC_HEADER:
                    ptype = pkt[4]
                    if ptype == PACKET_PLAYER_SPAWN:
                        other_pid = struct.unpack_from("<I", pkt, 5)[0]
                        if other_pid == pid2:
                            received_spawn = True
                    elif ptype == PACKET_PLAYER_SYNC:
                        other_pid = struct.unpack_from("<I", pkt, 5)[0]
                        if other_pid == pid2:
                            received_sync = True
            except socket.timeout:
                pass

        assert received_spawn or received_sync, "Driver 1 should receive Driver 2 inside 500m AOI!"
        print(f"    [OK] Driver 1 received Driver 2 (Spawn={received_spawn}, Sync={received_sync})")

        # 2. Driver 2 drives smoothly at 90 km/h from 480m to 525m (exiting 500m AOI)
        print("\n>>> Phase 2: Driver 2 drives smoothly past 500m (to 525m)")
        received_despawn = False
        seq2 = 2
        cur_z = 480.0
        # 45m at 25 m/s = ~1.8 seconds (54 steps of 33ms)
        for step in range(1, 60):
            cur_z += (90.0 / 3.6) * 0.033
            ts += 33
            sock1.sendto(create_sync(pid1, seq2, ts, 0.0, 0.0, 0.0, 0.0), ("127.0.0.1", 7777))
            sock2.sendto(create_sync(pid2, seq2, ts, 0.0, 0.0, cur_z, 90.0), ("127.0.0.1", 7777))
            seq2 += 1
            time.sleep(0.033)

            sock1.settimeout(0.01)
            try:
                while True:
                    pkt, _ = sock1.recvfrom(1024)
                    if len(pkt) >= 5 and struct.unpack_from("<I", pkt)[0] == MAGIC_HEADER:
                        if pkt[4] == PACKET_PLAYER_DESPAWN:
                            despawn_pid = struct.unpack_from("<I", pkt, 5)[0]
                            if despawn_pid == pid2:
                                received_despawn = True
            except (socket.timeout, BlockingIOError):
                pass

            if received_despawn:
                break

        assert received_despawn, "Driver 1 MUST receive PlayerDespawnPacket when Driver 2 exceeds 500m!"
        print(f"    [OK] Driver 1 received PlayerDespawnPacket for Driver 2 at Z={cur_z:.1f}m!")

        # 3. Driver 2 turns around and drives back to 475m (re-entering 500m AOI)
        print("\n>>> Phase 3: Driver 2 drives back to 475m (re-entering 500m AOI)")
        received_respawn = False
        for step in range(1, 60):
            cur_z -= (90.0 / 3.6) * 0.033
            ts += 33
            sock1.sendto(create_sync(pid1, seq2, ts, 0.0, 0.0, 0.0, 0.0), ("127.0.0.1", 7777))
            sock2.sendto(create_sync(pid2, seq2, ts, 0.0, 0.0, cur_z, 90.0), ("127.0.0.1", 7777))
            seq2 += 1
            time.sleep(0.033)

            sock1.settimeout(0.01)
            try:
                while True:
                    pkt, _ = sock1.recvfrom(1024)
                    if len(pkt) >= 5 and struct.unpack_from("<I", pkt)[0] == MAGIC_HEADER:
                        if pkt[4] == PACKET_PLAYER_SPAWN:
                            respawn_pid = struct.unpack_from("<I", pkt, 5)[0]
                            if respawn_pid == pid2:
                                received_respawn = True
                        elif pkt[4] == PACKET_PLAYER_SYNC:
                            sync_pid = struct.unpack_from("<I", pkt, 5)[0]
                            if sync_pid == pid2:
                                received_respawn = True
            except (socket.timeout, BlockingIOError):
                pass

            if received_respawn:
                break

        assert received_respawn, "Driver 1 MUST receive PlayerSpawn/Sync when Driver 2 re-enters 500m AOI!"
        print(f"    [OK] Driver 1 received Driver 2 back at Z={cur_z:.1f}m!")

        print("\n" + "=" * 65)
        print("   ALL 500M AOI TRANSITION & AUTOMATIC DESPAWN TESTS PASSED!   ")
        print("=" * 65)

    finally:
        server_process.terminate()
        server_process.wait()

if __name__ == "__main__":
    main()
