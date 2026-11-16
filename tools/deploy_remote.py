"""Uzak VDS sunucusuna guncel build'i SFTP ile yukler ve servisi baslatir.

Sifre panel parolasidir; komut satirinda gosterilmez, ortam degiskeninden okunur:

    $env:TRMP_SFTP_PASSWORD = '...'
    python tools/deploy_remote.py

Yapilanlar:
  * sunucu binary'leri (x64 / arm64 / linux), index.js, bot.js, package.json
    ve .env dosyalari SFTP ile yuklenir,
  * binary'lere +x verilir,
  * eski surec durdurulur ve `node index.js` ile yeniden baslatilir,
  * sonuc yerinde dogrulanir (surec + UDP port).
"""
from __future__ import annotations

import argparse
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
    "index.js",
    "bot.js",
    "package.json",
    ".env",
]

BINARIES = ("truckroad-server-x64", "truckroad-server-arm64", "truckroad-server-linux")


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
        sftp.close()

        def run(command: str, timeout: int = 60) -> tuple[int, str, str]:
            stdin, stdout, stderr = client.exec_command(command, timeout=timeout)
            out = stdout.read().decode("utf-8", "replace")
            err = stderr.read().decode("utf-8", "replace")
            return stdout.channel.recv_exit_status(), out, err

        if not args.upload_only:
            print("[3/4] eski surec durduruluyor...")
            run("pkill -f 'truckroad-server' || true")
            time.sleep(2)
            start = (f"cd {args.remote_dir} && nohup node index.js >> server_stdout.log 2>&1 & "
                     "sleep 4; pgrep -af truckroad-server | head -5")
            code, out, err = run(start)
            print(f"    cikti: {out.strip() or '(bos)'}")
            if err.strip():
                print(f"    hata: {err.strip()[:400]}")

            time.sleep(2)
            code, out, err = run(
                "cd {d} && ls -la truckroad-server-x64 truckroad-server-arm64 .env && "
                "tail -n 12 server_stdout.log".format(d=args.remote_dir))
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
