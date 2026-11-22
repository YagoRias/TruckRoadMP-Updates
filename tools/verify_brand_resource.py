import ctypes, os, sys

dll = r'D:\TruckRoadMP\client\build\bin\truckroad.dll'
k32 = ctypes.WinDLL('kernel32', use_last_error=True)

LOAD_LIBRARY_AS_DATAFILE = 0x00000002
RT_RCDATA = 10

k32.LoadLibraryExA.argtypes = [ctypes.c_char_p, ctypes.c_void_p, ctypes.c_uint32]
k32.LoadLibraryExA.restype = ctypes.c_void_p
k32.FindResourceA.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint]
k32.FindResourceA.restype = ctypes.c_void_p
k32.LoadResource.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
k32.LoadResource.restype = ctypes.c_void_p
k32.LockResource.argtypes = [ctypes.c_void_p]
k32.LockResource.restype = ctypes.c_void_p
k32.SizeofResource.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
k32.SizeofResource.restype = ctypes.c_uint32
k32.FreeLibrary.argtypes = [ctypes.c_void_p]

h = k32.LoadLibraryExA(dll.encode('utf-8'), None, LOAD_LIBRARY_AS_DATAFILE)
if not h:
    print('FAIL: could not open DLL', ctypes.get_last_error())
    sys.exit(1)

res = k32.FindResourceA(h, ctypes.c_void_p(1), ctypes.c_uint(RT_RCDATA))
if not res:
    print('FAIL: RCDATA #1 not found in the DLL')
    k32.FreeLibrary(h)
    sys.exit(1)

size = k32.SizeofResource(h, res)
hglob = k32.LoadResource(h, res)
ptr = k32.LockResource(hglob)
data = ctypes.string_at(ptr, size)
k32.FreeLibrary(h)

png_magic = data[:8] == b'\x89PNG\r\n\x1a\n'
print(f'DLL            : {dll}')
print(f'size           : {os.path.getsize(dll):,} bytes')
print(f'RCDATA #1      : {size:,} bytes')
print(f'PNG magic      : {png_magic}  ({data[:8].hex()})')

if png_magic:
    from PIL import Image
    import io
    im = Image.open(io.BytesIO(data))
    print(f'decoded image  : {im.size} {im.mode}')
    ok = True
else:
    ok = False

print('RESULT:', 'EMBEDDED BRAND MARK OK' if ok else 'BRAND MARK MISSING')
sys.exit(0 if ok else 1)
