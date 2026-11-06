import ctypes
from ctypes import wintypes
import time
from PIL import ImageGrab

user32 = ctypes.windll.user32

def enum_cb(hwnd, lparam):
    class_buff = ctypes.create_unicode_buffer(256)
    user32.GetClassNameW(hwnd, class_buff, 256)
    if 'Chrome_WidgetWin' in class_buff.value:
        rect = wintypes.RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(rect))
        w = rect.right - rect.left
        h = rect.bottom - rect.top
        length = user32.GetWindowTextLengthW(hwnd)
        buff = ctypes.create_unicode_buffer(length + 1)
        user32.GetWindowTextW(hwnd, buff, length + 1)
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        print(f"HWND {hwnd}: Class='{class_buff.value}', Title='{buff.value}', PID={pid.value}, Size={w}x{h}, Pos=({rect.left},{rect.top})")
        if w > 500 and h > 400 and 'Chrome' not in buff.value and 'Visual Studio' not in buff.value:
            user32.ShowWindow(hwnd, 9)
            user32.SetForegroundWindow(hwnd)
            time.sleep(0.5)
            img = ImageGrab.grab((rect.left, rect.top, rect.right, rect.bottom))
            img.save(r'd:\TruckRoadMP\launcher-gui\src\assets\live_window_capture.png')
            print("Successfully saved live_window_capture.png!")
            return False
    return True

EnumWindowsProc = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
user32.EnumWindows(EnumWindowsProc(enum_cb), 0)
