// TruckRoadMP Universal Internationalization (i18n) Engine

const translations = {
    tr: {
        // Topbar
        nav_community: 'Topluluk',
        nav_vtc: 'VTC Şirketleri',
        nav_ranking: 'Sürücü Sıralaması',
        nav_bans: 'Ceza Kayıtları',
        nav_rules: 'Resmi Kurallar',
        nav_social: 'Sosyal Medya',
        nav_contact: 'Bizimle iletişime geçin',
        tab_cockpit: 'KOKPİT',
        tab_events: 'ETKİNLİKLER',
        tab_mods: 'MODLAR',
        tab_servers: 'SUNUCU DURUMU',
        btn_login: 'GİRİŞ YAP',
        btn_play: 'OYNA',
        btn_verify: 'Dosya Doğrula',
        system_ready: 'v1.53.x Uyumlu • Sistem Hazır',

        // Cockpit
        convoy_badge: 'RESMİ AÇILIŞ SEFERİ',
        convoy_title: 'Büyük Türkiye & Balkanlar Açılış Konvoyu',
        convoy_route: 'İstanbul ➔ Sofya ➔ Belgrad ➔ Münih',
        convoy_time: '2.450 km - Cumartesi 21:00 TSİ',
        convoy_btn_route: 'Sefer Planı & Rota',
        convoy_btn_notes: 'v0.2.0 Beta Notları',
        tachograph_title: 'DİJİTAL TAKOGRAF & SÜRÜŞ İSTATİSTİKLERİ',
        stat_today: 'BUGÜN OYNAMA',
        stat_week: 'BU HAFTA',
        stat_month: 'BU AY',
        stat_total_play: 'TOPLAM OYNAMA',
        stat_total_km: 'AYLIK MESAFE',
        stat_month_km: 'AYLIK MESAFE',
        stat_total_km_all: 'TOPLAM MESAFE',
        stat_session: 'BU OTURUM',
        status_ready: 'Garajda Hazır • Takip Aktif',

        // Settings Header
        settings_title: 'Ayarlar',
        settings_desc: 'TruckRoadMP başlatıcı ve oyun yapılandırma merkezi.',
        btn_show_launcher_files: 'Başlatıcı Dosyalarını Göster',
        btn_show_app_data: 'Uygulama Verilerini Göster',
        btn_show_logs: 'Günlükleri Göster',

        // Settings - Launcher Section
        group_launcher: 'Launcher',
        label_theme: 'Tema:',
        theme_dark: 'Karanlık',
        theme_light: 'Açık',
        label_language: 'Dil:',
        lang_tr: 'Otomatik (Türkçe)',
        lang_en: 'English',
        opt_close_on_launch: 'Oyuna başlarken başlatıcıyı kapatın',
        opt_season_effects: 'Sezon etkilerini göster (yeniden başlatma gerektirir)',
        opt_start_windows: 'Windows ile birlikte başlat',
        opt_discord_rpc: 'Discord Zengin Varlık (Discord RPC)',
        label_install_path: 'TruckRoadMP kurulum dizini:',
        group_vtc: 'Oyun İçi Oyuncu Tagı (Player Tag)',
        label_vtc_tag: 'Oyuncu Tagı:',
        label_vtc_color: 'Tag Rengi:',
        group_radio: 'Kabin Canlı Tır Radyosu (live_streams.sii)',
        btn_install_radio: '🎵 Kabin Canlı Radyolarını Kur / Güncelle',
        radio_desc: 'Euro Truck Simulator 2 ve ATS içinde kabin radyonuzda (R tuşu) dinleyebileceğiniz 10 adet canlı radyo istasyonu.',
        btn_browse: 'Gözat',
        btn_open_folder: 'Klasörü Aç',
        btn_auto_detect: 'Otomatik',

        // Settings - Games
        group_ets2: 'Euro Truck Simulator 2',
        badge_steam_vac: 'Resmi Steam & VAC Lisanslı',
        label_game_path: 'Oyun dizinine giden yol',
        opt_steam_vac: 'Resmi Steam & Valve Anti-Cheat (VAC) Doğrulaması (Zorunlu)',
        label_launch_args: 'Konsol seçenekleri (gelişmiş):',
        group_ats: 'American Truck Simulator',
        badge_optional: 'İsteğe Bağlı',

        // Settings - In-game notice & save bar
        overlay_notice_title: 'Oyun İçi Ayarlar (DirectX 11 TAB Overlay):',
        overlay_notice_desc: 'Telsiz (CB Radio) ses seviyesi, mandallama bip sesi (Roger Beep), diğer tırların çizim mesafesi (Player LOD), far kalitesi ve TAB şeffaflığı gibi tüm oyun içi ayarlar; <strong>oyun esnasında TAB tuşuna basılı tutup [Çark] ayarlar simgesine tıklanarak canlı olarak ayarlanır.</strong>',
        btn_restore_defaults: 'Varsayılanlara Sıfırla',
        btn_save_settings: 'Kaydet',

        // Toasts
        toast_saved: 'Tüm ayarlar başarıyla kaydedildi!',
        toast_reset: 'Tüm ayarlar varsayılana sıfırlandı.',
        toast_folder_opened: 'Klasör açıldı.',
        toast_theme_changed: 'Tema güncellendi: ',
        toast_lang_changed: 'Dil değiştirildi: Türkçe'
    },
    en: {
        // Topbar
        nav_community: 'Community',
        nav_vtc: 'VTC Companies',
        nav_ranking: 'Driver Leaderboards',
        nav_bans: 'Ban Records',
        nav_rules: 'Official Rules',
        nav_social: 'Social Media',
        nav_contact: 'Contact Us',
        tab_cockpit: 'COCKPIT',
        tab_events: 'EVENTS',
        tab_mods: 'MODS',
        tab_servers: 'SERVER STATUS',
        btn_login: 'LOGIN',
        btn_play: 'PLAY',
        btn_verify: 'Verify Files',
        system_ready: 'v1.53.x Compatible • System Ready',

        // Cockpit
        convoy_badge: 'OFFICIAL OPENING CONVOY',
        convoy_title: 'Grand Turkey & Balkans Opening Convoy',
        convoy_route: 'Istanbul ➔ Sofia ➔ Belgrade ➔ Munich',
        convoy_time: '2,450 km - Saturday 21:00 UTC+3',
        convoy_btn_route: 'Route & Convoy Plan',
        convoy_btn_notes: 'v0.2.0 Beta Notes',
        tachograph_title: 'DIGITAL TACHOGRAPH & DRIVING STATISTICS',
        stat_today: 'PLAYTIME TODAY',
        stat_week: 'THIS WEEK',
        stat_month: 'THIS MONTH',
        stat_total_play: 'TOTAL PLAYTIME',
        stat_total_km: 'MONTHLY DISTANCE',
        stat_month_km: 'MONTHLY DISTANCE',
        stat_total_km_all: 'TOTAL DISTANCE',
        stat_session: 'THIS SESSION',
        status_ready: 'Ready in Garage • Tracking Active',

        // Settings Header
        settings_title: 'Settings',
        settings_desc: 'TruckRoadMP launcher and game configuration hub.',
        btn_show_launcher_files: 'Show Launcher Files',
        btn_show_app_data: 'Show App Data',
        btn_show_logs: 'Show Logs',

        // Settings - Launcher Section
        group_launcher: 'Launcher',
        label_theme: 'Theme:',
        theme_dark: 'Dark',
        theme_light: 'Light',
        label_language: 'Language:',
        lang_tr: 'Turkish (Türkçe)',
        lang_en: 'English',
        opt_close_on_launch: 'Close launcher when game starts',
        opt_season_effects: 'Show seasonal effects (requires restart)',
        opt_start_windows: 'Start with Windows',
        opt_discord_rpc: 'Discord Rich Presence (RPC)',
        label_install_path: 'TruckRoadMP installation directory:',
        group_vtc: 'In-Game Player Tag',
        label_vtc_tag: 'Player Tag:',
        label_vtc_color: 'Tag Color:',
        group_radio: 'Cabin Live Truck Radio (live_streams.sii)',
        btn_install_radio: '🎵 Install / Update Cabin Live Radios',
        radio_desc: '10 high-bitrate live radio stations for Euro Truck Simulator 2 & ATS playable directly from the in-cabin radio (R key).',
        btn_browse: 'Browse',
        btn_open_folder: 'Open Folder',
        btn_auto_detect: 'Auto Detect',

        // Settings - Games
        group_ets2: 'Euro Truck Simulator 2',
        badge_steam_vac: 'Official Steam & VAC Licensed',
        label_game_path: 'Game directory path',
        opt_steam_vac: 'Official Steam & Valve Anti-Cheat (VAC) Verification (Required)',
        label_launch_args: 'Console launch options (advanced):',
        group_ats: 'American Truck Simulator',
        badge_optional: 'Optional',

        // Settings - In-game notice & save bar
        overlay_notice_title: 'In-Game Settings (DirectX 11 TAB Overlay):',
        overlay_notice_desc: 'CB Radio volume, Roger Beep mic click, other truck rendering distance (Player LOD), headlight quality, and TAB transparency are adjusted live inside the game by <strong>holding TAB and clicking the [Gear] settings icon.</strong>',
        btn_restore_defaults: 'Reset to Defaults',
        btn_save_settings: 'Save',

        // Toasts
        toast_saved: 'All settings have been successfully saved!',
        toast_reset: 'All settings reset to defaults.',
        toast_folder_opened: 'Folder opened.',
        toast_theme_changed: 'Theme updated: ',
        toast_lang_changed: 'Language changed: English'
    }
};

