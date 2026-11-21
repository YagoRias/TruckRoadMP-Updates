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
import os
import re
import socket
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
