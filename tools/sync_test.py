#!/usr/bin/env python3
"""TruckRoadMP senkron regresyon testi (uçtan uca, iki istemci).

Neyi dogrular:
  1. Sunucu ayaga kalkiyor ve UDP portunu dinliyor.
  2. V4 el sikisma (175 bayt) kabul ediliyor -> oturum token'i veriliyor.
  3. Token yankisi (21 bayt) sonraki paketleri reddedilmeden geciriyor.
  4. IKI istemci birbirini AOI icinde GORUYOR (PlayerSync relay) ve 130 km/s
     hiz siniri kirpmasi dogrulaniyor.
  5. 0x12 VehicleDefinition uctan uca aktarimi: Bot A (--preset krone-bdouble)
     hem tir (stream=truck) hem cok bloklu B-double dorse (stream=trailer,
     slave_trailer zinciri) gonderir; Bot B ikisini de eksiksiz birlestirir.
  6. Gorsel durum dongusu: Bot B sifir olmayan isik/silecek/direksiyon
     sinyallerini (flags + LSTATE_*) gozlemler.

Kullanim:
    python tools/sync_test.py                 # gecici sunucu ile (varsayilan 24699)
    python tools/sync_test.py --port 7777
"""
import argparse
import glob
import math
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BOT = os.path.join(HERE, "standalone_test_bot.py")
SERVER_WIN = os.path.join(ROOT, "target", "release", "truckroad-server.exe")
SERVER_DEPLOY = os.path.join(ROOT, "server-deploy-vds")

sys.path.insert(0, HERE)
import standalone_test_bot as bot_mod  # noqa: E402


