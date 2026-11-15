"""Bozuk UTF-8 karakterlerini (PowerShell'in Set-Content round-trip'i) duzeltir.

PowerShell 5.1'in `Set-Content -Encoding UTF8` cagrisi dosyayi BOM'lu yaziyor ve
"──" gibi karakterleri iki kez kodlayarak "a€" haline getiriyor. Bu arac
dosyalari geri cevirir ve BOM'u kaldirir.

Kullanim:
  python tools/fix_encoding.py <dosya> [<dosya> ...]
"""
import sys
import pathlib

# "──" (U+2500) UTF-8 olarak E2 94 80 -> CP1252'de "a""€" -> tekrar UTF-8
MOJIBAKE = "â”€"
BOX = "─"

# Diger tek karakterli bozulmalar
OTHER = {
    "€”:": "”",   # nadir varyant
    "â€™": "’",
    "â€œ": "“",
    "â€": "",
}


def fix(path: pathlib.Path) -> bool:
    raw = path.read_bytes()
    text = raw.decode("utf-8", "replace")
    original = text

    # U+2500 (kutu cizgi) -> U+2014 (uzun tire) degil, duzgun kutu cizgi
    text = text.replace(MOJIBAKE, BOX)

    if text == original and not raw.startswith(b"\xef\xbb\xbf"):
        return False

    # BOM'u kaldir, LF satir sonu ile yaz.
    data = text.encode("utf-8")
    if data.startswith(b"\xef\xbb\xbf"):
        data = data[3:]
    data = data.replace(b"\r\n", b"\n")
    path.write_bytes(data)
    return True


def main():
    if len(sys.argv) < 2:
        print("kullanim: python tools/fix_encoding.py <dosya> ...")
        return 2
    for name in sys.argv[1:]:
        path = pathlib.Path(name)
        if not path.is_file():
            print(f"  yok: {name}")
            continue
        changed = fix(path)
        print(f"  {'düzeltildi' if changed else 'temiz   '}  {name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
