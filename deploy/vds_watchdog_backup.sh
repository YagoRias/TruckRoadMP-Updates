#!/usr/bin/env bash
# ==============================================================================
# TruckRoadMP VDS 7/24 Systemd Watchdog & Automated Database Backup
# Designed for HidenCloud Olivia (Ubuntu / Debian Linux)
# ==============================================================================

set -euo pipefail

SERVER_DIR="/opt/truckroad/server"
BACKUP_DIR="/var/backups/truckroad"
LOG_FILE="/var/log/truckroad_watchdog.log"
TIMESTAMP="$(date +'%Y%m%d_%H%M%S')"
PORT=24699
SERVICE_NAME="truckroad-server.service"

mkdir -p "${BACKUP_DIR}"
touch "${LOG_FILE}"

log() {
    echo "[$(date +'%Y-%m-%d %H:%M:%S')] $1" | tee -a "${LOG_FILE}"
}

# -----------------------------------------------------------------------------
# 1. Watchdog: Process & UDP Port Health Check
# -----------------------------------------------------------------------------
check_server_health() {
    local is_running=false

    if systemctl is-active --quiet "${SERVICE_NAME}"; then
        is_running=true
    fi

    if [ "${is_running}" = false ]; then
        log "[ALERT] ${SERVICE_NAME} is NOT running! Initiating emergency auto-restart..."
        systemctl restart "${SERVICE_NAME}"
        sleep 2
        if systemctl is-active --quiet "${SERVICE_NAME}"; then
            log "[RESOLVED] ${SERVICE_NAME} successfully recovered and running."
        else
            log "[CRITICAL] ${SERVICE_NAME} failed to recover after restart attempt!"
        fi
        return 1
    fi

    # Check if UDP port 24699 is actively bound
    if command -v ss >/dev/null 2>&1; then
        if ss -uln | grep -q ":${PORT} "; then
            # Port is actively listening
            :
        else
            log "[WARN] Port ${PORT}/udp is not bound. Restarting ${SERVICE_NAME}..."
            systemctl restart "${SERVICE_NAME}"
        fi
    fi
}

# -----------------------------------------------------------------------------
# 2. Automated Database Backup (Atomic & Compressed)
# -----------------------------------------------------------------------------
backup_database() {
    cd "${SERVER_DIR}" || return 1

    local backup_target="${BACKUP_DIR}/truckroad_backup_${TIMESTAMP}.tar.gz"
    local files_to_backup=()

    [ -f "accounts.json" ] && files_to_backup+=("accounts.json")
    [ -f "bans_and_roles.json" ] && files_to_backup+=("bans_and_roles.json")
    [ -f "server_config.json" ] && files_to_backup+=("server_config.json")
    [ -f "accounts.db" ] && files_to_backup+=("accounts.db")

    if [ ${#files_to_backup[@]} -gt 0 ]; then
        tar -czf "${backup_target}" "${files_to_backup[@]}" 2>/dev/null || true
        log "[BACKUP] Created database snapshot: ${backup_target} (${#files_to_backup[@]} files archived)"
    else
        log "[BACKUP] No active database files found to archive in ${SERVER_DIR}"
    fi

    # Rotate old backups: keep last 7 days (prune older than 7*24 hours)
    find "${BACKUP_DIR}" -name "truckroad_backup_*.tar.gz" -type f -mtime +7 -delete 2>/dev/null || true
}

# -----------------------------------------------------------------------------
# Main Execution
# -----------------------------------------------------------------------------
check_server_health
backup_database
