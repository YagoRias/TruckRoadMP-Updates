#!/usr/bin/env bash
# ==============================================================================
# TruckRoadMP VDS 1-Command Automated Installer & Systemd Setup
# For HidenCloud Olivia Linux Server (Ubuntu 22.04 / 24.04 LTS / Debian 12)
# ==============================================================================

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SERVER_INSTALL_DIR="/opt/truckroad/server"
SERVICE_DEST="/etc/systemd/system/truckroad-server.service"
WATCHDOG_SCRIPT="/opt/truckroad/vds_watchdog_backup.sh"

echo "=========================================================="
echo "    TruckRoadMP Dedicated Server & Watchdog Setup        "
echo "    Target Node: olivia.hidencloud.com                   "
echo "=========================================================="

# 1. Ensure required system packages
echo "[1/6] Installing system prerequisites..."
apt-get update -qq
apt-get install -y -qq ufw cron tar gzip net-tools

# 2. Setup directory hierarchy
echo "[2/6] Preparing installation directories..."
mkdir -p "${SERVER_INSTALL_DIR}"
mkdir -p "/var/backups/truckroad"
mkdir -p "/var/log"

# 3. Copy watchdog script
echo "[3/6] Installing watchdog and backup script..."
cp "${SCRIPT_DIR}/vds_watchdog_backup.sh" "${WATCHDOG_SCRIPT}"
chmod +x "${WATCHDOG_SCRIPT}"

# 4. Copy and register systemd service
echo "[4/6] Registering truckroad-server systemd unit..."
cp "${SCRIPT_DIR}/truckroad-server.service" "${SERVICE_DEST}"
systemctl daemon-reload
systemctl enable truckroad-server.service

# 5. Setup hourly cron job for watchdog & backups
echo "[5/6] Configuring cron watchdog & database backup schedule..."
CRON_JOB="*/5 * * * * ${WATCHDOG_SCRIPT} >/dev/null 2>&1"
(crontab -l 2>/dev/null | grep -Fv "${WATCHDOG_SCRIPT}" ; echo "${CRON_JOB}") | crontab -

# 6. Configure UFW firewall
echo "[6/6] Configuring UFW firewall rules for UDP 24699 and TCP 8080..."
ufw allow 24699/udp comment 'TruckRoadMP Multiplayer Game UDP' || true
ufw allow 8080/tcp comment 'TruckRoadMP Web Status & Auth API' || true

echo "=========================================================="
echo " [SUCCESS] TruckRoadMP Server Watchdog & Backups Configured!"
echo " "
echo " Next steps:"
echo " 1. Compile or copy your 'truckroad-server' binary to: ${SERVER_INSTALL_DIR}/truckroad-server"
echo " 2. Run: systemctl start truckroad-server.service"
echo " 3. Check status: systemctl status truckroad-server.service"
echo " 4. View live logs: journalctl -u truckroad-server.service -f"
echo " 5. Watchdog log: tail -f /var/log/truckroad_watchdog.log"
echo "=========================================================="
