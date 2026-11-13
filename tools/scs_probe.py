import lzma, struct, sys, zlib
path = sys.argv[1]
d = open(path,'rb').read()
print("len", len(d))
print("hdr12_64", d[12:64].hex(' '))
print("d[128:160]", d[128:160].hex(' '))
for off in range(128, 160):
    props = d[off:off+5]
    p0 = props[0]
    if p0 >= 225: continue
    ds = struct.unpack_from('<I', props, 1)[0]
    lc, lp, pb = p0 % 9, (p0 // 9) % 5, p0 // 45
    if not (0 < ds <= 1 << 30): continue
    try:
        dec = lzma.LZMADecompressor(format=lzma.FORMAT_RAW, filters=[{'id': lzma.FILTER_LZMA1, 'dict_size': ds, 'lc': lc, 'lp': lp, 'pb': pb}])
        out = dec.decompress(d[off+5:off+5+1<<24], 1 << 22)
        print("LZMA1 off=%d prop=%02x dict=%d lc=%d lp=%d pb=%d -> %d bytes" % (off, p0, ds, lc, lp, pb, len(out)))
        print("   ", repr(out[:400]))
        break
    except Exception as e:
        print("LZMA1 off=%d failed (%s)" % (off, e))
