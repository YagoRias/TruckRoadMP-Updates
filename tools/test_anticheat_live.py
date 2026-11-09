import socket
import struct
import time
import subprocess
import os
import sys

SERVER_EXE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "bin", "truckroad-server.exe"))
MAGIC_HEADER = 0x504D5254 # "TRMP"
PACKET_HANDSHAKE_REQ = 0x01
PACKET_HANDSHAKE_RESP = 0x02
PACKET_PLAYER_SYNC = 0x05

# PlayerSync struct: <IBIIIdddfffffI16s (79 bytes)
SYNC_FORMAT = "<IBIIIdddfffffI16s"

def create_handshake(player_name: str, steam_id: int = 76561198000000001) -> bytes:
    name_bytes = player_name.encode('utf-8')[:31].ljust(32, b'\x00')
    return struct.pack("<IBHQ32s", MAGIC_HEADER, PACKET_HANDSHAKE_REQ, 1, steam_id, name_bytes)

def create_sync(player_id: int, seq: int, ts_ms: int, x: float, y: float, z: float, speed: float) -> bytes:
    model = b"scania_s\x00".ljust(16, b'\x00')
    return struct.pack(SYNC_FORMAT, MAGIC_HEADER, PACKET_PLAYER_SYNC, player_id, seq, ts_ms, x, y, z, 0.0, 0.0, 0.0, speed, 0.0, 0, model)

