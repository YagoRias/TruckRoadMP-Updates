#!/usr/bin/env python3
"""
Adversarial Verification Oracle for Client Integrity (Milestone M2)
Tests:
1. Binary analysis of client/build/bin/TruckRoadClient.dll for banned demo strings.
2. Source-level analysis of client/src/gui.cpp for mock cargo, admin demo ticks, and real data bindings.
3. Source-level analysis of client/src/telemetry.cpp for exception handling & LogTelemetry coverage.
4. Source-level analysis of client/src/hook.cpp for VK_F11 interception and swallow across WndProc and RawInput.
"""

import sys
import os
import re

def test_binary_dll():
    print("[Test 1] Inspecting compiled binary: client/build/bin/TruckRoadClient.dll ...")
    dll_path = os.path.join("client", "build", "bin", "TruckRoadClient.dll")
    assert os.path.exists(dll_path), f"DLL not found at {dll_path}"
    dll_size = os.path.getsize(dll_path)
    print(f"  -> TruckRoadClient.dll size: {dll_size} bytes")

    with open(dll_path, "rb") as f:
        dll_bytes = f.read()

    banned_signatures = [
        b"Medical Vaccines",
        b"cargo.vaccines",
        b"PS LABS",
        b"m_admin_demo_last_tick",
        b"DemoScrubber"
    ]

    for sig in banned_signatures:
        pos = dll_bytes.find(sig)
        assert pos == -1, f"CRITICAL: Banned demo signature '{sig.decode()}' FOUND in binary at byte offset {pos}!"
        print(f"  -> Verified absence of '{sig.decode()}' in binary: 0 instances [OK]")

    # Check for expected live telemetry and log strings in the DLL
    expected_signatures = [
        b"[Telemetry] [",
        b"Repaired vehicle components",
        b"Applied authoritative server rollback",
        b"Canli Arac Telemetrisi"
    ]
    for sig in expected_signatures:
        pos = dll_bytes.find(sig)
        assert pos != -1, f"Expected signature '{sig.decode()}' missing from binary!"
        print(f"  -> Found expected production symbol '{sig.decode()}' at offset {pos} [OK]")


def test_gui_source():
    print("[Test 2] Adversarial analysis of client/src/gui.cpp ...")
    gui_path = os.path.join("client", "src", "gui.cpp")
    assert os.path.exists(gui_path)

    with open(gui_path, "r", encoding="utf-8", errors="replace") as f:
        content = f.read()

    banned_terms = [
        "Medical Vaccines",
        "cargo.vaccines",
        "PS LABS",
        "m_admin_demo_time_sec",
        "m_admin_demo_playing",
        "m_admin_last_demo_tick",
        "DemoScrubber"
    ]

    for term in banned_terms:
        assert term not in content, f"CRITICAL: Banned mock/demo term '{term}' still exists in gui.cpp!"
        print(f"  -> Eradication verified: '{term}' is 0 instances [OK]")

    # Check authentic convoy sync
    assert "SiiInjector::get().get_active_job(convoy_job)" in content, "Missing active job retrieval via SiiInjector!"
    print("  -> Convoy Sync uses authentic SiiInjector::get().get_active_job() [OK]")

    # Check live vehicle telemetry inspection card
    assert "RemoteVehicleManager::get().get_vehicle" in content, "Missing live remote vehicle query in admin inspection!"
    assert "m_cached_snapshot" in content, "Missing snapshot iteration in admin inspection!"
    print("  -> Admin moderation panel uses authentic live snapshot and RemoteVehicleManager [OK]")

    # Check admin reports initialization
    assert "m_admin_reports.clear()" in content, "Admin reports must initialize empty!"
    print("  -> Admin reports vector initializes clean and empty [OK]")


def test_telemetry_exceptions():
    print("[Test 3] Adversarial analysis of client/src/telemetry.cpp exception handling ...")
    telem_path = os.path.join("client", "src", "telemetry.cpp")
    assert os.path.exists(telem_path)

    with open(telem_path, "r", encoding="utf-8", errors="replace") as f:
        lines = f.readlines()

    full_text = "".join(lines)

    # Find all catch blocks
    catch_matches = list(re.finditer(r"catch\s*\(([^)]+)\)\s*\{([^}]*)\}", full_text))
    print(f"  -> Total catch blocks found in telemetry.cpp: {len(catch_matches)}")

    # We expect:
    # 1 catch inside LogTelemetry file I/O (to protect against recursive logging)
    # 4 pairs of (catch std::exception, catch ...) in operational functions:
    #   1. TelemetryReader::update (shared memory read)
    #   2. TelemetryReader::apply_server_rollback (server rollback write)
    #   3. TelemetryReader::repair_vehicle (baseline read)
    #   4. TelemetryReader::repair_vehicle (wear zeroing write)
    # That is 1 + 8 = 9 catch blocks total.
    operational_catches = [m for m in catch_matches if "LogTelemetry" in m.group(2)]
    print(f"  -> Operational catch blocks invoking LogTelemetry: {len(operational_catches)}")
    assert len(operational_catches) >= 8, f"Expected at least 8 operational catch blocks with LogTelemetry, found {len(operational_catches)}!"

    for i, m in enumerate(operational_catches):
        param = m.group(1).strip()
        body = m.group(2).strip()
        assert "LogTelemetry" in body, f"Catch block {i} does not call LogTelemetry: {body}"
        assert "ERROR" in body, f"Catch block {i} does not log at ERROR level: {body}"
        print(f"    - Catch block {i+1} [{param}]: invokes LogTelemetry with ERROR level [OK]")

    # Check if any empty catch blocks exist outside LogTelemetry file logging
    empty_catches = [m for m in catch_matches if len(m.group(2).strip()) == 0]
    # The only acceptable empty catch is line 54 inside GetTelemetryLogPaths / ofs file write
    assert len(empty_catches) <= 1, f"Found unexpected empty catch blocks: {empty_catches}"
    print("  -> No operational catch blocks silently swallow exceptions [OK]")


