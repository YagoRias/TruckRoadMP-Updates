import ctypes
from ctypes import wintypes
import time
from PIL import ImageGrab

user32 = ctypes.windll.user32

WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

matched = []

def enum_windows_callback(hwnd, lparam):
    if user32.IsWindowVisible(hwnd):
        length = user32.GetWindowTextLengthW(hwnd)
        buff = ctypes.create_unicode_buffer(length + 1)
        user32.GetWindowTextW(hwnd, buff, length + 1)
        rect = wintypes.RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(rect))
        w = rect.right - rect.left
        h = rect.bottom - rect.top
        title = buff.value
        if w > 400 and h > 300:
            print(f"HWND: {hwnd}, Size: {w}x{h}, Title: '{title}'")
            if "TruckRoad" in title or (w == 1120 and h == 700):
                matched.append((hwnd, rect.left, rect.top, rect.right, rect.bottom))
    return True

proc = WNDENUMPROC(enum_windows_callback)
user32.EnumWindows(proc, 0)

if matched:
    hwnd, left, top, right, bottom = matched[0]
    print(f"Capturing HWND {hwnd} at ({left}, {top}, {right}, {bottom})...")
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.5)
    img = ImageGrab.grab((left, top, right, bottom))
    img.save(r"d:\TruckRoadMP\launcher-gui\src\assets\live_screen.png")
    print("SUCCESS: Saved d:\\TruckRoadMP\\launcher-gui\\src\\assets\\live_screen.png")
else:
    print("No matching window found. Capturing primary screen...")
    img = ImageGrab.grab()
    img.save(r"d:\TruckRoadMP\launcher-gui\src\assets\live_screen.png")
    print("Saved primary screen screenshot.")
