"""Oyun sunucusundan imzali session ticket ister (TRMP-REQ-V1).

Sunucu ticket'i kendi Ed25519 anahtariyla imzalar; istemci hicbir imzalama
anahtari tasimaz. Istek, hesabin kimlik belirtecini (HMAC-SHA256) icerir -
anahtar `accounts.json` icindeki `auth_secret` alanidir.

Kullanim:
  python tools/request_ticket.py --host olivia.hidencloud.com --port 24699 \
      --steam-id 76561198888313060 --username YAGOME \
      --accounts server-deploy-vds/accounts.json
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import json
import os
import socket
import struct
import sys
import time

MAGIC = 0x504D5254  # "TRMP"
PKT_TICKET_REQUEST = 0x13
REQUEST_PREFIX = "TRMP-REQ-V1-"


def hex_encode(data: bytes) -> str:
    return data.hex()


def normalize_username(name: str) -> str:
    return name.strip().lower()


def identity_proof(secret: bytes, steam_id: int, username: str, nonce: bytes, timestamp: int) -> str:
    payload = f"{steam_id}:{normalize_username(username)}:{timestamp}:{hex_encode(nonce)}"
    return hmac.new(secret, payload.encode("utf-8"), hashlib.sha256).hexdigest()


def create_request(steam_id: int, username: str, timestamp: int, nonce: bytes, proof: str) -> str:
    user_hex = normalize_username(username).encode("utf-8").hex()
    return (f"{REQUEST_PREFIX}{steam_id:016X}-{timestamp:016X}-{hex_encode(nonce)}-"
            f"{proof}-{user_hex}")


def lookup_account(path: str, username: str):
    with open(path, "r", encoding="utf-8") as handle:
        data = json.load(handle)
    wanted = normalize_username(username)
    for account in data.get("accounts", []):
        if normalize_username(account.get("username", "")) == wanted:
            return account
    return None


def request_ticket(host: str, port: int, request: str, timeout: float = 4.0):
    packet = struct.pack("<I", MAGIC) + bytes([PKT_TICKET_REQUEST]) + request.encode("ascii")
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(timeout)
    try:
        sock.sendto(packet, (host, port))
        data, _ = sock.recvfrom(4096)
        return data.decode("utf-8", "replace")
    finally:
        sock.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="TRMP-V4 session ticket iste")
    parser.add_argument("--host", default="olivia.hidencloud.com")
    parser.add_argument("--port", type=int, default=24699)
    parser.add_argument("--steam-id", type=int, required=True)
    parser.add_argument("--username", required=True)
    parser.add_argument("--secret", default="", help="auth_secret (hex). Bos ise accounts.json'a bakilir.")
    parser.add_argument("--accounts", default="server-deploy-vds/accounts.json")
    parser.add_argument("--raw", action="store_true", help="Sunucunun tam cevabini yaz")
    args = parser.parse_args()

    secret_hex = args.secret
    if not secret_hex:
        account = lookup_account(args.accounts, args.username)
        if account is None:
            print(f"HESAP BULUNAMADI: {args.username} ({args.accounts})", file=sys.stderr)
            return 2
        secret_hex = account.get("auth_secret", "")
    if not secret_hex:
        print("HESABIN auth_secret ALANI BOS - ticket alinamaz.", file=sys.stderr)
        return 2

    nonce = os.urandom(16)
    timestamp = int(time.time())
    proof = identity_proof(bytes.fromhex(secret_hex), args.steam_id, args.username, nonce, timestamp)
    request = create_request(args.steam_id, args.username, timestamp, nonce, proof)

    try:
        answer = request_ticket(args.host, args.port, request)
    except socket.timeout:
        print(f"ZAMAN AŞIMI: {args.host}:{args.port} cevap vermedi", file=sys.stderr)
        return 3

    if args.raw:
        print(answer)
        return 0

    marker = '"ticket":"'
    start = answer.find(marker)
    if start < 0:
        print(f"TICKET YOK - sunucu cevabi: {answer}", file=sys.stderr)
        return 4
    start += len(marker)
    end = answer.find('"', start)
    ticket = answer[start:end]
    print(ticket)
    return 0


if __name__ == "__main__":
    sys.exit(main())
