// TruckRoadMP - Secure Ephemeral Session Ticket Manager
// Generates single-use, 60-second launch tickets to isolate real user credentials from the game memory space.

const crypto = require('crypto');

const activeTickets = new Map(); // ticketId -> { userId, steamId64, username, createdAt, expiresAt }
const TICKET_TTL_MS = 60 * 1000; // 60 seconds

function createLaunchTicket(user) {
  pruneExpiredTickets();

  const randomBytes = crypto.randomBytes(24).toString('hex');
  const now = Date.now();
  const ticketId = `TRMP_TICKET_${randomBytes}_${now}`;

  const ticketPayload = {
    ticketId,
    userId: user.id || user.username,
    username: user.username,
    displayName: user.displayName || user.username,
    steamId64: user.steamId64 || null,
    createdAt: now,
    expiresAt: now + TICKET_TTL_MS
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
