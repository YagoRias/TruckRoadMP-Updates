// ==============================================================================
// TruckRoadMP - Dedicated Server Discord Bot, Community Bridge & Auto Setup
// Runs natively under Node.js alongside the dedicated game server
// ==============================================================================

const fs = require('fs');
const path = require('path');
const dgram = require('dgram');

// -----------------------------------------------------------------------------
// Auto-load Environment Variables / Fallback configs
// -----------------------------------------------------------------------------
const envPath = path.join(__dirname, '.env');
if (fs.existsSync(envPath)) {
  const lines = fs.readFileSync(envPath, 'utf-8').split('\n');
  for (const line of lines) {
    const match = line.match(/^\s*([\w.-]+)\s*=\s*(.*)?\s*$/);
    if (match) {
      const key = match[1];
      let val = (match[2] || '').trim();
      if ((val.startsWith('"') && val.endsWith('"')) || (val.startsWith("'") && val.endsWith("'"))) {
        val = val.slice(1, -1);
      }
      if (!process.env[key]) process.env[key] = val;
    }
  }
}

// GÜVENLİK: Discord bot token'ı düz metin olarak KODDA bulunmaz.
// Yalnızca .env dosyasından (veya ortam değişkeninden) okunur. Sabit bir
// fallback değeri token'ı kaynak koda gömerek tüm kopyalarda sızdırıyordu.
let TOKEN = process.env.DISCORD_BOT_TOKEN || '';
if (!TOKEN) {
  const rootCfgPath = path.join(__dirname, '..', 'discord_bot', 'config.json');
  if (fs.existsSync(rootCfgPath)) {
    try {
      const cfg = JSON.parse(fs.readFileSync(rootCfgPath, 'utf-8'));
      TOKEN = cfg.bot_token || '';
    } catch (e) {}
  }
}

let STATUS_CHANNEL_ID = process.env.DISCORD_STATUS_CHANNEL_ID || '1568857977794855032';
let CHAT_CHANNEL_ID = process.env.DISCORD_CHAT_BRIDGE_CHANNEL_ID || '1568857983260037232';
const SERVER_PORT = parseInt(process.env.SERVER_PORT || process.env.PORT || '24699', 10);
const SERVER_HOST = '127.0.0.1';

const STATUS_FILE = path.join(__dirname, 'server_status.json');
const ACCOUNTS_FILE = path.join(__dirname, 'accounts.json');
const BANS_FILE = path.join(__dirname, 'bans_and_roles.json');
const BACKUPS_DIR = path.join(__dirname, 'backups');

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

setTimeout(performHourlyBackup, 10000);
setInterval(performHourlyBackup, 60 * 60 * 1000);

// -----------------------------------------------------------------------------
// Helper: Read Server Status & Accounts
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
// UDP Chat Bridge to Local Game Server
// -----------------------------------------------------------------------------
const MAGIC_HEADER = 0x504D5254; // "TRMP"
const udpSocket = dgram.createSocket('udp4');

