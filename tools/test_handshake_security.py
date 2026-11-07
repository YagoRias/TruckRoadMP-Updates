import socket
import struct
import subprocess
import time
import json
import hmac
import hashlib

MAGIC = 0x504D5254 # "TRMP"
PKT_HANDSHAKE_REQ = 0x01
PKT_HANDSHAKE_RESP = 0x02
MASTER_SECRET = b"TRMP-V3-RUST-SECRET-KEY-2026-ETS2-ULTRA-SECURE-KEY!"

def create_ticket(steam_id, username, timestamp=None):
    now = int(time.time()) if timestamp is None else int(timestamp)
    clean_user = username.strip().lower()
    payload = f"{steam_id}:{clean_user}:{now}".encode('utf-8')
    h = hmac.new(MASTER_SECRET, payload, hashlib.sha256).hexdigest()
    sid_hex = f"{steam_id:016X}"
    ts_hex = f"{now:08X}"
    return f"TRMP-V3-RUST-{sid_hex}-{ts_hex}-{h}"

def make_handshake(steam_id, username, ticket_str=""):
    ticket_bytes = ticket_str.encode('utf-8').ljust(128, b'\x00')[:128]
    uname_bytes = username.encode('utf-8').ljust(32, b'\x00')[:32]
    return struct.pack('<IBHQ32s128s', MAGIC, PKT_HANDSHAKE_REQ, 1, steam_id, uname_bytes, ticket_bytes)

def test_handshake(steam_id, username, ticket_str=""):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(2.0)
    try:
        pkt = make_handshake(steam_id, username, ticket_str)
        sock.sendto(pkt, ("127.0.0.1", 7777))
        start_t = time.time()
        while time.time() - start_t < 2.0:
            data, _ = sock.recvfrom(2048)
            if len(data) >= 6:
                magic, ptype, status = struct.unpack('<IBB', data[:6])
                if magic == MAGIC and ptype == PKT_HANDSHAKE_RESP:
                    return status
        raise TimeoutError("Handshake response timeout")
    finally:
        sock.close()

def run_test():
    # 1. Start server in background
    srv = subprocess.Popen(["bin\\truckroad-server.exe"], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    time.sleep(1.0)
    
    try:
        # Test 1: Valid Ticket for Founder YAGOME
        t1 = create_ticket(76561198888313060, "YAGOME")
        status1 = test_handshake(76561198888313060, "YAGOME", t1)
        assert status1 == 0, f"Expected status 0 (Success), got {status1}"
        print("[PASS] Test 1: Valid Ticket Founder Handshake Accepted (Status 0)")

        # Test 2: Tampered Ticket (Corrupted HMAC signature)
        bad_ticket = t1[:-4] + "dead"
        status2 = test_handshake(76561198888313060, "YAGOME", bad_ticket)
        assert status2 == 5, f"Expected status 5 (InvalidTicket), got {status2}"
        print("[PASS] Test 2: Tampered Ticket Rejected with InvalidTicket (Status 5)")

        # Test 3: Spoofing Founder YAGOME with another SteamID
        attacker_sid = 76561198000000001
        status3 = test_handshake(attacker_sid, "YAGOME", "")
        assert status3 == 7, f"Expected status 7 (AccountHijackBlocked), got {status3}"
        print("[PASS] Test 3: Account Impersonation / Hijack of Founder YAGOME Blocked (Status 7)")

        # Test 4: Regular Driver with Valid Ticket
        driver_sid = 76561198123456789
        t4 = create_ticket(driver_sid, "KaptanDemir")
        status4 = test_handshake(driver_sid, "KaptanDemir", t4)
        assert status4 == 0, f"Expected status 0 (Success), got {status4}"
        print("[PASS] Test 4: Regular Driver with Valid Cryptographic Ticket Accepted (Status 0)")

        # Test 5: Second player attempting to hijack KaptanDemir username
        time.sleep(1.05) # Allow 5-handshakes/sec rate-limit window to refresh
        hijacker_sid = 76561198999999999
        t5 = create_ticket(hijacker_sid, "KaptanDemir")
        status5 = test_handshake(hijacker_sid, "KaptanDemir", t5)
        assert status5 == 7, f"Expected status 7 (AccountHijackBlocked), got {status5}"
        print("[PASS] Test 5: Username Hijacking of Registered Account Blocked (Status 7)")

        # Test 6: Replay attack with expired ticket (600 seconds old)
        time.sleep(1.05) # Allow rate-limit window to refresh
        expired_time = int(time.time()) - 600
        t6 = create_ticket(driver_sid, "KaptanDemir", timestamp=expired_time)
        status6 = test_handshake(driver_sid, "KaptanDemir", t6)
        assert status6 == 5, f"Expected status 5 (InvalidTicket) for expired ticket replay, got {status6}"
        print("[PASS] Test 6: Expired Ticket Replay Attack Blocked (Status 5)")

        # Test 7: Multi-account namespace squatting (driver_sid trying to register a second username)
        t7 = create_ticket(driver_sid, "DemirClone")
        status7 = test_handshake(driver_sid, "DemirClone", t7)
        assert status7 == 7, f"Expected status 7 (AccountHijackBlocked) for multi-account squatting, got {status7}"
        print("[PASS] Test 7: Multi-account Namespace Squatting by Same SteamID Blocked (Status 7)")

        print("\nALL 7 LIVE SERVER HANDSHAKE SECURITY TESTS PASSED PERFECTLY!")
    finally:
        srv.terminate()
        srv.wait()

if __name__ == "__main__":
    run_test()
