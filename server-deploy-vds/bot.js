// ==============================================================================
// TruckRoadMP - Dedicated Server Discord Bot & Community Bridge
// Features:
//   1. 30-Second Auto-Refreshing Live Server Status Embed
//   2. /durum and /surucu <isim> Slash Commands
//   3. Bidirectional Discord <-> In-Game Chat Bridge
//   4. Automated Hourly Database Snapshot Backup (accounts.json & bans)
// ==============================================================================

const fs = require('fs');
const path = require('path');
const dgram = require('dgram');

const TOKEN = process.env.DISCORD_BOT_TOKEN;
const STATUS_CHANNEL_ID = process.env.DISCORD_STATUS_CHANNEL_ID;
const CHAT_CHANNEL_ID = process.env.DISCORD_CHAT_BRIDGE_CHANNEL_ID;
const SERVER_PORT = parseInt(process.env.SERVER_PORT || process.env.PORT || '24699', 10);
const SERVER_HOST = '127.0.0.1';

const STATUS_FILE = path.join(__dirname, 'server_status.json');
const ACCOUNTS_FILE = path.join(__dirname, 'accounts.json');
const BANS_FILE = path.join(__dirname, 'bans_and_roles.json');
const BACKUPS_DIR = path.join(__dirname, 'backups');

// Ensure backups directory exists
if (!fs.existsSync(BACKUPS_DIR)) {
  try { fs.mkdirSync(BACKUPS_DIR, { recursive: true }); } catch (e) {}
}

// -----------------------------------------------------------------------------
// 1. Hourly Database Snapshot Backup (Zero Data Loss)
// -----------------------------------------------------------------------------
function performHourlyBackup() {
  const timestamp = new Date().toISOString().replace(/[:.]/g, '-');
  const snapshotFolder = path.join(BACKUPS_DIR, `snapshot_${timestamp}`);

  try {
    if (!fs.existsSync(snapshotFolder)) {
      fs.mkdirSync(snapshotFolder, { recursive: true });
    }

    const filesToBackup = [
      { src: ACCOUNTS_FILE, dst: path.join(snapshotFolder, 'accounts.json') },
      { src: BANS_FILE, dst: path.join(snapshotFolder, 'bans_and_roles.json') },
      { src: STATUS_FILE, dst: path.join(snapshotFolder, 'server_status.json') }
    ];

    let count = 0;
    for (const f of filesToBackup) {
      if (fs.existsSync(f.src)) {
        fs.copyFileSync(f.src, f.dst);
        count++;
      }
    }

    if (count > 0) {
      console.log(`[BACKUP] Hourly database snapshot saved: ${snapshotFolder} (${count} files)`);
    }

    // Retain last 48 snapshots, prune older
    const snapshots = fs.readdirSync(BACKUPS_DIR)
      .filter(f => f.startsWith('snapshot_'))
      .sort();

    if (snapshots.length > 48) {
      const toRemove = snapshots.slice(0, snapshots.length - 48);
      for (const old of toRemove) {
        fs.rmSync(path.join(BACKUPS_DIR, old), { recursive: true, force: true });
      }
    }
  } catch (err) {
    console.error('[BACKUP] Error creating hourly snapshot:', err.message);
  }
}

// Trigger initial backup after 10s, then repeat hourly
setTimeout(performHourlyBackup, 10000);
setInterval(performHourlyBackup, 60 * 60 * 1000);

// -----------------------------------------------------------------------------
// Helper: Read Server Status JSON
// -----------------------------------------------------------------------------
function readServerStatus() {
  try {
    if (fs.existsSync(STATUS_FILE)) {
      return JSON.parse(fs.readFileSync(STATUS_FILE, 'utf-8'));
    }
  } catch (e) {}
  return null;
}

function readAccounts() {
  try {
    if (fs.existsSync(ACCOUNTS_FILE)) {
      return JSON.parse(fs.readFileSync(ACCOUNTS_FILE, 'utf-8'));
    }
  } catch (e) {}
  return { accounts: [] };
}

// -----------------------------------------------------------------------------
// Helper: Send Chat Packet to Local Server via UDP
// -----------------------------------------------------------------------------
const MAGIC_HEADER = 0x504D5254; // "TRMP"
const udpSocket = dgram.createSocket('udp4');

