import os, struct, glob

root = r"C:\Users\demir\Documents\Euro Truck Simulator 2\mod\user_map\map\europe"

# Let's check sec-0007+0004.aux item 0 vs sec-0003-0005.aux @0x79ca!
# Wait: earlier in sec-0003+0009.aux @0x5dc why did parse fail? Look at step 89:
# header+0x12b had: 0000... 7805 (=1400) 76570aa514180000... (that's at 0x5dc + 0x8b? No, at 0x5dc + 0x80 + 11 = 0x5dc + 0x8b!)
# Wait: why was `0x5dc + 0x12b` at `0x03030000...`? Because `0x5dc` was NOT type 1 at 0x5dc? Wait look at step 89:
# "header+0x12b: 0000000000000000000000 7805 76570aa514180000 ..."
# `78 05` (=1400!) WAS AT `0x5dc + 0x8b`!
# AND THEN AFTER SIDE 1 (starting at `0x5dc + 0x80 + ...`):
# Look at step 89 line 3: `... 3200e803 03000000 00e0bc3d 6073e340 54365242 00002042 01000000 ...`!
# WHOA!! `03 00 00 00` (`u32` = 3!!) FOLLOWED BY `3` x `20-byte` RECORDS (`00e0bc3d 6073e340 54365242 00002042 01000000`?!)!!
# THAT'S WHAT WAS AT `+0x127`!! TERRAIN STAMPS / ADDITIONS?!

b = open(os.path.join(root, "sec-0003+0009.aux"), "rb").read()
print("=== sec-0003+0009.aux @0x5dc ===")
for off in range(0x39, 0x260, 4):
    w = b[0x5dc+off : 0x5dc+off+4]
    u = int.from_bytes(w, 'little')
    u16a, u16b = struct.unpack("<HH", w)
    f = struct.unpack("<f", w)[0]
    print(f"  +0x{off:03x}: {w.hex()}  u32={u:10d} ({u16a:5d},{u16b:5d}) f={f:12.4f}")
