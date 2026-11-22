"""Uzak VDS sunucusuna guncel build'i SFTP ile yukler ve servisi baslatir.

Sifre panel parolasidir; komut satirinda gosterilmez, ortam degiskeninden okunur:

    $env:TRMP_SFTP_PASSWORD = '...'
    python tools/deploy_remote.py

Yapilanlar:
  * sunucu binary'leri (x64 / arm64 / linux), index.js, bot.js, package.json
    ve .env dosyalari SFTP ile yuklenir,
  * binary'lere +x verilir,
  * SERVIS DIZININE (/opt/truckroad/server) de guncel binary yazilir -
    systemd birimi oradaki `truckroad-server` dosyasini calistirir; sadece
    uzak dizine yuklemek servisin ESKI build'i calistirmaya devam etmesine
    yol acar (deploy sessizce ise yaramaz),
  * servis systemd ile yeniden baslatilir (yoksa elle),
  * sonuc yerinde dogrulanir (servis + UDP port + journal).
"""
from __future__ import annotations

import argparse
import json
import os
import posixpath
import stat
import sys
import time

try:
    import paramiko
except ImportError:
    print("paramiko gerekli: python -m pip install paramiko", file=sys.stderr)
    sys.exit(2)

FILES = [
    "truckroad-server-x64",
    "truckroad-server-arm64",
    "truckroad-server-linux",
    "ncz_zones.txt",
    "roads.bin",
    "index.js",
    "bot.js",
    "package.json",
    ".env",
]

BINARIES = ("truckroad-server-x64", "truckroad-server-arm64", "truckroad-server-linux")

# The systemd unit (deploy/truckroad-server.service) runs
# /opt/truckroad/server/truckroad-server and the watchdog restarts that same
# unit - so THAT is the file that has to be up to date.
SERVICE_NAME = "truckroad-server.service"
SERVICE_BINARY = "truckroad-server"


