import sys, struct, lzma, io, os

def read_at(f, off, n):
    f.seek(off); return f.read(n)

class SevenZip:
    def __init__(self, path):
        self.f = open(path,'rb')
        sig = self.f.read(6)
        if sig != b'7z\xbc\xaf\x27\x1c':
            # maybe scs prefix
            self.f.seek(0); head = self.f.read(32)
            idx = head.find(b'7z\xbc\xaf\x27\x1c')
            if idx < 0: raise SystemExit("no 7z signature in "+path)
            self.base = idx
        else:
            self.base = 0
        self.f.seek(self.base)
        hdr = self.f.read(32)
        assert hdr[:6]==b'7z\xbc\xaf\x27\x1c'
        self.next_off, self.next_size = struct.unpack_from("<QQ", hdr, 12)
        self.next_hdr = 32 + self.next_off
    def read_header(self):
        self.f.seek(self.next_hdr)
        raw = self.f.read(self.next_size)
        p = 0
        props = None
        nid = raw[p]; p+=1
        if nid == 0x17:  # encoded header
            streams, p = self.parse_streams_info(raw, p)
            dec = self.decode_stream(streams)
            nid = dec[0]
            raw = dec; p = 1
        if nid != 0x01: raise SystemExit("unsupported header id %x"%nid)
        files, p = self.parse_files_info(raw, p)
        return files
    def decode_stream(self, streams):
        packsize = streams['packsizes'][0]
        offset = streams['packpos'] if 'packpos' in streams else 0
        self.f.seek(self.base + 32 + offset)
        comp = self.f.read(packsize)
        coder = streams['coders'][0]
        if coder['id'] == 0x030101:  # LZMA
            props = coder['props']
            # props: 5 bytes lzma props, then 8 bytes dict size (7z LZMA coder props = 5 bytes)
            d = lzma.LZMADecompressor(format=lzma.FORMAT_RAW, filters=[{"id":lzma.FILTER_LZMA1, "dict_size":struct.unpack_from("<I",props,1)[0], "lc":props[0]%9, "lp":props[0]//9%5, "pb":props[0]//45}])
            out = d.decompress(comp, streams['unpacksizes'][0])
            return out
        elif coder['id'] == 0x21:  # LZMA2
            d = lzma.LZMADecompressor(format=lzma.FORMAT_RAW, filters=[{"id":lzma.FILTER_LZMA2, "dict_size":coder['props'][0]}])
            return d.decompress(comp, streams['unpacksizes'][0])
        else:
            raise SystemExit("unsupported coder %x"%coder['id'])
    def parse_streams_info(self, raw, p):
        out={}
        nid = raw[p]; p+=1
        if nid == 0x0A:  # packinfo
            packpos = struct.unpack_from("<Q", raw, p+1)[0]; p += 9
            n = struct.unpack_from("<I", raw, p)[0]; p+=4
            cnt = 0
            while cnt < n:
                t = raw[p]; p+=1
                if t==0x00: break
                size = 0; shift=0
                while True:
                    b=raw[p]; p+=1; size |= (b&0x7f)<<shift; shift+=7
                    if not (b&0x80): break
                cnt+=1
            out['packpos']=packpos
        else:
            out['packpos']=0
        p = self.skip_pack_sizes(raw,p,out)
        nid = raw[p]; p+=1
        if nid == 0x0C:  # unpackinfo
            nid2 = raw[p]; p+=1
            if nid2 == 0x0A:
                p+=1
                n = struct.unpack_from("<I", raw, p)[0]; p+=4
                for i in range(n):
                    t=raw[p]; p+=1
                    if t==0x00: break
                    # skip id
                    if t==0x21:
                        p+=1
                    elif t==0x03:
                        p+=2
                    else: raise SystemExit("unpackid %x"%t)
            else:
                raise SystemExit("unpackinfo folder %x"%nid2)
            nid3 = raw[p]; p+=1
            if nid3 != 0x0B: raise SystemExit("expected folder")
            nfolders = struct.unpack_from("<I", raw, p)[0]; p+=4
            if nfolders != 1: raise SystemExit("folders %d"%nfolders)
            outfolder = raw[p]; p+=1
            p += 1  # coder flags
            ncoders = struct.unpack_from("<I", raw, p)[0]; p+=4
            coders=[]
            for i in range(ncoders):
                flags = raw[p]; p+=1
                idsize = raw[p]; p+=1
                cid = raw[p:p+idsize]; p+=idsize
                if flags & 0x10:
                    nprops = struct.unpack_from("<I", raw, p)[0]; p+=4
                    props = raw[p:p+nprops]; p+=nprops
                else:
                    props=b''
                coders.append({'id':struct.unpack_from("<I",cid,0)[0],'props':props,'flags':flags})
            out['coders']=coders
            # bindpairs
            out['bindpairs']=[]
            npairs = struct.unpack_from("<I", raw, p)[0]; p+=4
            for i in range(npairs):
                a=struct.unpack_from("<I",raw,p)[0]; p+=4
                b=struct.unpack_from("<I",raw,p)[0]; p+=4
                out['bindpairs'].append((a,b))
            # packed streams indices
            out['packed_indices']=[]
            if npairs>0:
                for i in range(npairs):
                    out['packed_indices'].append(struct.unpack_from("<I",raw,p)[0]); p+=4
            out['unpacksizes']=[struct.unpack_from("<Q",raw,p)[0]]; p+=8
        else:
            out['coders']=[{'id':0x21,'props':b''}]
        return out,p
    def skip_pack_sizes(self, raw, p, out):
        nid = raw[p]; p+=1
        if nid != 0x09: raise SystemExit("expected packsizes got %x"%nid)
        n = struct.unpack_from("<I", raw, p)[0]; p+=4
        sizes=[]
        for i in range(n):
            size=0; shift=0
            while True:
                b=raw[p]; p+=1; size |= (b&0x7f)<<shift; shift+=7
                if not (b&0x80): break
            sizes.append(size)
        out['packsizes']=sizes
        return p
    def parse_files_info(self, raw, p):
        files=[]
        nfiles = struct.unpack_from("<Q", raw, p)[0]; p+=8
        p += 4  # unused
        while True:
            t = raw[p]; p+=1
            if t == 0x00: break
            size = struct.unpack_from("<Q", raw, p)[0]; p+=8
            end = p+size
            if t == 0x01:  # name
                external = raw[p]; p+=1
                while True:
                    b = raw[p]; p+=1
                    if b==0: break
                    if b & 0x80:
                        b2 = raw[p]; p+=1
                        s = (b & 0x3f) << 8 | b2
                        # utf16
                        pass
                    else:
                        s = b
                    # decode utf16le
                    chars = raw[p:p+s*2]; p+=s*2
                    nm = chars.decode('utf-16-le')
                    files.append(('name', nm))
            elif t == 0x11:  # kEmptyFile
                pass
            elif t == 0x12:  # kEmptyStream
                pass
            elif t == 0x14:  # kAnti
                pass
            elif t == 0x15:  # name utf16
                pass
            elif t in (0x19,0x1A,0x1C,0x1E):  # times
                p = end
            elif t in (0x20,0x21,0x22,0x23,0x25,0x26,0x27):  # attributes
                pass
            else:
                pass
            p = end
        # reconstruct names from 'name' entries
        names=[n for k,n in files if k=='name']
        return names

if __name__=="__main__":
    path=sys.argv[1]
    pat=sys.argv[2] if len(sys.argv)>2 else None
    sz=SevenZip(path)
    names=sz.read_header()
    print("total names:",len(names))
    for n in names:
        if pat is None or pat.lower() in n.lower():
            print(n)
