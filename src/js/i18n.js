// TruckRoadMP Localization Engine (Default: Turkish `tr`, live `tr`/`en` switcher)
(function () {
  const TRANSLATIONS = {
    tr: {
      splash_subtitle: 'YOLA HAZIRLANIYOR',
      splash_checking: 'Güncellemeler kontrol ediliyor...',
      splash_detecting: 'Oyunlar ve hesap oturumu doğrulanıyor...',
      splash_ready: 'Sistem hazır',

      nav_games: 'Oyunlar',
      nav_news: 'Haberler',
      nav_map: 'Harita',
      nav_map_full: 'Canlı Harita',
      nav_settings: 'Ayarlar',
      nav_support: 'Destek',

      btn_sign_in: 'Giriş Yap',
      btn_sign_out: 'Çıkış Yap',
      btn_open_ets2: "ETS 2'yi Aç",
      btn_open_ats: "ATS'yi Aç",
      btn_launch_ets2: "ETS 2'yi Başlat",
      btn_launch_ats: "ATS'yi Başlat",
      btn_change_game: 'Oyun Değiştir',
      btn_back: 'Geri',
      btn_save: 'Kaydet',
      btn_close: 'Kapat',
      btn_later: 'Sonra',
      btn_update_now: 'Şimdi Güncelle',
      btn_refresh: 'Yenile',
      btn_copy_diag: 'Bilgiyi Kopyala',

      ats_not_installed: 'Kurulu değil · Yakında',
      ats_coming_soon: 'Yakında',
      ats_ready_installed: 'Kurulu · Hazır',

      ready_to_play: 'Oynamaya Hazır',
      path_missing: 'Oyun Klasörü Eksik',
      up_to_date: 'Güncel',
      update_available: 'Güncelleme Mevcut',
      server_local: 'Yerel Sunucu',
      server_custom: 'Özel IP',
      server_events: 'Etkinlik',
      btn_connect_short: 'Bağlan',
      map_custom_placeholder: '127.0.0.1:24699 veya IP:Port',
      status_offline: 'Çevrimdışı',
      status_online: 'Çevrimiçi',
      drivers_online: '{n} sürücü çevrimiçi',
      drivers_count: '{n} sürücü',
      drivers_on_road: '{n} sürücü şu an yolda',

      stat_today: 'Bugün',
      stat_total_play: 'Toplam Sürüş',
      stat_total_km: 'Toplam Mesafe',
      stat_server_time: 'Sunucu Saati',

      tag_update: 'GÜNCELLEME',
      tag_community: 'TOPLULUK',
      tag_live: 'CANLI',
      tag_events: 'ETKİNLİK',
      quick_discord_title: 'Discord Topluluğu',
      quick_discord_sub: 'Duyurular, destek ve sürücü sohbeti',
      quick_map_title: 'Canlı Harita',
      quick_convoys_title: 'Konvoylar',
      quick_convoys_sub: 'Haftalık topluluk seferleri ve rotalar',
      latest_announcements: 'SON DUYURULAR',

      map_search_placeholder: 'Oyuncu veya şehir ara...',
      map_tab_players: 'Oyuncular',
      map_tab_events: 'Yol Olayları',
      map_players_online: 'Çevrimiçi sürücüler',
      map_events_active: 'Aktif yol olayları',
      map_overview: 'Genel Bakış',
      map_layers: 'Katmanlar',
      map_hide_list: 'Listeyi Gizle',
      map_show_list: 'Listeyi Göster',
      map_layer_cities: 'Şehirler',
      map_layer_roads: 'Otoyol Koridorları',
      map_layer_ncz: 'Güvenli Bölgeler (NCZ)',
      map_ncz_short: 'Güvenli Bölge (NCZ)',
      map_empty_players: 'Şu an çevrimiçi sürücü bulunmuyor.',
      map_empty_events: 'Şu an aktif yol olayı bulunmuyor.',
      map_server_offline: 'Seçili sunucu şu an çevrimdışı.',

      weather_clear: 'Açık',
      weather_cloudy: 'Bulutlu',
      weather_rain: 'Yağmurlu',
      weather_storm: 'Fırtına',

      event_accident: 'Kaza',
      event_roadwork: 'Yol Çalışması',
      event_police: 'Polis Kontrolü',

      set_game_location: 'OYUN KONUMU',
      set_ets2_folder: 'Euro Truck Simulator 2 Klasörü',
      set_ats_folder: 'American Truck Simulator Klasörü (İsteğe Bağlı)',
      game_linked: 'Oyun bağlı.',
      game_not_linked: 'Oyun bulunamadı — klasörü seçin veya Steam\'de arayın.',
      btn_change_folder: 'Klasör Değiştir',
      btn_find_steam: "Steam'de Bul",
      set_telemetry_mods: 'TELEMETRİ & MODLAR',
      set_telemetry_desc: 'TruckRoadMP, çok oyunculu senkronizasyon ve 60 Hz roads.bin AI trafik için SCS telemetri köprüsünü otomatik doğrular.',
      btn_check_telemetry: 'Telemetri Kontrol Et',
      btn_verify_files: 'Dosyaları Doğrula',
      btn_open_mods: 'Mod Klasörünü Aç',
      btn_install_radio: 'Kabin Radyosu Kur',
      set_close_on_launch: 'Oyun başlayınca sıfır yük moduna geç',
      set_close_on_launch_desc: 'Oyun açıldığında pencere gizlenir, öncelik düşürülür ve tüm arka plan sorguları durur.',
      set_discord_rpc: 'Discord Zengin Varlık (RPC)',
      set_discord_rpc_desc: 'Discord profilinizde aktif sunucu ve sürüş durumunu gösterir.',
      set_start_windows: 'Windows ile birlikte başlat',
      set_start_windows_desc: 'Bilgisayar açıldığında TruckRoadMP Başlatıcıyı hazır tutar.',
      set_sound_fx: 'Arayüz Ses Efektleri',
      set_sound_fx_desc: 'Buton tıklama ve bildirim seslerini açar veya kapatır.',
      set_vtc_tag: 'Sanal Şirket (VTC) Etiketi',
      set_launch_params: 'BAŞLATMA PARAMETRELERİ',
      set_extra_params: 'Ek ETS 2 Başlatma Parametreleri',
      set_params_hint: 'Desteklenenler: -nointro, -unlimitedlog, -64bit, -rdevice dx11, -mm_pool_size <n>, -mm_max_resource_size <n>, -mm_max_tmp_buffers_size <n>.',
      set_lang_ui: 'DİL & ARAYÜZ',
      set_language: 'Başlatıcı Dili',
      set_background: 'Vitrin Arka Planı',
      set_updates_account: 'GÜNCELLEMELER & HESAP',
      btn_check_updates: 'Güncelleme Kontrol Et',
      btn_manage_account: 'Hesabı Yönet',

      sup_logs_title: 'GÜNLÜK DOSYALARI & ONARIM',
      sup_logs_heading: 'Hata Bildirimi ve Log Klasörü',
      sup_logs_desc: 'Bağlantı veya oyun içi sorun yaşadığınızda client.log ve launcher.log dosyalarını destek ekibiyle paylaşabilirsiniz.',
      btn_open_logs: 'Log Klasörünü Aç',
      btn_open_install: 'Kurulum Klasörü',
      sup_comm_title: 'TOPLULUK & İLETİŞİM',
      sup_comm_heading: 'Discord Destek Sunucusu',
      sup_comm_desc: 'Geliştirici duyuruları, konvoy duyuruları ve canlı teknik destek için resmi TruckRoadMP Discord sunucusuna katılın.',
      btn_join_discord: "Discord'a Katıl",
      btn_release_notes: 'Sürüm Notları',
      sup_controls_title: 'OYUN İÇİ KISAYOLLAR',
      kbd_tab: 'Yakındaki Oyuncular',
      kbd_chat: 'Sohbet Penceresi',
      kbd_lobby: 'Lobi / Sunucu Değiştir',
      kbd_cb: 'Telsiz (CB Radio)',
      kbd_fix: 'Aracı Onar',
      kbd_hud: 'Arayüzü Gizle / Göster',
      sup_diag_title: 'SİSTEM TANILAMA',

      ticker_whats_new: 'Yenilikler',
      ticker_new_badge: 'YENİ',
      ticker_about: 'Hakkında',

      auth_modal_title: 'TruckRoadMP Hesap Yönetimi',
      auth_tab_login: 'Giriş Yap',
      auth_tab_register: 'Kayıt Ol',
      upd_modal_title: 'Yeni Güncelleme Mevcut',
      upd_downloading: 'İndiriliyor...',
      about_title: 'TruckRoadMP Hakkında & Sürüm Notları',
      about_tagline: '60 Hz Sunucu-Otoriter Çok Oyunculu Simülasyon Platformu',
      verify_title: 'Dosya Doğrulama Sonuçları'
    },
    en: {
      splash_subtitle: 'GETTING YOU ON THE ROAD',
      splash_checking: 'Checking for updates...',
      splash_detecting: 'Verifying games and session...',
      splash_ready: 'Ready to roll',

      nav_games: 'Games',
      nav_news: 'News',
      nav_map: 'Map',
      nav_map_full: 'Live Map',
      nav_settings: 'Settings',
      nav_support: 'Support',

      btn_sign_in: 'Sign In',
      btn_sign_out: 'Sign Out',
      btn_open_ets2: 'Open ETS 2',
      btn_open_ats: 'Open ATS',
      btn_launch_ets2: 'Play ETS 2',
      btn_launch_ats: 'Play ATS',
      btn_change_game: 'Change game',
      btn_back: 'Back',
      btn_save: 'Save',
      btn_close: 'Close',
      btn_later: 'Later',
      btn_update_now: 'Update Now',
      btn_refresh: 'Refresh',
      btn_copy_diag: 'Copy Diagnostics',

      ats_not_installed: 'Not installed · Coming soon',
      ats_coming_soon: 'Coming soon',
      ats_ready_installed: 'Installed · Ready',

      ready_to_play: 'Ready to play',
      path_missing: 'Game Folder Missing',
      up_to_date: 'Up to date',
      update_available: 'Update available',
      server_local: 'Local Server',
      server_custom: 'Custom IP',
      server_events: 'Events',
      btn_connect_short: 'Connect',
      map_custom_placeholder: '127.0.0.1:24699 or IP:Port',
      status_offline: 'Offline',
      status_online: 'Online',
      drivers_online: '{n} drivers online',
      drivers_count: '{n} drivers',
      drivers_on_road: '{n} driving now',

      stat_today: 'Today',
      stat_total_play: 'Total Drive',
      stat_total_km: 'Total Distance',
      stat_server_time: 'Server Clock',

      tag_update: 'UPDATE',
      tag_community: 'COMMUNITY',
      tag_live: 'LIVE',
      tag_events: 'EVENTS',
      quick_discord_title: 'Discord Community',
      quick_discord_sub: 'Announcements, support & driver lounge',
      quick_map_title: 'Live Map',
      quick_convoys_title: 'Convoys',
      quick_convoys_sub: 'Weekly community runs and routes',
      latest_announcements: 'LATEST ANNOUNCEMENTS',

      map_search_placeholder: 'Search players or cities...',
      map_tab_players: 'Players',
      map_tab_events: 'Road Incidents',
      map_players_online: 'Players online',
      map_events_active: 'Active road incidents',
      map_overview: 'Overview',
      map_layers: 'Layers',
      map_hide_list: 'Hide list',
      map_show_list: 'Show list',
      map_layer_cities: 'Cities',
      map_layer_roads: 'Highway Corridors',
      map_layer_ncz: 'Safe Zones (NCZ)',
      map_ncz_short: 'Safe Zone (NCZ)',
      map_empty_players: 'No drivers online right now.',
      map_empty_events: 'No active road incidents right now.',
      map_server_offline: 'Selected server is currently offline.',

      weather_clear: 'Clear',
      weather_cloudy: 'Cloudy',
      weather_rain: 'Rain',
      weather_storm: 'Storm',

      event_accident: 'Accident',
      event_roadwork: 'Roadwork',
      event_police: 'Police Checkpoint',

      set_game_location: 'GAME LOCATION',
      set_ets2_folder: 'Euro Truck Simulator 2 Folder',
      set_ats_folder: 'American Truck Simulator Folder (Optional)',
      game_linked: 'Game linked.',
      game_not_linked: 'Game not found — choose folder or find in Steam.',
      btn_change_folder: 'Change folder',
      btn_find_steam: 'Find in Steam',
      set_telemetry_mods: 'TELEMETRY & MODS',
      set_telemetry_desc: 'TruckRoadMP automatically validates the SCS telemetry bridge for multiplayer sync and 60 Hz roads.bin AI traffic.',
      btn_check_telemetry: 'Check telemetry',
      btn_verify_files: 'Verify files',
      btn_open_mods: 'Open mod folder',
      btn_install_radio: 'Install Cabin Radio',
      set_close_on_launch: 'Zero-load mode while in-game',
      set_close_on_launch_desc: 'Hides window, lowers priority, and suspends all polling & rendering while playing.',
      set_discord_rpc: 'Discord Rich Presence (RPC)',
      set_discord_rpc_desc: 'Displays active server and driving status on your Discord profile.',
      set_start_windows: 'Start with Windows',
      set_start_windows_desc: 'Launches TruckRoadMP automatically on sign-in.',
      set_sound_fx: 'UI Sound Effects',
      set_sound_fx_desc: 'Toggles subtle click and notification audio feedback.',
      set_vtc_tag: 'Virtual Trucking Company (VTC) Tag',
      set_launch_params: 'LAUNCH PARAMETERS',
      set_extra_params: 'Extra ETS 2 Launch Parameters',
      set_params_hint: 'Supported: -nointro, -unlimitedlog, -64bit, -rdevice dx11, -mm_pool_size <n>, -mm_max_resource_size <n>, -mm_max_tmp_buffers_size <n>.',
      set_lang_ui: 'LANGUAGE & INTERFACE',
      set_language: 'Launcher Language',
      set_background: 'Showcase Background',
      set_updates_account: 'UPDATES & ACCOUNT',
      btn_check_updates: 'Check for updates',
      btn_manage_account: 'Manage account',

      sup_logs_title: 'LOGS & DIAGNOSTICS',
      sup_logs_heading: 'Bug Reports & Log Folder',
      sup_logs_desc: 'Open the folder containing client.log and launcher.log when reporting connectivity or in-game issues.',
      btn_open_logs: 'Open Logs Folder',
      btn_open_install: 'Install Folder',
      sup_comm_title: 'COMMUNITY & HELP',
      sup_comm_heading: 'Discord Support Server',
      sup_comm_desc: 'Join the official TruckRoadMP Discord server for announcements, convoys, and live support.',
      btn_join_discord: 'Join Discord',
      btn_release_notes: 'Release Notes',
      sup_controls_title: 'IN-GAME SHORTCUTS',
      kbd_tab: 'Nearby Drivers',
      kbd_chat: 'Chat Window',
      kbd_lobby: 'Lobby / Switch Server',
      kbd_cb: 'CB Radio Push-to-Talk',
      kbd_fix: 'Repair Truck',
      kbd_hud: 'Toggle HUD',
      sup_diag_title: 'SYSTEM DIAGNOSTICS',

      ticker_whats_new: "What's new",
      ticker_new_badge: 'NEW',
      ticker_about: 'About',

      auth_modal_title: 'TruckRoadMP Account',
      auth_tab_login: 'Sign In',
      auth_tab_register: 'Register',
      upd_modal_title: 'Update Available',
      upd_downloading: 'Downloading...',
      about_title: 'About TruckRoadMP & Release Notes',
      about_tagline: '60 Hz Server-Authoritative Multiplayer Simulation Platform',
      verify_title: 'File Verification Results'
    }
  };

  let currentLang = localStorage.getItem('trmp_lang') || 'tr';
  if (currentLang !== 'tr' && currentLang !== 'en') currentLang = 'tr';

  function t(key, vars) {
    const dict = TRANSLATIONS[currentLang] || TRANSLATIONS.tr;
    let str = (dict && dict[key] !== undefined) ? dict[key] : (TRANSLATIONS.tr[key] || key);
    if (vars && typeof vars === 'object') {
      Object.keys(vars).forEach((k) => {
        str = str.replace(new RegExp(`\\{${k}\\}`, 'g'), String(vars[k]));
      });
    }
    return str;
  }

  function applyTranslations() {
    document.documentElement.lang = currentLang;
    document.querySelectorAll('[data-i18n]').forEach((el) => {
      const key = el.getAttribute('data-i18n');
      if (key) el.textContent = t(key);
    });
    document.querySelectorAll('[data-i18n-placeholder]').forEach((el) => {
      const key = el.getAttribute('data-i18n-placeholder');
      if (key) el.setAttribute('placeholder', t(key));
    });

    const btnTr = document.getElementById('langBtnTr');
    const btnEn = document.getElementById('langBtnEn');
    if (btnTr) btnTr.classList.toggle('active', currentLang === 'tr');
    if (btnEn) btnEn.classList.toggle('active', currentLang === 'en');

    if (typeof window.__trmp_onLanguageChanged === 'function') {
      window.__trmp_onLanguageChanged(currentLang);
    }
  }

  function setLanguage(lang, persist = true) {
    currentLang = (lang === 'en') ? 'en' : 'tr';
    localStorage.setItem('trmp_lang', currentLang);
    applyTranslations();
    if (persist && window.api && window.api.saveAppConfig) {
      window.api.saveAppConfig({ language: currentLang }).catch(() => {});
    }
  }

  window.t = t;
  window.setLanguage = setLanguage;
  window.getCurrentLanguage = () => currentLang;
  window.applyTranslations = applyTranslations;

  document.addEventListener('DOMContentLoaded', applyTranslations);
})();
