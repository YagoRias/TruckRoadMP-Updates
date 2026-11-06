import os
import sys
import subprocess

bin_path = os.path.join(os.path.dirname(__file__), "truckroad-server-linux")

try:
    os.chmod(bin_path, 0o755)
except Exception as e:
    print(f"Chmod notice: {e}")

port = os.environ.get("SERVER_PORT") or os.environ.get("PORT") or "24699"
print("============================================================")
print(f"[VDS RUNNER] Starting TruckRoad Dedicated Server on port {port}...")
print("============================================================")

proc = subprocess.Popen([bin_path, "--port", port])
proc.wait()
sys.exit(proc.returncode)
