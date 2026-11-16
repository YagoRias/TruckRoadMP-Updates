#!/usr/bin/env python3
"""
TruckRoadMP - Standalone 2-Player Test Bot
Allows solo developers to test multiplayer features as 2 players by connecting
a realistic second network client directly to the UDP game server.

Usage:
    python tools/standalone_test_bot.py [--server 127.0.0.1] [--port 7777] [--name "TEST_ARKADAS [BOT]"]
"""

import sys
import time
import socket
import struct
import threading
import math
import argparse

MAGIC = 0x504D5254 # "TRMP"
PKT_HANDSHAKE_REQ = 0x01
PKT_HANDSHAKE_RESP = 0x02
PKT_PING = 0x03
PKT_PONG = 0x04
PKT_SYNC = 0x05
PKT_SPAWN = 0x06
PKT_DESPAWN = 0x07
PKT_CHAT = 0x08
PKT_DISCONNECT = 0x09
PKT_VOICE = 0x0A
PKT_WORLD_STATE = 0x0C
PKT_SERVER_NOTICE = 0x11

# ── Oturum tokenı (client/include/net_client.hpp) ───────────────────────────
# Sunucu 26 baytlık ayrı bir çerçeveyle token verir:
#     magic(4) | version(1) | kind(1) | player_id(4) | token(16)
# İstemci her paketin SONUNA 21 bayt yankı ekler:
#     magic(4) | version(1) | token(16)
SESSION_TOKEN_MAGIC = 0x54524D53      # "TRMS"
SESSION_TOKEN_VERSION = 0x01
SESSION_TOKEN_LEN = 16
SESSION_TOKEN_ECHO_LEN = 21
SESSION_TOKEN_GRANT_LEN = 26

# HandshakeStatus (shared/src/packet.rs)
HS_STATUS = {
    0: "OK",
    1: "VERSION_MISMATCH",
    2: "SERVER_FULL",
    3: "BANNED",
    4: "INVALID_NAME",
    5: "INVALID_TICKET",
    6: "STEAM_MISMATCH",
    7: "ACCOUNT_HIJACK_BLOCKED",
}

FLAG_LIGHTS_BEAM_LOW  = 1 << 3
FLAG_LIGHTS_BRAKE     = 1 << 6
FLAG_TRAILER_ATTACHED = 1 << 9