function sendDiscordChatToServer(authorName, messageText) {
  try {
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
// Discord.js v14 Client Setup
// -----------------------------------------------------------------------------
if (!TOKEN || TOKEN.trim() === '' || TOKEN.includes('YOUR_DISCORD_BOT_TOKEN')) {
  console.log('[DISCORD BOT] No valid DISCORD_BOT_TOKEN found in environment.');
  console.log('[DISCORD BOT] Running in Standby Mode (Automatic hourly backups are active).');
  module.exports = { performHourlyBackup, sendDiscordChatToServer };
  return;
}

const {
  Client,
  GatewayIntentBits,
  ActionRowBuilder,
  ButtonBuilder,
  ButtonStyle,
  StringSelectMenuBuilder,
  StringSelectMenuOptionBuilder,
  EmbedBuilder,
  PermissionsBitField,
  ChannelType,
  ActivityType
} = require('discord.js');

const client = new Client({
  intents: [
    GatewayIntentBits.Guilds,
    GatewayIntentBits.GuildMembers,
    GatewayIntentBits.GuildMessages,
    GatewayIntentBits.MessageContent,
    GatewayIntentBits.GuildVoiceStates
  ]
});

// Languages & Roles Configuration
const LANGUAGES = [
  { id: 'lang_tr', name: '🇹🇷 Türkçe', roleName: '🇹🇷 Türkçe', textChan: '🇹🇷・turkce-sohbet', voiceChan: '🔊 TR | Türkçe Ses', desc: 'Türkçe sohbet ve ses kanallarını açar.' },
  { id: 'lang_en', name: '🇬🇧 English', roleName: '🇬🇧 English', textChan: '🇬🇧・english-chat', voiceChan: '🔊 EN | English Voice', desc: 'Unlocks English chat and voice channels.' },
  { id: 'lang_de', name: '🇩🇪 Deutsch', roleName: '🇩🇪 Deutsch', textChan: '🇩🇪・deutsch-chat', voiceChan: '🔊 DE | Deutsch Voice', desc: 'Schaltet deutsche Text- und Sprachkanäle frei.' },
  { id: 'lang_fr', name: '🇫🇷 Français', roleName: '🇫🇷 Français', textChan: '🇫🇷・francais-chat', voiceChan: '🔊 FR | Français Voice', desc: 'Débloque les salons textuels et vocaux français.' },
  { id: 'lang_pl', name: '🇵🇱 Polski', roleName: '🇵🇱 Polski', textChan: '🇵🇱・polski-chat', voiceChan: '🔊 PL | Polski Voice', desc: 'Odblokowuje polskie kanały tekstowe i głosowe.' },
  { id: 'lang_ru', name: '🇷🇺 Русский', roleName: '🇷🇺 Русский', textChan: '🇷🇺・russkiy-chat', voiceChan: '🔊 RU | Русский Voice', desc: 'Открывает русские текстовые и голосовые каналы.' },
  { id: 'lang_es', name: '🇪🇸 Español', roleName: '🇪🇸 Español', textChan: '🇪🇸・espanol-chat', voiceChan: '🔊 ES | Español Voice', desc: 'Desbloquea canales de texto y voz en español.' }
];

const ROLE_HIERARCHY = [
  // --- Management ---
  { name: 'Founder', color: 0x2ECC71, hoist: true, admin: true },
  { name: 'Project Manager', color: 0x9B59B6, hoist: true, admin: true },
  { name: 'Lead Developer', color: 0x00BCD4, hoist: true, admin: true },
  { name: 'Developer', color: 0x1ABC9C, hoist: true, admin: false },
  { name: 'Media Manager', color: 0xFD79A8, hoist: true, admin: false },
  { name: 'Community Moderation Manager', color: 0xE67E22, hoist: true, admin: false },

  // --- Moderation & Trainers ---
  { name: 'Game Moderation Trainer', color: 0xD63031, hoist: true, admin: false },
  { name: 'Game Moderator', color: 0xFF4757, hoist: true, admin: false },
  { name: 'Game Moderator Trainee', color: 0xFF7675, hoist: true, admin: false },

  // --- Teams & Trainees ---
  { name: 'Discord Language Moderator', color: 0x3742FA, hoist: true, admin: false },
  { name: 'Support Team', color: 0x2ED573, hoist: true, admin: false },
  { name: 'Support Team Trainee', color: 0x7BED9F, hoist: true, admin: false },
  { name: 'Event Team', color: 0xF1C40F, hoist: true, admin: false },
  { name: 'Event Team Trainee', color: 0xFFA502, hoist: true, admin: false },
  { name: 'Media Team', color: 0xA55EEA, hoist: true, admin: false },
  { name: 'Translator', color: 0x1E90FF, hoist: true, admin: false },
  { name: 'Staff', color: 0x747D8C, hoist: false, admin: false },

  // --- VIP, Supporters & Partners ---
  { name: 'Patreon Supporter', color: 0xFF424D, hoist: true, admin: false },
  { name: 'Server Booster', color: 0xF47FFF, hoist: true, admin: false },
  { name: 'Creator', color: 0x9B59B6, hoist: true, admin: false },
  { name: 'Official Partner', color: 0xF39C12, hoist: true, admin: false },
  { name: 'Beta Tester', color: 0x70A1FF, hoist: true, admin: false },
  { name: 'Verified VTC Leader', color: 0x16A085, hoist: true, admin: false },
  { name: 'Verified Driver', color: 0x27AE60, hoist: true, admin: false },

  // --- Language Roles ---
  { name: '🇹🇷 Türkçe', color: 0xE74C3C, hoist: false, admin: false },
  { name: '🇬🇧 English', color: 0x3498DB, hoist: false, admin: false },
  { name: '🇩🇪 Deutsch', color: 0xF39C12, hoist: false, admin: false },
  { name: '🇫🇷 Français', color: 0x2980B9, hoist: false, admin: false },
  { name: '🇵🇱 Polski', color: 0xC0392B, hoist: false, admin: false },
  { name: '🇷🇺 Русский', color: 0x8E44AD, hoist: false, admin: false },
  { name: '🇪🇸 Español', color: 0xE67E22, hoist: false, admin: false },

  // --- Pings & Base ---
  { name: '🔔 Announcements Ping', color: 0x95A5A6, hoist: false, admin: false },
  { name: '🎉 Events Ping', color: 0xF1C40F, hoist: false, admin: false },
  { name: '🔄 Updates Ping', color: 0x3498DB, hoist: false, admin: false },
  { name: '👤 Member / Sürücü', color: 0xBDC3C7, hoist: false, admin: false },
  { name: '🤖 Bots', color: 0x7289DA, hoist: true, admin: false }
];

const STAFF_ROLE_NAMES = new Set([
  'Founder', 'Project Manager', 'Lead Developer', 'Developer',
  'Media Manager', 'Community Moderation Manager', 'Game Moderation Trainer',
  'Game Moderator', 'Game Moderator Trainee', 'Discord Language Moderator',
  'Support Team', 'Support Team Trainee', 'Event Team', 'Event Team Trainee',
  'Media Team', 'Translator', 'Staff'
]);

let statusMessageId = null;

// Helper function to build the language selection component
function buildLanguageRow() {
  const selectMenu = new StringSelectMenuBuilder()
    .setCustomId('truckroadmp:language_multiselect')
    .setPlaceholder('🌍 Dillerinizi seçin / Choose your languages... (Çoklu seçim)')
    .setMinValues(0)
    .setMaxValues(LANGUAGES.length);

  for (const lang of LANGUAGES) {
    const [emoji, label] = lang.name.split(' ');
    selectMenu.addOptions(
      new StringSelectMenuOptionBuilder()
        .setLabel(label || lang.name)
        .setValue(lang.id)
        .setEmoji(emoji)
        .setDescription(lang.desc)
    );
  }

  return new ActionRowBuilder().addComponents(selectMenu);
}

// -----------------------------------------------------------------------------
// Client Ready Event
// -----------------------------------------------------------------------------
client.once('clientReady', async () => {
  console.log(`============================================================`);
  console.log(`[DISCORD BOT] Logged in as ${client.user.tag}!`);
  console.log(`[DISCORD BOT] Connected Guilds: ${client.guilds.cache.map(g => g.name).join(', ') || 'None'}`);
  console.log(`============================================================`);

  client.user.setActivity('TruckRoadMP Community | !setup', { type: ActivityType.Watching });

  // Auto-discover status channel if not explicitly set
  if (!STATUS_CHANNEL_ID) {
    for (const guild of client.guilds.cache.values()) {
      const ch = guild.channels.cache.find(c => c.name.includes('server-status'));
      if (ch) {
        STATUS_CHANNEL_ID = ch.id;
        console.log(`[DISCORD BOT] Auto-detected Server Status Channel: #${ch.name} (${ch.id})`);
        break;
      }
    }
  }

  updateStatusEmbed();
  setInterval(updateStatusEmbed, 30000);
});

// -----------------------------------------------------------------------------
// Live Server Status Embed Generator (30s)
// -----------------------------------------------------------------------------
async function updateStatusEmbed() {
  if (!STATUS_CHANNEL_ID) return;

  try {
    const channel = await client.channels.fetch(STATUS_CHANNEL_ID).catch(() => null);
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
        .setColor(0x22C55E)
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
        .setColor(0xEF4444)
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
        statusMessageId = null;
      }
    }

    const sent = await channel.send({ embeds: [embed] });
    statusMessageId = sent.id;
  } catch (err) {
    console.error('[STATUS EMBED] Error updating status:', err.message);
  }
}

