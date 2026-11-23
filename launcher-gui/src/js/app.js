// TruckRoadMP Modern Desktop Launcher — Master UI Controller (v0.3.15)
// Zero-Load Suspension Mode · 2-Stage Games Flow · LiveDirectoryQuery (0x17/0x18) · Offline Ready
(function () {
  // Track any intervals/RAFs so __trmp_setSuspended(true) guarantees ZERO background ticks
  const activeIntervals = new Set();
  const activeRafs = new Set();
  const origSetInterval = window.setInterval.bind(window);
  const origClearInterval = window.clearInterval.bind(window);
  const origRaf = window.requestAnimationFrame.bind(window);
  const origCancelRaf = window.cancelAnimationFrame.bind(window);

  window.setInterval = function (fn, ms, ...args) {
    const id = origSetInterval(fn, ms, ...args);
    activeIntervals.add(id);
    return id;
  };
  window.clearInterval = function (id) {
    activeIntervals.delete(id);
    return origClearInterval(id);
  };
  window.requestAnimationFrame = function (cb) {
    const id = origRaf((ts) => {
      activeRafs.delete(id);
      cb(ts);
    });
    activeRafs.add(id);
    return id;
  };
  window.cancelAnimationFrame = function (id) {
    activeRafs.delete(id);
    return origCancelRaf(id);
  };

  let isSuspended = false;

  // Called by Rust backend on WindowHideForGame / minimize / restore
  window.__trmp_setSuspended = function (suspended) {
    isSuspended = Boolean(suspended);
    if (isSuspended) {
      document.documentElement.classList.add('trmp-suspended');
      activeIntervals.forEach((id) => origClearInterval(id));
      activeIntervals.clear();
      activeRafs.forEach((id) => origCancelRaf(id));
      activeRafs.clear();
    } else {
      document.documentElement.classList.remove('trmp-suspended');
    }
    if (window.soundFX) {
      if (typeof window.soundFX.setSuspended === 'function') {
        window.soundFX.setSuspended(isSuspended);
      } else if (isSuspended && typeof window.soundFX.suspend === 'function') {
        window.soundFX.suspend();
      }
    }
    if (window.LiveMap && window.LiveMap.setSuspended) {
      window.LiveMap.setSuspended(isSuspended);
    }
  };

  // App State
  const appState = {
    version: window.__TRMP_VERSION__ || 'v0.3.15',
    activeTab: 'games',
    gamesStage: 'selector', // 'selector' | 'showcase'
    selectedGame: 'ets2',   // 'ets2' | 'ats'
    config: {
      ets2Path: '',
      atsPath: '',
      launchArgs: '-nointro -unlimitedlog -64bit -rdevice dx11',
      atsLaunchArgs: '-nointro -64bit',
      language: 'tr',
      closeOnLaunch: true,
      discordRpc: true,
      startWithWindows: false,
      soundEffects: true,
      soundVolume: 0.30,
      vtcTag: '[TRMP]',
      serverHost: 'olivia.hidencloud.com',
      serverPort: 24699
    },
    detectedGames: {
      ets2: { found: false, gameRoot: '' },
      ats: { found: false, gameRoot: '' }
    },
    directory: {
      online: false,
      pingMs: 0,
      data: null
    },
    pendingUpdate: null,
    changelog: [],
    diagnostics: null,
    selectedBackground: localStorage.getItem('trmp_showcase_bg') || 'assets/truck_scania_branded.webp',
    isLaunching: false,
    inGame: false
  };

  const BUILTIN_BACKGROUNDS = [
    { name: 'ETS 2 Sunset', url: 'backgrounds/ets2_sunset.jpg', fallback: 'assets/truck_scania_branded.webp' },
    { name: 'Scania V8', url: 'assets/truck_scania_branded.webp', fallback: 'assets/truck_scania_branded.webp' },
    { name: 'Gece Konvoyu', url: 'assets/truck_convoy.webp', fallback: 'assets/truck_convoy.webp' },
    { name: 'Klasik Dorse', url: 'assets/truckroadmp_classic_trailer.webp', fallback: 'assets/truck_scania_branded.webp' }
  ];

  const ANNOUNCEMENTS = [
    {
      id: 'v0313-engine',
      date: '22.11.2026',
      image: 'assets/cargo_servers.webp',
      titleTr: 'Sıfır Yük Oyun Modu ve Yerel Win32 Optimizasyonu',
      titleEn: 'Zero-Load In-Game Mode & Native Win32 Optimization',
      excerptTr: 'tasklist.exe ve netstat.exe çağrıları tamamen kaldırıldı; ETS 2 açıkken başlatıcı CPU yükü sıfıra indirildi.',
      excerptEn: 'Eliminated all tasklist.exe/netstat.exe spawns and dropped launcher CPU load to near-zero while driving.',
      bodyTr: 'TruckRoadMP v0.3.14 ile başlatıcı süreç denetimi tamamen Win32 CreateToolhelp32Snapshot çekirdek API\'sine taşındı. ETS 2 açıldığında pencere gizlenir, işlem önceliği BELOW_NORMAL_CLASS düzeyine düşürülür, canlı harita sorguları ve tüm CSS/Canvas işlemleri anında duraklatılır. Paylaşılan bellek (246 B) ve Ed25519 tek kullanımlık bilet yenilemesi ise arka planda kesintisiz çalışmaya devam eder.',
      bodyEn: 'With TruckRoadMP v0.3.14, process tracking uses native Win32 CreateToolhelp32Snapshot directly with zero child process spawns. When ETS 2 launches, the window hides, process priority lowers to BELOW_NORMAL_CLASS, and all live directory polling & animations suspend cleanly while 246 B SharedMem Ed25519 ticket refresh stays active.'
    },
    {
      id: 'roads-bin-ai',
      date: '18.11.2026',
      image: 'assets/cargo_car_transporter.webp',
      titleTr: '60 Hz Sunucu-Otoriter roads.bin AI Trafik',
      titleEn: '60 Hz Server-Authoritative roads.bin AI Traffic',
      excerptTr: 'Tüm sürücüler için aynı zaman, aynı hava durumu ve roads.bin harita grafiği üzerinde senkronize yapay zeka araçları.',
      excerptEn: 'Unified world clock, synchronized weather, and server-authoritative AI traffic on roads.bin road graphs.',
      bodyTr: 'TruckRoad Europe 1 sunucusu, roads.bin yol ağı üzerinden tüm sürücülere senkronize AI trafik akışı ve dinamik yol olayları (kaza, yol çalışması, polis kontrolü) yayınlar. 130 km/s hız sınırı ve güvenli bölge (NCZ) koruması 60 Hz hızında doğrulanır.',
      bodyEn: 'TruckRoad Europe 1 broadcasts synchronized AI traffic across the roads.bin road network alongside dynamic road incidents (accidents, roadworks, police checkpoints), enforcing the 130 km/h speed limit and Safe Zones (NCZ) at 60 Hz.'
    },
    {
      id: 'convoys',
      date: '14.11.2026',
      image: 'assets/cargo_excavator.webp',
      titleTr: 'Topluluk Konvoyları & Oyun İçi Lobi',
      titleEn: 'Community Convoys & In-Game Lobby',
      excerptTr: 'Oyun içi F9 lobi ekranından sunucu seçin, canlı haritadan konvoy arkadaşlarını takip edin.',
      excerptEn: 'Pick servers from the redesigned F9 in-game lobby and track convoy friends on the live map.',
      bodyTr: 'ETS 2 ana menüsünde açılan yeni tam ekran TruckRoadMP Lobisi ile doğrudan sunucu doluluğunu görebilir ve tek tıkla sürüşe geçebilirsiniz. Resmi hafta sonu konvoy duyuruları ve VTC buluşmaları için Discord topluluğumuza katılın.',
      bodyEn: 'The redesigned fullscreen in-game lobby lets you check live server capacity and jump straight into driving. Join our Discord community for weekly official convoy routes and VTC events.'
    }
  ];

  // --------------------------------------------------------------------------
  // Toast Notifications
  // --------------------------------------------------------------------------
  let toastTimer = null;
  function showToast(msg, type = 'success') {
    if (type === 'error') {
      playError();
    }
    let existing = document.querySelector('.trmp-toast');
    if (existing) existing.remove();
    if (toastTimer) clearTimeout(toastTimer);

    const el = document.createElement('div');
    el.className = `trmp-toast ${type}`;
    el.textContent = msg;
    document.body.appendChild(el);

    toastTimer = setTimeout(() => {
      el.remove();
    }, 3200);
  }
  window.showToast = showToast;

  function playHover() {
    if (window.soundFX && window.soundFX.playHover && appState.config.soundEffects !== false) {
      window.soundFX.playHover();
    }
  }

  function playClick() {
    if (window.soundFX && window.soundFX.playClick && appState.config.soundEffects !== false) {
      window.soundFX.playClick();
    }
  }

  function playSwitch() {
    if (window.soundFX && window.soundFX.playSwitch && appState.config.soundEffects !== false) {
      window.soundFX.playSwitch();
    }
  }

  function playConfirm() {
    if (window.soundFX && window.soundFX.playConfirm && appState.config.soundEffects !== false) {
      window.soundFX.playConfirm();
    }
  }

  function playError() {
    if (window.soundFX && window.soundFX.playError && appState.config.soundEffects !== false) {
      window.soundFX.playError();
    }
  }

  // --------------------------------------------------------------------------
  // Splash Screen Boot Sequence
  // --------------------------------------------------------------------------
  function setSplashProgress(pct, statusKey) {
    const fill = document.getElementById('splashProgressFill');
    const txt = document.getElementById('splashStatusText');
    if (fill) fill.style.width = `${Math.min(100, Math.max(5, pct))}%`;
    if (txt && statusKey) txt.textContent = window.t ? window.t(statusKey) : statusKey;
  }

  function hideSplashScreen() {
    const overlay = document.getElementById('splashOverlay');
    if (!overlay || overlay.classList.contains('splash-hidden')) return;
    overlay.classList.add('splash-hiding');
    setTimeout(() => {
      overlay.classList.add('splash-hidden');
      // Detach the splash artwork: a hidden <img> keeps its decoded bitmap in
      // the WebView2 GPU process for the whole launcher lifetime.
      const hero = document.getElementById('splashHeroImg');
      if (hero && hero.parentElement) hero.parentElement.removeChild(hero);
    }, 300);
  }

  async function bootLauncher() {
    setSplashProgress(18, 'splash_checking');

    // Parallel startup queries (fast, non-blocking)
    const tasks = [];

    if (window.api?.getAppVersion) {
      tasks.push(window.api.getAppVersion().then((res) => {
        if (res && res.version) appState.version = res.version;
      }).catch(() => {}));
    }

    if (window.api?.getAppConfig) {
      tasks.push(window.api.getAppConfig().then((cfg) => {
        if (cfg) {
          appState.config = { ...appState.config, ...cfg };
          if (cfg.language && window.setLanguage) {
            window.setLanguage(cfg.language, false);
          }
        }
      }).catch(() => {}));
    }

    if (window.api?.autoDetectAllGames) {
      tasks.push(window.api.autoDetectAllGames().then((res) => {
        if (res && res.detected) {
          appState.detectedGames = res.detected;
        }
      }).catch(() => {}));
    }

    if (window.api?.getChangelog) {
      tasks.push(window.api.getChangelog().then((res) => {
        if (res && Array.isArray(res.entries)) {
          appState.changelog = res.entries;
        }
      }).catch(() => {}));
    }

    await Promise.all(tasks);
    setSplashProgress(55, 'splash_detecting');

    // Apply loaded config & version across UI
    applyVersionLabels();
    applyAudioSettingLabels();
    populateSettingsUI();
    updateGameDetectionUI();
    renderChangelogModalContent();
    // The announcements grid and the background picker hold heavy art. They are
    // rendered on demand (news / settings tab) so the WebView2 GPU process does
    // not decode them while the launcher is showing the game selector.
    applyShowcaseBackground(appState.selectedBackground);

    // Check updates & live directory (bounded timeout so splash never hangs offline)
    const softChecks = [];
    if (window.api?.checkForUpdates) {
      softChecks.push(
        Promise.race([
          window.api.checkForUpdates(),
          new Promise((resolve) => setTimeout(() => resolve(null), 1600))
        ]).then((res) => {
          if (res && res.updateAvailable) {
            setPendingUpdate(res);
          }
          if (res && res.releaseNotes && res.releaseNotes.trim()) {
            const desc = document.getElementById('newsHeroDesc');
            // The release notes arrive as markdown; strip the markup so the hero
            // shows a clean sentence instead of '## ...' headings and bullets.
            if (desc) desc.textContent = stripMarkdown(res.releaseNotes).slice(0, 260);
          }
        }).catch(() => {})
      );
    }

    if (window.api?.getLiveDirectory) {
      softChecks.push(
        Promise.race([
          window.api.getLiveDirectory(appState.config.serverHost, appState.config.serverPort),
          new Promise((resolve) => setTimeout(() => resolve(null), 1400))
        ]).then((res) => {
          if (res) handleLiveDirectoryUpdate(res);
        }).catch(() => {})
      );
    }

    if (window.api?.getDriverStats) {
      softChecks.push(window.api.getDriverStats().then(updateDriverStatsStrip).catch(() => {}));
    }

    await Promise.all(softChecks);
    setSplashProgress(100, 'splash_ready');

    setTimeout(hideSplashScreen, 260);
  }

  // --------------------------------------------------------------------------
  // Navigation & 2-Stage Games Routing
  // --------------------------------------------------------------------------
  function updateTitlebarTabLabel() {
    const el = document.getElementById('titlebarActiveTabLabel');
    if (!el) return;
    const t = window.t || ((k) => k);
    if (appState.activeTab === 'games') {
      if (appState.gamesStage === 'showcase') {
        el.textContent = appState.selectedGame === 'ats' ? 'ATS' : 'ETS 2';
      } else {
        el.textContent = t('nav_games');
      }
    } else if (appState.activeTab === 'news') {
      el.textContent = t('nav_news');
    } else if (appState.activeTab === 'map') {
      el.textContent = t('nav_map_full');
    } else if (appState.activeTab === 'settings') {
      el.textContent = t('nav_settings');
    } else if (appState.activeTab === 'support') {
      el.textContent = t('nav_support');
    }
  }

  // ---------------------------------------------------------------------------
  // Deferred background mounting
  //
  // WebView2 keeps ONE DECODED bitmap per image URL for as long as the element
  // exists in the DOM. A background that is present but hidden still costs RAM
  // (a 3840x2143 source is 31 MB decoded, a 1376x768 one is 4 MB). Every heavy
  // art layer therefore carries its URL in a data-bg attribute and is only
  // mounted when its panel actually becomes visible.
  // ---------------------------------------------------------------------------

  // Turns a markdown blob (release notes, changelog) into a plain sentence.
  function stripMarkdown(md) {
    return String(md || '')
      .replace(/^\s{0,3}#{1,6}\s*/gm, '')      // headings
      .replace(/^\s{0,3}[-*+]\s+/gm, '')        // list bullets
      .replace(/^\s{0,3}\d+\.\s+/gm, '')        // ordered list markers
      .replace(/!\[[^\]]*\]\([^)]*\)/g, '')     // images
      .replace(/\[([^\]]*)\]\([^)]*\)/g, '$1')   // links -> label
      .replace(/[*_`>#]/g, '')                  // emphasis / code / quotes
      .replace(/\r?\n{2,}/g, ' ')                // paragraph breaks
      .replace(/\s*\r?\n\s*/g, ' ')              // line breaks
      .replace(/\s{2,}/g, ' ')
      .trim();
  }
  function mountDeferredBackgrounds(scope) {
    const root = scope || document;
    root.querySelectorAll('[data-bg]').forEach((el) => {
      if (el.dataset.bgMounted === '1') return;
      const url = el.getAttribute('data-bg');
      if (!url) return;
      const fallback = el.getAttribute('data-bg-fallback');
      el.style.backgroundImage = fallback ? `url('${url}'), url('${fallback}')` : `url('${url}')`;
      el.dataset.bgMounted = '1';
    });
  }

  let announcementsRendered = false;
  let backgroundChoicesLoaded = false;

  function switchTab(tab) {
    playSwitch();
    appState.activeTab = tab;

    document.querySelectorAll('.nav-item').forEach((btn) => {
      btn.classList.toggle('active', btn.getAttribute('data-tab') === tab);
    });
    document.querySelectorAll('.view-panel').forEach((panel) => {
      panel.classList.toggle('active', panel.id === `view-${tab}`);
    });

    if (window.LiveMap && window.LiveMap.setActive) {
      window.LiveMap.setActive(tab === 'map');
    }
    if (tab === 'support') {
      refreshDiagnosticsUI();
    }
    if (tab === 'news') {
      // The news art is only decoded when the news tab is opened.
      const newsPanel = document.getElementById('view-news');
      if (newsPanel) mountDeferredBackgrounds(newsPanel);
      if (!announcementsRendered) {
        announcementsRendered = true;
        renderAnnouncements();
      }
    }
    if (tab === 'settings' && !backgroundChoicesLoaded) {
      backgroundChoicesLoaded = true;
      loadBackgroundChoices();
    }
    updateTitlebarTabLabel();
  }
  window.switchTab = switchTab;

  function openGameShowcase(gameKey) {
    playSwitch();
    appState.selectedGame = gameKey === 'ats' ? 'ats' : 'ets2';
    appState.gamesStage = 'showcase';
    document.getElementById('gamesStageSelector')?.classList.remove('active');
    document.getElementById('gamesStageShowcase')?.classList.add('active');

    // Mount the showcase art only now that the stage is on screen (the
    // WebView2 GPU process would otherwise decode a 8 MB bitmap for a hidden
    // panel for the whole launcher lifetime).
    const showcaseStage = document.getElementById('gamesStageShowcase');
    if (showcaseStage) mountDeferredBackgrounds(showcaseStage);

    const logoImg = document.getElementById('showcaseLogoImg');
    const logoImgAts = document.getElementById('showcaseLogoImgAts');
    const showcaseBg = document.getElementById('showcaseBgLayer');
    const launchText = document.getElementById('btnLaunchGameText');
    const t = window.t || ((k) => k);

    if (appState.selectedGame === 'ats') {
      // ATS gets the official ATS logo image - no plain text, same as HaulMP.
      if (logoImg) logoImg.style.display = 'none';
      if (logoImgAts) logoImgAts.style.display = 'block';
      // The American truck is mirrored so it faces the same way as the reference.
      if (showcaseBg) {
        showcaseBg.classList.add('cine-mirror');
        showcaseBg.setAttribute('data-bg', 'assets/cinematic_ats.webp');
        showcaseBg.dataset.bgMounted = '0';
      }
      if (launchText && !appState.inGame && !appState.isLaunching) {
        launchText.textContent = t('btn_launch_ats');
      }
    } else {
      if (logoImg) logoImg.style.display = 'block';
      if (logoImgAts) logoImgAts.style.display = 'none';
      if (showcaseBg) {
        showcaseBg.classList.remove('cine-mirror');
        showcaseBg.setAttribute('data-bg', appState.selectedBackground || 'assets/truck_scania_branded.webp');
        showcaseBg.dataset.bgMounted = '0';
      }
      if (launchText && !appState.inGame && !appState.isLaunching) {
        launchText.textContent = t('btn_launch_ets2');
      }
    }

    updateGameDetectionUI();
    updateTitlebarTabLabel();
  }
  window.openGameShowcase = openGameShowcase;

  function backToGameSelector() {
    playSwitch();
    appState.gamesStage = 'selector';
    document.getElementById('gamesStageShowcase')?.classList.remove('active');
    document.getElementById('gamesStageSelector')?.classList.add('active');
    updateTitlebarTabLabel();
  }
  window.backToGameSelector = backToGameSelector;

  function handleAtsCardClick() {
    playClick();
    const atsFound = Boolean(appState.detectedGames?.ats?.found || (appState.config.atsPath && appState.config.atsPath.trim()));
    if (atsFound) {
      openGameShowcase('ats');
    } else {
      showToast('American Truck Simulator henüz kurulmamış. Ayarlardan klasör seçebilirsiniz.', 'info');
      switchTab('settings');
    }
  }
  window.handleAtsCardClick = handleAtsCardClick;

  // --------------------------------------------------------------------------
  // LiveDirectoryQuery (UDP 0x17/0x18) Consumer
  // --------------------------------------------------------------------------
  function formatWorldClock(minutes) {
    const total = ((Math.floor(Number(minutes) || 720) % 1440) + 1440) % 1440;
    const hh = String(Math.floor(total / 60)).padStart(2, '0');
    const mm = String(total % 60).padStart(2, '0');
    return `${hh}:${mm}`;
  }

  function handleLiveDirectoryUpdate(payload) {
    if (!payload) return;
    appState.directory = payload;

    const europe1 = payload.servers?.europe1 || payload;
    const local = payload.servers?.local || null;

    const euOnline = Boolean(europe1?.online);
    const euData = europe1?.data || {};
    const euCount = Number(euData.players_online) || 0;
    const euPing = Number(europe1?.pingMs) || 0;

    const localOnline = Boolean(local?.online);
    const localData = local?.data || {};
    const localCount = Number(localData.players_online) || 0;
    const localPing = Number(local?.pingMs) || 0;

    const activeOnline = euOnline || localOnline || Boolean(payload.online);
    const activeData = euOnline ? euData : (localOnline ? localData : (payload.data || {}));
    const activeCount = euOnline ? euCount : (localOnline ? localCount : (Number(activeData.players_online) || 0));
    const activePing = euOnline ? euPing : (localOnline ? localPing : (Number(payload.pingMs) || 0));
    const activeLabel = euOnline
      ? 'Europe 1'
      : (localOnline ? (window.t ? window.t('server_local') : 'Yerel Sunucu') : 'Europe 1');

    const t = window.t || ((k) => k);

    // Topbar pill
    const topDot = document.getElementById('topbarServerDot');
    const topTxt = document.getElementById('topbarServerText');
    if (topDot) topDot.className = `status-dot ${activeOnline ? 'online' : 'offline'}`;
    if (topTxt) {
      topTxt.textContent = activeOnline
        ? `${activeLabel} · ${activeCount} (${activePing} ms)`
        : `Europe 1 · ${t('status_offline')}`;
    }

    // Selector ETS 2 live driver count
    const selDot = document.getElementById('selectorEts2Dot');
    const selTxt = document.getElementById('selectorEts2Drivers');
    if (selDot) selDot.className = `status-dot ${activeOnline ? 'online' : 'offline'}`;
    if (selTxt) {
      selTxt.textContent = activeOnline
        ? t('drivers_online', { n: activeCount })
        : t('status_offline');
    }

    // Showcase Europe 1 chip
    const chipEu = document.getElementById('chipEurope1');
    const chipDot = document.getElementById('chipEurope1Dot');
    const chipCount = document.getElementById('chipEurope1Count');
    if (chipDot) chipDot.className = `status-dot ${euOnline ? 'online' : 'offline'}`;
    if (chipCount) {
      chipCount.textContent = euOnline
        ? `${t('drivers_count', { n: euCount })} · ${euPing} ms`
        : t('status_offline');
    }

    // Showcase Local Server (`127.0.0.1:24699`) chip — auto-shown when online or selected
    const chipLocal = document.getElementById('chipLocalServer');
    const chipLocalDot = document.getElementById('chipLocalDot');
    const chipLocalCount = document.getElementById('chipLocalCount');
    const isLocalSelected = appState.config.serverHost === '127.0.0.1';
    if (chipLocal) {
      chipLocal.style.display = (localOnline || isLocalSelected) ? 'inline-flex' : 'none';
      chipLocal.classList.toggle('selected', isLocalSelected);
    }
    if (chipEu) {
      chipEu.classList.toggle('selected', !isLocalSelected);
    }
    if (chipLocalDot) {
      chipLocalDot.className = `status-dot ${localOnline ? 'online' : 'offline'}`;
    }
    if (chipLocalCount) {
      chipLocalCount.textContent = localOnline
        ? `${t('drivers_count', { n: localCount })} · ${localPing} ms`
        : t('status_offline');
    }

    // Showcase world clock
    const clockEl = document.getElementById('statServerClockVal');
    if (clockEl) {
      clockEl.textContent = activeOnline ? formatWorldClock(activeData.game_time_minutes) : '--:--';
    }

    // News quick card live count
    const newsMapCount = document.getElementById('newsLiveMapCount');
    if (newsMapCount) {
      newsMapCount.textContent = activeOnline ? t('drivers_on_road', { n: activeCount }) : t('status_offline');
    }

    // Forward to dirty-flag Canvas 2D Live Map
    if (window.LiveMap && window.LiveMap.updateData) {
      window.LiveMap.updateData(payload);
    }
  }

  async function selectTargetServer(host, port, label) {
    playConfirm();
    appState.config.serverHost = host;
    appState.config.serverPort = port;
    const isLocal = host === '127.0.0.1';
    document.getElementById('chipEurope1')?.classList.toggle('selected', !isLocal);
    document.getElementById('chipLocalServer')?.classList.toggle('selected', isLocal);
    if (window.LiveMap && window.LiveMap.selectServer) {
      window.LiveMap.selectServer(isLocal ? 'local' : 'europe1');
    }
    if (window.api?.saveAppConfig) {
      await window.api.saveAppConfig({ serverHost: host, serverPort: port }).catch(() => {});
    }
    showToast(`Sunucu seçildi: ${label} (${host}:${port})`);
  }
  window.selectTargetServer = selectTargetServer;

  // --------------------------------------------------------------------------
  // Game Launch & Lifecycle (Preserves Auth, Ticket, SharedMem, hideForGame)
  // --------------------------------------------------------------------------
  function updateLaunchButtonState() {
    const btn = document.getElementById('btnLaunchGame');
    const txt = document.getElementById('btnLaunchGameText');
    const t = window.t || ((k) => k);
    if (!btn || !txt) return;

    btn.classList.remove('in-game');
    btn.disabled = false;

    if (appState.inGame) {
      btn.classList.add('in-game');
      btn.disabled = true;
      txt.textContent = 'YOLDASIN';
    } else if (appState.isLaunching) {
      btn.disabled = true;
      txt.textContent = 'BAŞLATILIYOR...';
    } else if (appState.pendingUpdate) {
      txt.textContent = t('btn_update_now');
    } else {
      txt.textContent = appState.selectedGame === 'ats' ? t('btn_launch_ats') : t('btn_launch_ets2');
    }
  }

  async function handleLaunchSelectedGame() {
    if (appState.isLaunching || appState.inGame) return;

    if (appState.pendingUpdate) {
      playClick();
      showLauncherUpdateModal(appState.pendingUpdate);
      return;
    }

    if (typeof window.isUserAuthenticated === 'function' && !window.isUserAuthenticated()) {
      showToast('Oyuna girmek için önce hesabınızla giriş yapmalısınız!', 'error');
      if (window.openAuthModal) {
        window.openAuthModal('login', 'Oyuna bağlanabilmek için lütfen TruckRoadMP hesabınızla giriş yapın.');
      }
      return;
    }

    playConfirm();
    appState.isLaunching = true;
    updateLaunchButtonState();

    try {
      const res = await window.api.launchGame(appState.selectedGame);
      if (res && !res.success) {
        appState.isLaunching = false;
        updateLaunchButtonState();
        if (res.code === 'AUTH_REQUIRED' && window.openAuthModal) {
          window.openAuthModal('login', res.error);
        }
        showToast(res.error || 'Oyun başlatılamadı.', 'error');
      }
    } catch (err) {
      appState.isLaunching = false;
      updateLaunchButtonState();
      showToast('Başlatma hatası: ' + (err.message || err), 'error');
    }
  }
  window.handleLaunchSelectedGame = handleLaunchSelectedGame;

  function bindGameStatusListener() {
    if (!window.api?.onGameStatusUpdate) return;
    window.api.onGameStatusUpdate((data) => {
      if (!data) return;
      if (data.state === 'launching_game' || data.state === 'starting' || data.state === 'injecting') {
        appState.isLaunching = true;
        updateLaunchButtonState();
      } else if (data.state === 'in_game') {
        appState.isLaunching = false;
        appState.inGame = true;
        updateLaunchButtonState();

        if (appState.config.closeOnLaunch !== false && window.api?.hideForGame) {
          setTimeout(() => {
            window.api.hideForGame();
          }, 1200);
        }
      } else if (data.state === 'idle' || data.state === 'error') {
        appState.isLaunching = false;
        appState.inGame = false;
        updateLaunchButtonState();
        if (data.state === 'error' && data.message) {
          showToast(data.message, 'error');
        }
      }
    });
  }

  // --------------------------------------------------------------------------
  // Driver Stats Strip
  // --------------------------------------------------------------------------
  function formatPlaytime(sec) {
    const s = Math.max(0, Number(sec) || 0);
    const h = Math.floor(s / 3600);
    const m = Math.floor((s % 3600) / 60);
    if (h === 0) return `${m} dk`;
    return m === 0 ? `${h} sa` : `${h} sa ${m} dk`;
  }

  function formatKm(km) {
    const v = Number(km) || 0;
    if (v > 0 && v < 100) return `${(Math.round(v * 10) / 10).toLocaleString('tr-TR')} km`;
    return `${Math.round(v).toLocaleString('tr-TR')} km`;
  }

  function updateDriverStatsStrip(stats) {
    if (!stats) return;
    const todayEl = document.getElementById('statTodayVal');
    const totalPlayEl = document.getElementById('statTotalPlayVal');
    const totalKmEl = document.getElementById('statTotalKmVal');
    if (todayEl) todayEl.textContent = formatPlaytime(stats.todaySeconds);
    if (totalPlayEl) totalPlayEl.textContent = formatPlaytime(stats.totalSeconds);
    if (totalKmEl) totalKmEl.textContent = formatKm(stats.totalDistanceKm);
  }

  // --------------------------------------------------------------------------
  // Backgrounds & Settings
  // --------------------------------------------------------------------------
  function applyShowcaseBackground(url) {
    const bgEl = document.getElementById('showcaseBgLayer');
    const target = url || 'assets/truck_scania_branded.webp';

    // Do NOT probe the image with an <img> here: a probe decodes the full
    // bitmap immediately even though the showcase is not on screen yet. The art
    // is mounted lazily when the showcase actually opens.
    //
    // The selector cards keep their own cinematic hero art - the showcase
    // background is a separate choice and must not overwrite them.
    if (bgEl) {
      bgEl.setAttribute('data-bg', target);
      bgEl.dataset.bgMounted = '0';
    }
  }

  async function loadBackgroundChoices() {
    const grid = document.getElementById('bgPickerGrid');
    if (!grid) return;

    const list = [...BUILTIN_BACKGROUNDS];
    if (window.api?.getBackgrounds) {
      try {
        const res = await window.api.getBackgrounds();
        if (res && Array.isArray(res.backgrounds)) {
          res.backgrounds.forEach((b) => {
            if (!list.some((x) => x.url === b.url)) {
              list.push({ name: b.name.replace(/\.[^.]+$/, ''), url: b.url, fallback: 'assets/truck_scania_branded.webp' });
            }
          });
        }
      } catch (_) {}
    }

    grid.innerHTML = list.map((item) => {
      const active = appState.selectedBackground === item.url ? ' active' : '';
      return `
        <button class="bg-choice${active}" data-bg="${item.url}" data-bg-fallback="${item.fallback}" onclick="selectShowcaseBg('${item.url}')">
          <span>${window.escapeHtml ? window.escapeHtml(item.name) : item.name}</span>
        </button>
      `;
    }).join('');
    mountDeferredBackgrounds(grid);
  }

  window.selectShowcaseBg = function (url) {
    playClick();
    appState.selectedBackground = url;
    localStorage.setItem('trmp_showcase_bg', url);
    applyShowcaseBackground(url);
    loadBackgroundChoices();
    // Re-mount immediately when the showcase is already on screen.
    if (appState.gamesStage === 'showcase') {
      const showcaseStage = document.getElementById('gamesStageShowcase');
      if (showcaseStage) mountDeferredBackgrounds(showcaseStage);
    }
    showToast('Vitrin arka planı güncellendi.');
  };

  function applyAudioSettingLabels() {
    const isEn = window.getCurrentLanguage && window.getCurrentLanguage() === 'en';
    const fxTitle = document.getElementById('labelSoundEffectsTitle');
    const fxDesc = document.getElementById('labelSoundEffectsDesc');
    const volTitle = document.getElementById('labelSoundVolumeTitle');
    const volDesc = document.getElementById('labelSoundVolumeDesc');
    const slider = document.getElementById('sliderSoundVolume');

    if (fxTitle) fxTitle.textContent = isEn ? 'Interface Sounds' : 'Arayüz Sesleri';
    if (fxDesc) {
      fxDesc.textContent = isEn
        ? 'Toggles subtle hover, click, switch and alert audio feedback.'
        : 'Buton tıklama, geçiş ve bildirim seslerini açar veya kapatır.';
    }
    if (volTitle) volTitle.textContent = isEn ? 'Sound Volume' : 'Ses Seviyesi';
    if (volDesc) {
      volDesc.textContent = isEn
        ? 'Master volume level for interface sound effects.'
        : 'Arayüz ses efektlerinin ana ses düzeyi.';
    }
    if (slider) slider.setAttribute('aria-label', isEn ? 'Sound Volume' : 'Ses Seviyesi');
  }

  function syncSoundVolumeUI(volume01, enabled) {
    const clamped = Number.isFinite(Number(volume01))
      ? Math.min(1, Math.max(0, Number(volume01)))
      : 0.30;
    const pct = Math.round(clamped * 100);
    const slider = document.getElementById('sliderSoundVolume');
    const readout = document.getElementById('soundVolumeReadout');
    const row = document.getElementById('soundVolumeRow');

    if (slider) {
      slider.value = String(pct);
      slider.style.setProperty('--range-pct', `${pct}%`);
      slider.disabled = !enabled;
    }
    if (readout) readout.textContent = `%${pct}`;
    if (row) row.classList.toggle('is-muted', !enabled);
  }

  function populateSettingsUI() {
    const cfg = appState.config;
    const ets2Input = document.getElementById('inputEts2Path');
    const atsInput = document.getElementById('inputAtsPath');
    const argsInput = document.getElementById('inputLaunchArgs');
    const vtcInput = document.getElementById('inputVtcTag');

    if (ets2Input) ets2Input.value = cfg.ets2Path || '';
    if (atsInput) atsInput.value = cfg.atsPath || '';
    if (argsInput) argsInput.value = cfg.launchArgs || '';
    if (vtcInput) vtcInput.value = cfg.vtcTag || '[TRMP]';

    const chkClose = document.getElementById('toggleCloseOnLaunch');
    const chkRpc = document.getElementById('toggleDiscordRpc');
    const chkWin = document.getElementById('toggleStartWithWindows');
    const chkSfx = document.getElementById('toggleSoundEffects');
    const soundEnabled = cfg.soundEffects !== false;
    const soundVolume = (typeof cfg.soundVolume === 'number' && Number.isFinite(cfg.soundVolume))
      ? Math.min(1, Math.max(0, cfg.soundVolume))
      : 0.30;
    appState.config.soundVolume = soundVolume;

    if (chkClose) chkClose.checked = cfg.closeOnLaunch !== false;
    if (chkRpc) chkRpc.checked = cfg.discordRpc !== false;
    if (chkWin) chkWin.checked = cfg.startWithWindows === true;
    if (chkSfx) chkSfx.checked = soundEnabled;

    if (window.soundFX) {
      if (typeof window.soundFX.setEnabled === 'function') {
        window.soundFX.setEnabled(soundEnabled);
      } else {
        window.soundFX.enabled = soundEnabled;
      }
      if (typeof window.soundFX.setVolume === 'function') {
        window.soundFX.setVolume(soundVolume);
      }
    }
    syncSoundVolumeUI(soundVolume, soundEnabled);
  }

  function updateGameDetectionUI() {
    const t = window.t || ((k) => k);
    const ets2Ok = Boolean(appState.detectedGames?.ets2?.found || (appState.config.ets2Path && appState.config.ets2Path.trim()));
    const atsOk = Boolean(appState.detectedGames?.ats?.found || (appState.config.atsPath && appState.config.atsPath.trim()));

    const ets2Dot = document.getElementById('ets2LinkDot');
    const ets2Txt = document.getElementById('ets2LinkText');
    if (ets2Dot) ets2Dot.className = `status-dot ${ets2Ok ? 'online' : 'offline'}`;
    if (ets2Txt) ets2Txt.textContent = ets2Ok ? t('game_linked') : t('game_not_linked');

    const readyDot = document.getElementById('showcaseReadyDot');
    const readyLabel = document.getElementById('showcaseReadyLabel');
    const activeOk = appState.selectedGame === 'ats' ? atsOk : ets2Ok;
    if (readyDot) readyDot.className = `status-dot ${activeOk ? 'online' : 'offline'}`;
    if (readyLabel) readyLabel.textContent = activeOk ? t('ready_to_play') : t('path_missing');

    // ATS Selector card state.
    //
    // TruckRoadMP does not run an American Truck Simulator server yet, so the
    // ATS entry is a TEASER: it always reads "Yakında" and the button stays
    // disabled - even when ATS itself is installed on the machine.
    const atsCard = document.getElementById('selectorAtsCard');
    const atsDot = document.getElementById('selectorAtsDot');
    const atsStatus = document.getElementById('selectorAtsStatusText');
    const atsBtn = document.getElementById('btnOpenAts');
    const atsBtnTxt = document.getElementById('btnOpenAtsText');
    if (atsCard) {
      atsCard.classList.add('game-muted');
      atsCard.classList.remove('game-active');
    }
    if (atsDot) atsDot.className = 'status-dot';
    if (atsStatus) atsStatus.textContent = t('ats_coming_soon');
    if (atsBtn) {
      atsBtn.className = 'btn-ghost-pill';
      atsBtn.disabled = true;
      atsBtn.setAttribute('aria-disabled', 'true');
      atsBtn.title = t('ats_coming_soon');
    }
    if (atsBtnTxt) atsBtnTxt.textContent = t('ats_coming_soon');
  }

  window.browseEts2Folder = async function () {
    playClick();
    if (!window.api?.selectEts2Folder) return;
    const res = await window.api.selectEts2Folder();
    if (res && res.success && res.path) {
      appState.config.ets2Path = res.path;
      const el = document.getElementById('inputEts2Path');
      if (el) el.value = res.path;
      updateGameDetectionUI();
      showToast(`ETS 2 klasörü bağlandı: ${res.path}`);
    }
  };

  window.browseAtsFolder = async function () {
    playClick();
    if (!window.api?.selectAtsFolder) return;
    const res = await window.api.selectAtsFolder();
    if (res && res.success && res.path) {
      appState.config.atsPath = res.path;
      const el = document.getElementById('inputAtsPath');
      if (el) el.value = res.path;
      updateGameDetectionUI();
      showToast(`ATS klasörü bağlandı: ${res.path}`);
    }
  };

  window.findGamesInSteam = async function () {
    playClick();
    const fn = window.api?.findInSteam || window.api?.autoDetectAllGames;
    if (!fn) return;
    const res = await fn();
    if (res && res.detected) {
      appState.detectedGames = res.detected;
      const found = [];
      if (res.detected.ets2?.found) {
        appState.config.ets2Path = res.detected.ets2.gameRoot;
        found.push('ETS 2');
      }
      if (res.detected.ats?.found) {
        appState.config.atsPath = res.detected.ats.gameRoot;
        found.push('ATS');
      }
      populateSettingsUI();
      updateGameDetectionUI();
      if (found.length > 0) {
        showToast(`Steam kütüphanesinde bulundu: ${found.join(' & ')}`);
      } else {
        showToast('Steam kütüphanelerinde oyun bulunamadı. Klasörü elle seçebilirsiniz.', 'error');
      }
    }
  };

  window.checkTelemetryUI = async function () {
    playClick();
    if (!window.api?.checkTelemetry) return;
    const res = await window.api.checkTelemetry({ gameType: 'ets2', repair: true });
    if (res && res.installed) {
      showToast(res.repaired ? 'Telemetri eklentisi otomatik kuruldu ve doğrulandı!' : 'SCS Telemetri eklentisi kurulu ve sağlıklı.');
    } else {
      showToast('Telemetri eklentisi doğrulanamadı. Önce ETS 2 klasörünü seçin.', 'error');
    }
  };

  window.saveLaunchParamsUI = async function () {
    playClick();
    const val = (document.getElementById('inputLaunchArgs')?.value || '').trim();
    appState.config.launchArgs = val;
    if (window.api?.saveLaunchParams) {
      await window.api.saveLaunchParams({ launchArgs: val });
    } else if (window.api?.saveAppConfig) {
      await window.api.saveAppConfig({ launchArgs: val });
    }
    showToast('Başlatma parametreleri kaydedildi.');
  };

  window.saveVtcTagUI = async function () {
    playClick();
    const val = (document.getElementById('inputVtcTag')?.value || '').trim();
    appState.config.vtcTag = val;
    if (window.api?.saveAppConfig) {
      await window.api.saveAppConfig({ vtcTag: val });
    }
    showToast('VTC etiketi kaydedildi.');
  };

  window.saveToggleSetting = async function (prop, checked) {
    const isChecked = Boolean(checked);
    appState.config[prop] = isChecked;
    if (prop === 'soundEffects') {
      if (window.soundFX) {
        if (typeof window.soundFX.setEnabled === 'function') {
          window.soundFX.setEnabled(isChecked);
        } else {
          window.soundFX.enabled = isChecked;
        }
      }
      syncSoundVolumeUI(appState.config.soundVolume, isChecked);
    }
    playClick();
    if (window.api?.saveAppConfig) {
      await window.api.saveAppConfig({ [prop]: isChecked }).catch(() => {});
    }
    showToast('Ayar kaydedildi.');
  };

  // Slider preview throttle — the preview tick fires while the knob is dragged,
  // but not more often than this (keeps the drag smooth and the mix pleasant).
  const SOUND_PREVIEW_THROTTLE_MS = 85;
  let lastSoundPreviewAt = 0;

  function playVolumePreview(vol) {
    if (appState.config.soundEffects === false) return;
    if (!(vol > 0)) return;
    const now = typeof performance !== 'undefined' ? performance.now() : Date.now();
    if (now - lastSoundPreviewAt < SOUND_PREVIEW_THROTTLE_MS) return;
    lastSoundPreviewAt = now;
    playSwitch();
  }

  window.handleSoundVolumeInput = function (pctValue) {
    const pct = Math.min(100, Math.max(0, Math.round(Number(pctValue) || 0)));
    const vol = Math.round(pct) / 100;
    appState.config.soundVolume = vol;
    if (window.soundFX && typeof window.soundFX.setVolume === 'function') {
      window.soundFX.setVolume(vol);
    }
    syncSoundVolumeUI(vol, appState.config.soundEffects !== false);
    // Live preview: audible while the slider is being dragged.
    playVolumePreview(vol);
  };

  window.handleSoundVolumeChange = async function (pctValue) {
    const pct = Math.min(100, Math.max(0, Math.round(Number(pctValue) || 0)));
    const vol = Math.round(pct) / 100;
    appState.config.soundVolume = vol;
    if (window.soundFX && typeof window.soundFX.setVolume === 'function') {
      window.soundFX.setVolume(vol);
    }
    syncSoundVolumeUI(vol, appState.config.soundEffects !== false);
    if (appState.config.soundEffects !== false && vol > 0) {
      playClick();
    }
    if (window.api?.saveAppConfig) {
      await window.api.saveAppConfig({ soundVolume: vol }).catch(() => {});
    }
  };

  window.changeLanguageUI = function (lang) {
    playClick();
    appState.config.language = lang;
    if (window.setLanguage) window.setLanguage(lang, true);
  };

  window.openModFolderUI = function () {
    playClick();
    window.api?.openModFolder?.();
  };

  window.installRadioUI = async function () {
    playClick();
    if (!window.api?.installLiveStreams) return;
    const res = await window.api.installLiveStreams();
    if (res && res.success) {
      showToast(`${res.stationCount || 10} kabin radyo istasyonu yüklendi!`);
    } else {
      showToast((res && res.error) || 'Radyo yüklenemedi.', 'error');
    }
  };

  // --------------------------------------------------------------------------
  // Updates, Verification, News & Support
  // --------------------------------------------------------------------------
  function applyVersionLabels() {
    const v = appState.version || 'v0.3.15';
    const t = window.t || ((k) => k);
    const tb = document.getElementById('titlebarVersionBadge');
    const ab = document.getElementById('aboutVersionBadge');
    const sc = document.getElementById('showcaseVersionStatus');
    const sv = document.getElementById('settingsVersionLine');
    if (tb) tb.textContent = v;
    if (ab) ab.textContent = v;
    if (sc) sc.textContent = appState.pendingUpdate
      ? `${t('update_available')} (${appState.pendingUpdate.latestVersion})`
      : `${t('up_to_date')} ${v}`;
    if (sv) sv.textContent = appState.pendingUpdate
      ? `${v} · ${t('update_available')}: ${appState.pendingUpdate.latestVersion}`
      : `${v} · ${t('up_to_date')}`;
  }

  function setPendingUpdate(info) {
    appState.pendingUpdate = info || null;
    applyVersionLabels();
    updateLaunchButtonState();
  }

  window.checkForUpdatesManual = async function () {
    playClick();
    if (!window.api?.checkForUpdates) return;
    showToast('Güncellemeler kontrol ediliyor...');
    const res = await window.api.checkForUpdates();
    if (res && res.updateAvailable) {
      setPendingUpdate(res);
      showLauncherUpdateModal(res);
    } else {
      showToast(`TruckRoadMP güncel (${appState.version}).`);
    }
  };

  function showLauncherUpdateModal(info) {
    const modal = document.getElementById('launcherUpdateModal');
    if (!modal || !info) return;
    const meta = document.getElementById('launcherUpdateMeta');
    const notes = document.getElementById('launcherUpdateNotes');
    if (meta) {
      meta.innerHTML = `Mevcut: <strong>${info.currentVersion || appState.version}</strong> → Yeni: <strong style="color:#F59E0B;">${info.latestVersion || ''}</strong>`;
    }
    if (notes) {
      notes.textContent = (info.releaseNotes || 'Yeni kararlı sürüm indirilmeye hazır.').slice(0, 600);
    }
    modal.classList.add('active');
  }
  window.showLauncherUpdateModal = showLauncherUpdateModal;

  window.closeLauncherUpdateModal = function () {
    document.getElementById('launcherUpdateModal')?.classList.remove('active');
  };

  window.handleStartLauncherUpdate = async function () {
    if (!appState.pendingUpdate || !window.api?.applyUpdate) return;
    playConfirm();
    const btn = document.getElementById('btnApplyUpdateAction');
    const box = document.getElementById('launcherUpdateProgressBox');
    if (btn) { btn.disabled = true; btn.textContent = 'İndiriliyor...'; }
    if (box) box.style.display = 'block';

    const res = await window.api.applyUpdate(
      appState.pendingUpdate.downloadUrl || '',
      appState.pendingUpdate.latestVersion || appState.version
    );
    if (res && res.success) {
      showToast('Güncelleme kuruldu, başlatıcı yeniden başlatılıyor...');
      setTimeout(() => window.api?.restartLauncher?.(), 1500);
    } else {
      showToast((res && res.error) || 'Güncelleme indirilemedi.', 'error');
      if (btn) { btn.disabled = false; btn.textContent = 'Şimdi Güncelle'; }
    }
  };

  window.verifyFilesUI = async function () {
    playClick();
    const modal = document.getElementById('verifyModal');
    const list = document.getElementById('verifyResultsList');
    const sum = document.getElementById('verifySummaryStatus');
    if (modal) modal.classList.add('active');
    if (list) list.innerHTML = '<div class="field-hint">Dosyalar kontrol ediliyor...</div>';
    if (!window.api?.verifyFiles) return;
    const res = await window.api.verifyFiles();
    if (list && res && Array.isArray(res.checks)) {
      list.innerHTML = res.checks.map((c) => `
        <div style="display:flex; justify-content:space-between; align-items:center; padding:8px 0; border-bottom:1px solid var(--border-subtle); font-size:13px;">
          <span>${window.escapeHtml ? window.escapeHtml(c.name) : c.name}</span>
          <strong style="color:${c.exists ? '#10B981' : '#EF4444'};">${c.exists ? 'HAZIR' : 'EKSİK'}</strong>
        </div>
      `).join('');
    }
    if (sum) {
      sum.textContent = res && res.allOk
        ? 'Tüm TruckRoadMP dosyaları eksiksiz ve hazır.'
        : 'Bazı bileşenler eksik görünüyor.';
      sum.style.color = res && res.allOk ? '#10B981' : '#F59E0B';
    }
  };

  window.closeVerifyModal = function () {
    document.getElementById('verifyModal')?.classList.remove('active');
  };

  function renderAnnouncements() {
    const grid = document.getElementById('announcementsGrid');
    if (!grid) return;
    const isEn = window.getCurrentLanguage && window.getCurrentLanguage() === 'en';
    grid.innerHTML = ANNOUNCEMENTS.map((a) => `
      <article class="announce-card" onclick="openNewsDetail('${a.id}')">
        <div class="announce-thumb" data-bg="${a.image}"></div>
        <div class="announce-body">
          <div class="announce-date">${a.date}</div>
          <div class="announce-title">${isEn ? a.titleEn : a.titleTr}</div>
          <div class="announce-excerpt">${isEn ? a.excerptEn : a.excerptTr}</div>
        </div>
      </article>
    `).join('');
    mountDeferredBackgrounds(grid);
  }

  window.openNewsDetail = function (id) {
    playClick();
    const item = ANNOUNCEMENTS.find((a) => a.id === id);
    if (!item) return;
    const isEn = window.getCurrentLanguage && window.getCurrentLanguage() === 'en';
    const titleEl = document.getElementById('newsDetailTitle');
    const bodyEl = document.getElementById('newsDetailBody');
    if (titleEl) titleEl.textContent = isEn ? item.titleEn : item.titleTr;
    if (bodyEl) bodyEl.textContent = isEn ? item.bodyEn : item.bodyTr;
    document.getElementById('newsDetailModal')?.classList.add('active');
  };

  window.closeNewsDetailModal = function () {
    document.getElementById('newsDetailModal')?.classList.remove('active');
  };

  function renderChangelogModalContent() {
    const list = document.getElementById('aboutChangelogList');
    if (!list) return;
    const isEn = window.getCurrentLanguage && window.getCurrentLanguage() === 'en';
    const entries = appState.changelog.length > 0 ? appState.changelog : [
      {
        version: 'v0.3.15',
        date: '2026-11-23',
        badge: 'YENİ',
        titleTr: 'TruckRoadMP v0.3.15 — Gerçek ETS 2 Haritası, Stüdyo Sesleri ve Parlak Lobi',
        titleEn: 'TruckRoadMP v0.3.15 — Real ETS 2 Map, Studio UI Audio & Polished Lobby',
        summaryTr: 'Gerçek ETS 2 v1.59 haritası (4096 px, 155 şehir / 719 NCZ), stüdyo kalitesinde CC0 arayüz sesleri, varsayılan port 24699 ve çift yerel port algılama.',
        summaryEn: 'Real ETS 2 v1.59 map (4096 px, 155 cities / 719 NCZ), studio-quality CC0 UI sounds, default port 24699 and dual local port detection.',
        highlightsTr: [
          'Gerçek ETS 2 Canlı Haritası: 4096×4096 koyu-karbon taban harita, tekerlekle yakınlaştırma ve LOD şehir etiketleri.',
          'Stüdyo arayüz sesleri: Kenney CC0 paketinden 5 gerçek ses; "Arayüz Sesleri" anahtarı ve %0–%100 seviye kaydırıcısı.',
          'Sunucu varsayılan portu 24699; Launcher ve oyun içi lobi 24699 ile 7777 portlarını otomatik tarar.',
          'Oyun içi lobi: büyük "X / 128 sürücü çevrimiçi" sayacı, amber doluluk çubuğu, yeşil ÇEVRİMİÇİ rozeti ve %100 klavye sahipliği.'
        ],
        highlightsEn: [
          'Real ETS 2 Live Map: 4096×4096 dark-carbon base map, wheel zoom and LOD city labels.',
          'Studio UI audio: 5 real Kenney CC0 sounds; "Arayüz Sesleri" switch and a 0–100 % volume slider.',
          'Default server port 24699; the Launcher and the in-game lobby auto-scan 24699 and 7777.',
          'In-game lobby: large "X / 128 drivers online" counter, amber capacity bar, green ONLINE badge and 100 % keyboard ownership.'
        ]
      }
    ];

    list.innerHTML = entries.map((e) => {
      const title = isEn ? (e.titleEn || e.titleTr) : (e.titleTr || e.titleEn);
      const summary = isEn ? (e.summaryEn || e.summaryTr) : (e.summaryTr || e.summaryEn);
      const bullets = isEn ? (e.highlightsEn || []) : (e.highlightsTr || []);
      return `
        <div class="changelog-entry">
          <div style="display:flex; justify-content:space-between; align-items:center;">
            <strong>${title}</strong>
            <span style="font-size:11.5px; color:var(--text-muted);">${e.date || ''}</span>
          </div>
          <div class="field-hint">${summary || ''}</div>
          ${bullets.length ? `<ul>${bullets.map((b) => `<li>${b}</li>`).join('')}</ul>` : ''}
        </div>
      `;
    }).join('');
  }

  window.openAboutModal = function () {
    playClick();
    renderChangelogModalContent();
    document.getElementById('aboutModal')?.classList.add('active');
  };

  window.closeAboutModal = function () {
    document.getElementById('aboutModal')?.classList.remove('active');
  };

  window.openLogsFolderUI = function () {
    playClick();
    window.api?.openLogsFolder?.();
    showToast('Log klasörü açıldı (client.log / launcher.log).');
  };

  window.openLauncherFolderUI = function () {
    playClick();
    window.api?.openLauncherFolder?.();
  };

  window.openExternalSafe = function (url) {
    playClick();
    window.api?.openExternal?.(url);
  };

  async function refreshDiagnosticsUI() {
    const grid = document.getElementById('diagnosticsGrid');
    if (!grid || !window.api?.getDiagnostics) return;
    try {
      const d = await window.api.getDiagnostics();
      appState.diagnostics = d;
      const items = [
        { k: 'Sürüm', v: d.version || appState.version },
        { k: 'ETS 2', v: d.ets2Linked ? 'Bağlı' : 'Bulunamadı' },
        { k: 'Telemetri DLL', v: d.telemetryInstalled ? 'Kurulu' : 'Eksik' },
        { k: 'Sunucu', v: `${d.serverHost || 'olivia.hidencloud.com'}:${d.serverPort || 24699}` },
        { k: 'Discord RPC', v: d.discordConnected ? 'Bağlı' : 'Beklemede' },
        { k: 'Log Klasörü', v: d.logsDir || '%APPDATA%\\truckroad-launcher' }
      ];
      grid.innerHTML = items.map((it) => `
        <div class="diag-item">
          <div class="diag-label">${it.k}</div>
          <div class="diag-value">${window.escapeHtml ? window.escapeHtml(it.v) : it.v}</div>
        </div>
      `).join('');
    } catch (_) {}
  }
  window.refreshDiagnosticsUI = refreshDiagnosticsUI;

  window.copyDiagnosticsUI = function () {
    playClick();
    const d = appState.diagnostics || { version: appState.version };
    const text = JSON.stringify(d, null, 2);
    if (navigator.clipboard?.writeText) {
      navigator.clipboard.writeText(text).then(() => showToast('Tanılama bilgisi panoya kopyalandı.')).catch(() => {});
    }
  };

  // Language change hook
  window.__trmp_onLanguageChanged = function () {
    applyVersionLabels();
    applyAudioSettingLabels();
    updateGameDetectionUI();
    updateTitlebarTabLabel();
    updateLaunchButtonState();
    if (announcementsRendered) renderAnnouncements();
    renderChangelogModalContent();
    handleLiveDirectoryUpdate(appState.directory);
    if (window.LiveMap && window.LiveMap.refreshLabels) {
      window.LiveMap.refreshLabels();
    }
  };

  // --------------------------------------------------------------------------
  // Bind DOM Controls & IPC Listeners on Load
  // --------------------------------------------------------------------------
  document.addEventListener('DOMContentLoaded', () => {
    document.querySelectorAll('.nav-item').forEach((btn) => {
      btn.addEventListener('click', () => {
        const tab = btn.getAttribute('data-tab');
        if (tab) switchTab(tab);
      });
    });

    document.getElementById('btnWinMin')?.addEventListener('click', () => {
      playClick();
      window.api?.minimizeWindow?.();
    });
    document.getElementById('btnWinClose')?.addEventListener('click', () => {
      playClick();
      window.api?.closeWindow?.();
    });

    // Subtle delegated hover sound for primary interactive UI controls (throttled in SoundFX)
    const HOVER_AUDIO_SELECTOR = [
      '.nav-item',
      '.btn-amber',
      '.btn-secondary',
      '.btn-danger',
      '.btn-ghost-pill',
      '.server-inline-chip:not(.disabled)',
      '.quick-card',
      '.announce-card',
      '.seg-btn',
      '.bg-choice',
      '.topbar-server-pill',
      '.topbar-auth-btn',
      '.sidebar-user-btn',
      '.map-ctrl-btn',
      '.map-server-tab',
      '.map-subtab',
      '.map-zoom-btn',
      '.auth-tab-btn',
      '.ticker-about-btn'
    ].join(', ');
    let lastHoverTarget = null;
    document.addEventListener('mouseover', (e) => {
      const target = e.target && typeof e.target.closest === 'function'
        ? e.target.closest(HOVER_AUDIO_SELECTOR)
        : null;
      if (!target) {
        lastHoverTarget = null;
        return;
      }
      if (target !== lastHoverTarget && !target.disabled) {
        lastHoverTarget = target;
        playHover();
      }
    }, { passive: true });

    // Close modals on Escape or backdrop click
    document.addEventListener('keydown', (e) => {
      if (e.key === 'Escape') {
        document.querySelectorAll('.modal-backdrop.active').forEach((m) => m.classList.remove('active'));
      }
    });
    document.querySelectorAll('.modal-backdrop').forEach((backdrop) => {
      backdrop.addEventListener('click', (e) => {
        if (e.target === backdrop) backdrop.classList.remove('active');
      });
    });

    // Subscribe to Rust background event pushes
    if (window.api?.onLiveDirectoryUpdate) {
      window.api.onLiveDirectoryUpdate(handleLiveDirectoryUpdate);
    }
    if (window.api?.onDriverStatsUpdate) {
      window.api.onDriverStatsUpdate(updateDriverStatsStrip);
    }
    if (window.api?.onUpdateStatus) {
      window.api.onUpdateStatus((data) => {
        if (data && data.status === 'downloading') {
          const pct = Number(data.percent) || 0;
          const bar = document.getElementById('launcherUpdateProgressBar');
          const txt = document.getElementById('launcherUpdateProgressText');
          if (bar) bar.style.width = `${pct}%`;
          if (txt) txt.textContent = `${pct}%`;
        }
      });
    }

    bindGameStatusListener();
    bootLauncher();
  });
})();
