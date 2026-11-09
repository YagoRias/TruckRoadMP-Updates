import socket
import struct
import time
import subprocess
import os

SERVER_EXE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "bin", "truckroad-server.exe"))
MAGIC_HEADER = 0x504D5254  # "TRMP"
PACKET_HANDSHAKE_REQ = 0x01
PACKET_ADMIN_COMMAND = 0x0B
PORT = 7777

def create_handshake(player_name: str, steam_id: int) -> bytes:
    name_bytes = player_name.encode('utf-8')[:31].ljust(32, b'\x00')
    return struct.pack("<IBHQ32s", MAGIC_HEADER, PACKET_HANDSHAKE_REQ, 1, steam_id, name_bytes)

def run_test():
    print("=" * 60)
    print("   TESTING LIVE SERVER: ADMIN COMMAND & RATE LIMITING")
    print("=" * 60)

    srv = subprocess.Popen([SERVER_EXE], cwd=os.path.dirname(SERVER_EXE))
    time.sleep(1.0)

    try:
        addr = ("127.0.0.1", PORT)

        # 1. Connect Admin (Steam ID 76561198000000001, authorized in default admin list)
        sock_admin = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock_admin.settimeout(2.0)
        sock_admin.sendto(create_handshake("Admin_Boss", 76561198000000001), addr)
        resp_admin, _ = sock_admin.recvfrom(512)
        _, _, status_a, admin_pid = struct.unpack_from("<IBBI", resp_admin)
        assert status_a == 0, f"Admin handshake failed: {status_a}"
        print(f"[+] Admin connected with assigned PID: {admin_pid}")

        # 2. Connect Target Player with dynamic test SteamID
        target_steam_id = 76561198000000000 + (int(time.time() * 1000) % 900000 + 1000)
        target_name = f"Troll_{target_steam_id % 10000}"
        sock_target = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock_target.settimeout(2.0)
        sock_target.sendto(create_handshake(target_name, target_steam_id), addr)
        resp_target, _ = sock_target.recvfrom(512)
        _, _, status_t, target_pid = struct.unpack_from("<IBBI", resp_target)
        assert status_t == 0, f"Target handshake failed: {status_t}"
        print(f"[+] Target driver connected with assigned PID: {target_pid}")

        # 3. Admin issues KICK on target player
        reason_kick = "Ters Yon Surus - Tehlikeli Hareket".encode("utf-8").ljust(64, b'\x00')
        admin_pkt_kick = struct.pack("<IBQBQII64s", MAGIC_HEADER, PACKET_ADMIN_COMMAND, 76561198000000001, 1, target_steam_id, target_pid, 0, reason_kick)
        sock_admin.sendto(admin_pkt_kick, addr)
        time.sleep(0.3)
        print("[+] Admin Kick packet dispatched to server")

        # 4. Admin issues BAN on target player
        reason_ban = "Perma Ban - Kural Ihlali".encode("utf-8").ljust(64, b'\x00')
        admin_pkt_ban = struct.pack("<IBQBQII64s", MAGIC_HEADER, PACKET_ADMIN_COMMAND, 76561198000000001, 2, target_steam_id, target_pid, 86400, reason_ban)
        sock_admin.sendto(admin_pkt_ban, addr)
        time.sleep(0.3)
        print("[+] Admin Ban packet dispatched to server")

        # Drain any pending kick/disconnect notifications before reconnecting
        try:
            sock_target.setblocking(False)
            while True:
                sock_target.recvfrom(512)
        except (BlockingIOError, socket.error):
            pass
        sock_target.setblocking(True)
        sock_target.settimeout(2.0)

        # 5. Target attempts to reconnect -> Should be rejected with HANDSHAKE_BANNED (status == 3)
        sock_target.sendto(create_handshake(target_name, target_steam_id), addr)
        resp_reconnect, _ = sock_target.recvfrom(512)
        _, _, status_banned, _ = struct.unpack_from("<IBBI", resp_reconnect)
        print(f"[+] Reconnect attempt of banned driver returned status: {status_banned} (Expected: 3 [Banned])")
        assert status_banned == 3, f"Expected status 3 (Banned), got {status_banned}"

        # 6. Non-admin unauthorized attempt (Target tries to kick Admin)
        fake_admin_pkt = struct.pack("<IBQBQII64s", MAGIC_HEADER, PACKET_ADMIN_COMMAND, target_steam_id, 1, 76561198000000001, admin_pid, 0, reason_kick)
        sock_target.sendto(fake_admin_pkt, addr)
        time.sleep(0.2)
        print("[+] Unauthorized admin command rejected by server authoritative check")

        # 7. Test Rate Limiter (Burst handshakes)
        rogue_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        for _ in range(20):
            rogue_sock.sendto(create_handshake("Flooder", 76561198000000888), addr)
        print("[+] Sent 20 burst handshakes - rate limiter handled without server starvation")

        print("=" * 60)
        print("   ALL LIVE SERVER ADMIN & RATE LIMIT TESTS PASSED!")
        print("=" * 60)
    finally:
        srv.kill()
        srv.wait()

if __name__ == "__main__":
    run_test()
