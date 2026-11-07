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

    def start(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(2.0)
        self.running = True
        
        print(f"[*] Connecting to TruckRoadMP server at {self.host}:{self.port} as '{self.name}'...")
        
        # Send Handshake Request: <I (magic), B (type=1), H (ver=1), Q (steam_id), 32s (name)
        req = struct.pack('<IBHQ32s', MAGIC, PKT_HANDSHAKE_REQ, 1, self.steam_id, self.name.encode('utf-8'))
        self.sock.sendto(req, (self.host, self.port))
        
        # Wait for Handshake Response: <I (magic), B (type=2), B (status), I (assigned_id), B (tick_rate), H (aoi_radius), 48s (server_name)
        try:
            data, _ = self.sock.recvfrom(2048)
            if len(data) >= 13:
                magic, ptype, status, assigned_id, tick_rate, aoi_radius, server_name = struct.unpack('<IBBIH48s', data[:59])
                if magic == MAGIC and ptype == PKT_HANDSHAKE_RESP:
                    self.player_id = assigned_id
                    s_name = server_name.decode('utf-8', errors='ignore').strip('\x00')
                    print(f"[+] Connected successfully! Server: '{s_name}', Assigned Player ID: #{self.player_id}, Status: {status}")
        except socket.timeout:
            print(f"[!] Server handshake timeout! Operating in autonomous simulation mode (Player ID: #{self.player_id})")
        except Exception as e:
            print(f"[!] Handshake warning: {e}. Continuing with simulation...")
            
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

    def _recv_loop(self):
        while self.running:
            try:
                data, _ = self.sock.recvfrom(2048)
                if len(data) < 5:
                    continue
                magic, ptype = struct.unpack_from('<IB', data, 0)
                if magic != MAGIC:
                    continue
                
                if ptype == PKT_PING:
                    # Echo Pong: <I (magic), B (type=4), I (sequence), Q (timestamp_ms)
                    _, _, p_seq, p_time = struct.unpack_from('<IBIQ', data, 0)
                    pong = struct.pack('<IBIQ', MAGIC, PKT_PONG, p_seq, p_time)
                    self.sock.sendto(pong, (self.host, self.port))
                    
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
                    # Remote player sync
                    if len(data) >= struct.calcsize('<IBIIIdddfffffI16s'):
                        _, _, p_id, _, _, px, py, pz, hdg, _, _, spd, _, flg, _ = struct.unpack_from('<IBIIIdddfffffI16s', data, 0)
                        if p_id != self.player_id:
                            self.target_player_id = p_id
                            self.target_pos = (px, py, pz)
                            self.target_heading = hdg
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
                
                # PlayerSyncPacket: <I (magic), B (type=5), I (player_id), I (sequence), I (timestamp_ms),
                #                     d (pos_x), d (pos_y), d (pos_z),
                #                     f (heading), f (pitch), f (roll), f (speed_kph), f (steer_angle),
                #                     I (flags), 16s (truck_model_id)
                ts_ms = int(time.time() * 1000) & 0xFFFFFFFF
                model = b"scania_s\x00"
                model_pad = model + b"\x00" * (16 - len(model))
                
                sync_pkt = struct.pack(
                    '<IBIIIdddfffffI16s',
                    MAGIC,
                    PKT_SYNC,
                    self.player_id,
                    self.seq,
                    ts_ms,
                    self.pos_x,
                    self.pos_y,
                    self.pos_z,
                    self.heading,
                    0.0, # pitch
                    0.0, # roll
                    self.speed_kph,
                    0.0, # steer_angle
                    self.flags,
                    model_pad
                )
                self.seq += 1
                self.sock.sendto(sync_pkt, (self.host, self.port))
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
            self.sock.sendto(pkt, (self.host, self.port))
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
            self.sock.sendto(vpkt, (self.host, self.port))
            time.sleep(0.030) # 30ms frames
        print("[+] Voice transmission simulation finished (Roger Beep should fire).")

    def stop(self):
        self.running = False
        try:
            dis = struct.pack('<IBI', MAGIC, PKT_DISCONNECT, self.player_id)
            self.sock.sendto(dis, (self.host, self.port))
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
    args = parser.parse_args()

    bot = TestBot(host=args.server, port=args.port, name=args.name)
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