def main() -> int:
    parser = argparse.ArgumentParser(description="TruckRoadMP VDS deploy")
    parser.add_argument("--host", default="olivia.hidencloud.com")
    parser.add_argument("--port", type=int, default=2022)
    parser.add_argument("--user", default="yagome-182981.ef54c3a8")
    parser.add_argument("--remote-dir", default="/home/yagome/server")
    parser.add_argument("--local-dir", default="server-deploy-vds")
    parser.add_argument("--upload-only", action="store_true", help="Servisi yeniden baslatma")
    parser.add_argument("--skip-env", action="store_true",
                        help=".env dosyasini yukleme (uzaktaki ayarlari oldugu gibi birak)")
    parser.add_argument("--service-dir", default="/opt/truckroad/server",
                        help="systemd biriminin calistirdigi dizin (bos birakilirsa atlanir)")
    parser.add_argument("--sync-account", action="append", default=[],
                        help="Belirtilen kullanicinin auth_secret degerini yerel accounts.json'dan "
                             "uzak VDS accounts.json dosyasina guvenle birlestirir (diger hesaplara dokunmaz). "
                             "Orn: --sync-account YAGOME")
    parser.add_argument("--reset-accounts", action="store_true",
                        help="Uzak VDS accounts.json dosyalarini yedekleyip sifirlar (tum hesaplar temizlenir; "
                             "oyuncular yeniden kayit olup ilk giriste otomatik baglanir).")
    args = parser.parse_args()

    password = os.environ.get("TRMP_SFTP_PASSWORD", "")
    if not password:
        print("TRMP_SFTP_PASSWORD ortam degiskeni bos.", file=sys.stderr)
        return 2

    client = paramiko.SSHClient()
    client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    try:
        client.connect(args.host, port=args.port, username=args.user, password=password,
                       timeout=20, allow_agent=False, look_for_keys=False)
        print(f"[1/4] SSH baglantisi kuruldu: {args.user}@{args.host}:{args.port}")

        sftp = client.open_sftp()
        uploaded = []
        for name in FILES:
            if name == ".env" and args.skip_env:
                print("    (atlandi): .env (--skip-env)")
                continue
            local = os.path.join(args.local_dir, name)
            if not os.path.exists(local):
                print(f"    (atlandi, yok): {name}")
                continue
            remote = posixpath.join(args.remote_dir, name)
            # The .env holds the Discord token and the session token settings -
            # the old one is kept as a backup before it is replaced.
            if name == ".env":
                try:
                    sftp.stat(remote)
                    backup = remote + ".bak"
                    sftp.rename(remote, backup)
                    print(f"    yedeklendi: .env -> .env.bak")
                except IOError:
                    pass
            sftp.put(local, remote)
            size = sftp.stat(remote).st_size
            uploaded.append(name)
            print(f"[2/4] yuklendi: {name} ({size} bayt)")

        for name in BINARIES:
            if name not in uploaded:
                continue
            remote = posixpath.join(args.remote_dir, name)
            sftp.chmod(remote, 0o755)

        def run(command: str, timeout: int = 60) -> tuple[int, str, str]:
            stdin, stdout, stderr = client.exec_command(command, timeout=timeout)
            out = stdout.read().decode("utf-8", "replace")
            err = stderr.read().decode("utf-8", "replace")
            return stdout.channel.recv_exit_status(), out, err

        _, arch_out, _ = run("uname -m")
        remote_arch = (arch_out or "").strip().lower()
        is_arm64 = remote_arch in ("aarch64", "arm64")
        preferred_binaries = (
            ("truckroad-server-arm64",)
            if is_arm64
            else ("truckroad-server-x64", "truckroad-server-linux")
        )
        print(f"    uzak mimari: {remote_arch or 'bilinmiyor'} -> tercih: {preferred_binaries[0]}")

        # ── The systemd directory ──────────────────────────────────────────
        # The unit runs /opt/truckroad/server/truckroad-server and the watchdog
        # restarts that unit - so the binary (and ncz_zones.txt) in THAT directory
        # are what the service actually executes and loads. Uploading only to the
        # remote directory would leave the old build or 0 NCZ zones running.
        if args.service_dir and not args.upload_only:
            try:
                sftp.stat(args.service_dir)
            except IOError:
                print(f"    (uyari): {args.service_dir} yok - servis dizini atlandi")
            else:
                for name in preferred_binaries:
                    if name not in uploaded:
                        continue
                    remote = posixpath.join(args.service_dir, SERVICE_BINARY)
                    sftp.put(os.path.join(args.local_dir, name), remote)
                    sftp.chmod(remote, 0o755)
                    print(f"    servis binary'si guncellendi ({name}): {remote}")
                    break
                if "ncz_zones.txt" in uploaded:
                    local_ncz = os.path.join(args.local_dir, "ncz_zones.txt")
                    remote_ncz = posixpath.join(args.service_dir, "ncz_zones.txt")
                    sftp.put(local_ncz, remote_ncz)
                    print(f"    servis ncz_zones.txt guncellendi: {remote_ncz}")
                if "roads.bin" in uploaded:
                    local_roads = os.path.join(args.local_dir, "roads.bin")
                    remote_roads = posixpath.join(args.service_dir, "roads.bin")
                    sftp.put(local_roads, remote_roads)
                    print(f"    servis roads.bin guncellendi: {remote_roads}")

        if args.reset_accounts:
            ts = int(time.time())
            reset_dirs = [args.remote_dir]
            if args.service_dir and args.service_dir not in reset_dirs:
                reset_dirs.append(args.service_dir)
            empty_payload = json.dumps({"accounts": []}, indent=2) + "\n"
            for remote_base in reset_dirs:
                remote_acc = posixpath.join(remote_base, "accounts.json")
                try:
                    with sftp.open(remote_acc, "r") as orig:
                        old_bytes = orig.read()
                    backup_path = f"{remote_acc}.bak.{ts}"
                    with sftp.open(backup_path, "w") as bhandle:
                        bhandle.write(old_bytes)
                    print(f"    yedeklendi: {backup_path}")
                except IOError:
                    pass
                try:
                    with sftp.open(remote_acc, "w") as whandle:
                        whandle.write(empty_payload.encode("utf-8"))
                    print(f"    [OK] hesaplar sifirlandi: {remote_acc}")
                except IOError as exc:
                    print(f"    (uyari): {remote_acc} yazilamadi: {exc}")

        if args.sync_account:
            local_acc_path = os.path.join(args.local_dir, "accounts.json")
            if not os.path.exists(local_acc_path):
                print(f"    (uyari): yerel accounts.json yok: {local_acc_path}")
            else:
                with open(local_acc_path, "r", encoding="utf-8") as handle:
                    local_data = json.load(handle)
                local_map = {
                    str(a.get("username", "")).strip().lower(): a
                    for a in local_data.get("accounts", [])
                }
                targets_dirs = [args.remote_dir]
                if args.service_dir and args.service_dir not in targets_dirs:
                    targets_dirs.append(args.service_dir)
                for remote_base in targets_dirs:
                    remote_acc = posixpath.join(remote_base, "accounts.json")
                    try:
                        with sftp.open(remote_acc, "r") as rhandle:
                            remote_data = json.loads(rhandle.read().decode("utf-8"))
                    except IOError:
                        continue
                    remote_list = remote_data.get("accounts", [])
                    changed = False
                    for wanted in args.sync_account:
                        key = wanted.strip().lower()
                        src_rec = local_map.get(key)
                        if not src_rec or not src_rec.get("auth_secret"):
                            print(f"    (uyari): yerelde '{wanted}' icin auth_secret bulunamadi")
                            continue
                        matched = False
                        for rec in remote_list:
                            if str(rec.get("username", "")).strip().lower() == key or (
                                rec.get("steam_id") == src_rec.get("steam_id")
                            ):
                                rec["auth_secret"] = src_rec["auth_secret"]
                                matched = True
                                changed = True
                                break
                        if not matched:
                            remote_list.append(src_rec)
                            changed = True
                    if changed:
                        remote_data["accounts"] = remote_list
                        try:
                            with sftp.open(remote_acc + ".bak", "w") as bhandle:
                                with sftp.open(remote_acc, "r") as orig:
                                    bhandle.write(orig.read())
                        except IOError:
                            pass
                        payload = json.dumps(remote_data, indent=2) + "\n"
                        with sftp.open(remote_acc, "w") as whandle:
                            whandle.write(payload.encode("utf-8"))
                        print(f"    accounts.json birlestirildi ({', '.join(args.sync_account)}): {remote_acc}")

        sftp.close()

        if not args.upload_only:
            print("[3/4] servis yeniden baslatiliyor...")
            code, out, err = run(
                f"systemctl restart {SERVICE_NAME} 2>&1; sleep 3; "
                f"systemctl is-active {SERVICE_NAME} 2>&1")
            state = (out or "").strip()
            print(f"    systemd: {state or '(bos)'}")
            if err.strip():
                print(f"    hata: {err.strip()[:400]}")

            if "active" not in state:
                # systemd yok ya da calismiyor - elle baslat.
                print("    systemd aktif degil - elle baslatiliyor...")
                run("pkill -f 'truckroad-server' || true")
                time.sleep(2)
                fallback_bin = preferred_binaries[0]
                start = (f"cd {args.remote_dir} && nohup ./{fallback_bin} >> server_stdout.log 2>&1 & "
                         "sleep 4; pgrep -af truckroad-server | head -5")
                code, out, err = run(start)
                print(f"    cikti: {out.strip() or '(bos)'}")
                if err.strip():
                    print(f"    hata: {err.strip()[:400]}")

            time.sleep(2)
            code, out, err = run(
                "systemctl is-active {s}; ss -uln | grep 24699; "
                "journalctl -u {s} -n 10 --no-pager 2>&1 | tail -n 10".format(s=SERVICE_NAME))
            print("[4/4] uzaktaki durum:")
            for line in out.strip().splitlines():
                print("    " + line)
            if err.strip():
                print("    stderr: " + err.strip()[:400])
        else:
            print("[3/4] servis yeniden baslatilmadi (--upload-only)")

        return 0
    finally:
        try:
            client.close()
        except Exception:
            pass


if __name__ == "__main__":
    sys.exit(main())