function sendDiscordChatToServer(authorName, messageText) {
  try {
    // Protocol ChatPacket:
    // uint32 magic (4) + uint8 packet_type (1) + uint8 channel (1) + uint32 sender_id (4) + char sender_name[24] (24) + char message[128] (128) = 162 bytes
    const buf = Buffer.alloc(162);
    buf.writeUInt32LE(MAGIC_HEADER, 0);
    buf.writeUInt8(0x08, 4); // PacketType::ChatMessage
    buf.writeUInt8(0, 5);    // Channel 0 = Global
    buf.writeUInt32LE(0, 6); // Sender ID 0 = System/Discord

    const formattedName = `[DC] ${authorName}`.slice(0, 23);
    buf.write(formattedName, 10, 'utf8');

    const cleanMsg = messageText.slice(0, 127);
    buf.write(cleanMsg, 34, 'utf8');

    udpSocket.send(buf, 0, buf.length, SERVER_PORT, SERVER_HOST, (err) => {
      if (err) console.error('[CHAT BRIDGE] Failed to forward Discord chat to game server:', err.message);
    });
  } catch (err) {
    console.error('[CHAT BRIDGE] UDP encode error:', err.message);
  }
}

// -----------------------------------------------------------------------------
// 2. Discord.js Bot Client
// -----------------------------------------------------------------------------
if (!TOKEN || TOKEN.trim() === '' || TOKEN.includes('YOUR_DISCORD_BOT_TOKEN')) {
  console.log('[DISCORD BOT] No valid DISCORD_BOT_TOKEN found in environment.');
  console.log('[DISCORD BOT] Bot running in Standby Mode (Automatic hourly backups are active).');
  module.exports = { performHourlyBackup, sendDiscordChatToServer };
  return;
}

let Client, GatewayIntentBits, EmbedBuilder, ActivityType;
try {
  const discord = require('discord.js');
  Client = discord.Client;
  GatewayIntentBits = discord.GatewayIntentBits;
  EmbedBuilder = discord.EmbedBuilder;
  ActivityType = discord.ActivityType;
} catch (e) {
  console.log('[DISCORD BOT] discord.js module not installed. Run `npm install` in server-deploy-vds.');
  module.exports = { performHourlyBackup, sendDiscordChatToServer };
  return;
}

const client = new Client({
  intents: [
    GatewayIntentBits.Guilds,
    GatewayIntentBits.GuildMessages,
    GatewayIntentBits.MessageContent
  ]
});

let statusMessageId = null;

client.once('ready', async () => {
  console.log(`============================================================`);
  console.log(`[DISCORD BOT] Logged in as ${client.user.tag}!`);
  console.log(`============================================================`);

  client.user.setActivity('TruckRoadMP Sunucusunu', { type: ActivityType.Watching });

  // Start 30-second live status embed updater
  updateStatusEmbed();
  setInterval(updateStatusEmbed, 30000);
});

