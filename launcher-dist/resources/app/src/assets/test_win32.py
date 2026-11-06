import win32gui
import win32process
from PIL import ImageGrab
import time

def enum_windows_callback(hwnd, extra):
    if win32gui.IsWindowVisible(hwnd):
        title = win32gui.GetWindowText(hwnd)
        rect = win32gui.GetWindowRect(hwnd)
        w = rect[2] - rect[0]
        h = rect[3] - rect[1]
        _, pid = win32process.GetWindowThreadProcessId(hwnd)
        if w > 300 and h > 200:
            print(f"HWND: {hwnd}, PID: {pid}, Size: {w}x{h}, Title: '{title}'")
            if "TruckRoad" in title or (w == 1120 and h == 700):
                print(f"--> Found Target Window! Capturing...")
                win32gui.SetForegroundWindow(hwnd)
                time.sleep(0.5)
                rect_now = win32gui.GetWindowRect(hwnd)
                img = ImageGrab.grab(rect_now)
                img.save(r"d:\TruckRoadMP\launcher-gui\src\assets\live_screen.png")
                print("Saved to d:\\TruckRoadMP\\launcher-gui\\src\\assets\\live_screen.png")

try:
    win32gui.EnumWindows(enum_windows_callback, None)
except Exception as e:
    print("Error:", e)
