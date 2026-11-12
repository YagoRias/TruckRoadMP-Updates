import sys, struct, re

def parse_pe(data):
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    coff = e_lfanew + 4
    num_sections = struct.unpack_from("<H", data, coff + 2)[0]
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    image_base = struct.unpack_from("<Q", data, opt + 24)[0]
    sec_off = opt + opt_size
    sections = []
    for i in range(num_sections):
        o = sec_off + i * 40
        name = data[o:o + 8].rstrip(b"\x00").decode("ascii", "replace")
        vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", data, o + 8)
        sections.append(dict(name=name, vaddr=vaddr, vsize=vsize, raddr=raddr, rsize=rsize))
    return image_base, sections

def main():
    args = sys.argv[1:]
    path = args[0]
    kws = [a.lower() for a in args[1:] if not a.startswith("--")]
    minlen = 4
    if "--minlen" in args:
        minlen = int(args[args.index("--minlen")+1])
    with open(path, "rb") as f:
        data = f.read()
    image_base, sections = parse_pe(data)
    strings = []
    for s in sections:
        if s["name"] not in (".rdata", ".data"):
            continue
        start = s["raddr"]; end = s["raddr"] + s["rsize"]
        cur = None; i = start
        while i < end:
            b = data[i]
            if 0x20 <= b < 0x7F:
                if cur is None: cur = i
            else:
                if cur is not None and i - cur >= minlen:
                    txt = data[cur:i].decode("ascii", "replace")
                    va = image_base + s["vaddr"] + (cur - s["raddr"])
                    strings.append((cur, va, txt, s["name"]))
                cur = None
            i += 1
    hits = set()
    for idx, (raw, va, txt, sec) in enumerate(strings):
        low = txt.lower()
        if any(k in low for k in kws):
            hits.add(idx)
    clusters = []
    for idx in sorted(hits):
        if clusters and idx - clusters[-1][-1] <= 12:
            clusters[-1].append(idx)
        else:
            clusters.append([idx])
    seen = set()
    for c in clusters:
        for idx in range(c[0], c[-1]+1):
            if idx in seen: continue
            seen.add(idx)
            raw, va, txt, sec = strings[idx]
            mark = "*" if idx in hits else " "
            print("%s raw=0x%08X VA=0x%X %-7s %r" % (mark, raw, va, sec, txt))

main()