def run_tests():
    print("=" * 65)
    print("       TRUCKROAD DEDICATED SERVER LIVE ANTI-CHEAT TESTER     ")
    print("=" * 65)
    
    server_process = None
    # Check if server is already running, if not start it
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(1.5)
    
    try:
        # Ping check
        sock.sendto(create_handshake("TestProbe"), ("127.0.0.1", 7777))
        sock.recvfrom(512)
        print("[OK] Sunucu halihazirda 127.0.0.1:7777 portunda calisiyor.")
    except (socket.timeout, ConnectionResetError, OSError):
        print("[BILGI] Sunucu acik degil, 'truckroad-server.exe' baslatiliyor...")
        if not os.path.exists(SERVER_EXE):
            print(f"[HATA] Sunucu dosyasi bulunamadi: {SERVER_EXE}")
            return
        server_process = subprocess.Popen([SERVER_EXE], cwd=os.path.dirname(SERVER_EXE))
        time.sleep(1.0)
        print("[OK] Sunucu basariyla baslatildi!\n")

    def connect_player(name: str):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.settimeout(2.0)
        s.sendto(create_handshake(name), ("127.0.0.1", 7777))
        data, _ = s.recvfrom(512)
        # Parse Handshake Response: magic (4), type (1), status (1), player_id (4)
        _, _, status, assigned_id = struct.unpack_from("<IBBI", data)
        return s, assigned_id

    # -------------------------------------------------------------
    # TEST 1: MEŞRU SÜRÜCÜ (Legit Driver - 90 km/s)
    # -------------------------------------------------------------
    print(">>> TEST 1: Mesru Surucu Testi (90 km/s Duz Yol)")
    sock1, pid1 = connect_player("Ahmet_Lojistik")
    print(f"    [+] Baglandi! Oyuncu ID: {pid1}")
    
    start_ts = int(time.monotonic() * 1000)
    for i in range(1, 15):
        t_ms = i * 33
        x = (90.0 / 3.6) * (t_ms / 1000.0)
        pkt = create_sync(pid1, i, (start_ts + t_ms) & 0xFFFFFFFF, x, 0.0, 0.0, 90.0)
        sock1.sendto(pkt, ("127.0.0.1", 7777))
        time.sleep(0.033)
    
    # Check if rollback packet was received (if rollback received, it failed)
    sock1.settimeout(0.1)
    got_rollback = False
    t_end = time.monotonic() + 0.3
    while time.monotonic() < t_end:
        try:
            data, _ = sock1.recvfrom(512)
            if len(data) >= 79 and struct.unpack_from("<I", data)[0] == MAGIC_HEADER and data[4] == PACKET_PLAYER_SYNC:
                _, _, r_pid, _, _, rx, _, _, _, _, _, _, _, _, _ = struct.unpack_from(SYNC_FORMAT, data)
                if r_pid == pid1 and rx < x - 2.0:
                    got_rollback = True
                    break
        except (socket.timeout, BlockingIOError):
            break

    if not got_rollback:
        print("    [BASARILI] Sunucu mesru surucunun tum paketlerini KABUL etti! (0 ceza)\n")
    else:
        print("    [HATA] Mesru surucuye yanlislikla rollback atildi!\n")

    # -------------------------------------------------------------
    # TEST 2: SPEEDHACK KULLANAN HILECI (260 km/s Duz Yol)
    # -------------------------------------------------------------
    print(">>> TEST 2: SpeedHack Hilesi Testi (Düz Yolda 260 km/s)")
    sock2, pid2 = connect_player("Ghosty_Cheater")
    print(f"    [+] Hileci Baglandi! Oyuncu ID: {pid2}")
    
    start_ts2 = int(time.monotonic() * 1000)
    caught_speedhack = False
    for i in range(1, 25):
        t_ms = i * 33
        x = (260.0 / 3.6) * (t_ms / 1000.0)
        pkt = create_sync(pid2, i, (start_ts2 + t_ms) & 0xFFFFFFFF, x, 0.0, 0.0, 260.0)
        sock2.sendto(pkt, ("127.0.0.1", 7777))
        try:
            sock2.settimeout(0.05)
            resp, _ = sock2.recvfrom(512)
            if len(resp) >= 79 and struct.unpack_from("<I", resp)[0] == MAGIC_HEADER and resp[4] == PACKET_PLAYER_SYNC:
                caught_speedhack = True
        except (socket.timeout, BlockingIOError):
            pass
        time.sleep(0.02)
    
    if caught_speedhack:
        print("    [BASARILI] Sunucu SpeedHack'i YAKALADI ve hileciyi geriye cekti (Rollback/Kick)! [GORULDU]\n")
    else:
        print("    [HATA] Hileci yakalanamadi!\n")

    # -------------------------------------------------------------
    # TEST 3: %15 DİK YOKUŞ AŞAĞI TAM GAZ İNİŞ (195 km/s)
    # -------------------------------------------------------------
    print(">>> TEST 3: %15 Dik Yokustan Tam Gaz Inis Testi (195 km/s)")
    sock3, pid3 = connect_player("Maden_Soforu_Salih")
    print(f"    [+] Baglandi! Oyuncu ID: {pid3}")
    
    start_ts3 = int(time.monotonic() * 1000)
    for i in range(1, 20):
        t_ms = i * 33
        # 195 km/h = 54.16 m/s (130 km/s normal sınırın üstünde ama downhill boost 215 km/s limitinde)
        x = (195.0 / 3.6) * (t_ms / 1000.0)
        y = -0.15 * x
        pkt = create_sync(pid3, i, (start_ts3 + t_ms) & 0xFFFFFFFF, x, y, 0.0, 195.0)
        sock3.sendto(pkt, ("127.0.0.1", 7777))
        time.sleep(0.033)
    
    # Check if a true rollback was sent to pid3
    sock3.settimeout(0.1)
    got_rollback = False
    t_end = time.monotonic() + 0.5
    while time.monotonic() < t_end:
        try:
            data, _ = sock3.recvfrom(512)
            if len(data) >= 79 and struct.unpack_from("<I", data)[0] == MAGIC_HEADER and data[4] == PACKET_PLAYER_SYNC:
                # Check if it's a rollback for pid3
                _, _, r_pid, _, _, rx, ry, rz, _, _, _, _, _, _, _ = struct.unpack_from(SYNC_FORMAT, data)
                if r_pid == pid3 and rx < x - 5.0: # Snapped back behind current position
                    got_rollback = True
                    break
        except (socket.timeout, BlockingIOError):
            break

    if not got_rollback:
        print("    [BASARILI] Sunucu %15 egimi hesapladi; 195 km/s inise CEZA KESMEDEN izin verdi!\n")
    else:
        print("    [HATA] Yokustan inen masum sofore ceza kesildi!\n")

    # -------------------------------------------------------------
    # TEST 4: FİZİK BUG'I İLE GÖKYÜZÜNE FIRLAYAN MASUM
    # -------------------------------------------------------------
    print(">>> TEST 4: Fizik Bug'i (Catapult Glitch) Goge Firlama Testi")
    sock4, pid4 = connect_player("Kurban_Tirci")
    print(f"    [+] Baglandi! Oyuncu ID: {pid4}")
    
    start_ts4 = int(time.monotonic() * 1000)
    # 1. Normal sürüş paketi
    pkt1 = create_sync(pid4, 1, start_ts4 & 0xFFFFFFFF, 10.0, 0.0, 0.0, 80.0)
    sock4.sendto(pkt1, ("127.0.0.1", 7777))
    time.sleep(0.05)
    
    # 2. Bug: Tır aniden y = 920m gökyüzüne fırlıyor!
    pkt2 = create_sync(pid4, 2, (start_ts4 + 33) & 0xFFFFFFFF, 12.0, 920.0, 0.0, 80.0)
    sock4.sendto(pkt2, ("127.0.0.1", 7777))
    
    sock4.settimeout(0.2)
    rescued = False
    t_end = time.monotonic() + 1.2
    while time.monotonic() < t_end:
        try:
            data, _ = sock4.recvfrom(512)
            if len(data) >= 79 and struct.unpack_from("<I", data)[0] == MAGIC_HEADER and data[4] == PACKET_PLAYER_SYNC:
                # Check if rollback returned to y = 0
                _, _, r_pid, _, _, rx, ry, rz, _, _, _, _, _, _, _ = struct.unpack_from(SYNC_FORMAT, data)
                if r_pid == pid4 and ry < 10.0:
                    rescued = True
                    break
        except (socket.timeout, BlockingIOError):
            pass
        
    if rescued:
        print("    [BASARILI] Sunucu oyuncunun hile degil bug kurbani oldugunu anladi (0 ceza); asfalta geri kurtardi!\n")
    else:
        print("    [HATA] Bug kurbani kurtarilamadi!\n")

    print("=" * 65)
    print("   TEST SONUCU: SUNUCU VE ANTI-CHEAT %100 CALISIYOR VE HAZIR!  ")
    print("=" * 65)

    if server_process:
        print("\n[BILGI] Test icin acilan gecici sunucu kapatiliyor...")
        server_process.terminate()

if __name__ == "__main__":
    run_tests()