def test_hook_f11_interception():
    print("[Test 4] Adversarial analysis of client/src/hook.cpp F11 hotkey interception ...")
    hook_path = os.path.join("client", "src", "hook.cpp")
    assert os.path.exists(hook_path)

    with open(hook_path, "r", encoding="utf-8", errors="replace") as f:
        hook_code = f.read()

    # 1. Window message interception in HookedWndProc
    wndproc_pattern = r"if\s*\(\s*wParam\s*==\s*VK_F11\s*&&\s*\(\s*uMsg\s*==\s*WM_KEYDOWN\s*\|\|\s*uMsg\s*==\s*WM_SYSKEYDOWN\s*\|\|\s*uMsg\s*==\s*WM_KEYUP\s*\|\|\s*uMsg\s*==\s*WM_SYSKEYUP\s*\)\s*\)\s*\{\s*return\s+true\s*;\s*\}"
    assert re.search(wndproc_pattern, hook_code), "HookedWndProc does not intercept VK_F11 across WM_KEYDOWN, WM_SYSKEYDOWN, WM_KEYUP, and WM_SYSKEYUP!"
    print("  -> HookedWndProc intercepts VK_F11 across WM_KEYDOWN, WM_SYSKEYDOWN, WM_KEYUP, WM_SYSKEYUP and returns true [OK]")

    # Verify that this interception occurs BEFORE ImGui and BEFORE CallWindowProc
    wndproc_start = hook_code.find("LRESULT CALLBACK HookedWndProc")
    f11_check = hook_code.find("wParam == VK_F11 && (uMsg == WM_KEYDOWN", wndproc_start)
    imgui_call = hook_code.find("ImGui_ImplWin32_WndProcHandler", wndproc_start)
    owndproc_call = hook_code.find("CallWindowProc(oWndProc", wndproc_start)

    assert f11_check != -1, "VK_F11 check not found in HookedWndProc!"
    assert imgui_call != -1, "ImGui handler not found in HookedWndProc!"
    assert owndproc_call != -1, "CallWindowProc not found in HookedWndProc!"

    assert f11_check < imgui_call, f"F11 check ({f11_check}) is placed AFTER ImGui handler ({imgui_call})! F11 could leak to ImGui!"
    assert f11_check < owndproc_call, f"F11 check ({f11_check}) is placed AFTER oWndProc call ({owndproc_call})! F11 could leak to game engine!"
    print("  -> Interception precedence verified: F11 check is executed BEFORE ImGui handler and BEFORE game engine WndProc [OK]")

    # 2. RawInput interception in HookedGetRawInputData
    rawinput_pattern = r"else\s+if\s*\(\s*vkey\s*==\s*VK_F11\s*\|\|\s*scan\s*==\s*0x57\s*\)\s*\{[^}]*raw->data\.keyboard\.VKey\s*=\s*0;[^}]*raw->data\.keyboard\.MakeCode\s*=\s*0;[^}]*raw->data\.keyboard\.Flags\s*\|=\s*RI_KEY_BREAK;[^}]*\}"
    assert re.search(rawinput_pattern, hook_code), "HookedGetRawInputData does not zero VKey and MakeCode for VK_F11 / scan 0x57!"
    print("  -> HookedGetRawInputData zeroes VKey and MakeCode and sets RI_KEY_BREAK for VK_F11 and DirectInput scan 0x57 [OK]")


if __name__ == "__main__":
    print("============================================================")
    print("   ADVERSARIAL CLIENT INTEGRITY VERIFICATION ORACLE (M2)   ")
    print("============================================================")
    try:
        test_binary_dll()
        test_gui_source()
        test_telemetry_exceptions()
        test_hook_f11_interception()
        print("============================================================")
        print("   ALL 4 EMPIRICAL VERIFICATION TESTS PASSED SUCCESSFULLY!  ")
        print("============================================================")
        sys.exit(0)
    except AssertionError as e:
        print(f"\n[FAIL] VERIFICATION FAILED: {e}")
        sys.exit(1)
