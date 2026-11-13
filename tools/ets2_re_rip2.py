import sys, struct
EXE = r"D:\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\eurotrucks2.exe"
d = open(EXE,"rb").read()
BASE=0x140000000
text_raw=0x400; text_va=0x140001000; text_size=0x1DF0C00
targets=[int(a,16) for a in sys.argv[1:]]
buf=d[text_raw:text_raw+text_size]
for tgt in targets:
    print("#### target 0x%X"%tgt)
    n=0
    for i in range(len(buf)-8):
        j=i
        op=buf[i]
        if 0x40<=op<=0x4F: j=i+1
        else: j=i
        if j+6>len(buf): break
        op2=buf[j]
        if op2 in (0x8D,0x8B):
            modrm=buf[j+1]
            if (modrm & 0xC7)==0x05:
                disp=struct.unpack_from("<i",buf,j+2)[0]
                site=text_va+i
                if site+(j+6-i)+disp==tgt:
                    n+=1
                    print("  site VA=0x%X raw=0x%X  op=%02X %02X %02X"%(site,text_raw+i,buf[i],buf[j],modrm))
    print("  valid refs: %d"%n)
