#!/usr/bin/env python3
"""TruckRoadMP senkron regresyon testi (uçtan uca, iki istemci).

Neyi dogrular:
  1. Sunucu ayaga kalkiyor ve UDP portunu dinliyor.
  2. V4 el sikisma (175 bayt) kabul ediliyor -> oturum token'i veriliyor.
  3. Token yankisi (21 bayt) sonraki paketleri reddedilmeden geciriyor.
  4. IKI istemci birbirini AOI icinde GORUYOR (PlayerSync relay).

Kullanim:
    python tools/sync_test.py                 # gecici sunucu ile (varsayilan 24699)
    python tools/sync_test.py --port 7777
"""
import argparse
import os
import re
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BOT = os.path.join(HERE, "standalone_test_bot.py")
SERVER_WIN = os.path.join(ROOT, "target", "release", "truckroad-server.exe")
SERVER_DEPLOY = os.path.join(ROOT, "server-deploy-vds")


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


def run_bot(port, name, steam_id, seconds, speed=25.0):
    proc = subprocess.Popen(
        [sys.executable, BOT, "--server", "127.0.0.1", "--port", str(port),
         "--name", name, "--steam-id", str(steam_id), "--speed", str(speed)],
        stdin=subprocess.PIPE,          # bot stdin'den EOF alip erken cikip
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,   # kapanmasin
        encoding="utf-8", errors="replace",
    )
    out = []

    def reader():
        for line in proc.stdout:
            out.append(line.rstrip())
    import threading
    t = threading.Thread(target=reader, daemon=True)
    t.start()
    time.sleep(seconds)
    proc.terminate()
    try:
        proc.wait(timeout=3)
    except Exception:
        proc.kill()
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
    import tempfile
    workdir = tempfile.mkdtemp(prefix="trmp_sync_test_")

    server = None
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

        import threading
        results = {}

        def bot_a():
            # BOT A 300 km/s bildirir: sunucu limiti kirpmalidir, o yuzden
            # BOT B 130 km/s'den FAZLA gormemelidir.
            results["A"] = run_bot(args.port, "SYNC_BOT_ALFA_%d" % stamp, ids["A"], args.seconds, speed=300.0)

        def bot_b():
            results["B"] = run_bot(args.port, "SYNC_BOT_BETA_%d" % stamp, ids["B"], args.seconds)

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
            for l in lines[:8]:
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

        print("\n" + ("SENKRON TESTI BASARILI" if ok else "SENKRON TESTI BASARISIZ"))
        return 0 if ok else 1
    finally:
        if server:
            server.terminate()
            try:
                server.wait(timeout=3)
            except Exception:
                server.kill()


if __name__ == "__main__":
    sys.exit(main())