class TestBot:
    def __init__(self, host="127.0.0.1", port=7777, name="TEST_ARKADAS [BOT]", steam_id=76561198999999999):
        self.host = host
        self.port = port
        self.name = name
        self.steam_id = steam_id
        self.player_id = 9999
        self.seq = 1
        self.running = False
        self.sock = None
        
        # Default starting position (e.g. Duisburg area / arbitrary origin)
        self.pos_x = -15320.0
        self.pos_y = 12.5
        self.pos_z = 8450.0
        self.heading = 45.0
        self.speed_kph = 0.0
        self.flags = FLAG_LIGHTS_BEAM_LOW | FLAG_TRAILER_ATTACHED
        
        # Follow / Mirror state
        self.target_player_id = None
        self.target_pos = None
        self.target_heading = 0.0
        self.mirror_mode = False
        self.session_token = None
        self.has_session_token = False
        self.server_speed_limit = 130
        self.reported_speed = 25.0
        self.last_remote_speed = None

    def start(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(2.0)
        self.running = True
        
        print(f"[*] Connecting to TruckRoadMP server at {self.host}:{self.port} as '{self.name}'...")
        
        # ── Handshake Request (TRMP-V4) ──────────────────────────────────────
        # <I (magic), B (type=1), H (version), Q (steam_id), 32s (name),
        # 128s (session_ticket)   = 175 bayt
        #
        # V1 istemcisi 47 baytlık istek gönderiyordu; sunucu V4 bekliyor ve
        # eksik alanı NO_SESSION olarak reddediyordu.
        ticket = (getattr(self, 'ticket', '') or '').encode('utf-8')[:127]
        ticket = ticket + b'\x00' * (128 - len(ticket))
        name = self.name.encode('utf-8')[:31]
        name = name + b'\x00' * (32 - len(name))
        req = struct.pack('<IBHQ32s128s', MAGIC, PKT_HANDSHAKE_REQ, 1,
                          self.steam_id, name, ticket)
        self.sock.sendto(req, (self.host, self.port))

        # ── Handshake Response (TRMP-V4) ────────────────────────────────────
        # <I (magic), B (type=2), B (status), I (assigned_id), B (tick_rate),
        #  H (aoi_radius), 48s (server_name)   = 61 bayt
        #
        # Eski cozumleme 'H' ile tick_rate'i okuyordu (dogru olan 'B') ve
        # 59 baytlik tamponu 62 baytlik bir kaydi acmaya calisiyordu.
        try:
            data, _ = self.sock.recvfrom(2048)
            if len(data) >= 61:
                magic, ptype, status, assigned_id, tick_rate, aoi_radius, server_name = \
                    struct.unpack_from('<IBBIBH48s', data, 0)
                if magic == MAGIC and ptype == PKT_HANDSHAKE_RESP:
                    self.player_id = assigned_id
                    s_name = server_name.decode('utf-8', errors='ignore').strip('\x00')
                    if status == 0:
                        print(f"[+] Connected successfully! Server: '{s_name}', "
                              f"Assigned Player ID: #{self.player_id}, "
                              f"tick: {tick_rate} Hz, AOI: {aoi_radius} m")
                    else:
                        print(f"[!] Handshake REJECTED (status={status} - "
                              f"{HS_STATUS.get(status, 'unknown')})")
                        self.running = False
            else:
                print(f"[!] Handshake response too short ({len(data)} bytes, 61 expected)")
        except socket.timeout:
            print("[!] Server handshake timeout! (sunucu yanit vermiyor - "
                  "ticket'siz baglanti 10 sn sonra reddedilir)")
        except Exception as e:
            print(f"[!] Handshake warning: {e}")
            
        self.sock.settimeout(0.1)
        
        # Start receiver thread
        t_recv = threading.Thread(target=self._recv_loop, daemon=True)
        t_recv.start()
        
        # Start sync sender thread (30 Hz)
        t_sync = threading.Thread(target=self._sync_loop, daemon=True)
        t_sync.start()
        
        # Send initial join chat announcement
        time.sleep(0.5)
        self.send_chat(1, "Selam! Test arkadasiniz [BOT] konvoy icin sunucuya baglandi.")

    def send_raw(self, payload):
        """Paketi gonderir; oturum tokeni varsa sonuna 21 bayt yanki ekler.

        Bu yanki olmadan sunucu (TRMP_REQUIRE_SESSION_TOKEN=1) "NO_SESSION"
        diye paketleri dusurur: oturum kaynak adresine baglanir ve token
        yankisi o adresi kanitlar.
        """
        if getattr(self, 'has_session_token', False):
            frame = bytearray(payload)
            frame += struct.pack('<I', SESSION_TOKEN_MAGIC)
            frame += bytes([SESSION_TOKEN_VERSION])
            frame += self.session_token
            assert len(frame) == len(payload) + SESSION_TOKEN_ECHO_LEN
            payload = bytes(frame)
        self.sock.sendto(payload, (self.host, self.port))

    def _recv_loop(self):
        while self.running:
            try:
                data, _ = self.sock.recvfrom(2048)
                if len(data) < 5:
                    continue
                magic, ptype = struct.unpack_from('<IB', data, 0)

                # ── Oturum tokenı çerçevesi (TRMS) ──────────────────────────
                # Sunucu token'i 26 baytlık ayrı bir paketle verir; client
                # bundan sonra her paketin sonuna 21 bayt yankı ekler.
                if magic == SESSION_TOKEN_MAGIC and len(data) >= SESSION_TOKEN_GRANT_LEN:
                    if (data[4] == SESSION_TOKEN_VERSION and data[5] == 0x01):
                        granted_for = struct.unpack_from('<I', data, 6)[0]
                        if granted_for == self.player_id:
                            self.session_token = data[10:10 + SESSION_TOKEN_LEN]
                            self.has_session_token = True
                            print(f"[+] Oturum tokeni alindi ({self.session_token.hex()})")
                    continue

                if magic != MAGIC:
                    continue

                # ── ServerNotice (0x11): sunucunun hiz siniri bildirimi ──
                # Yapi: magic(4) | type(1) | notice_type(1) | reason_len(2) |
                #        duration_seconds(4) | reason[128]
                # notice_type=3 (SpeedLimit) icinde duration_seconds km/s degeridir.
                if ptype == PKT_SERVER_NOTICE and len(data) >= 138:
                    notice_type = data[5]
                    if notice_type == 3:
                        limit = struct.unpack_from('<I', data, 8)[0]
                        self.server_speed_limit = limit
                        print(f"[*] Sunucu hiz siniri: {limit} km/s")
                    continue
                
                if ptype == PKT_PING:
                    # Echo Pong: <I (magic), B (type=4), I (sequence), Q (timestamp_ms)
                    _, _, p_seq, p_time = struct.unpack_from('<IBIQ', data, 0)
                    pong = struct.pack('<IBIQ', MAGIC, PKT_PONG, p_seq, p_time)
                    self.send_raw(pong)
                    
                elif ptype == PKT_CHAT:
                    # <I (magic), B (type=8), B (channel), I (sender_id), 24s (sender_name), 128s (message)
                    if len(data) >= struct.calcsize('<IBBI24s128s'):
                        _, _, ch, s_id, s_name, msg = struct.unpack_from('<IBBI24s128s', data, 0)
                        sender = s_name.decode('utf-8', errors='ignore').strip('\x00')
                        text = msg.decode('utf-8', errors='ignore').strip('\x00')
                        ch_name = "Global" if ch == 0 else f"Kanal {ch}" if ch == 1 else "Sistem"
                        print(f"\n[{ch_name}] <{sender} #{s_id}>: {text}\nTestBot> ", end="", flush=True)
                        
                        # Auto-reply to /bot or /testbot in chat
                        if "!bot" in text.lower() or "/bot" in text.lower() or "selam" in text.lower():
                            if s_id != self.player_id:
                                time.sleep(0.8)
                                self.send_chat(ch, f"Aleykum selam @{sender}, konvoydayim! Takip mesafesindeyim.")
                                
                elif ptype == PKT_SYNC:
                    # Uzak oyuncunun senkron paketi (121 bayt, V4).
                    if len(data) >= 121:
                        (_, _, p_id, _, _, px, py, pz, hdg, _pitch, _roll, spd,
                         _steer, _flags, _model, _wheel, trl_yaw, _trl_pitch,
                         tpx, tpy, tpz, _lights) = struct.unpack_from(
                            '<IBIIIdddfffffI16sfffdddI', data, 0)
                        if p_id != self.player_id:
                            if getattr(self, 'target_player_id', None) != p_id:
                                self.target_player_id = p_id
                                print(f"[+] SENKRON: uzak oyuncu #{p_id} goruldu "
                                      f"({px:.0f}, {py:.0f}, {pz:.0f}) hdg={hdg:.1f} spd={spd:.0f}")
                                self.last_remote_speed = spd
                            self.target_pos = (px, py, pz)
                            self.target_heading = hdg
                            self.trailer_pos = (tpx, tpy, tpz)
                            self.trailer_yaw = trl_yaw
                            if self.mirror_mode:
                                # Maintain 18m forward formation in front of target
                                rad = math.radians(hdg)
                                self.pos_x = px + math.sin(rad) * 18.0
                                self.pos_y = py
                                self.pos_z = pz - math.cos(rad) * 18.0
                                self.heading = hdg
                                self.speed_kph = spd
                                
            except socket.timeout:
                continue
            except Exception:
                if not self.running:
                    break

    def _sync_loop(self):
        t0 = time.time()
        while self.running:
            try:
                # If not mirrored, execute subtle simulated autonomous cruise
                if not self.mirror_mode:
                    elapsed = time.time() - t0
                    # Orbit or advance slightly
                    orbit_rad = elapsed * 0.4
                    self.heading = (45.0 + math.degrees(orbit_rad)) % 360.0
                    self.speed_kph = 25.0
                    self.pos_x += math.sin(orbit_rad) * 0.15
                    self.pos_z -= math.cos(orbit_rad) * 0.15
                
                # PlayerSyncPacket (TRMP-V4) - TAM 121 bayt:
                # <I magic, B type, I player_id, I sequence, I timestamp_ms,
                #  d pos_x, d pos_y, d pos_z,
                #  f heading, f pitch, f roll, f speed_kph, f steer_angle,
                #  I flags, 16s truck_model_id,
                #  f wheel_rotation, f trailer_yaw, f trailer_pitch,
                #  d trailer_pos_x, d trailer_pos_y, d trailer_pos_z,
                #  I light_state>
                #
                # V1 paketi 81 baytti; sunucu genisletilmis gorsel durumu
                # (tekerlek donusu, dorse acisi, konum, isiklar) bekliyor.
                ts_ms = int(time.time() * 1000) & 0xFFFFFFFF
                model = b"scania_s\x00"
                model_pad = model + b"\x00" * (16 - len(model))

                sync_pkt = struct.pack(
                    '<IBIIIdddfffffI16sfffdddI',
                    MAGIC,
                    PKT_SYNC,
                    self.player_id,
                    self.seq,
                    ts_ms,
                    self.pos_x,
                    self.pos_y,
                    self.pos_z,
                    self.heading,
                    0.0,      # pitch
                    0.0,      # roll
                    getattr(self, "reported_speed", self.speed_kph),
                    0.0,      # steer_angle
                    self.flags,
                    model_pad,
                    0.0,      # wheel_rotation
                    0.0,      # trailer_yaw
                    0.0,      # trailer_pitch
                    self.pos_x,
                    self.pos_y,
                    self.pos_z,
                    0,        # light_state
                )
                assert len(sync_pkt) == 121, len(sync_pkt)
                self.seq += 1
                self.send_raw(sync_pkt)
            except Exception:
                pass
            time.sleep(0.033) # ~30 Hz tick rate

    def send_chat(self, channel, message):
        try:
            msg_bytes = message.encode('utf-8')[:127]
            sender_bytes = self.name.encode('utf-8')[:23]
            pkt = struct.pack(
                '<IBBI24s128s',
                MAGIC,
                PKT_CHAT,
                channel,
                self.player_id,
                sender_bytes.ljust(24, b'\x00'),
                msg_bytes.ljust(128, b'\x00')
            )
            self.send_raw(pkt)
            print(f"[Sent Chat] {message}")
        except Exception as e:
            print(f"[!] Send chat error: {e}")

    def send_voice_chirp(self, duration_sec=2.0):
        """Simulate transmitting CB radio voice audio chunk"""
        print(f"[*] Simulating CB voice transmission for {duration_sec}s...")
        t_end = time.time() + duration_sec
        chunk_samples = 480
        tone_freq = 440.0
        sample_rate = 16000
        sample_idx = 0
        v_seq = 1
        
        while time.time() < t_end and self.running:
            # Generate 480 samples of synthetic 16kHz sine wave PCM
            audio = bytearray(chunk_samples * 2)
            for s in range(chunk_samples):
                val = int(math.sin(2.0 * math.pi * tone_freq * (sample_idx / sample_rate)) * 12000.0)
                struct.pack_into('<h', audio, s * 2, val)
                sample_idx += 1
            
            # VoicePacket: <I (magic), B (type=0x0A), I (sender_id), I (sequence), H (data_len), 960s (payload)
            vpkt = struct.pack('<IBIIH960s', MAGIC, PKT_VOICE, self.player_id, v_seq, len(audio), bytes(audio))
            v_seq += 1
            self.send_raw(vpkt)
            time.sleep(0.030) # 30ms frames
        print("[+] Voice transmission simulation finished (Roger Beep should fire).")

    def stop(self):
        self.running = False
        try:
            dis = struct.pack('<IBI', MAGIC, PKT_DISCONNECT, self.player_id)
            self.send_raw(dis)
            self.sock.close()
        except Exception:
            pass
        print("[*] Test Bot disconnected.")

def main():
    parser = argparse.ArgumentParser(description="TruckRoadMP Standalone 2-Player Test Bot")
    parser.add_argument("--server", default="127.0.0.1", help="Game server host (default: 127.0.0.1 or olivia.hidencloud.com)")
    parser.add_argument("--port", type=int, default=7777, help="Server port (default: 7777 or 24699)")
    parser.add_argument("--name", default="TEST_ARKADAS [BOT]", help="Bot display name")
    parser.add_argument("--mirror", action="store_true", help="Mirror nearest live player in convoy formation")
    parser.add_argument("--ticket", default="", help="TRMP-V4 session ticket (launcher'dan alinir). "
                                                  "Loopback olmadan uzaktan baglanmak icin zorunlu.")
    parser.add_argument("--steam-id", type=int, default=76561198999999999,
                        help="SteamID64 (iki bot testi icin farkli verin)")
    parser.add_argument("--speed", type=float, default=25.0,
                        help="Bildirilecek hiz (km/s) - sunucu limiti kirpmasin diye test edilir)")
    args = parser.parse_args()

    bot = TestBot(host=args.server, port=args.port, name=args.name, steam_id=args.steam_id)
    bot.ticket = args.ticket
    bot.reported_speed = args.speed
    if args.mirror:
        bot.mirror_mode = True
    bot.start()

    print("\n" + "="*60)
    print("   TruckRoadMP Standalone 2-Player Test Bot Console")
    print("="*60)
    print("Commands:")
    print("  chat <msg>   : Send chat message (Kanal 19 / Local)")
    print("  gchat <msg>  : Send chat message (Global)")
    print("  voice        : Simulate 2.5s CB radio transmission")
    print("  mirror       : Toggle auto-following / mirroring player")
    print("  pos <x> <y> <z> : Set bot coordinates")
    print("  quit         : Exit bot")
    print("="*60 + "\n")

    try:
        while bot.running:
            try:
                line = input("TestBot> ").strip()
            except (EOFError, KeyboardInterrupt):
                break
            if not line:
                continue
            parts = line.split(" ", 1)
            cmd = parts[0].lower()
            arg = parts[1] if len(parts) > 1 else ""

            if cmd == "quit" or cmd == "exit":
                break
            elif cmd == "chat":
                bot.send_chat(1, arg if arg else "Selam reis, telsiz dinlemedeyim.")
            elif cmd == "gchat":
                bot.send_chat(0, arg if arg else "TruckRoadMP test konvoyu devam ediyor!")
            elif cmd == "voice":
                bot.send_voice_chirp(2.5)
            elif cmd == "mirror":
                bot.mirror_mode = not bot.mirror_mode
                print(f"[*] Mirror formation mode: {'ENABLED (Following player)' if bot.mirror_mode else 'DISABLED'}")
            elif cmd == "pos":
                c = arg.split()
                if len(c) == 3:
                    bot.pos_x, bot.pos_y, bot.pos_z = float(c[0]), float(c[1]), float(c[2])
                    print(f"[*] Pos updated: {bot.pos_x}, {bot.pos_y}, {bot.pos_z}")
                else:
                    print("[!] Usage: pos <x> <y> <z>")
            else:
                print(f"[!] Unknown command '{cmd}'. Try 'chat <msg>', 'voice', 'mirror', 'quit'.")
    finally:
        bot.stop()

if __name__ == "__main__":
    main()