// -----------------------------------------------------------------------------
// Message Handling & Anti-Spam Honeypot
// -----------------------------------------------------------------------------
client.on('messageCreate', async (message) => {
  if (message.author.bot || !message.guild) return;

  // 1. Honeypot Channel Watcher (# ⚠️・dont-write-here)
  if (message.channel.name && message.channel.name.includes('dont-write-here')) {
    const isStaff = (
      message.member?.permissions.has(PermissionsBitField.Flags.Administrator) ||
      message.guild.ownerId === message.author.id ||
      message.member?.roles.cache.some(r => STAFF_ROLE_NAMES.has(r.name))
    );

    if (!isStaff) {
      try { await message.delete(); } catch (e) {}

      try {
        if (message.member?.moderatable) {
          await message.member.timeout(60 * 60 * 1000, 'Yasaklı kanala (#dont-write-here) mesaj gönderdi.');
        }
      } catch (e) {}

      const modLogCh = message.guild.channels.cache.find(c => c.name.includes('moderation-logs'));
      if (modLogCh && modLogCh.isTextBased()) {
        const logEmbed = new EmbedBuilder()
          .setTitle('🚨 Otomatik Moderasyon Tetiklendi (Honeypot)')
          .setDescription(`**Kullanıcı:** <@${message.author.id}> (\`${message.author.id}\`)\n` +
            `**Kanal:** <#${message.channel.id}>\n` +
            `**İşlem:** Mesaj silindi ve 1 saat zaman aşımı uygulandı.\n` +
            `**İçerik:** \`\`\`${message.content.slice(0, 500)}\`\`\``)
          .setColor(0xE74C3C);
        modLogCh.send({ embeds: [logEmbed] }).catch(() => {});
      }

      try {
        await message.author.send(`⚠️ **${message.guild.name} Uyarı:** \`# ⚠️・dont-write-here\` kanalına mesaj gönderdiğiniz için mesajınız silindi ve geçici ceza uygulandı.`);
      } catch (e) {}
      return;
    }
  }

  // 2. Chat Bridge Forwarding
  if (CHAT_CHANNEL_ID && message.channel.id === CHAT_CHANNEL_ID) {
    sendDiscordChatToServer(message.author.username, message.content);
    return;
  }

  const text = message.content.trim();

  // 3. Setup Command (!setup)
  if (text === '!setup') {
    if (!message.member?.permissions.has(PermissionsBitField.Flags.Administrator)) {
      return message.reply('❌ Bu komutu yalnızca **Yönetici (Administrator)** yetkisine sahip kullanıcılar çalıştırabilir!');
    }

    const confirmEmbed = new EmbedBuilder()
      .setTitle('⚠️ TruckRoadMP Sunucu Kurulum Sihirbazı (Node.js)')
      .setDescription(
        '**DİKKAT! Bu işlem geri alınamaz!**\n\n' +
        'Aşağıdaki işlemler gerçekleştirilecektir:\n' +
        '1. 🗑️ Botun silebildiği tüm eski kanallar ve kategoriler silinecektir.\n' +
        '2. 🎭 Botun yetkisinin yettiği tüm eski roller temizlenecektir.\n' +
        '3. 👑 Eksiksiz TrucklineMP rol hiyerarşisi (Founder, PM, Dev, Moderator, Trainee, vb.) kurulacaktır.\n' +
        '4. 📂 Özel emojili ve estetik kategoriler, kanallar ve ses odaları açılacaktır.\n' +
        '5. 🌍 Çoklu seçimli İnteraktif Dil Paneli (`#select-language`) gönderilecektir.\n' +
        '6. ⚠️ Otomatik moderasyonlu honeypot (`#dont-write-here`) kanalı kurulacaktır.\n\n' +
        'Devam etmek istiyor musunuz?'
      )
      .setColor(0xE67E22);

    const row = new ActionRowBuilder().addComponents(
      new ButtonBuilder()
        .setCustomId('confirm_setup')
        .setLabel('💥 Evet, Sunucuyu Sıfırla ve Kur!')
        .setStyle(ButtonStyle.Danger),
      new ButtonBuilder()
        .setCustomId('cancel_setup')
        .setLabel('İptal Et')
        .setStyle(ButtonStyle.Secondary)
    );

    return message.reply({ embeds: [confirmEmbed], components: [row] });
  }

  // 4. Manual Language Panel Command (!language_panel)
  if (text === '!language_panel') {
    if (!message.member?.permissions.has(PermissionsBitField.Flags.Administrator)) return;
    const langEmbed = new EmbedBuilder()
      .setTitle('🌍 Language Selection / Dil Seçimi')
      .setDescription(
        'Select your preferred language(s) below to unlock dedicated language text and voice channels!\n' +
        'You can choose **multiple languages** from the dropdown menu.\n\n' +
        'Aşağıdaki menüden dillerinizi seçerek kendi dilinize özel sohbet ve ses odalarına erişebilirsiniz.\n' +
        '**Birden fazla dil seçebilirsiniz!**\n\n' +
        '🇹🇷 **Türkçe** • 🇬🇧 **English** • 🇩🇪 **Deutsch** • 🇫🇷 **Français**\n' +
        '🇵🇱 **Polski** • 🇷🇺 **Русский** • 🇪🇸 **Español**'
      )
      .setColor(0x3498DB)
      .setFooter({ text: 'Dilediğiniz zaman tekrar seçim yaparak dillerinizi güncelleyebilirsiniz.' });

    return message.channel.send({ embeds: [langEmbed], components: [buildLanguageRow()] });
  }

  // 5. Status / Info Commands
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

// -----------------------------------------------------------------------------
// Interaction Handling (Buttons & Multi-Select Language Menu)
// -----------------------------------------------------------------------------
client.on('interactionCreate', async (interaction) => {
  // A. Setup Confirmation Button
  if (interaction.isButton()) {
    if (interaction.customId === 'cancel_setup') {
      return interaction.update({ content: '🛑 **Kurulum işlemi iptal edildi.**', embeds: [], components: [] });
    }

    if (interaction.customId === 'confirm_setup') {
      if (!interaction.member?.permissions.has(PermissionsBitField.Flags.Administrator)) {
        return interaction.reply({ content: 'Bu butona yalnızca yöneticiler tıklayabilir!', ephemeral: true });
      }

      await interaction.update({ content: '🔄 **Kurulum onaylandı! Sunucu sıfırlanıyor ve yapılandırılıyor... Lütfen bekleyin.**', embeds: [], components: [] });

      const guild = interaction.guild;
      const statusChannel = interaction.channel;

      try {
        await executeServerSetup(guild, statusChannel);
      } catch (err) {
        console.error('[SETUP ERROR]', err);
        statusChannel.send(`❌ **Kurulum sırasında bir hata oluştu:** ${err.message}`).catch(() => {});
      }
    }
  }

  // B. Language Multi-Select Menu
  if (interaction.isStringSelectMenu() && interaction.customId === 'truckroadmp:language_multiselect') {
    const guild = interaction.guild;
    const member = interaction.member;
    if (!guild || !member) return;

    const selectedValues = new Set(interaction.values);
    const addedRoles = [];
    const removedRoles = [];

    for (const lang of LANGUAGES) {
      const role = guild.roles.cache.find(r => r.name === lang.roleName);
      if (!role) continue;

      if (selectedValues.has(lang.id)) {
        if (!member.roles.cache.has(role.id)) {
          await member.roles.add(role, 'Language Selection').catch(() => {});
          addedRoles.push(lang.name);
        }
      } else {
        if (member.roles.cache.has(role.id)) {
          await member.roles.remove(role, 'Language Deselection').catch(() => {});
          removedRoles.push(lang.name);
        }
      }
    }

    // Auto-verify base Member role
    const memberRole = guild.roles.cache.find(r => r.name.includes('Member / Sürücü'));
    if (memberRole && !member.roles.cache.has(memberRole.id)) {
      await member.roles.add(memberRole, 'Auto-verified Driver Member').catch(() => {});
    }

    const descParts = [];
    if (addedRoles.length > 0) descParts.push(`🟢 **Eklenen Diller:** ${addedRoles.join(', ')}`);
    if (removedRoles.length > 0) descParts.push(`🔴 **Kaldırılan Diller:** ${removedRoles.join(', ')}`);
    if (addedRoles.length === 0 && removedRoles.length === 0) descParts.push('ℹ️ Dil tercihlerinizde herhangi bir değişiklik yapılmadı.');

    const respEmbed = new EmbedBuilder()
      .setTitle('🌍 Dil Tercihleri Güncellendi / Languages Updated')
      .setDescription(descParts.join('\n') + '\n\nSeçtiğiniz dillere ait kanallar sol menüde açılmıştır! 🎉')
      .setColor(0x3498DB);

    return interaction.reply({ embeds: [respEmbed], ephemeral: true });
  }
});

// -----------------------------------------------------------------------------
// Complete Server Setup Engine
// -----------------------------------------------------------------------------
async function executeServerSetup(guild, setupChannel) {
  console.log(`[SETUP] Starting full server build for: ${guild.name}`);

  const botMember = await guild.members.fetchMe();
  const botTopRole = botMember.roles.highest;

  // 1. Wipe Old Roles
  console.log('[SETUP] Wiping old roles...');
  const roles = await guild.roles.fetch();
  for (const role of roles.values()) {
    if (role.name === '@everyone' || role.name === 'Nitro Booster' || role.managed) continue;
    if (role.position < botTopRole.position) {
      try {
        await role.delete('TruckRoadMP Setup Wipe');
        await new Promise(r => setTimeout(r, 250));
      } catch (e) {}
    }
  }

  // 2. Create Roles Hierarchy (Bottom to Top)
  console.log('[SETUP] Creating new roles...');
  const createdRoles = new Map();

  for (const rData of [...ROLE_HIERARCHY].reverse()) {
    try {
      const perms = rData.admin ? PermissionsBitField.Flags.Administrator : PermissionsBitField.Default;
      const created = await guild.roles.create({
        name: rData.name,
        color: rData.color,
        hoist: rData.hoist,
        mentionable: true,
        permissions: perms,
        reason: 'TruckRoadMP Role Setup'
      });
      createdRoles.set(rData.name, created);
      await new Promise(r => setTimeout(r, 300));
    } catch (e) {
      console.error(`[SETUP] Could not create role ${rData.name}:`, e.message);
    }
  }

  // Explicitly ensure exact role positions (Founder at top, Bots at bottom)
  console.log('[SETUP] Reordering roles to exact hierarchy positions...');
  const reversedHierarchy = [...ROLE_HIERARCHY].reverse();
  let targetPos = 1;
  for (const rData of reversedHierarchy) {
    const role = createdRoles.get(rData.name);
    if (role && !role.managed && role.name !== '@everyone') {
      try {
        await role.setPosition(targetPos);
        await new Promise(r => setTimeout(r, 200));
      } catch (e) {}
      targetPos++;
    }
  }

  const getRole = (name) => createdRoles.get(name) || guild.roles.cache.find(r => r.name === name);

  const staffRoles = [
    getRole('Founder'),
    getRole('Project Manager'),
    getRole('Lead Developer'),
    getRole('Developer'),
    getRole('Media Manager'),
    getRole('Community Moderation Manager'),
    getRole('Game Moderation Trainer'),
    getRole('Game Moderator'),
    getRole('Game Moderator Trainee'),
    getRole('Discord Language Moderator'),
    getRole('Support Team'),
    getRole('Support Team Trainee'),
    getRole('Event Team'),
    getRole('Event Team Trainee'),
    getRole('Media Team'),
    getRole('Translator'),
    getRole('Staff')
  ].filter(Boolean);

  // 3. Wipe Old Channels
  console.log('[SETUP] Wiping old channels...');
  const channels = await guild.channels.fetch();
  for (const ch of channels.values()) {
    if (!ch || ch.id === setupChannel.id) continue;
    try {
      await ch.delete('TruckRoadMP Channel Wipe');
      await new Promise(r => setTimeout(r, 250));
    } catch (e) {}
  }

  // Permission Helpers
  const everyone = guild.roles.everyone;
  const roEveryone = [
    { id: everyone.id, deny: [PermissionsBitField.Flags.SendMessages], allow: [PermissionsBitField.Flags.ViewChannel, PermissionsBitField.Flags.ReadMessageHistory] }
  ];

  const staffOnlyOverwrites = [
    { id: everyone.id, deny: [PermissionsBitField.Flags.ViewChannel] },
    ...staffRoles.map(role => ({
      id: role.id,
      allow: [PermissionsBitField.Flags.ViewChannel, PermissionsBitField.Flags.SendMessages, PermissionsBitField.Flags.ManageMessages]
    }))
  ];

  // 4. Build Categories and Channels
  console.log('[SETUP] Creating categories and channels...');

  // Cat 1: Information
  const catInfo = await guild.channels.create({ name: '📌・INFORMATION', type: ChannelType.GuildCategory, permissionOverwrites: roEveryone });
  const chWelcome = await guild.channels.create({ name: '📌・welcome', type: ChannelType.GuildText, parent: catInfo.id, permissionOverwrites: roEveryone });
  const chRules = await guild.channels.create({ name: '📜・rules', type: ChannelType.GuildText, parent: catInfo.id, permissionOverwrites: roEveryone });
  const chLang = await guild.channels.create({ name: '🌐・select-language', type: ChannelType.GuildText, parent: catInfo.id, permissionOverwrites: roEveryone });
  const chDontWrite = await guild.channels.create({
    name: '⚠️・dont-write-here',
    type: ChannelType.GuildText,
    parent: catInfo.id,
    permissionOverwrites: [
      { id: everyone.id, allow: [PermissionsBitField.Flags.ViewChannel, PermissionsBitField.Flags.SendMessages], deny: [PermissionsBitField.Flags.AddReactions] }
    ]
  });
  const chLinks = await guild.channels.create({ name: '🔗・official-links', type: ChannelType.GuildText, parent: catInfo.id, permissionOverwrites: roEveryone });
  const chFaq = await guild.channels.create({ name: '❓・faq', type: ChannelType.GuildText, parent: catInfo.id, permissionOverwrites: roEveryone });

  // Cat 2: Announcements
  const catAnn = await guild.channels.create({ name: '📢・ANNOUNCEMENTS', type: ChannelType.GuildCategory, permissionOverwrites: roEveryone });
  await guild.channels.create({ name: '📣・announcements', type: ChannelType.GuildText, parent: catAnn.id, permissionOverwrites: roEveryone });
  const chUpdates = await guild.channels.create({ name: '🔄・updates-patchnotes', type: ChannelType.GuildText, parent: catAnn.id, permissionOverwrites: roEveryone });
  const chStatus = await guild.channels.create({ name: '📡・server-status', type: ChannelType.GuildText, parent: catAnn.id, permissionOverwrites: roEveryone });
  STATUS_CHANNEL_ID = chStatus.id; // hook live status directly!
  await guild.channels.create({ name: '🎉・events-convoys', type: ChannelType.GuildText, parent: catAnn.id, permissionOverwrites: roEveryone });
  await guild.channels.create({ name: '🤝・partnerships', type: ChannelType.GuildText, parent: catAnn.id, permissionOverwrites: roEveryone });

  // Cat 3: Community
  const catComm = await guild.channels.create({ name: '💬・COMMUNITY', type: ChannelType.GuildCategory });
  const chGen = await guild.channels.create({ name: '💬・general-chat', type: ChannelType.GuildText, parent: catComm.id });
  CHAT_CHANNEL_ID = chGen.id; // optionally hook chat bridge to general chat
  await guild.channels.create({ name: '📸・media-screenshots', type: ChannelType.GuildText, parent: catComm.id });
  await guild.channels.create({ name: '🎬・videos-clips', type: ChannelType.GuildText, parent: catComm.id });
  await guild.channels.create({ name: '💡・suggestions', type: ChannelType.GuildText, parent: catComm.id });
  await guild.channels.create({ name: '🤖・bot-commands', type: ChannelType.GuildText, parent: catComm.id });
  await guild.channels.create({ name: '🎭・memes', type: ChannelType.GuildText, parent: catComm.id });

  // Cat 4: Trucking & Mods
  const catTrucking = await guild.channels.create({ name: '🚚・TRUCKING & MODS', type: ChannelType.GuildCategory });
  await guild.channels.create({ name: '🚛・ets2-talk', type: ChannelType.GuildText, parent: catTrucking.id });
  await guild.channels.create({ name: '🎨・truck-mods-skins', type: ChannelType.GuildText, parent: catTrucking.id });
  await guild.channels.create({ name: '👥・looking-to-play', type: ChannelType.GuildText, parent: catTrucking.id });
  await guild.channels.create({ name: '🎮・other-games', type: ChannelType.GuildText, parent: catTrucking.id });

  // Cat 5: Support & Help
  const catSup = await guild.channels.create({ name: '🎫・SUPPORT & HELP', type: ChannelType.GuildCategory });
  const chTicket = await guild.channels.create({ name: '🎫・ticket-support', type: ChannelType.GuildText, parent: catSup.id, permissionOverwrites: roEveryone });
  await guild.channels.create({ name: '🐛・bug-reports', type: ChannelType.GuildText, parent: catSup.id });
  await guild.channels.create({ name: '❓・community-help', type: ChannelType.GuildText, parent: catSup.id });

  // Cat 6: Advertisements
  const catAdv = await guild.channels.create({ name: '📢・ADVERTISEMENTS', type: ChannelType.GuildCategory });
  const chVtcAdv = await guild.channels.create({ name: '🏢・vtc-advertising', type: ChannelType.GuildText, parent: catAdv.id });
  await guild.channels.create({ name: '🔴・stream-advertising', type: ChannelType.GuildText, parent: catAdv.id });

  // Cat 7: International Chats (Language Locked)
  const catLang = await guild.channels.create({
    name: '🌍・INTERNATIONAL CHATS',
    type: ChannelType.GuildCategory,
    permissionOverwrites: [{ id: everyone.id, deny: [PermissionsBitField.Flags.ViewChannel] }]
  });

  for (const lang of LANGUAGES) {
    const role = getRole(lang.roleName);
    const overwrites = [
      { id: everyone.id, deny: [PermissionsBitField.Flags.ViewChannel] },
      ...(role ? [{ id: role.id, allow: [PermissionsBitField.Flags.ViewChannel, PermissionsBitField.Flags.SendMessages, PermissionsBitField.Flags.Connect, PermissionsBitField.Flags.Speak] }] : [])
    ];
    await guild.channels.create({ name: lang.textChan, type: ChannelType.GuildText, parent: catLang.id, permissionOverwrites: overwrites });
    await guild.channels.create({ name: lang.voiceChan, type: ChannelType.GuildVoice, parent: catLang.id, permissionOverwrites: overwrites });
  }

  // Cat 8: Voice Channels
  const catVoice = await guild.channels.create({ name: '🔊・VOICE CHANNELS', type: ChannelType.GuildCategory });
  await guild.channels.create({ name: '🔊 General Voice 1', type: ChannelType.GuildVoice, parent: catVoice.id });
  await guild.channels.create({ name: '🔊 General Voice 2', type: ChannelType.GuildVoice, parent: catVoice.id });
  await guild.channels.create({ name: '🚛 ETS2 Convoy #1', type: ChannelType.GuildVoice, parent: catVoice.id, userLimit: 12 });
  await guild.channels.create({ name: '🚛 ETS2 Convoy #2', type: ChannelType.GuildVoice, parent: catVoice.id, userLimit: 12 });
  await guild.channels.create({ name: '📻 Radio & Music Room', type: ChannelType.GuildVoice, parent: catVoice.id });
  const chAfk = await guild.channels.create({ name: '⛔ AFK Lounge', type: ChannelType.GuildVoice, parent: catVoice.id });

  try {
    await guild.setAFKChannel(chAfk.id);
    await guild.setAFKTimeout(300);
  } catch (e) {}

  // Cat 9: Staff Zone
  const catStaff = await guild.channels.create({
    name: '🛡️・STAFF ZONE',
    type: ChannelType.GuildCategory,
    permissionOverwrites: staffOnlyOverwrites
  });
  await guild.channels.create({ name: '🔒・staff-chat', type: ChannelType.GuildText, parent: catStaff.id, permissionOverwrites: staffOnlyOverwrites });
  await guild.channels.create({ name: '🤖・bot-logs', type: ChannelType.GuildText, parent: catStaff.id, permissionOverwrites: staffOnlyOverwrites });
  const chModLogs = await guild.channels.create({ name: '🔨・moderation-logs', type: ChannelType.GuildText, parent: catStaff.id, permissionOverwrites: staffOnlyOverwrites });
  await guild.channels.create({ name: '🔊 Staff Meeting Room', type: ChannelType.GuildVoice, parent: catStaff.id, permissionOverwrites: staffOnlyOverwrites });

  // Delete old setup channel and any leftover orphan channels
  if (setupChannel && setupChannel.id !== chGen.id) {
    try { await setupChannel.delete('Wipe leftover setup channel'); } catch (e) {}
  }

  try {
    const finalChannels = await guild.channels.fetch();
    const validCatIds = new Set([catInfo.id, catAnn.id, catComm.id, catTrucking.id, catSup.id, catAdv.id, catLang.id, catVoice.id, catStaff.id]);
    for (const ch of finalChannels.values()) {
      if (ch && !validCatIds.has(ch.id) && !validCatIds.has(ch.parentId)) {
        await ch.delete('Wipe orphan channel').catch(() => {});
      }
    }
  } catch (e) {}

  // 5. Send Starter Embeds
  console.log('[SETUP] Sending starter embeds...');

  const bannerPath = path.join(__dirname, 'assets', 'banner.jpg');
  const hasBanner = fs.existsSync(bannerPath);

  // Welcome
  const welcomeEmbed = new EmbedBuilder()
    .setTitle('🚛 Welcome to TruckRoadMP Official Discord!')
    .setDescription(
      '**TruckRoadMP**, Euro Truck Simulator 2 ve American Truck Simulator için geliştirilmiş yeni nesil, yüksek performanslı ve akıcı bir multiplayer modifikasyonudur.\n\n' +
      '🔹 **Neler Yapabilirsin?**\n' +
      '• Binlerce oyuncuyla senkronize şekilde yollara çıkabilirsin.\n' +
      '• Kendi lojistik şirketini (VTC) tanıtabilir ve konvoylar düzenleyebilirsin.\n' +
      '• Gelişmiş launcher ve istemci güncellemelerinden anında haberdar olabilirsin.\n\n' +
      `📌 **İlk Adım:**\nLütfen kurallarımızı okumak için <#${chRules.id}> kanalını ziyaret et ve kendi dilini seçmek için <#${chLang.id}> kanalına göz at!`
    )
    .setColor(0x3498DB)
    .setFooter({ text: 'TruckRoadMP Official • Safe travels on the roads!' });
  await chWelcome.send({ embeds: [welcomeEmbed] });

  // Rules (Header + Sections)
  const headerEmbed = new EmbedBuilder()
    .setTitle('📜 TruckRoadMP Resmi Kuralları / Official Rules & Policies')
    .setDescription(
      '**TruckRoadMP topluluğuna hoş geldiniz!**\n' +
      'Tüm oyuncularımızın keyifli, gerçekçi ve adil bir simülasyon deneyimi yaşaması için aşağıdaki kurallar uygulanmaktadır. Sunucumuza katılan ve oyunumuza bağlanan herkes bu kuralları kabul etmiş sayılır.\n\n' +
      '**Welcome to TruckRoadMP!**\n' +
      'To ensure a safe, fair, and immersive multiplayer trucking experience, all players must abide by the rules outlined below. Connecting to our servers constitutes agreement to all policies.'
    )
    .setColor(0xE74C3C);

  if (hasBanner) {
    headerEmbed.setImage('attachment://truckroadmp_banner.jpg');
    await chRules.send({ embeds: [headerEmbed], files: [new AttachmentBuilder(bannerPath, { name: 'truckroadmp_banner.jpg' })] });
  } else {
    await chRules.send({ embeds: [headerEmbed] });
  }

  const drivingEmbed = new EmbedBuilder()
    .setTitle('🚚 §1. Sürüş Kuralları / In-Game Driving Rules (ETS2)')
    .setColor(0x3498DB)
    .addFields(
      {
        name: '1.1 Hile ve Bug İstismarı / Hacking, Cheating & Bug Exploiting',
        value: '🇹🇷 **TR:** Oyun fiziğini değiştiren araçlar (speed hack, jump hack, NC / çarpışmasızlık hilesi, uçma vb.) ve sunucu korumalarını aşmaya yönelik her türlü 3. parti yazılım kesinlikle yasaktır.\n' +
               '🇬🇧 **EN:** Using any tool, trainer, or client to exploit vulnerabilities or alter gameplay (speed hack, NC hack, flying, jump hack) is strictly prohibited.\n' +
               '*Ceza / Punishment: 6 Ay - Kalıcı Ban (6 Months to Permanent Ban)*'
      },
      {
        name: '1.2 Dikkatsiz ve Tehlikeli Sürüş / Reckless Driving (*)',
        value: '🇹🇷 **TR:** Diğer oyuncuların deneyimini olumsuz etkileyecek güvensiz sürüş yapmak, trafiği tehlikeye atacak aşırı hız, ters yöne girmek ve uygunsuz alanlarda yarışmak yasaktır.\n' +
               '🇬🇧 **EN:** Maintaining an unsafe driving style that endangers others, driving the wrong way, excessive speeding contributing to incidents, or unsanctioned racing is forbidden.'
      },
      {
        name: '1.3 Kasıtlı Çarpma / Ramming (*)',
        value: '🇹🇷 **TR:** Başka bir oyuncunun aracına kasten veya dikkatsizlik sonucu çarpmak yasaktır. Arkadaş ortamında olsa bile başka sürücülerin etkilenmesi kural ihlalidir.\n' +
               '🇬🇧 **EN:** Purposely or negligently causing a collision with another player. Colliding with friends is only permitted if no other player is endangered or impacted.'
      },
      {
        name: '1.4 Yolu Kapatma ve Engelleme / Blocking (*)',
        value: '🇹🇷 **TR:** Yolları, şeritleri, kavşakları veya şirket girişlerini 60 saniyeden uzun süre trafiği kapatacak şekilde engellemek yasaktır. Kaza durumunda derhal F7 (Servis) kullanılmalıdır.\n' +
               '🇬🇧 **EN:** Prolonged blocking of roadways, intersections, or company prefabs for 60 seconds or more. Players involved in crashes must immediately tow to service (F7).'
      },
      {
        name: '1.5 Hatalı Sollama / Inappropriate Overtaking (*)',
        value: '🇹🇷 **TR:** Yoğun trafik bölgelerinde (örneğin Duisburg - Calais veya 25+ oyuncunun bulunduğu alanlar), virajlarda ve tek şeritli yollarda kör sollama yapmak yasaktır.\n' +
               '🇬🇧 **EN:** Overtaking in highly populated areas (e.g. Duisburg - Calais, 25+ players), around blind corners, or causing an oncoming collision is strictly prohibited.'
      },
      {
        name: '1.6 Etkinlik ve Konvoy Kontrolü / Dynamic Events & Convoy Control',
        value: '🇹🇷 **TR:** Yetkili ekibin dinamik etkinliklerde koyduğu duba, bariyer ve talimatlara harfiyen uyulmalıdır. 5 araçtan fazla grup sürüşü konvoy kabul edilir.\n' +
               '🇬🇧 **EN:** Temporary cones, barriers, and instructions placed by staff during live events must be obeyed. Groups of 5 or more trucks are classified as a convoy.'
      }
    )
    .setFooter({ text: '(*) İşaretli kurallar NCZ (Çarpışmasız Alan) içerisinde geçerli değildir. / Marked rules do not apply in NCZs.' });

  const vehicleEmbed = new EmbedBuilder()
    .setTitle('🔧 §2. Modifiye, Save Editing ve Tır Limitleri / Save Editing Rules')
    .setColor(0xF1C40F)
    .addFields(
      {
        name: '2.1 Kod Sınırı: Maksimum 50 Parça / Accessory Code Limit: 50 Parts',
        value: '🇹🇷 **TR:** Sunucu performansını ve diğer oyuncuların FPS değerini korumak amacıyla **KOD SINIRI 50 PARÇA** olarak belirlenmiştir. Çekicide 50\'den fazla save edit parçası/slotu içeren araçlar yasaktır!\n' +
               '🇬🇧 **EN:** To prevent lag and FPS drops, the **MAXIMUM SAVE EDIT CODE LIMIT IS 50 PARTS** per truck. Vehicles exceeding 50 accessory slots/codes are strictly prohibited!\n' +
               '• **Çekici / Truck:** Maksimum 50 Parça / Max 50 Accessories\n' +
               '• **Dorse / Trailer:** Maksimum 50 Parça / Max 50 Accessories\n' +
               '• **Hookup:** Maksimum 25 Bağlantı / Max 25 Hookups'
      },
      {
        name: '2.2 Dorse Kuralları & Negatif Tonaj / Trailers & Negative Mass',
        value: '🇹🇷 **TR:** ETS2 üzerinde en fazla **3 parçalı dorse kombinasyonu** kullanılabilir. Eksi ağırlık (negatif tonaj) içeren dorseler sunucudan otomatik kicklenir. Diğer oyuncuların ekranında kırmızı kutu olarak gözüken uyumsuz dorse modları yasaktır.\n' +
               '🇬🇧 **EN:** Maximum **3-part trailer combinations** allowed in ETS2. Cargo mass lower than 0 (negative mass) is auto-kicked. Custom trailers showing as a red square on other clients are forbidden.'
      },
      {
        name: '2.3 Far ve Aydınlatma Zorunluluğu / Mandatory Headlights',
        value: '🇹🇷 **TR:** ETS2 oyun saatiyle **18:00 - 07:00** saatleri arasında gece farlarının yakılması zorunludur. Farsız sürüş kazaya sebep olursa ceza artırılır.\n' +
               '🇬🇧 **EN:** Headlights must be illuminated in ETS2 between **18:00 and 07:00** in-game time. Driving in darkness without lights is subject to penalty.'
      }
    );

  const commEmbed = new EmbedBuilder()
    .setTitle('💬 §3. Sohbet, İletişim ve Topluluk / Chat & Community Rules')
    .setColor(0x2ECC71)
    .addFields(
      {
        name: '3.1 Hakaret ve Ayrımcılık / Inappropriate Language & Swearing',
        value: '🇹🇷 **TR:** Irkçılık, cinsiyetçilik, dini değerlere hakaret, nefret söylemi veya şahsa yönelik ağır küfürler kesinlikle yasaktır. Ağır hakaretler doğrudan kalıcı yasaklanma sebebidir.\n' +
               '🇬🇧 **EN:** Racist, sexist, xenophobic, religiously discriminatory, or abusive language targeting individuals is strictly forbidden. Severe offenses result in a permanent ban.'
      },
      {
        name: '3.2 Taklit ve Sahte Roller / Impersonation',
        value: '🇹🇷 **TR:** Yetkili ekibi, başka bir oyuncuyu veya üyesi olmadığınız bir lojistiği (VTC) isim veya etiketle taklit etmek yasaktır.\n' +
               '🇬🇧 **EN:** Impersonating staff, other players, or using a VTC tag that you do not belong to is strictly prohibited.'
      },
      {
        name: '3.3 Reklam ve Spam / Advertising & Spam',
        value: '🇹🇷 **TR:** İlgili reklam kanalı haricinde; genel sohbetlerde veya üyelere özel mesajla (DM) başka sunucu, VTC veya bağlantı reklamı yapmak yasaktır.\n' +
               '🇬🇧 **EN:** Unauthorized advertising in text channels or via member DMs is strictly prohibited. VTC promo is only allowed in dedicated advertising channels.'
      },
      {
        name: '3.4 Kişisel Bilgi Güvenliği (Doxxing) / Privacy Protection',
        value: '🇹🇷 **TR:** Herhangi bir üyenin adını, fotoğrafını, sosyal medya hesabını veya kişisel bilgilerini rızasız paylaşmak anında sınırsız ban sebebidir.\n' +
               '🇬🇧 **EN:** Sharing personal information, photos, or private data of others without explicit consent (doxxing) results in an immediate permanent ban.'
      },
      {
        name: '3.5 Dil Politikası / Language Policy',
        value: '🇹🇷 **TR:** Ana sohbet kanallarında Türkçe ve İngilizce kullanılır. Diğer diller için dil seçim kanalından rol alabilirsiniz.\n' +
               '🇬🇧 **EN:** English and Turkish are standard in public channels. For other languages, select your language in the language channel.'
      }
    );

  const punishEmbed = new EmbedBuilder()
    .setTitle('⚖️ §4. Ceza Basamakları, Rapor ve İtiraz / Punishments & Appeals')
    .setColor(0x9B59B6)
    .addFields(
      {
        name: '4.1 Ceza Basamakları / Punishment Escalation Ladder',
        value: '🇹🇷 **TR:** Kural ihlallerinde uygulanan ceza basamakları:\n' +
               '1. **Yazılı / Sözlü Uyarı (Warning)**\n' +
               '2. **1 - 7 Gün Süreli Timeout / Susturma**\n' +
               '3. **7 - 30 Gün Oyun & Sunucu Banı**\n' +
               '4. **90 Gün veya Kalıcı Ban (Permanent)**\n' +
               '*Hile, doxxing ve ağır ihlaller doğrudan kalıcı ban ile cezalandırılır.*\n\n' +
               '🇬🇧 **EN:** Standard progression of disciplinary actions:\n' +
               '1. **Formal Warning**\n' +
               '2. **1 to 7 Days Timeout**\n' +
               '3. **7 to 30 Days Server Ban**\n' +
               '4. **90 Days to Permanent Ban**\n' +
               '*Severe violations (hacking, doxxing, racism) skip straight to a permanent ban.*'
      },
      {
        name: '4.2 Rapor Gönderme Şartları / Reporting Rules',
        value: '🇹🇷 **TR:** Raporlar destek kanalından açılmalıdır. Olay 14 günden eski olmamalı, video kırpılmamış tam ekran olmalı ve failin ismi net gözükmelidir.\n' +
               '🇬🇧 **EN:** Reports must be filed via support channel. Incidents must not be older than 14 days, with uncropped full-screen video evidence clearly showing the perpetrator.'
      },
      {
        name: '4.3 Ban İtirazı / Appealing a Ban',
        value: '🇹🇷 **TR:** Aldığınız cezanın haksız olduğunu düşünüyorsanız destek masası üzerinden tek seferlik itiraz hakkınızı kullanabilirsiniz. Yetkili kararı nihaidir.\n' +
               '🇬🇧 **EN:** If you believe a punishment was issued in error, you may submit a one-time appeal via our support desk. Management decisions are final.'
      }
    )
    .setFooter({ text: 'TruckRoadMP Management reserves the right to modify rules without prior notice.' });

  await chRules.send({ embeds: [drivingEmbed] });
  await chRules.send({ embeds: [vehicleEmbed] });
  await chRules.send({ embeds: [commEmbed] });
  await chRules.send({ embeds: [punishEmbed] });

  // Language Picker
  const langEmbed = new EmbedBuilder()
    .setTitle('🌍 Language Selection / Dil Seçimi')
    .setDescription(
      'Select your preferred language(s) below to unlock dedicated language text and voice channels!\n' +
      'You can choose **multiple languages** from the dropdown menu.\n\n' +
      'Aşağıdaki menüden dillerinizi seçerek kendi dilinize özel sohbet ve ses odalarına erişebilirsiniz.\n' +
      '**Birden fazla dil seçebilirsiniz!**\n\n' +
      '🇹🇷 **Türkçe** • 🇬🇧 **English** • 🇩🇪 **Deutsch** • 🇫🇷 **Français**\n' +
      '🇵🇱 **Polski** • 🇷🇺 **Русский** • 🇪🇸 **Español**'
    )
    .setColor(0x3498DB)
    .setFooter({ text: 'Dilediğiniz zaman tekrar seçim yaparak dillerinizi güncelleyebilirsiniz.' });
  await chLang.send({ embeds: [langEmbed], components: [buildLanguageRow()] });

  // Honeypot Warning
  const dontWriteEmbed = new EmbedBuilder()
    .setTitle('⚠️ Warning — Read before posting / Yazmadan Önce Okuyun')
    .setDescription(
      'This channel is **actively monitored by an automated anti-bot system**.\n\n' +
      'Sending any message or image here will result in:\n' +
      '• **Immediate kick / timeout from the server**\n' +
      '• **Deletion of your message**\n' +
      '• **A moderation strike recorded against your account**\n\n' +
      '---\n\n' +
      'Bu kanal **otomatik güvenlik ve anti-bot sistemi** tarafından izlenmektedir.\n\n' +
      'Buraya herhangi bir mesaj veya görsel göndermek şunlarla sonuçlanır:\n' +
      '• **Sunucudan anında uzaklaştırılma / 1 saat susturma**\n' +
      '• **Mesajınızın anında silinmesi**\n' +
      '• **Hesabınıza moderasyon cezası işlenmesi**\n\n' +
      '**You have been warned / Uyarıldınız.**'
    )
    .setColor(0xC0392B);

  if (hasBanner) {
    dontWriteEmbed.setImage('attachment://truckroadmp_banner.jpg');
    await chDontWrite.send({ embeds: [dontWriteEmbed], files: [new AttachmentBuilder(bannerPath, { name: 'truckroadmp_banner.jpg' })] });
  } else {
    await chDontWrite.send({ embeds: [dontWriteEmbed] });
  }

  // Official Links
  const linksEmbed = new EmbedBuilder()
    .setTitle('🔗 TruckRoadMP Official Links / Resmi Bağlantılar')
    .setDescription(
      '**TruckRoadMP ile ilgili tüm resmi platformlara aşağıdaki bağlantılardan ulaşabilirsiniz:**\n\n' +
      '🌐 **Resmi Web Sitesi:** https://truckroadmp.com (Yakında)\n' +
      '💻 **Multiplayer Launcher:** Launcher üzerinden otomatik güncellenir\n' +
      '📢 **Resmi Steam Grubu:** https://steamcommunity.com/groups/truckroadmp\n' +
      '💬 **Discord Davet Linki:** https://discord.gg/truckroadmp\n' +
      '📹 **YouTube Kanalı:** https://youtube.com/@truckroadmp\n'
    )
    .setColor(0x1ABC9C);
  await chLinks.send({ embeds: [linksEmbed] });

  // FAQ
  const faqEmbed = new EmbedBuilder()
    .setTitle('❓ TruckRoadMP FAQ / Sıkça Sorulan Sorular')
    .setDescription(
      '**S: TruckRoadMP ücretsiz mi?**\n' +
      'C: Evet! Orijinal ETS2 veya ATS oyununa Steam üzerinden sahip olan herkes ücretsiz olarak oynayabilir.\n\n' +
      '**S: Hangi oyun sürümleri destekleniyor?**\n' +
      `C: En güncel resmi SCS oyun sürümleri desteklenmektedir. Güncellemeler yayınlandığında <#${chUpdates.id}> kanalından duyurulur.\n\n` +
      '**S: Ban veya ceza aldığımda nereye başvurabilirim?**\n' +
      `C: <#${chTicket.id}> kanalından destek talebi oluşturarak itirazınızı iletebilirsiniz.\n\n` +
      "**S: Kendi VTC'mizi nasıl onaylatabiliriz?**\n" +
      'C: Belirli aktif üye sayısına ve konvoy düzenine sahip lojistik şirketleri için ticket üzerinden başvuru kabul edilmektedir.'
    )
    .setColor(0xF1C40F);
  await chFaq.send({ embeds: [faqEmbed] });

  // Ticket Support
  const ticketEmbed = new EmbedBuilder()
    .setTitle('🎫 TruckRoadMP Support Desk / Destek Masası')
    .setDescription(
      'Bir sorun mu yaşıyorsunuz? Yetkili ekibimiz size yardımcı olmaktan mutluluk duyar.\n\n' +
      '**Destek Alabileceğiniz Konular:**\n' +
      '• 🛠️ Launcher & Bağlantı Hataları\n' +
      '• 🐛 Oyun İçi Bug & Hata Bildirimleri\n' +
      '• ⚖️ Oyuncu Şikayetleri & Ban İtirazları\n' +
      '• 🤝 Partnerlik & VTC Başvuruları\n\n' +
      'Destek bileti oluşturmak için lütfen bir yetkiliye DM atmak yerine buradaki adımları takip edin.'
    )
    .setColor(0x2ECC71);
  await chTicket.send({ embeds: [ticketEmbed] });

  // Completion Notification
  const finishEmbed = new EmbedBuilder()
    .setTitle('✅ TruckRoadMP Sunucu Kurulumu Başarıyla Tamamlandı!')
    .setDescription(
      '🎉 **Tüm roller, kanallar, yetkiler ve dil panelleri Node.js motoruyla kuruldu!**\n\n' +
      `• **Toplam Rol Sayısı:** ${createdRoles.size}\n` +
      `• **Toplam Kanal Sayısı:** ${guild.channels.cache.size}\n` +
      `• **İnteraktif Dil Paneli:** <#${chLang.id}>\n` +
      `• **Honeypot Güvenlik Kanalı:** <#${chDontWrite.id}>\n` +
      `• **Canlı Durum Kanalı:** <#${chStatus.id}>\n\n` +
      'Keyifli ve güvenli sürüşler dileriz!'
    )
    .setColor(0x2ECC71);

  await chModLogs.send({ embeds: [finishEmbed] });
  await chGen.send({ embeds: [finishEmbed] });

  console.log(`[SETUP] Completed successfully for guild: ${guild.name}`);
}

// -----------------------------------------------------------------------------
// Login
// -----------------------------------------------------------------------------
client.login(TOKEN).catch((err) => {
  if (err.message.includes('disallowed intents') || err.message.includes('PrivilegedIntentsRequired')) {
    console.error('\n============================================================');
    console.error('[HATA] Discord Developer Portal\'da Privileged Intents KAPALI!');
    console.error('Lütfen şu 2 ayarı açın: SERVER MEMBERS INTENT ve MESSAGE CONTENT INTENT');
    console.error('Link: https://discord.com/developers/applications');
    console.error('============================================================\n');
  } else {
    console.error('[DISCORD BOT] Login failed:', err.message);
  }
});

module.exports = { performHourlyBackup, sendDiscordChatToServer };
