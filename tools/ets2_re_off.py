import struct,sys
d=open(r"D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe","rb").read()
raw0=0x400; size=0x1DF0C00; va0=0x140001000
lo=int(sys.argv[1],16); hi=int(sys.argv[2],16)
disps={int(x,16) for x in sys.argv[3:]}
a=lo-va0; b=hi-va0
buf=d[raw0:raw0+size]
i=a
while i<b-6:
    j=i; op=buf[i]
    if 0x40<=op<=0x4F: j=i+1
    else: j=i
    if j+6>len(buf): break
    o2=buf[j]
    if o2 in (0x8B,0x89,0x8D,0x03,0x2B,0x01,0x29,0x39,0x3B):
        modrm=buf[j+1]
        if (modrm & 0xC0)==0x80:
            disp=struct.unpack_from("<i",buf,j+2)[0] & 0xFFFFFFFF
            if disp in disps:
                print("VA=0x%X  bytes=%s  disp=0x%X"%(va0+i, buf[i:i+8].hex(" "), disp))
    i+=1
