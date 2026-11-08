#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
TruckRoadMP - Discord Server Setup & Management Bot
Author: Antigravity for TruckRoadMP

Features:
- Full channel & role wipe (clean slate with confirmation)
- Aesthetic, modern ETS2MP channel structure with emojis and separators
- Complete role hierarchy with custom hex colors and hoisted permissions
- Interactive, multi-select Language Picker with persistent views (unlocks language channels)
- Honeypot auto-moderation channel (# ⚠️・dont-write-here)
- Professional pre-filled embeds for Welcome, Rules, Links, FAQ, and Support
"""

import os
import json
import asyncio
import logging
from typing import Dict, List, Optional
import discord
from discord.ext import commands
from discord import app_commands

logging.basicConfig(level=logging.INFO, format="[%(asctime)s] %(levelname)s: %(message)s")

# Load configuration
CONFIG_PATH = os.path.join(os.path.dirname(__file__), "config.json")
if not os.path.exists(CONFIG_PATH):
    raise FileNotFoundError("config.json bulunamadı! Lütfen ayarlarınızı girin.")

with open(CONFIG_PATH, "r", encoding="utf-8") as f:
    config = json.load(f)

TOKEN = config.get("bot_token", "")
PREFIX = config.get("prefix", "!")
PROJECT_NAME = config.get("project_name", "TruckRoadMP")
EMBED_COLOR = int(config.get("embed_color", 0x3498DB))

intents = discord.Intents.default()
intents.guilds = True
intents.members = True
intents.message_content = True

bot = commands.Bot(command_prefix=PREFIX, intents=intents, help_command=None)

# Language Definitions
LANGUAGES = [
    {
        "id": "lang_tr",
        "name": "🇹🇷 Türkçe",
        "role_name": "🇹🇷 Türkçe",
        "color": 0xE74C3C,
        "channel_text": "🇹🇷・turkce-sohbet",
        "channel_voice": "🔊 TR | Türkçe Ses",
        "desc": "Türkçe sohbet ve ses kanallarına erişim sağlar."
    },
    {
        "id": "lang_en",
        "name": "🇬🇧 English",
        "role_name": "🇬🇧 English",
        "color": 0x3498DB,
        "channel_text": "🇬🇧・english-chat",
        "channel_voice": "🔊 EN | English Voice",
        "desc": "Access international English chat and voice channels."
    },
    {
        "id": "lang_de",
        "name": "🇩🇪 Deutsch",
        "role_name": "🇩🇪 Deutsch",
        "color": 0xF39C12,
        "channel_text": "🇩🇪・deutsch-chat",
        "channel_voice": "🔊 DE | Deutsch Voice",
        "desc": "Schaltet deutsche Text- und Sprachkanäle frei."
    },
    {
        "id": "lang_fr",
        "name": "🇫🇷 Français",
        "role_name": "🇫🇷 Français",
        "color": 0x2980B9,
        "channel_text": "🇫🇷・francais-chat",
        "channel_voice": "🔊 FR | Français Voice",
        "desc": "Débloque les salons textuels et vocaux français."
    },
    {
        "id": "lang_pl",
        "name": "🇵🇱 Polski",
        "role_name": "🇵🇱 Polski",
        "color": 0xC0392B,
        "channel_text": "🇵🇱・polski-chat",
        "channel_voice": "🔊 PL | Polski Voice",
        "desc": "Odblokowuje polskie kanały tekstowe i głosowe."
    },
    {
        "id": "lang_ru",
        "name": "🇷🇺 Русский",
        "role_name": "🇷🇺 Русский",
        "color": 0x8E44AD,
        "channel_text": "🇷🇺・russkiy-chat",
        "channel_voice": "🔊 RU | Русский Voice",
        "desc": "Открывает русские текстовые и голосовые каналы."
    },
    {
        "id": "lang_es",
        "name": "🇪🇸 Español",
        "role_name": "🇪🇸 Español",
        "color": 0xE67E22,
        "channel_text": "🇪🇸・espanol-chat",
        "channel_voice": "🔊 ES | Español Voice",
        "desc": "Desbloquea canales de texto y voz en español."
    }
]

# Role definitions based on TrucklineMP / TruckersMP hierarchy
ROLE_HIERARCHY = [
    # --- Management ---
    {"name": "Founder", "color": 0x2ECC71, "hoist": True, "admin": True},
    {"name": "Project Manager", "color": 0x9B59B6, "hoist": True, "admin": True},
    {"name": "Lead Developer", "color": 0x00BCD4, "hoist": True, "admin": True},
    {"name": "Developer", "color": 0x1ABC9C, "hoist": True, "admin": False},
    {"name": "Media Manager", "color": 0xFD79A8, "hoist": True, "admin": False},
    {"name": "Community Moderation Manager", "color": 0xE67E22, "hoist": True, "admin": False},
    
    # --- Moderation & Trainers ---
    {"name": "Game Moderation Trainer", "color": 0xD63031, "hoist": True, "admin": False},
    {"name": "Game Moderator", "color": 0xFF4757, "hoist": True, "admin": False},
    {"name": "Game Moderator Trainee", "color": 0xFF7675, "hoist": True, "admin": False},
    
    # --- Teams & Trainees ---
    {"name": "Discord Language Moderator", "color": 0x3742FA, "hoist": True, "admin": False},
    {"name": "Support Team", "color": 0x2ED573, "hoist": True, "admin": False},
    {"name": "Support Team Trainee", "color": 0x7BED9F, "hoist": True, "admin": False},
    {"name": "Event Team", "color": 0xF1C40F, "hoist": True, "admin": False},
    {"name": "Event Team Trainee", "color": 0xFFA502, "hoist": True, "admin": False},
    {"name": "Media Team", "color": 0xA55EEA, "hoist": True, "admin": False},
    {"name": "Translator", "color": 0x1E90FF, "hoist": True, "admin": False},
    {"name": "Staff", "color": 0x747D8C, "hoist": False, "admin": False},

    # --- VIP, Supporters & Partners ---
    {"name": "Patreon Supporter", "color": 0xFF424D, "hoist": True, "admin": False},
    {"name": "Server Booster", "color": 0xF47FFF, "hoist": True, "admin": False},
    {"name": "Creator", "color": 0x9B59B6, "hoist": True, "admin": False},
    {"name": "Official Partner", "color": 0xF39C12, "hoist": True, "admin": False},
    {"name": "Beta Tester", "color": 0x70A1FF, "hoist": True, "admin": False},
    {"name": "Verified VTC Leader", "color": 0x16A085, "hoist": True, "admin": False},
    {"name": "Verified Driver", "color": 0x27AE60, "hoist": True, "admin": False},

    # --- Language Roles (Hoisted: False) ---
    {"name": "🇹🇷 Türkçe", "color": 0xE74C3C, "hoist": False, "admin": False},
    {"name": "🇬🇧 English", "color": 0x3498DB, "hoist": False, "admin": False},
    {"name": "🇩🇪 Deutsch", "color": 0xF39C12, "hoist": False, "admin": False},
    {"name": "🇫🇷 Français", "color": 0x2980B9, "hoist": False, "admin": False},
    {"name": "🇵🇱 Polski", "color": 0xC0392B, "hoist": False, "admin": False},
    {"name": "🇷🇺 Русский", "color": 0x8E44AD, "hoist": False, "admin": False},
    {"name": "🇪🇸 Español", "color": 0xE67E22, "hoist": False, "admin": False},

    # --- Ping Roles ---
    {"name": "🔔 Announcements Ping", "color": 0x95A5A6, "hoist": False, "admin": False},
    {"name": "🎉 Events Ping", "color": 0xF1C40F, "hoist": False, "admin": False},
    {"name": "🔄 Updates Ping", "color": 0x3498DB, "hoist": False, "admin": False},

    # --- Base Roles ---
    {"name": "👤 Member / Sürücü", "color": 0xBDC3C7, "hoist": False, "admin": False},
    {"name": "🤖 Bots", "color": 0x7289DA, "hoist": True, "admin": False}
]


# ==============================================================================
# Persistent UI Components for Language Selection
# ==============================================================================

class LanguageSelectDropdown(discord.ui.Select):
    def __init__(self):
        options = [
            discord.SelectOption(
                label=lang["name"].split(" ", 1)[1],
                value=lang["id"],
                emoji=lang["name"].split(" ", 1)[0],
                description=lang["desc"]
            )
            for lang in LANGUAGES
        ]
        super().__init__(
            placeholder="🌍 Dillerinizi seçin / Choose your languages... (Çoklu seçim yapabilirsiniz)",
            min_values=0,
            max_values=len(LANGUAGES),
            custom_id="truckroadmp:language_multiselect",
            options=options
        )

    async def callback(self, interaction: discord.Interaction):
        guild = interaction.guild
        member = interaction.user
        if not guild or not isinstance(member, discord.Member):
            return

        selected_values = set(self.values)
        added_roles = []
        removed_roles = []

        for lang in LANGUAGES:
            role = discord.utils.get(guild.roles, name=lang["role_name"])
            if not role:
                continue
            
            if lang["id"] in selected_values:
                if role not in member.roles:
                    await member.add_roles(role, reason="Language Self-Role Selection")
                    added_roles.append(lang["name"])
            else:
                if role in member.roles:
                    await member.remove_roles(role, reason="Language Self-Role Deselection")
                    removed_roles.append(lang["name"])

        # Also give base member role if not present
        member_role = discord.utils.get(guild.roles, name="👤 Member / Sürücü")
        if member_role and member_role not in member.roles:
            await member.add_roles(member_role, reason="Language selection auto-verify")

        response_parts = []
        if added_roles:
            response_parts.append(f"🟢 **Eklenen Diller:** {', '.join(added_roles)}")
        if removed_roles:
            response_parts.append(f"🔴 **Kaldırılan Diller:** {', '.join(removed_roles)}")
        if not added_roles and not removed_roles:
            response_parts.append("ℹ️ Dil tercihlerinizde herhangi bir değişiklik yapılmadı.")

        embed = discord.Embed(
            title="🌍 Dil Tercihleri Güncellendi / Languages Updated",
            description="\n".join(response_parts) + "\n\nSeçtiğiniz dillere ait kanallar sol menüde açılmıştır! 🎉",
            color=EMBED_COLOR
        )
        await interaction.response.send_message(embed=embed, ephemeral=True)


class LanguageSelectView(discord.ui.View):
    def __init__(self):
        super().__init__(timeout=None)
        self.add_item(LanguageSelectDropdown())


class SetupConfirmationView(discord.ui.View):
    def __init__(self, ctx: commands.Context):
        super().__init__(timeout=60.0)
        self.ctx = ctx
        self.value = None

    @discord.ui.button(label="⚠️ Evet, Sunucuyu Sıfırla ve Kur!", style=discord.ButtonStyle.danger, emoji="💥")
    async def confirm(self, interaction: discord.Interaction, button: discord.ui.Button):
        if interaction.user.id != self.ctx.author.id:
            return await interaction.response.send_message("Bu butonu yalnızca komutu kullanan yönetici basabilir!", ephemeral=True)
        self.value = True
        self.stop()
        for item in self.children:
            item.disabled = True
        await interaction.response.edit_message(content="🔄 **Kurulum onaylandı! Sunucu sıfırlanıyor ve yapılandırılıyor...**", view=self)

    @discord.ui.button(label="İptal Et", style=discord.ButtonStyle.secondary, emoji="❌")
    async def cancel(self, interaction: discord.Interaction, button: discord.ui.Button):
        if interaction.user.id != self.ctx.author.id:
            return await interaction.response.send_message("Bu butonu yalnızca komutu kullanan yönetici basabilir!", ephemeral=True)
        self.value = False
        self.stop()
        for item in self.children:
            item.disabled = True
        await interaction.response.edit_message(content="🛑 **Kurulum işlemi iptal edildi.**", view=self)


# ==============================================================================
# Bot Lifecycle Events
# ==============================================================================

@bot.event
async def on_ready():
    logging.info(f"Bot giris yapti: {bot.user} (ID: {bot.user.id})")
    bot.add_view(LanguageSelectView())
    await bot.change_presence(
        activity=discord.Activity(
            type=discord.ActivityType.watching,
            name=f"{PROJECT_NAME} Community | !setup"
        )
    )
    logging.info("Persistent LanguageSelectView basariyla kaydedildi.")


@bot.event
async def on_message(message: discord.Message):
    if message.author.bot:
        return

    # Check for Honeypot Channel (# ⚠️・dont-write-here)
    if "dont-write-here" in message.channel.name.lower():
        # Allow admins, server owner, or staff members to configure
        staff_role_names = {
            "Founder", "Project Manager", "Lead Developer", "Developer",
            "Media Manager", "Community Moderation Manager", "Game Moderation Trainer",
            "Game Moderator", "Game Moderator Trainee", "Discord Language Moderator",
            "Support Team", "Support Team Trainee", "Event Team", "Event Team Trainee",
            "Media Team", "Translator", "Staff"
        }
        is_staff = (
            message.author.guild_permissions.administrator
            or message.author == message.guild.owner
            or any(r.name in staff_role_names for r in getattr(message.author, "roles", []))
        )
        if is_staff:
            await bot.process_commands(message)
            return

        try:
            await message.delete()
        except Exception:
            pass

        try:
            # Apply 1 hour timeout
            timeout_duration = discord.utils.utcnow() + discord.utils.datetime.timedelta(hours=1)
            await message.author.timeout(timeout_duration, reason="Yasakli kanala (dont-write-here) mesaj gonderdi.")
        except Exception as e:
            logging.warning(f"Kullaniciya timeout uygulanamadi: {e}")

        # Log into moderation logs channel if exists
        mod_log_channel = discord.utils.get(message.guild.text_channels, name="🔨・moderation-logs")
        if mod_log_channel:
            log_embed = discord.Embed(
                title="🚨 Otomatik Moderasyon Tetiklendi (Honeypot)",
                description=f"**Kullanıcı:** {message.author.mention} (`{message.author.id}`)\n"
                            f"**Kanal:** {message.channel.mention}\n"
                            f"**İşlem:** Mesaj silindi ve 1 saat zaman aşımı uygulandı.\n"
                            f"**İçerik:** ```{message.content[:500]}```",
                color=0xE74C3C
            )
            await mod_log_channel.send(embed=log_embed)

        try:
            await message.author.send(
                f"⚠️ **{message.guild.name} Uyarı:** `# ⚠️・dont-write-here` kanalına mesaj gönderdiğiniz için mesajınız silindi ve geçici ceza uygulandı. Lütfen sunucu kurallarını okuyunuz."
            )
        except Exception:
            pass
        return

    await bot.process_commands(message)


# ==============================================================================
# Server Setup Engine
# ==============================================================================

@bot.command(name="setup")
@commands.has_permissions(administrator=True)
async def setup_server(ctx: commands.Context):
    """
    Sunucuyu tamamen sıfırlayıp TruckRoadMP profesyonel şablonunu oluşturur.
    """
    confirm_embed = discord.Embed(
        title="⚠️ TruckRoadMP Sunucu Kurulum Sihirbazı",
        description=(
            "**DİKKAT! Bu işlem geri alınamaz!**\n\n"
            "Aşağıdaki işlemler gerçekleştirilecektir:\n"
            "1. 🗑️ Botun silebildiği tüm eski kanallar ve kategoriler silinecektir.\n"
            "2. 🎭 Botun yetkisinin yettiği tüm eski roller temizlenecektir.\n"
            "3. 👑 Eksiksiz ETS2MP rol hiyerarşisi (Kurucu, Dev, Game Mod, Destek, VTC, Dil Rolleri) kurulacaktır.\n"
            "4. 📂 Özel emojili ve estetik kategoriler, kanallar ve ses odaları açılacaktır.\n"
            "5. 🌍 Çoklu seçimli İnteraktif Dil Seçim Paneli (#select-language) gönderilecektir.\n"
            "6. ⚠️ Otomatik moderasyonlu honeypot (#dont-write-here) kanalı kurulacaktır.\n\n"
            "Devam etmek istiyor musunuz?"
        ),
        color=0xE67E22
    )
    view = SetupConfirmationView(ctx)
    confirm_msg = await ctx.send(embed=confirm_embed, view=view)
    await view.wait()

    if not view.value:
        return

    guild = ctx.guild
    status_channel = ctx.channel

    def progress_log(text: str):
        logging.info(f"[{guild.name}] {text}")

    # Step 1: Wipe Old Roles
    progress_log("Eski roller temizleniyor...")
    bot_top_role = guild.me.top_role
    for role in list(guild.roles):
        if role.name in ["@everyone", "Nitro Booster"] or role.managed:
            continue
        if role < bot_top_role:
            try:
                await role.delete(reason="TruckRoadMP Setup Wipe")
                await asyncio.sleep(0.3)
            except Exception as e:
                progress_log(f"Rol silinemedi: {role.name} ({e})")

    # Step 2: Create Roles
    progress_log("Yeni roller oluşturuluyor...")
    created_roles: Dict[str, discord.Role] = {}

    # Create from bottom to top so hierarchy is right
    for role_data in reversed(ROLE_HIERARCHY):
        perms = discord.Permissions(administrator=True) if role_data.get("admin") else discord.Permissions.none()
        try:
            new_role = await guild.create_role(
                name=role_data["name"],
                colour=discord.Colour(role_data["color"]),
                hoist=role_data["hoist"],
                mentionable=True,
                permissions=perms,
                reason="TruckRoadMP Role Setup"
            )
            created_roles[role_data["name"]] = new_role
            progress_log(f"Rol oluşturuldu: {role_data['name']}")
            await asyncio.sleep(0.35)
        except Exception as e:
            progress_log(f"Rol oluşturulamadı {role_data['name']}: {e}")

    # Cache helper
    def get_role(name: str) -> Optional[discord.Role]:
        return created_roles.get(name) or discord.utils.get(guild.roles, name=name)

    staff_roles = [
        get_role("Founder"),
        get_role("Project Manager"),
        get_role("Lead Developer"),
        get_role("Developer"),
        get_role("Media Manager"),
        get_role("Community Moderation Manager"),
        get_role("Game Moderation Trainer"),
        get_role("Game Moderator"),
        get_role("Game Moderator Trainee"),
        get_role("Discord Language Moderator"),
        get_role("Support Team"),
        get_role("Support Team Trainee"),
        get_role("Event Team"),
        get_role("Event Team Trainee"),
        get_role("Media Team"),
        get_role("Translator"),
        get_role("Staff")
    ]
    staff_roles = [r for r in staff_roles if r is not None]

    # Step 3: Wipe Old Channels
    progress_log("Eski kanallar temizleniyor...")
    for channel in list(guild.channels):
        if channel.id == status_channel.id:
            continue
        try:
            await channel.delete(reason="TruckRoadMP Channel Wipe")
            await asyncio.sleep(0.3)
        except Exception as e:
            progress_log(f"Kanal silinemedi: {channel.name} ({e})")

    # Step 4: Build Categories & Channels
    progress_log("Yeni kategoriler ve kanallar oluşturuluyor...")

    # Overwrite Helpers
    everyone = guild.default_role
    ro_everyone = {everyone: discord.PermissionOverwrite(read_messages=True, send_messages=False, add_reactions=True)}
    staff_view_only = {
        everyone: discord.PermissionOverwrite(read_messages=False),
        **{role: discord.PermissionOverwrite(read_messages=True, send_messages=True, manage_messages=True) for role in staff_roles}
    }

    # 1. INFORMATION CATEGORY
    cat_info = await guild.create_category("📌・INFORMATION", overwrites=ro_everyone)
    ch_welcome = await cat_info.create_text_channel("📌・welcome")
    ch_rules = await cat_info.create_text_channel("📜・rules")
    ch_lang = await cat_info.create_text_channel("🌐・select-language")
    ch_dont_write = await cat_info.create_text_channel(
        "⚠️・dont-write-here",
        overwrites={everyone: discord.PermissionOverwrite(read_messages=True, send_messages=True, add_reactions=False)}
    )
    ch_links = await cat_info.create_text_channel("🔗・official-links")
    ch_faq = await cat_info.create_text_channel("❓・faq")

    # 2. ANNOUNCEMENTS CATEGORY
    cat_ann = await guild.create_category("📢・ANNOUNCEMENTS", overwrites=ro_everyone)
    ch_ann = await cat_ann.create_text_channel("📣・announcements")
    ch_updates = await cat_ann.create_text_channel("🔄・updates-patchnotes")
    ch_status = await cat_ann.create_text_channel("📡・server-status")
    ch_events = await cat_ann.create_text_channel("🎉・events-convoys")
    ch_partners = await cat_ann.create_text_channel("🤝・partnerships")

    # 3. COMMUNITY CATEGORY
    cat_comm = await guild.create_category("💬・COMMUNITY")
    ch_gen = await cat_comm.create_text_channel("💬・general-chat")
    ch_media = await cat_comm.create_text_channel("📸・media-screenshots")
    ch_videos = await cat_comm.create_text_channel("🎬・videos-clips")
    ch_suggestions = await cat_comm.create_text_channel("💡・suggestions")
    ch_botcmds = await cat_comm.create_text_channel("🤖・bot-commands")
    ch_memes = await cat_comm.create_text_channel("🎭・memes")

    # 4. TRUCKING & MODS CATEGORY
    cat_trucking = await guild.create_category("🚚・TRUCKING & MODS")
    await cat_trucking.create_text_channel("🚛・ets2-talk")
    await cat_trucking.create_text_channel("🚚・ats-talk")
    await cat_trucking.create_text_channel("🎨・truck-mods-skins")
    await cat_trucking.create_text_channel("👥・looking-to-play")
    await cat_trucking.create_text_channel("🎮・other-games")

    # 5. SUPPORT & HELP CATEGORY
    cat_sup = await guild.create_category("🎫・SUPPORT & HELP")
    ch_ticket = await cat_sup.create_text_channel("🎫・ticket-support", overwrites=ro_everyone)
    await cat_sup.create_text_channel("🐛・bug-reports")
    await cat_sup.create_text_channel("❓・community-help")

    # 6. ADVERTISEMENTS CATEGORY
    cat_adv = await guild.create_category("📢・ADVERTISEMENTS")
    await cat_adv.create_text_channel("🏢・vtc-advertising")
    await cat_adv.create_text_channel("🔴・stream-advertising")

    # 7. INTERNATIONAL CHATS (LANGUAGE LOCKED)
    cat_lang = await guild.create_category(
        "🌍・INTERNATIONAL CHATS",
        overwrites={everyone: discord.PermissionOverwrite(read_messages=False)}
    )
    for lang in LANGUAGES:
        role = get_role(lang["role_name"])
        if role:
            lang_overwrites = {
                everyone: discord.PermissionOverwrite(read_messages=False, connect=False),
                role: discord.PermissionOverwrite(read_messages=True, send_messages=True, connect=True, speak=True)
            }
            await cat_lang.create_text_channel(lang["channel_text"], overwrites=lang_overwrites)
            await cat_lang.create_voice_channel(lang["channel_voice"], overwrites=lang_overwrites)

    # 8. VOICE CHANNELS CATEGORY
    cat_voice = await guild.create_category("🔊・VOICE CHANNELS")
    await cat_voice.create_voice_channel("🔊 General Voice 1")
    await cat_voice.create_voice_channel("🔊 General Voice 2")
    await cat_voice.create_voice_channel("🚛 ETS2 Convoy #1", user_limit=12)
    await cat_voice.create_voice_channel("🚛 ETS2 Convoy #2", user_limit=12)
    await cat_voice.create_voice_channel("🚚 ATS Convoy", user_limit=10)
    await cat_voice.create_voice_channel("📻 Radio & Music Room")
    afk_channel = await cat_voice.create_voice_channel("⛔ AFK Lounge")

    # Set AFK channel in guild settings
    try:
        await guild.edit(afk_channel=afk_channel, afk_timeout=300)
    except Exception:
        pass

    # 9. STAFF ZONE CATEGORY (PRIVATE)
    cat_staff = await guild.create_category("🛡️・STAFF ZONE", overwrites=staff_view_only)
    await cat_staff.create_text_channel("🔒・staff-chat")
    await cat_staff.create_text_channel("🤖・bot-logs")
    ch_mod_logs = await cat_staff.create_text_channel("🔨・moderation-logs")
    await cat_staff.create_voice_channel("🔊 Staff Meeting Room")

    # Delete the old status channel if it wasn't one of the newly created
    if status_channel.id not in [c.id for c in guild.channels]:
        try:
            await status_channel.delete(reason="Wipe leftover setup channel")
        except Exception:
            pass

    # ==============================================================================
    # Step 5: Send Pre-filled Starter Embeds
    # ==============================================================================

    # 1. Welcome Embed
    welcome_embed = discord.Embed(
        title=f"🚛 Welcome to {PROJECT_NAME} Official Discord!",
        description=(
            f"**{PROJECT_NAME}**, Euro Truck Simulator 2 ve American Truck Simulator için geliştirilmiş yeni nesil, yüksek performanslı ve akıcı bir multiplayer modifikasyonudur.\n\n"
            "🔹 **Neler Yapabilirsin?**\n"
            "• Binlerce oyuncuyla senkronize şekilde yollara çıkabilirsin.\n"
            "• Kendi lojistik şirketini (VTC) tanıtabilir ve konvoylar düzenleyebilirsin.\n"
            "• Gelişmiş launcher ve istemci güncellemelerinden anında haberdar olabilirsin.\n\n"
            "📌 **İlk Adım:**\n"
            "Lütfen kurallarımızı okumak için <#" + str(ch_rules.id) + "> kanalını ziyaret et ve kendi dilini seçmek için <#" + str(ch_lang.id) + "> kanalına göz at!"
        ),
        color=EMBED_COLOR
    )
    welcome_embed.set_footer(text=f"{PROJECT_NAME} Official • Safe travels on the roads!")
    await ch_welcome.send(embed=welcome_embed)

    # 2. Rules Embed
    rules_embed = discord.Embed(
        title=f"📜 {PROJECT_NAME} Official Server Rules / Sunucu Kuralları",
        description=(
            "**1. Saygı ve Nezaket / Respect & Courtesy**\n"
            "Tüm üyelere, geliştiricilere ve yetkililere saygılı davranın. Küfür, hakaret, nefret söylemi, ırkçılık veya taciz kesinlikle yasaktır.\n\n"
            "**2. Reklam ve Spam / Advertising & Spam**\n"
            "İzinsiz Discord sunucu davetleri, DM reklamları veya kanallarda flood/spam yapmak yasaktır. VTC tanıtımları yalnızca <#" + str(cat_adv.channels[0].id) + "> kanalında yapılabilir.\n\n"
            "**3. Kanal Amacına Uygunluk / Proper Channel Usage**\n"
            "Konuşmalarınızı ve paylaşımlarınızı ilgili kanallarda yapınız. Bot komutları için bot kanalını kullanınız.\n\n"
            "**4. Honeypot Tuzağı / Honeypot Warning**\n"
            "<#" + str(ch_dont_write.id) + "> kanalına herhangi bir mesaj veya görsel atmak yasaktır! Atan kullanıcılar bot tarafından anında sunucudan uzaklaştırılır.\n\n"
            "**5. Hile, Exploit ve Tersine Mühendislik / Exploits & Cheating**\n"
            "Oyun istemcisi üzerinde hile kullanımı, exploit istismarı veya yetkisiz dosya modifikasyonları kalıcı ban sebebidir.\n\n"
            "**6. Discord Hizmet Şartları / Discord ToS**\n"
            "Tüm üyeler Discord Topluluk Kuralları ve Hizmet Şartları'na uymak zorundadır."
        ),
        color=0xE74C3C
    )
    await ch_rules.send(embed=rules_embed)

    # 3. Interactive Language Selection Panel
    lang_embed = discord.Embed(
        title="🌍 Language Selection / Dil Seçimi",
        description=(
            "Select your preferred language(s) below to unlock dedicated language text and voice channels!\n"
            "You can choose **multiple languages** from the dropdown menu.\n\n"
            "Aşağıdaki menüden dillerinizi seçerek kendi dilinize özel sohbet ve ses odalarına erişebilirsiniz.\n"
            "**Birden fazla dil seçebilirsiniz!**\n\n"
            "🇹🇷 **Türkçe** • 🇬🇧 **English** • 🇩🇪 **Deutsch** • 🇫🇷 **Français**\n"
            "🇵🇱 **Polski** • 🇷🇺 **Русский** • 🇪🇸 **Español**"
        ),
        color=EMBED_COLOR
    )
    lang_embed.set_footer(text="Dilediğiniz zaman tekrar seçim yaparak dillerinizi güncelleyebilirsiniz.")
    await ch_lang.send(embed=lang_embed, view=LanguageSelectView())

    # 4. Honeypot Warning Channel
    dont_write_embed = discord.Embed(
        title="⚠️ Warning — Read before posting",
        description=(
            "This channel is **actively monitored by an automated anti-bot system**.\n\n"
            "Sending any message or image here will result in:\n"
            "• **Immediate kick / timeout from the server**\n"
            "• **Deletion of your message**\n"
            "• **A moderation strike recorded against your account**\n\n"
            "**You have been warned.**"
        ),
        color=0xC0392B
    )
    dont_write_embed.set_image(url="https://images.unsplash.com/photo-1601584115197-04ecc0da31d7?auto=format&fit=crop&w=1200&q=80")
    await ch_dont_write.send(embed=dont_write_embed)

    # 5. Official Links Embed
    links_embed = discord.Embed(
        title=f"🔗 {PROJECT_NAME} Official Links / Resmi Bağlantılar",
        description=(
            f"**TruckRoadMP ile ilgili tüm resmi platformlara aşağıdaki bağlantılardan ulaşabilirsiniz:**\n\n"
            "🌐 **Resmi Web Sitesi:** https://truckroadmp.com (Yakında)\n"
            "💻 **Multiplayer Launcher:** Launcher üzerinden en son sürüme otomatik güncellenir\n"
            "📢 **Resmi Steam Grubu:** https://steamcommunity.com/groups/truckroadmp\n"
            "💬 **Discord Davet Linki:** https://discord.gg/truckroadmp\n"
            "📹 **YouTube Kanalı:** https://youtube.com/@truckroadmp\n"
        ),
        color=0x1ABC9C
    )
    await ch_links.send(embed=links_embed)

    # 6. FAQ Embed
    faq_embed = discord.Embed(
        title=f"❓ {PROJECT_NAME} FAQ / Sıkça Sorulan Sorular",
        description=(
            "**S: TruckRoadMP ücretsiz mi?**\n"
            "C: Evet! Orijinal ETS2 veya ATS oyununa Steam üzerinden sahip olan herkes ücretsiz olarak oynayabilir.\n\n"
            "**S: Hangi oyun sürümleri destekleniyor?**\n"
            "C: En güncel resmi SCS oyun sürümleri desteklenmektedir. Güncellemeler yayınlandığında <#" + str(ch_updates.id) + "> kanalından duyurulur.\n\n"
            "**S: Ban veya ceza aldığımda nereye başvurabilirim?**\n"
            "C: <#" + str(ch_ticket.id) + "> kanalından destek talebi oluşturarak itirazınızı iletebilirsiniz.\n\n"
            "**S: Kendi VTC'mizi nasıl onaylatabiliriz?**\n"
            "C: Belirli aktif üye sayısına ve konvoy düzenine sahip lojistik şirketleri için ticket üzerinden başvuru kabul edilmektedir."
        ),
        color=0xF1C40F
    )
    await ch_faq.send(embed=faq_embed)

    # 7. Ticket Support Embed
    ticket_embed = discord.Embed(
        title="🎫 TruckRoadMP Support Desk / Destek Masası",
        description=(
            "Bir sorun mu yaşıyorsunuz? Yetkili ekibimiz size yardımcı olmaktan mutluluk duyar.\n\n"
            "**Destek Alabileceğiniz Konular:**\n"
            "• 🛠️ Launcher & Bağlantı Hataları\n"
            "• 🐛 Oyun İçi Bug & Hata Bildirimleri\n"
            "• ⚖️ Oyuncu Şikayetleri & Ban İtirazları\n"
            "• 🤝 Partnerlik & VTC Başvuruları\n\n"
            "Destek bileti oluşturmak için lütfen bir yetkiliye DM atmak yerine buradaki adımları takip edin."
        ),
        color=0x2ECC71
    )
    await ch_ticket.send(embed=ticket_embed)

    # Finish Notification
    finish_embed = discord.Embed(
        title="✅ TruckRoadMP Sunucu Kurulumu Başarıyla Tamamlandı!",
        description=(
            "🎉 **Tüm roller, kanallar, yetkiler ve dil panelleri eksiksiz kuruldu!**\n\n"
            f"• **Toplam Rol Sayısı:** {len(created_roles)}\n"
            f"• **Toplam Kanal Sayısı:** {len(guild.channels)}\n"
            "• **İnteraktif Dil Paneli:** <#" + str(ch_lang.id) + ">\n"
            "• **Honeypot Güvenlik Kanalı:** <#" + str(ch_dont_write.id) + ">\n\n"
            "Keyifli ve güvenli sürüşler dileriz!"
        ),
        color=0x2ECC71
    )
    await ch_mod_logs.send(embed=finish_embed)
    await ch_gen.send(embed=finish_embed)


# ==============================================================================
# Helper Commands
# ==============================================================================

@bot.command(name="language_panel")
@commands.has_permissions(administrator=True)
async def send_language_panel(ctx: commands.Context):
    """Sadece dil seçim panelini belirtilen kanala tekrar gönderir."""
    lang_embed = discord.Embed(
        title="🌍 Language Selection / Dil Seçimi",
        description=(
            "Select your preferred language(s) below to unlock dedicated language text and voice channels!\n"
            "You can choose **multiple languages** from the dropdown menu.\n\n"
            "Aşağıdaki menüden dillerinizi seçerek kendi dilinize özel sohbet ve ses odalarına erişebilirsiniz.\n"
            "**Birden fazla dil seçebilirsiniz!**\n\n"
            "🇹🇷 **Türkçe** • 🇬🇧 **English** • 🇩🇪 **Deutsch** • 🇫🇷 **Français**\n"
            "🇵🇱 **Polski** • 🇷🇺 **Русский** • 🇪🇸 **Español**"
        ),
        color=EMBED_COLOR
    )
    lang_embed.set_footer(text="Dilediğiniz zaman tekrar seçim yaparak dillerinizi güncelleyebilirsiniz.")
    await ctx.send(embed=lang_embed, view=LanguageSelectView())


if __name__ == "__main__":
    if not TOKEN or TOKEN == "YOUR_DISCORD_BOT_TOKEN_HERE":
        print("\n" + "=" * 60)
        print("[HATA] Lütfen 'config.json' dosyasına botunuzun tokenını girin!")
        print("Token almak için: https://discord.com/developers/applications")
        print("=" * 60 + "\n")
    else:
        try:
            bot.run(TOKEN)
        except discord.errors.PrivilegedIntentsRequired:
            print("\n" + "=" * 70)
            print("[HATA] Discord Developer Portal'da 'Privileged Gateway Intents' KAPALI!")
            print("Lütfen şu linke gidin:")
            print("https://discord.com/developers/applications/1568854096298119319/bot")
            print("Ve şu 2 seçeneği AÇIP kaydedin:")
            print("1. [x] SERVER MEMBERS INTENT")
            print("2. [x] MESSAGE CONTENT INTENT")
            print("=" * 70 + "\n")
        except Exception as e:
            print(f"[HATA] Bot çalışırken bir hata oluştu: {e}")