def wait_for_port(port, timeout=12.0):
    """Sunucunun UDP portunu acmasini bekler (UDP 'acik mi' diye sorulamaz,
    bu yuzden gonderi-receive denemesi yapilir)."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.settimeout(0.4)
        try:
            s.sendto(b"TRMP\x13probe", ("127.0.0.1", port))
            s.recvfrom(2048)
            return True
        except Exception:
            time.sleep(0.3)
        finally:
            s.close()
    return False


def run_bot(port, name, steam_id, seconds, speed=25.0, preset=None, extra_args=None):
    cmd = [
        sys.executable, "-u", BOT,
        "--server", "127.0.0.1",
        "--port", str(port),
        "--name", name,
        "--steam-id", str(steam_id),
        "--speed", str(speed),
    ]
    if preset:
        cmd.extend(["--preset", preset])
    if extra_args:
        cmd.extend(extra_args)

    proc = subprocess.Popen(
        cmd,
        stdin=subprocess.PIPE,          # bot stdin'den EOF alip erken cikip kapanmasin
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        encoding="utf-8", errors="replace",
    )
    out = []

    def reader():
        for line in proc.stdout:
            out.append(line.rstrip())

    t = threading.Thread(target=reader, daemon=True)
    t.start()
    time.sleep(seconds)
    proc.terminate()
    try:
        proc.wait(timeout=3)
    except Exception:
        proc.kill()
    t.join(timeout=1.0)
    return out


def verify_real_road_ai_traffic(port, stamp, roads_bin_path):
    """Connects a lightweight probe client on a real ETS2 road coordinate from
    `bin/roads.bin`, sends PlayerSync, and verifies the server emits valid
    `0x0D AiTrafficSync` packets with real-road AI vehicles (`ai_id >= 950_000`)
    aligned to road segments and moving smoothly over time.
    """
    # Pick a real road anchor from roads.bin (fallback to known ETS2 segment if missing)
    anchor_x, anchor_y, anchor_z = 1998.0, 20.0, 2965.0
    local_segs = []
    if os.path.exists(roads_bin_path):
        with open(roads_bin_path, "rb") as rf:
            raw = rf.read()
        if len(raw) >= 28:
            magic, ver, count = struct.unpack_from("<III", raw, 0)
            if magic == 0x524F4144 and ver == 1 and count > 0:
                x1, z1, x2, z2 = struct.unpack_from("<ffff", raw, 12)
                anchor_x = (x1 + x2) * 0.5
                anchor_z = (z1 + z2) * 0.5
                # Collect segments within 900m of anchor for road-distance validation
                for i in range(count):
                    sx1, sz1, sx2, sz2 = struct.unpack_from("<ffff", raw, 12 + i * 16)
                    mx = (sx1 + sx2) * 0.5
                    mz = (sz1 + sz2) * 0.5
                    if (mx - anchor_x) ** 2 + (mz - anchor_z) ** 2 <= 900.0 ** 2:
                        local_segs.append((sx1, sz1, sx2, sz2))

    def dist_to_nearest_seg(px, pz):
        best = 1e9
        for sx1, sz1, sx2, sz2 in local_segs:
            dx = sx2 - sx1
            dz = sz2 - sz1
            l2 = dx * dx + dz * dz
            if l2 < 1e-6:
                continue
            t = max(0.0, min(1.0, ((px - sx1) * dx + (pz - sz1) * dz) / l2))
            qx = sx1 + dx * t
            qz = sz1 + dz * t
            d = math.hypot(px - qx, pz - qz)
            if d < best:
                best = d
        return best

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(0.25)
    addr = ("127.0.0.1", port)
    try:
        name = ("SYNC_AI_PROBE_%d" % stamp).encode("utf-8")[:31].ljust(32, b"\x00")
        steam_id = 76561199000000000 + stamp * 10 + 9
        req = struct.pack("<IBHQ32s128s", bot_mod.MAGIC, bot_mod.PKT_HANDSHAKE_REQ, 1,
                          steam_id, name, b"\x00" * 128)
        sock.sendto(req, addr)

        player_id = None
        token = None
        ai_packets = []
        positions_by_id = {}
        seq = 1
        deadline = time.time() + 4.5
        last_sync_at = 0.0

        while time.time() < deadline:
            now = time.time()
            if player_id is not None and now - last_sync_at >= 0.05:
                sync = struct.pack(
                    "<IBIIIdddfffffI16sfffdddI",
                    bot_mod.MAGIC, bot_mod.PKT_SYNC, player_id, seq, int(now * 1000) & 0xFFFFFFFF,
                    anchor_x, anchor_y, anchor_z, 0.0, 0.0, 0.0, 0.0, 0.0,
                    0, b"scania_s".ljust(16, b"\x00"), 0.0, 0.0, 0.0,
                    anchor_x, anchor_y, anchor_z, 0,
                )
                if token is not None:
                    sync += struct.pack("<IB16s", bot_mod.SESSION_TOKEN_MAGIC,
                                        bot_mod.SESSION_TOKEN_VERSION, token)
                sock.sendto(sync, addr)
                seq += 1
                last_sync_at = now

            try:
                data, _ = sock.recvfrom(4096)
            except socket.timeout:
                continue

            if len(data) == 26 and struct.unpack_from("<I", data, 0)[0] == bot_mod.SESSION_TOKEN_MAGIC:
                token = data[10:26]
                continue
            if len(data) < 5 or struct.unpack_from("<I", data, 0)[0] != bot_mod.MAGIC:
                continue
            ptype = data[4]
            if ptype == bot_mod.PKT_HANDSHAKE_RESP and len(data) >= 61:
                _, _, status, assigned_id, _, _, _ = struct.unpack_from("<IBBIBH48s", data, 0)
                if status == 0:
                    player_id = assigned_id
            elif ptype == 0x0D and len(data) >= 10:
                _, _, srv_tick, count = struct.unpack_from("<IBIB", data, 0)
                entry_size = struct.calcsize("<IBBdddff")  # 38 bytes
                entries = []
                for i in range(min(count, (len(data) - 10) // entry_size)):
                    ai_id, vtype, flags, vx, vy, vz, hdg, spd = struct.unpack_from(
                        "<IBBdddff", data, 10 + i * entry_size)
                    entries.append((ai_id, vtype, flags, vx, vy, vz, hdg, spd))
                    positions_by_id.setdefault(ai_id, []).append((vx, vy, vz, hdg, spd))
                if entries:
                    ai_packets.append((srv_tick, entries))
                    if len(ai_packets) >= 15:
                        break

        if player_id is None:
            return False, "AI probe client el sikismasi basarisiz"
        if not ai_packets:
            return False, "0x0D AiTrafficSync paketi alinamadi"

        sample_entries = ai_packets[-1][1]
        road_ids = [e[0] for e in sample_entries if e[0] >= 950_000]
        if os.path.exists(roads_bin_path) and not road_ids:
            return False, "0x0D alindi fakat real-road AI ID (>= 950000) gorulmedi: %r" % ([e[0] for e in sample_entries],)

        for ai_id, vtype, flags, vx, vy, vz, hdg, spd in sample_entries:
            if vtype not in (0, 1, 2, 3):
                return False, "Gecersiz AI vehicle_type=%d (ai_id=%d)" % (vtype, ai_id)
            if not all(math.isfinite(v) for v in (vx, vy, vz, hdg, spd)):
                return False, "AI koordinat/heading NaN/Inf (ai_id=%d)" % ai_id
            if not (0.0 <= hdg < 360.01) or spd < 0.0:
                return False, "AI heading=%.2f veya speed=%.2f gecersiz" % (hdg, spd)

        max_road_dist = 0.0
        if local_segs:
            dists = [dist_to_nearest_seg(e[3], e[5]) for e in sample_entries]
            max_road_dist = max(dists)
            if max_road_dist > 25.0:
                return False, "AI araclari yol segmentlerinden uzak (max_dist=%.2fm)" % max_road_dist

        moved = any(
            math.hypot(pts[-1][0] - pts[0][0], pts[-1][2] - pts[0][2]) > 0.5
            for pts in positions_by_id.values()
            if len(pts) >= 2
        )
        if not moved:
            return False, "AI araclari 0x0D guncellemeleri boyunca hareket etmedi"

        return True, (
            "0x0D Real-Road AI dogrulandi: %d paket, %d arac (road_ids=%d, max_road_dist=%.2fm, moving=yes)"
            % (len(ai_packets), len(sample_entries), len(road_ids), max_road_dist)
        )
    finally:
        sock.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=24699)
    ap.add_argument("--seconds", type=int, default=18)
    ap.add_argument("--external-server", action="store_true",
                    help="Dokunulmus sunucu (disarida) kullanma")
    args = ap.parse_args()

    env = dict(os.environ)
    env["SERVER_PORT"] = str(args.port)
    env["TRMP_REQUIRE_SESSION_TOKEN"] = "1"   # en sik mod
    env["TRMP_SESSION_TOKEN_GRACE_SECS"] = "10"
    roads_bin_path = os.path.join(ROOT, "bin", "roads.bin")
    if os.path.exists(roads_bin_path):
        env["TRMP_ROADS_BIN"] = roads_bin_path

    # Sunucu gecici bir klasorde calisir: accounts.json / server_status.json
    # gibi dosyalar gercek veritabanini kirletmesin.
    workdir = tempfile.mkdtemp(prefix="trmp_sync_test_")
    dump_dir = os.path.join(workdir, "received_sii")

    server = None
    log = None
    if not args.external_server:
        if not os.path.exists(SERVER_WIN):
            print("HATA: sunucu binary'si yok: %s" % SERVER_WIN)
            print("      once 'cargo build --release -p truckroad-server' calistir.")
            return 2
        # ESKI BINARY TUZAGI: 'cargo test' release binary'sini DERLEMEZ.
        # Sunucu kaynaklari binary'den yeniyse test eski kodu olcer.
        newest_src = max(os.path.getmtime(os.path.join(ROOT, "server", "src", f))
                         for f in os.listdir(os.path.join(ROOT, "server", "src")))
        if os.path.getmtime(SERVER_WIN) < newest_src:
            print("[!] Sunucu binary'si eski - once 'cargo build --release -p truckroad-server' calistir.")
            return 2
        log = open(os.path.join(workdir, "server.log"), "w",
                   encoding="utf-8", errors="replace")
        server = subprocess.Popen([SERVER_WIN], cwd=workdir, env=env,
                                  stdout=log, stderr=subprocess.STDOUT)
        print("[*] Sunucu baslatildi (PID %d, port %d, REQUIRE_SESSION_TOKEN=1)"
              % (server.pid, args.port))
        time.sleep(3)

    # Her calistirmada taze SteamID: sunucu bir SteamID'yi bir isme kalici olarak
    # bagliyor (hesap kacirma korumasi), ayni isimle yeniden denenirse
    # "ACCOUNT_HIJACK_BLOCKED" doner.
    stamp = int(time.time()) % 100000
    ids = {
        "A": 76561199000000000 + stamp * 10 + 1,
        "B": 76561199000000000 + stamp * 10 + 2,
    }

    try:
        if not args.external_server and not wait_for_port(args.port):
            print("[!] Sunucu portu acmadi.")
            return 2

        results = {}

        def bot_a():
            # BOT A 300 km/s bildirir ve krone-bdouble (truck + multi-block B-double
            # slave_trailer) 0x12 tanimlarini gonderir: sunucu hiz limitini kirpmali
            # ve 0x12 tanimlarini BOT B'ye eksiksiz iletmelidir.
            results["A"] = run_bot(
                args.port,
                "SYNC_BOT_ALFA_%d" % stamp,
                ids["A"],
                args.seconds,
                speed=300.0,
                preset="krone-bdouble",
            )

        def bot_b():
            results["B"] = run_bot(
                args.port,
                "SYNC_BOT_BETA_%d" % stamp,
                ids["B"],
                args.seconds,
                extra_args=["--dump-sii-dir", dump_dir],
            )

        ta = threading.Thread(target=bot_a)
        tb = threading.Thread(target=bot_b)
        ta.start()
        time.sleep(2)
        tb.start()
        ta.join()
        tb.join()

        ok = True
        for key in ("A", "B"):
            lines = results.get(key, [])
            joined = any("Connected successfully" in l for l in lines)
            token = any("Oturum tokeni alindi" in l for l in lines)
            seen = [l for l in lines if "SENKRON: uzak oyuncu" in l]
            print("\n--- BOT %s ---" % key)
            for l in lines[:12]:
                print("   " + l)
            if not joined:
                print("   [!] el sikisma basarisiz")
                ok = False
            if not token:
                print("   [!] oturum token'i alinmadi")
                ok = False
            limit_line = next((l for l in lines if "Sunucu hiz siniri" in l), None)
            if not limit_line:
                print("   [!] sunucu hiz siniri bildirimi alinmadi")
                ok = False
            else:
                print("   [ok] " + limit_line.strip())

            if not seen:
                print("   [!] uzak oyuncu GORULMEDI (AOI relay bozuk)")
                ok = False
            else:
                print("   [ok] uzak oyuncu goruldu: " + seen[0].strip())
                # Kirpma denetimi: sunucu limiti asan hizi YAYINLAMAMALIDIR.
                if key == "B":
                    m = re.search(r"spd=([0-9.]+)", seen[0])
                    if m:
                        spd = float(m.group(1))
                        limit = 130.0
                        lm = re.search(r"Sunucu hiz siniri: ([0-9.]+)", limit_line or "")
                        if lm:
                            limit = float(lm.group(1))
                        if spd > limit + 0.5:
                            print("   [!] KIRPMA YOK: uzak oyuncu %.1f km/s gordu (limit %.0f)" % (spd, limit))
                            ok = False
                        else:
                            print("   [ok] kirpma dogrulandi: %.1f km/s <= limit %.0f km/s" % (spd, limit))

        # ── 0x12 VehicleDefinition uctan uca aktarim denetimi (Bot A -> Bot B) ─
        print("\n--- 0x12 VEHICLE DEFINITION RELAY (Bot A krone-bdouble -> Bot B) ---")
        b_lines = results.get("B", [])
        expected = bot_mod.build_preset_definitions("krone-bdouble")

        truck_relay = next(
            (l for l in b_lines if "DEFINITION RELAY:" in l and "stream=truck" in l),
            None,
        )
        trailer_relay = next(
            (l for l in b_lines if "DEFINITION RELAY:" in l and "stream=trailer" in l),
            None,
        )

        if not truck_relay:
            print("   [!] Bot B stream=truck 0x12 tanimini ALMADI")
            ok = False
        else:
            print("   [ok] " + truck_relay.strip())
            if "SiiNunit=ok" not in truck_relay:
                print("   [!] stream=truck iceriginde SiiNunit eksik")
                ok = False

        if not trailer_relay:
            print("   [!] Bot B stream=trailer 0x12 tanimini ALMADI")
            ok = False
        else:
            print("   [ok] " + trailer_relay.strip())
            if "SiiNunit=ok" not in trailer_relay or "slave_trailer=yes" not in trailer_relay:
                print("   [!] stream=trailer SiiNunit veya slave_trailer dogrulamasi basarisiz")
                ok = False

        # Verify byte-for-byte reassembled .sii files written by Bot B
        truck_files = sorted(glob.glob(os.path.join(dump_dir, "player_*_truck.sii")))
        trailer_files = sorted(glob.glob(os.path.join(dump_dir, "player_*_trailer.sii")))
        if not truck_files:
            print("   [!] Bot B birlestirilmis truck .sii dosyasini yazmadi")
            ok = False
        else:
            with open(truck_files[0], "r", encoding="utf-8", errors="replace") as fh:
                got_truck = fh.read()
            if got_truck != expected["truck"]:
                print("   [!] stream=truck byte-for-byte eslesmiyor (%d B vs %d B)"
                      % (len(got_truck), len(expected["truck"])))
                ok = False
            else:
                print("   [ok] stream=truck byte-for-byte dogrulandi (%d B)" % len(got_truck))

        if not trailer_files:
            print("   [!] Bot B birlestirilmis trailer .sii dosyasini yazmadi")
            ok = False
        else:
            with open(trailer_files[0], "r", encoding="utf-8", errors="replace") as fh:
                got_trailer = fh.read()
            if got_trailer != expected["trailer"]:
                print("   [!] stream=trailer byte-for-byte eslesmiyor (%d B vs %d B)"
                      % (len(got_trailer), len(expected["trailer"])))
                ok = False
            elif "SiiNunit" not in got_trailer or "slave_trailer: .slave" not in got_trailer or "trailer : .slave" not in got_trailer:
                print("   [!] stream=trailer B-double slave_trailer zinciri eksik")
                ok = False
            else:
                print("   [ok] stream=trailer byte-for-byte + slave_trailer zinciri dogrulandi (%d B)"
                      % len(got_trailer))

        # ── Gorsel kontrol dongusu (isik / silecek / direksiyon) denetimi ───
        visual_line = next((l for l in b_lines if "VISUAL SYNC:" in l), None)
        if not visual_line:
            print("   [!] Bot B gorsel isik/silecek dongusunu gozlemlemedi")
            ok = False
        else:
            print("   [ok] " + visual_line.strip())

        # ── Real-Road AI Traffic (roads.bin + 0x0D AiTrafficSync) denetimi ──
        print("\n--- 0x0D REAL-ROAD AI TRAFFIC (roads.bin) ---")
        if not args.external_server and os.path.exists(roads_bin_path):
            if log:
                try:
                    log.flush()
                except Exception:
                    pass
            with open(os.path.join(workdir, "server.log"), "r", encoding="utf-8", errors="replace") as lf:
                srv_log = lf.read()
            road_log_line = next((l for l in srv_log.splitlines() if "Road network loaded:" in l), None)
            if not road_log_line:
                print("   [!] Sunucu logunda 'Road network loaded:' bulunamadi")
                ok = False
            else:
                print("   [ok] " + road_log_line.strip())

        ai_ok, ai_msg = verify_real_road_ai_traffic(args.port, stamp, roads_bin_path)
        if not ai_ok:
            print("   [!] " + ai_msg)
            ok = False
        else:
            print("   [ok] " + ai_msg)

        print("\n" + ("SENKRON TESTI BASARILI" if ok else "SENKRON TESTI BASARISIZ"))
        return 0 if ok else 1
    finally:
        if server:
            server.terminate()
            try:
                server.wait(timeout=3)
            except Exception:
                server.kill()
        if log:
            try:
                log.close()
            except Exception:
                pass


if __name__ == "__main__":
    sys.exit(main())
