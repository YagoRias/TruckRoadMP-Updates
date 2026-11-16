"""Uzak (canli) sunucuyu bastan sona dogrular.

Yaptigi isler:
  1. Iki test hesabi icin sunucudan IMLALI session ticket ister
     (TRMP-REQ-V1 + HMAC kimlik belirteci).
  2. Iki botu uzak sunucuya baglar:
       BOT A 300 km/s bildirir  -> sunucu limiti kirpmalidir
       BOT B normal hiz bildirir -> A'yi gorunce en fazla 130 km/s gormelidir
  3. Kontroller:
       * iki bot da baglanabildi mi
       * oturum tokeni alindi mi (sik mod)
       * birbirlerini goruyorlar mi (AOI relay + konum/baslik/hiz)
       * hiz kirpmasi sunucu tarafinda mi

Kullanim:
  python tools/remote_verify.py --host olivia.hidencloud.com --port 24699
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BOT = os.path.join(ROOT, "tools", "standalone_test_bot.py")
ACCOUNTS = os.path.join(ROOT, "server-deploy-vds", "accounts.json")

sys.path.insert(0, os.path.join(ROOT, "tools"))
from request_ticket import identity_proof, create_request, request_ticket  # noqa: E402


def account(username: str):
    with open(ACCOUNTS, "r", encoding="utf-8") as handle:
        data = json.load(handle)
    wanted = username.strip().lower()
    for acc in data.get("accounts", []):
        if acc.get("username", "").strip().lower() == wanted:
            return acc
    return None


def get_ticket(host: str, port: int, username: str) -> str | None:
    acc = account(username)
    if acc is None:
        print(f"[!] Hesap yok: {username}")
        return None
    secret = bytes.fromhex(acc.get("auth_secret", ""))
    if not secret:
        print(f"[!] {username} icin auth_secret yok (ticket alinamaz)")
        return None
    nonce = os.urandom(16)
    timestamp = int(time.time())
    proof = identity_proof(secret, acc["steam_id"], acc["username"], nonce, timestamp)
    request = create_request(acc["steam_id"], acc["username"], timestamp, nonce, proof)
    try:
        answer = request_ticket(host, port, request)
    except OSError as exc:
        print(f"[!] Ticket istegi basarisiz: {exc}")
        return None
    marker = '"ticket":"'
    start = answer.find(marker)
    if start < 0:
        print(f"[!] Ticket alinamadi - sunucu cevabi: {answer.strip()[:160]}")
        return None
    start += len(marker)
    return answer[start:answer.find('"', start)]


def run_bot(host, port, name, steam_id, ticket, seconds, speed):
    proc = subprocess.Popen(
        [sys.executable, BOT, "--server", host, "--port", str(port), "--name", name,
         "--steam-id", str(steam_id), "--ticket", ticket, "--speed", str(speed)],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, encoding="utf-8", errors="replace")
    out = []

    def reader():
        for line in proc.stdout:
            out.append(line.rstrip())
    threading.Thread(target=reader, daemon=True).start()
    time.sleep(seconds)
    proc.terminate()
    try:
        proc.wait(timeout=3)
    except Exception:
        proc.kill()
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Uzak sunucu dogrulamasi")
    parser.add_argument("--host", default="olivia.hidencloud.com")
    parser.add_argument("--port", type=int, default=24699)
    parser.add_argument("--seconds", type=int, default=18)
    args = parser.parse_args()

    print(f"=== Uzak sunucu dogrulamasi: {args.host}:{args.port} ===")
    tickets = {}
    for username in ("BOT_ALFA", "BOT_BETA"):
        ticket = get_ticket(args.host, args.port, username)
        if not ticket:
            print(f"\nSONUC: BASARISIZ - {username} icin ticket alinamadi "
                  f"(sunucu ayakta mi? hesaplar guncel mi?)")
            return 2
        tickets[username] = ticket
        print(f"[ok] {username} ticket alindi ({len(ticket)} karakter)")

    results = {}

    def bot_a():
        results["A"] = run_bot(args.host, args.port, "BOT_ALFA", 76561198999999997,
                               tickets["BOT_ALFA"], args.seconds, 300.0)

    def bot_b():
        results["B"] = run_bot(args.host, args.port, "BOT_BETA", 76561198999999998,
                               tickets["BOT_BETA"], args.seconds, 25.0)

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
        print(f"\n--- BOT {key} ---")
        for line in lines[:10]:
            print("   " + line)
        connected = any("Connected successfully" in l for l in lines)
        token = any("Oturum tokeni" in l for l in lines)
        seen = [l for l in lines if "SENKRON: uzak oyuncu" in l]
        limit_line = next((l for l in lines if "Sunucu hiz siniri" in l), "")

        if not connected:
            print("   [!] BAGLANAMADI")
            ok = False
            continue
        print("   [ok] baglandi")
        if token:
            print("   [ok] oturum tokeni alindi (sik mod)")
        else:
            print("   [!] oturum tokeni gorunmedi")
            ok = False
        if not seen:
            print("   [!] uzak oyuncu GORULMEDI (AOI relay bozuk)")
            ok = False
            continue
        print("   [ok] uzak oyuncu goruldu: " + seen[0].strip())
        if limit_line:
            print("   " + limit_line.strip())
        if key == "B":
            match = re.search(r"spd=([0-9.]+)", seen[0])
            if match:
                speed = float(match.group(1))
                limit = 130.0
                lm = re.search(r"Sunucu hiz siniri: ([0-9.]+)", limit_line)
                if lm:
                    limit = float(lm.group(1))
                if speed > limit + 0.5:
                    print(f"   [!] KIRPMA YOK: uzak oyuncu {speed:.1f} km/s gordu (limit {limit:.0f})"
                          f" -> uzak sunucu ESKI build calisiyor")
                    ok = False
                else:
                    print(f"   [ok] kirpma dogrulandi: {speed:.1f} km/s <= limit {limit:.0f} km/s")

    print("\n" + ("UZAK SUNUCU DOGRULAMASI BASARILI" if ok else "UZAK SUNUCU DOGRULAMASI BASARISIZ"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