let currentLanguage = 'tr';

function t(key) {
    const langDict = translations[currentLanguage] || translations.tr;
    return langDict[key] || (translations.tr && translations.tr[key]) || key;
}

window.t = t;

window.setLanguage = function(lang, notify = true) {
    if (!translations[lang]) {
        lang = 'tr';
    }
    currentLanguage = lang;
    localStorage.setItem('tr_lang', lang);

    const sel = document.getElementById('selectLanguage');
    if (sel && sel.value !== lang) {
        sel.value = lang;
    }

    applyLanguageToDOM();

    if (window.api && window.api.saveAppConfig) {
        window.api.saveAppConfig({ language: lang }).catch(() => {});
    }

    if (notify && typeof showToast === 'function') {
        showToast(lang === 'en' ? 'Language changed: English' : 'Dil değiştirildi: Türkçe');
    }
};

window.getCurrentLanguage = function() {
    return currentLanguage;
};

function applyLanguageToDOM() {
    const dict = translations[currentLanguage] || translations.tr;

    // Translate elements marked with data-i18n
    document.querySelectorAll('[data-i18n]').forEach(el => {
        const key = el.getAttribute('data-i18n');
        if (dict[key]) {
            el.innerHTML = dict[key];
        }
    });

    // Translate placeholder attributes
    document.querySelectorAll('[data-i18n-ph]').forEach(el => {
        const key = el.getAttribute('data-i18n-ph');
        if (dict[key]) {
            el.setAttribute('placeholder', dict[key]);
        }
    });

    // Translate title attributes
    document.querySelectorAll('[data-i18n-title]').forEach(el => {
        const key = el.getAttribute('data-i18n-title');
        if (dict[key]) {
            el.setAttribute('title', dict[key]);
        }
    });
}

window.applyLanguageToDOM = applyLanguageToDOM;

document.addEventListener('DOMContentLoaded', () => {
    const savedLang = localStorage.getItem('tr_lang') || 'tr';
    window.setLanguage(savedLang, false);
});
