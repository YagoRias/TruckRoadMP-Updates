import socket
import struct
import time
import subprocess
import os

SERVER_EXE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "bin", "truckroad-server.exe"))
MAGIC_HEADER = 0x504D5254  # "TRMP"
PACKET_HANDSHAKE_REQ = 0x01
PACKET_PLAYER_SYNC = 0x05
PACKET_VOICE_DATA = 0x0A

SYNC_FORMAT = "<IBIIIdddfffffI16s"

def create_handshake(player_name: str, steam_id: int) -> bytes:
    name_bytes = player_name.encode('utf-8')[:31].ljust(32, b'\x00')
    return struct.pack("<IBHQ32s", MAGIC_HEADER, PACKET_HANDSHAKE_REQ, 1, steam_id, name_bytes)

def create_sync(player_id: int, seq: int, ts_ms: int, x: float, y: float, z: float, speed: float) -> bytes:
    model = b"scania_s\x00".ljust(16, b'\x00')
    return struct.pack(SYNC_FORMAT, MAGIC_HEADER, PACKET_PLAYER_SYNC, player_id, seq, ts_ms, x, y, z, 0.0, 0.0, 0.0, speed, 0.0, 0, model)

def create_voice(player_id: int, seq: int, audio_payload: bytes) -> bytes:
    data_len = len(audio_payload)
    padded = audio_payload.ljust(960, b'\x00')
    return struct.pack("<IBIIH960s", MAGIC_HEADER, PACKET_VOICE_DATA, player_id, seq, data_len, padded)

def main():
    print("=================================================================")
    print("        LIVE 500M VOICE CHAT ISOLATION & CUTOFF TESTER           ")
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

        sock1, pid1 = connect("Driver_Listener", 76561198000000011)
        sock2, pid2 = connect("Driver_Speaker", 76561198000000012)
        print(f"[+] Driver_Listener joined with ID: {pid1}")
        print(f"[+] Driver_Speaker joined with ID: {pid2}")

        ts = int(time.monotonic() * 1000)

        # 1. Listener at (0, 0, 0), Speaker at (0, 0, 480) (within 500m)
        print("\n>>> Phase 1: Speaker at 480m transmits CB Voice (inside 500m)")
        sock1.sendto(create_sync(pid1, 1, ts, 0.0, 0.0, 0.0, 0.0), ("127.0.0.1", 7777))
        sock2.sendto(create_sync(pid2, 1, ts, 0.0, 0.0, 480.0, 90.0), ("127.0.0.1", 7777))
        time.sleep(0.05)

        test_audio = b"\x12\x34" * 160  # 320 bytes PCM16 audio
        v_pkt = create_voice(pid2, 1, test_audio)
        sock2.sendto(v_pkt, ("127.0.0.1", 7777))

        sock1.settimeout(1.0)
        received_voice_in_range = False
        t_end = time.time() + 1.0
        while time.time() < t_end:
            try:
                pkt, _ = sock1.recvfrom(2048)
                if len(pkt) >= 5 and struct.unpack_from("<I", pkt)[0] == MAGIC_HEADER:
                    if pkt[4] == PACKET_VOICE_DATA:
                        received_voice_in_range = True
                        break
            except socket.timeout:
                pass

        assert received_voice_in_range, "Listener MUST receive voice from speaker within 500m!"
        print("    [OK] Listener received voice audio from Speaker at 480m!")

        # 2. Speaker moves to 520m (outside 500m)
        print("\n>>> Phase 2: Speaker at 520m transmits CB Voice (outside 500m)")
        cur_z = 480.0
        seq2 = 2
        for step in range(1, 55):
            cur_z += (90.0 / 3.6) * 0.033
            ts += 33
            sock1.sendto(create_sync(pid1, seq2, ts, 0.0, 0.0, 0.0, 0.0), ("127.0.0.1", 7777))
            sock2.sendto(create_sync(pid2, seq2, ts, 0.0, 0.0, cur_z, 90.0), ("127.0.0.1", 7777))
            seq2 += 1
            time.sleep(0.033)

        assert cur_z > 500.0, f"Speaker must be beyond 500m (was {cur_z})"
        print(f"    [+] Speaker reached Z={cur_z:.1f}m (beyond 500m)")

        # Flush any currently queued packets on sock1 non-blockingly
        sock1.setblocking(False)
        for _ in range(64):
            try:
                sock1.recvfrom(2048)
            except (BlockingIOError, socket.error):
                break
        sock1.setblocking(True)

        # Speaker transmits voice from > 500m
        v_pkt_far = create_voice(pid2, seq2 + 1, test_audio)
        sock2.sendto(v_pkt_far, ("127.0.0.1", 7777))

        received_voice_out_range = False
        t_end = time.time() + 1.0
        while time.time() < t_end:
            try:
                pkt, _ = sock1.recvfrom(2048)
                if len(pkt) >= 5 and struct.unpack_from("<I", pkt)[0] == MAGIC_HEADER:
                    if pkt[4] == PACKET_VOICE_DATA:
                        received_voice_out_range = True
                        break
            except socket.timeout:
                pass

        assert not received_voice_out_range, "Listener MUST NOT receive voice from speaker beyond 500m!"
        print("    [OK] Server strictly dropped voice audio because Speaker is at 520m (> 500m cutoff)!")

        print("\n" + "=" * 65)
        print("      ALL LIVE 500M VOICE CHAT ISOLATION TESTS PASSED!         ")
        print("=" * 65)

    finally:
        server_process.terminate()
        server_process.wait()

if __name__ == "__main__":
    main()
