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
    print("      LIVE 3D ELEVATION (DY) 500M ISOLATION TESTER       ")
    print("=================================================================")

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

        sock1, pid1 = connect("Driver_Valley", 76561198000000091)
        sock2, pid2 = connect("Driver_Mountain", 76561198000000092)
        print(f"[+] Driver_Valley joined with ID: {pid1}")
        print(f"[+] Driver_Mountain joined with ID: {pid2}")

        ts = int(time.monotonic() * 1000)

        # Driver 1 is in valley at Y=0, Z=0.
        # Driver 2 is on mountain pass at Y=200m, Z=470m.
        # Horizontal dist = 470m (< 500m).
        # 3D Euclidean dist = sqrt(200^2 + 470^2) = 510.7m (> 500m).
        print("\n>>> Phase 1: Driver_Mountain is at Y=200m, Z=470m (horiz=470m < 500m, but 3D=510.7m > 500m)")
        sock1.sendto(create_sync(pid1, 1, ts, 0.0, 0.0, 0.0, 0.0), ("127.0.0.1", 7777))
        sock2.sendto(create_sync(pid2, 1, ts, 0.0, 200.0, 470.0, 90.0), ("127.0.0.1", 7777))

        sock1.settimeout(0.5)
        received_driver2 = False
        t_end = time.time() + 0.6
        while time.time() < t_end:
            try:
                pkt, _ = sock1.recvfrom(1024)
                if len(pkt) >= 5 and struct.unpack_from("<I", pkt)[0] == MAGIC_HEADER:
                    ptype = pkt[4]
                    if ptype in (PACKET_PLAYER_SPAWN, PACKET_PLAYER_SYNC):
                        other_pid = struct.unpack_from("<I", pkt, 5)[0]
                        if other_pid == pid2:
                            received_driver2 = True
            except socket.timeout:
                pass

        assert not received_driver2, "FAIL: Driver 1 received Driver 2 who is 510.7m away in 3D Euclidean space!"
        print("    [OK] Server strictly isolated Driver 2 at 3D dist = 510.7m (> 500m cutoff) despite horiz=470m!")

        # Phase 2: Driver 2 drives smoothly along mountain road towards Z=430m at 90 km/h (25 m/s)
        # 3D distance reaches sqrt(200^2 + 430^2) = 474.2m (inside 500m 3D AOI)
        print("\n>>> Phase 2: Driver_Mountain drives smoothly along mountain road to Z=430m (3D dist = 474m <= 500m)")
        current_z = 470.0
        seq = 2
        received_spawn = False
        received_sync = False
        ts = int(time.monotonic() * 1000)

        for _ in range(60):
            current_z -= (90.0 / 3.6) * 0.033
            ts += 33
            sock1.sendto(create_sync(pid1, seq, ts, 0.0, 0.0, 0.0, 0.0), ("127.0.0.1", 7777))
            sock2.sendto(create_sync(pid2, seq, ts, 0.0, 200.0, current_z, 90.0), ("127.0.0.1", 7777))
            seq += 1
            time.sleep(0.033)

            sock1.settimeout(0.01)
            try:
                while True:
                    pkt, _ = sock1.recvfrom(1024)
                    if len(pkt) >= 5 and struct.unpack_from("<I", pkt)[0] == MAGIC_HEADER:
                        if pkt[4] == PACKET_PLAYER_SPAWN:
                            if struct.unpack_from("<I", pkt, 5)[0] == pid2:
                                received_spawn = True
                        elif pkt[4] == PACKET_PLAYER_SYNC:
                            if struct.unpack_from("<I", pkt, 5)[0] == pid2:
                                received_sync = True
            except (socket.timeout, BlockingIOError):
                pass

            if received_spawn or received_sync:
                break

        assert received_spawn or received_sync, "FAIL: Driver 1 did not receive spawn/sync when Driver 2 entered 500m 3D radius!"
        print(f"    [OK] Driver 1 received Driver 2 at Z={current_z:.1f}m (3D dist <= 500m, Spawn={received_spawn}, Sync={received_sync})!")

        # Phase 3: Driver 2 turns around and drives back past 500m (Z > 458.2m -> 3D > 500m)
        print("\n>>> Phase 3: Driver_Mountain turns around and drives past 500m 3D boundary (Z > 459m)")
        received_despawn = False

        for _ in range(60):
            current_z += (90.0 / 3.6) * 0.033
            ts += 33
            sock1.sendto(create_sync(pid1, seq, ts, 0.0, 0.0, 0.0, 0.0), ("127.0.0.1", 7777))
            sock2.sendto(create_sync(pid2, seq, ts, 0.0, 200.0, current_z, 90.0), ("127.0.0.1", 7777))
            seq += 1
            time.sleep(0.033)

            sock1.settimeout(0.01)
            try:
                while True:
                    pkt, _ = sock1.recvfrom(1024)
                    if len(pkt) >= 5 and struct.unpack_from("<I", pkt)[0] == MAGIC_HEADER:
                        if pkt[4] == PACKET_PLAYER_DESPAWN:
                            if struct.unpack_from("<I", pkt, 5)[0] == pid2:
                                received_despawn = True
            except (socket.timeout, BlockingIOError):
                pass

            if received_despawn:
                break

        assert received_despawn, "FAIL: Driver 1 did not receive PlayerDespawnPacket when Driver 2 crossed 500m 3D boundary!"
        print(f"    [OK] Driver 1 received PlayerDespawnPacket for Driver 2 at Z={current_z:.1f}m (3D dist > 500m)!")

        print("\n=================================================================")
        print("   ALL 3D ELEVATION (DY) 500M ISOLATION TESTS PASSED!   ")
        print("=================================================================")

    finally:
        server_process.terminate()
        server_process.wait()

if __name__ == "__main__":
    main()