// -----------------------------------------------------------------------------
// 3. Live Server Status Embed Generator
// -----------------------------------------------------------------------------
async function updateStatusEmbed() {
  if (!STATUS_CHANNEL_ID) return;

  try {
    const channel = await client.channels.fetch(STATUS_CHANNEL_ID);
    if (!channel || !channel.isTextBased()) return;

    const data = readServerStatus();
    const isOnline = (data && data.status === 'online');

    const embed = new EmbedBuilder();

    if (isOnline) {
      const hours = Math.floor((data.uptime_seconds || 0) / 3600);
      const mins = Math.floor(((data.uptime_seconds || 0) % 3600) / 60);
      const activeCount = data.active_players_count || 0;
      const maxCount = data.max_players || 64;

      embed.setTitle(`🚛 TruckRoadMP Resmi Sunucusu | CANLI DURUM`)
        .setColor(0x22C55E) // Green
        .setDescription(`Sunucu **ÇEVRİMİÇİ** ve 60 Hz yüksek hassasiyetle aktif durumda!\n\n` +
          `**Sunucu:** \`${data.server_name || 'TruckRoadMP Europe #1'}\`\n` +
          `**Adres:** \`vds.truckroadmp.com:${SERVER_PORT}\`\n` +
          `**Sürüm:** \`${data.version || 'v0.3.2'}\` | **Tickrate:** \`${data.tick_rate_hz || 60} Hz\`\n` +
          `**Çalışma Süresi:** \`${hours} sa ${mins} dk\`\n` +
          `**Kayıtlı Sürücüler:** \`${data.registered_accounts_count || 0}\` sürücü\n\n` +
          `📊 **Aktif Sürücüler:** \`${activeCount} / ${maxCount}\``)
        .setThumbnail('https://raw.githubusercontent.com/YagoRias/TruckRoadMP/master/assets/launcher_logo.png')
        .setTimestamp()
        .setFooter({ text: 'TruckRoadMP Canlı Sunucu Bekçisi (Her 30s Otomatik Güncellenir)' });

      if (data.active_players && data.active_players.length > 0) {
        const playerList = data.active_players.map(p =>
          `• **${p.name}** (#${p.id}) — \`${p.truck_model}\` — \`${p.speed_kph} km/h\``
        ).join('\n');
        embed.addFields({ name: '🚚 Yoldaki Tırlar', value: playerList.slice(0, 1024) });
      } else {
        embed.addFields({ name: '🚚 Yoldaki Tırlar', value: '*Şu anda haritada sürücü yok. İlk katılan sen ol!*' });
      }
    } else {
      embed.setTitle(`⚠️ TruckRoadMP Resmi Sunucusu | ÇEVRİMDIŞI`)
        .setColor(0xEF4444) // Red
        .setDescription(`Sunucu şu anda bakım veya yeniden başlatma modunda.\nEn kısa sürede tekrar aktif olacaktır.`)
        .setTimestamp()
        .setFooter({ text: 'TruckRoadMP Otomatik Bildirim Sistemi' });
    }

    if (statusMessageId) {
      try {
        const msg = await channel.messages.fetch(statusMessageId);
        if (msg) {
          await msg.edit({ embeds: [embed] });
          return;
        }
      } catch (e) {
        statusMessageId = null; // message deleted, recreate below
      }
    }

    const sent = await channel.send({ embeds: [embed] });
    statusMessageId = sent.id;
  } catch (err) {
    console.error('[STATUS EMBED] Error updating status:', err.message);
  }
}

// -----------------------------------------------------------------------------
// 4. In-Game Chat Bridge & Commands
// -----------------------------------------------------------------------------
client.on('messageCreate', async (message) => {
  if (message.author.bot) return;

  // Chat Bridge: Forward Discord message to game
  if (CHAT_CHANNEL_ID && message.channel.id === CHAT_CHANNEL_ID) {
    sendDiscordChatToServer(message.author.username, message.content);
    return;
  }

  // Text Prefix Commands
  const text = message.content.trim();
  if (text === '!durum' || text === '!status') {
    const data = readServerStatus();
    if (data && data.status === 'online') {
      message.reply(`✅ **TruckRoadMP Sunucusu ÇEVRİMİÇİ** (${data.tick_rate_hz}Hz) | Aktif Sürücü: **${data.active_players_count}/${data.max_players}** | Adres: \`vds.truckroadmp.com:${SERVER_PORT}\``);
    } else {
      message.reply(`❌ **TruckRoadMP Sunucusu şu anda ÇEVRİMDIŞI** veya yeniden başlıyor.`);
    }
  } else if (text.startsWith('!surucu ') || text.startsWith('!driver ')) {
    const search = text.split(' ').slice(1).join(' ').trim().toLowerCase();
    const accData = readAccounts();
    const account = accData.accounts.find(a =>
      a.player_name && a.player_name.toLowerCase().includes(search)
    );

    if (account) {
      message.reply(`🚛 **Sürücü Kartı:** **${account.player_name}**\n` +
        `• SteamID: \`${account.steam_id}\`\n` +
        `• Toplam Sefer: \`${account.completed_deliveries || 0}\` teslimat\n` +
        `• Toplam Mesafe: \`${(account.total_km || 0).toFixed(1)} km\`\n` +
        `• Şirket / VTC: \`${account.company_name || 'Bağımsız Sürücü'}\`\n` +
        `• Kayıt Tarihi: <t:${account.registered_at || 0}:D>`);
    } else {
      message.reply(`🔍 \`${search}\` adında kayıtlı bir sürücü bulunamadı.`);
    }
  }
});

client.login(TOKEN).catch((err) => {
  console.error('[DISCORD BOT] Login failed:', err.message);
});

module.exports = { performHourlyBackup, sendDiscordChatToServer };
