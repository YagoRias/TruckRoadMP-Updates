// TruckRoadMP - Secure Ephemeral Session Ticket Manager
// Generates single-use, 60-second cryptographic launch tickets to isolate real user credentials from the game memory space.

const crypto = require('crypto');
const os = require('os');
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const activeTickets = new Map(); // ticketId -> { userId, steamId64, username, createdAt, expiresAt }
const TICKET_TTL_MS = 60 * 1000; // 60 seconds

function findRustAuthExe() {
  if (process.env.TRUCKROAD_AUTH_EXE && fs.existsSync(process.env.TRUCKROAD_AUTH_EXE)) {
    return path.resolve(process.env.TRUCKROAD_AUTH_EXE);
  }

  const searchStarts = [
    __dirname,
    process.cwd(),
    process.execPath ? path.dirname(process.execPath) : null
  ];

  for (const start of searchStarts) {
    if (!start) continue;
    let cur = path.resolve(start);
    for (let i = 0; i < 7; i++) {
      const candidates = [
        path.join(cur, 'bin', 'truckroad-auth.exe'),
        path.join(cur, 'truckroad-auth.exe'),
        path.join(cur, 'target', 'release', 'truckroad-auth.exe'),
        path.join(cur, 'resources', 'bin', 'truckroad-auth.exe')
      ];
      for (const c of candidates) {
        try {
          if (fs.existsSync(c)) return path.resolve(c);
        } catch (_) {}
      }
      const parent = path.dirname(cur);
      if (parent === cur) break;
      cur = parent;
    }
  }
  return null;
}

function createLaunchTicket(user) {
  pruneExpiredTickets();

  const steamId = String(user.steamId64 || user.steamId || '76561198000000000');
  const username = String(user.username || 'Driver');
  const now = Math.floor(Date.now() / 1000);

  const rustAuth = findRustAuthExe();
  if (!rustAuth) {
    console.error('[Security Error] truckroad-auth.exe native security engine could not be found!');
    throw new Error('TruckRoadMP Rust Güvenlik Çekirdeği (truckroad-auth.exe) bulunamadı! Lütfen dosyaları doğrulayın.');
  }

  let ticketId = null;
  try {
    const out = execFileSync(rustAuth, ['create-ticket', '--steam-id', steamId, '--username', username], {
      encoding: 'utf8',
      timeout: 3000,
      windowsHide: true
    });
    const parsed = JSON.parse(out.trim());
    if (parsed && parsed.ticket) {
      ticketId = parsed.ticket;
    }
  } catch (e) {
    console.error('[Security Error] Failed to generate cryptographic launch ticket via truckroad-auth.exe:', e);
    throw new Error('Oturum bileti oluşturulamadı: ' + (e.message || e));
  }

  if (!ticketId) {
    throw new Error('Rust güvenlik çekirdeğinden geçerli bilet alınamadı.');
  }

  const ticketPayload = {
    ticketId,
    userId: user.id || user.username,
    username: user.username,
    displayName: user.displayName || user.username,
    steamId64: String(steamId),
    createdAt: now * 1000,
    expiresAt: now * 1000 + TICKET_TTL_MS
  };

  activeTickets.set(ticketId, ticketPayload);
  return ticketPayload;
}

function validateAndConsumeTicket(ticketId) {
  pruneExpiredTickets();
  const ticket = activeTickets.get(ticketId);
  if (!ticket) return { valid: false, reason: 'Ticket bulunamadı veya süresi dolmuş.' };

  activeTickets.delete(ticketId); // Single-use consumption
  return { valid: true, ticket };
}

function pruneExpiredTickets() {
  const now = Date.now();
  for (const [id, data] of activeTickets.entries()) {
    if (now > data.expiresAt) {
      activeTickets.delete(id);
    }
  }
}

module.exports = {
  createLaunchTicket,
  validateAndConsumeTicket
};
