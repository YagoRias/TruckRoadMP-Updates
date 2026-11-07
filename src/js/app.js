// Master Launcher UI Controller

document.addEventListener('DOMContentLoaded', () => {
    initWindowControls();
    initTabRouting();
    initPlayButton();
    initVerificationModal();
    initCommunityLinks();

    // Render contents
    renderNewsCards('newsContainer');
    renderServerCards('serversContainer');
    renderEvents();
    renderVersions();

    // Start services
    initSettings();
    startServerMonitoring();
    initDriverTripComputer();
});

// --------------------------------------------------------------------------
// Titlebar Window Controls
// --------------------------------------------------------------------------
function initWindowControls() {
    const minBtn = document.getElementById('btnWinMin');
    const maxBtn = document.getElementById('btnWinMax');
    const closeBtn = document.getElementById('btnWinClose');

    if (minBtn) minBtn.addEventListener('click', () => {
        window.soundFX.playClick();
        window.api.minimizeWindow();
    });

    if (maxBtn) maxBtn.addEventListener('click', () => {
        window.soundFX.playClick();
        window.api.maximizeWindow();
    });

    if (closeBtn) closeBtn.addEventListener('click', () => {
        window.soundFX.playClick();
        window.api.closeWindow();
    });
}

// --------------------------------------------------------------------------
// Cockpit / Sidebar Tab Routing
// --------------------------------------------------------------------------
function initTabRouting() {
    const menuItems = document.querySelectorAll('.menu-item, .cockpit-nav-tab');
    const sections = document.querySelectorAll('.view-section');

    menuItems.forEach(item => {
        item.addEventListener('click', () => {
            if (window.soundFX && window.soundFX.playClick) {
                window.soundFX.playClick();
            }
            const target = item.getAttribute('data-tab');

            menuItems.forEach(m => m.classList.remove('active'));
            sections.forEach(s => s.classList.remove('active'));

            item.classList.add('active');
            const targetSection = document.getElementById(`view-${target}`);
            if (targetSection) {
                targetSection.classList.add('active');
            }

            if (target === 'mods') {
                const ets2ltFrame = document.getElementById('ets2ltFrame');
                if (ets2ltFrame && (ets2ltFrame.src === 'about:blank' || !ets2ltFrame.src || ets2ltFrame.src.endsWith('about:blank'))) {
                    const realSrc = ets2ltFrame.getAttribute('data-src') || 'https://ets2.lt/';
                    ets2ltFrame.src = realSrc;
                }
                if (typeof refreshInstalledMods === 'function') {
                    refreshInstalledMods().then(() => {
                        if (typeof renderInstalledModsUI === 'function') renderInstalledModsUI();
                    });
                }
            } else if (target === 'servers' && typeof updateServerPings === 'function') {
                updateServerPings();
            }
        });
    });
}

// --------------------------------------------------------------------------
// Big Master Play Button & Game Lifecycle (Ford Engine Start Ignition)
// --------------------------------------------------------------------------
let pendingLauncherUpdateInfo = null;

function setLauncherUpdateRequiredState(info) {
    pendingLauncherUpdateInfo = info || null;
    activeUpdateDownloadUrl = (info && info.downloadUrl) ? info.downloadUrl : '';
    const playBtn = document.getElementById('btnPlayMaster');
    const playText = document.getElementById('playBtnText');
    if (playBtn) {
        playBtn.classList.remove('loading', 'in-game');
        if (pendingLauncherUpdateInfo) {
            playBtn.classList.add('update-required');
        } else {
            playBtn.classList.remove('update-required');
        }
    }
    if (playText) {
        playText.innerText = pendingLauncherUpdateInfo ? 'GÜNCELLE' : 'OYNA';
    }
}

function initPlayButton() {
    const playBtn = document.getElementById('btnPlayMaster');
    const playText = document.getElementById('playBtnText');

    if (!playBtn) return;

    // Automatically check for launcher updates on startup
    if (window.api && window.api.checkForUpdates) {
        window.api.checkForUpdates().then((res) => {
            if (res && res.updateAvailable) {
                setLauncherUpdateRequiredState(res);
                showLauncherUpdateModal(res);
            }
        }).catch(() => {});
    }

    playBtn.addEventListener('click', async () => {
        if (playBtn.classList.contains('loading') || playBtn.classList.contains('in-game')) {
            return;
        }

        // Mandatory Update Gate: If Launcher is outdated, clicking "GÜNCELLE" downloads & installs the new version instead of launching the game
        if (pendingLauncherUpdateInfo) {
            if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
            playBtn.classList.add('loading');
            if (playText) playText.innerText = 'İNDİRİLİYOR... %0';
            showLauncherUpdateModal(pendingLauncherUpdateInfo);
            await handleStartLauncherUpdate();
            return;
        }

        // Security Gate: Block game launch if user is not logged in
        if (typeof window.isUserAuthenticated === 'function' && !window.isUserAuthenticated()) {
            if (window.soundFX) window.soundFX.playClick();
            showToast('Oyuna girmek için önce hesabınızla giriş yapmalısınız!', 'error');
            if (typeof openAuthModal === 'function') {
                openAuthModal('login', 'Oyuna bağlanabilmek için lütfen TruckRoadMP hesabınızla giriş yapın.');
            }
            return;
        }

        if (window.soundFX && window.soundFX.playIgnition) {
            window.soundFX.playIgnition();
        } else {
            window.soundFX.playAirBrake();
        }

        playBtn.classList.add('loading');
        if (playText) playText.innerText = 'ÇALIŞTIRILIYOR...';

        try {
            const res = await window.api.launchGame('ets2');
            if (res && !res.success) {
                resetPlayButton();
                if (res.code === 'OUTDATED_LAUNCHER') {
                    setLauncherUpdateRequiredState(res.updateInfo || { latestVersion: 'Yeni Sürüm', downloadUrl: activeUpdateDownloadUrl });
                    showToast(res.error || 'Launcher sürümünüz eski! Lütfen GÜNCELLE butonuna tıklayın.', 'error');
                    showLauncherUpdateModal(pendingLauncherUpdateInfo);
                } else if (res.code === 'AUTH_REQUIRED') {
                    showToast(res.error || 'Giriş yapmanız gerekiyor!', 'error');
                    if (typeof openAuthModal === 'function') {
                        openAuthModal('login', res.error);
                    }
                } else if (res.code === 'OUTDATED_GAME_VERSION') {
                    showVersionMismatchModal(res.error, res.currentVersion);
                } else if (res.error) {
                    showToast(res.error, 'error');
                }
            }
        } catch (e) {
            console.error('Launch failed:', e);
            resetPlayButton();
        }
    });

    // Listen to IPC status updates from Electron main process
    if (window.api && window.api.onGameStatusUpdate) {
        window.api.onGameStatusUpdate((data) => {
            console.log('[Game Status]:', data);
            if (data.state === 'auth_required') {
                resetPlayButton();
                showToast(data.message || 'Giriş yapmalısınız!', 'error');
                if (typeof openAuthModal === 'function') {
                    openAuthModal('login', data.message);
                }
            } else if (data.state === 'version_incompatible') {
                resetPlayButton();
                showVersionMismatchModal(data.message, data.version);
            } else if (data.state === 'starting' || data.state === 'launching_game') {
                playBtn.classList.add('loading');
                if (playText) playText.innerText = 'OYUN AÇILIYOR...';
            } else if (data.state === 'waiting_for_process') {
                playBtn.classList.add('loading');
                if (playText) playText.innerText = 'BEKLENİYOR...';
            } else if (data.state === 'injecting') {
                playBtn.classList.add('loading');
                if (playText) playText.innerText = 'ENJEKTE EDİLİYOR...';
            } else if (data.state === 'in_game') {
                playBtn.classList.remove('loading');
                playBtn.classList.add('in-game');
                if (playText) playText.innerText = 'YOLDASIN';
            } else if (data.state === 'idle' || data.state === 'error') {
                resetPlayButton();
                if (data.state === 'error') {
                    showToast('Hata: ' + data.message, 'error');
                }
            }
        });
    }

    if (window.api && window.api.onUpdateStatus) {
        window.api.onUpdateStatus((data) => {
            console.log('[Update Status]:', data);
            if (data.status === 'available') {
                setLauncherUpdateRequiredState(data.info);
                showLauncherUpdateModal(data.info);
            } else if (data.status === 'downloading') {
                const pct = data.percent || 0;
                const pBox = document.getElementById('launcherUpdateProgressBox');
                const pBar = document.getElementById('launcherUpdateProgressBar');
                const pText = document.getElementById('launcherUpdateProgressText');
                if (pBox) pBox.style.display = 'block';
                if (pBar) pBar.style.width = pct + '%';
                if (pText) pText.innerText = pct + '%';
                if (playText) playText.innerText = `İNDİRİLİYOR... %${pct}`;
            } else if (data.status === 'installed') {
                setLauncherUpdateRequiredState(null);
                showToast(data.message || 'Güncelleme başarıyla yüklendi!', 'info');
                closeLauncherUpdateModal();
            }
        });
    }
}

function resetPlayButton() {
    const playBtn = document.getElementById('btnPlayMaster');
    const playText = document.getElementById('playBtnText');
    if (playBtn) {
        playBtn.classList.remove('loading', 'in-game');
        if (pendingLauncherUpdateInfo) {
            playBtn.classList.add('update-required');
        } else {
            playBtn.classList.remove('update-required');
        }
    }
    if (playText) {
        playText.innerText = pendingLauncherUpdateInfo ? 'GÜNCELLE' : 'OYNA';
    }
}

// --------------------------------------------------------------------------
// File Verification Modal
// --------------------------------------------------------------------------
function initVerificationModal() {
    const verifyBtn = document.getElementById('btnVerifyFiles');
    if (!verifyBtn) return;

    verifyBtn.addEventListener('click', async () => {
        window.soundFX.playClick();
        const modal = document.getElementById('verifyModal');
        modal.classList.add('active');

        const listContainer = document.getElementById('verifyResultsList');
        listContainer.innerHTML = '<div style="color:var(--text-muted); padding:10px;">Dosyalar taranıyor...</div>';

        const res = await window.api.verifyFiles();
        listContainer.innerHTML = res.checks.map(c => `
            <div style="display:flex; justify-content:space-between; align-items:center; padding:9px 0; border-bottom:1px solid rgba(255,255,255,0.06); font-size:13px;">
                <span>${c.name}</span>
                <span style="color:${c.exists ? '#2ed573' : '#ff4757'}; font-weight:700;">
                    ${c.exists ? '[DOĞRULANDI] Mevcut' : '[EKSİK] Dosya Yok'}
                </span>
            </div>
        `).join('');

        const statusEl = document.getElementById('verifySummaryStatus');
        if (res.allOk) {
            statusEl.innerHTML = '<span style="color:#2ed573; font-weight:700;">Tüm multiplayer dosyaları hazır ve güncel!</span>';
        } else {
            statusEl.innerHTML = '<span style="color:#ffa502; font-weight:700;">Bazı bileşenler eksik, lütfen build_all.bat çalıştırın.</span>';
        }
    });
}

function closeVerifyModal() {
    window.soundFX.playClick();
    document.getElementById('verifyModal').classList.remove('active');
}

// --------------------------------------------------------------------------
// Top Community & Social Media Links (Click-to-Toggle & Anti-Flicker Hover)
// --------------------------------------------------------------------------
function initCommunityLinks() {
    const dropdownItems = document.querySelectorAll('.dropdown-item');

    dropdownItems.forEach(item => {
        const btn = item.querySelector('.topbar-link-btn');
        let closeTimeout = null;

        // Toggle on click so user can click to keep open
        if (btn) {
            btn.addEventListener('click', (e) => {
                e.stopPropagation();
                if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
                const isOpen = item.classList.contains('is-open');
                dropdownItems.forEach(other => other.classList.remove('is-open'));
                if (!isOpen) {
                    item.classList.add('is-open');
                }
            });
        }

        // Anti-flicker hover with 250ms grace period
        item.addEventListener('mouseenter', () => {
            if (closeTimeout) {
                clearTimeout(closeTimeout);
                closeTimeout = null;
            }
            item.classList.add('is-open');
        });

        item.addEventListener('mouseleave', () => {
            closeTimeout = setTimeout(() => {
                item.classList.remove('is-open');
            }, 250);
        });
    });

    // Close on click outside
    document.addEventListener('click', (e) => {
        if (!e.target.closest('.dropdown-item')) {
            dropdownItems.forEach(item => item.classList.remove('is-open'));
        }
    });

    // Handle external links inside dropdowns
    document.querySelectorAll('[data-external]').forEach(el => {
        el.addEventListener('click', (e) => {
            e.preventDefault();
            if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
            dropdownItems.forEach(item => item.classList.remove('is-open'));
            const url = el.getAttribute('data-external');
            if (url && window.api && window.api.openExternal) {
                window.api.openExternal(url);
            }
        });
    });
}

// --------------------------------------------------------------------------
// Events & Cargo Logistics Fleet Data (AAA Photorealistic Showcase)
// --------------------------------------------------------------------------
const DEFAULT_EVENTS = [
    {
        id: 'grand-convoy-balkan',
        title: 'Büyük Türkiye & Balkanlar Açılış Konvoyu',
        date: 'Bu Cumartesi • 21:00 TSİ',
        departure: 'İstanbul (TR)',
        destination: 'Münih (DE)',
        distance: '2,450 km',
        server: 'Europe #1 [Simulation]',
        cargoName: 'Ağır İş Makineleri (45T Paletli Ekskavatör)',
        image: 'assets/cargo_excavator.jpg',
        status: 'Kayıt Açık'
    },
    {
        id: 'chemical-adr-night',
        title: 'Gece Lojistiği: Tehlikeli Kimyasal (ADR) Taşımacılığı',
        date: 'Pazar • 20:00 TSİ',
        departure: 'Rotterdam (NL)',
        destination: 'Hamburg (DE)',
        distance: '480 km',
        server: 'Europe #1 [Simulation]',
        cargoName: 'Sıvı Kimyasal & Yanıcı Madde (ADR Tanker)',
        image: 'assets/cargo_adr_chemical.jpg',
        status: 'Kayıt Açık'
    },
    {
        id: 'nordic-express-scania',
        title: 'İskandinav Ekspres: Scania V8 Fabrika Sevkiyatı',
        date: 'Çarşamba • 21:30 TSİ',
        departure: 'Södertälje (SE)',
        destination: 'Oslo (NO)',
        distance: '520 km',
        server: 'Europe #1 [Simulation]',
        cargoName: 'Scania V8 Dizel Motor Blokları & Şanzıman',
        image: 'assets/cargo_engine_parts.jpg',
        status: 'Kayıt Açık'
    },
    {
        id: 'luxury-auto-convoy',
        title: 'Alp Dağları Geçişi: Lüks Otomobil Taşıma Konvoyu',
        date: 'Gelecek Cuma • 21:00 TSİ',
        departure: 'Stuttgart (DE)',
        destination: 'Milano (IT)',
        distance: '510 km',
        server: 'Europe #1 [Simulation]',
        cargoName: 'Sıfır Km Spor Otomobiller (Çift Katlı Dorse)',
        image: 'assets/cargo_car_transporter.jpg',
        status: 'Hazırlık Aşamasında'
    },
    {
        id: 'cold-chain-balkan',
        title: 'Akdeniz Frigo Hattı: Taze Gıda & Soğuk Zincir',
        date: 'Cumartesi • 19:00 TSİ',
        departure: 'İzmir (TR)',
        destination: 'Selanik (GR)',
        distance: '760 km',
        server: 'Europe #1 [Simulation]',
        cargoName: 'Dondurulmuş Gıda & İlaç (-25°C Frigo Dorse)',
        image: 'assets/cargo_refrigerated.jpg',
        status: 'Kayıt Açık'
    },
    {
        id: 'high-tech-data-center',
        title: 'Frankfurt - Paris Yüksek Teknoloji Sunucu Transferi',
        date: 'Pazar • 22:00 TSİ',
        departure: 'Frankfurt (DE)',
        destination: 'Paris (FR)',
        distance: '570 km',
        server: 'Europe #1 [Simulation]',
        cargoName: 'Hassas Bulut Sunucu Kabinleri (Pnömatik Dorse)',
        image: 'assets/cargo_servers.jpg',
        status: 'Kayıt Açık'
    }
];

function renderEvents(eventsList = null) {
    const container = document.getElementById('eventsGridContainer');
    if (!container) return;

    const list = (eventsList && eventsList.length > 0) ? eventsList : DEFAULT_EVENTS;

    container.innerHTML = `
        <div class="events-grid-layout">
            ${list.map(e => `
                <div class="event-card">
                    ${e.image ? `<img src="${e.image}" alt="${escapeHtml(e.title)}" class="event-banner-img">` : ''}
                    <div class="event-header">
                        <div class="event-title">${escapeHtml(e.title)}</div>
                        <div class="event-date-badge">${escapeHtml(e.date)}</div>
                    </div>
                    ${e.cargoName ? `
                        <div class="event-cargo-tag">
                            <svg class="inline-svg" viewBox="0 0 24 24"><path d="M19 3H5c-1.1 0-2 .9-2 2v14c0 1.1.9 2 2 2h14c1.1 0 2-.9 2-2V5c0-1.1-.9-2-2-2zm-1 14H6c-.55 0-1-.45-1-1V8h14v8c0 .55-.45 1-1 1z"/></svg>
                            <span>${escapeHtml(e.cargoName)}</span>
                        </div>
                    ` : ''}
                    <div class="route-info">
                        <span>Rota:</span>
                        <span class="route-badge">${escapeHtml(e.departure)}</span>
                        <span class="route-arrow"><svg class="route-arrow-svg" width="11" height="11" viewBox="0 0 24 24" fill="currentColor"><path d="M12 4l-1.41 1.41L16.17 11H4v2h12.17l-5.58 5.59L12 20l8-8z"/></svg></span>
                        <span class="route-badge">${escapeHtml(e.destination)}</span>
                        <span style="margin-left:auto; font-weight:600; color:#38bdf8;">${escapeHtml(e.distance)}</span>
                    </div>
                    <div style="display:flex; justify-content:space-between; align-items:center; margin-top:4px; font-size:11.5px; color:var(--text-muted);">
                        <span>Sunucu: <strong style="color:#fff;">${escapeHtml(e.server)}</strong></span>
                        <span>Durum: <strong style="color:#2ed573;">${escapeHtml(e.status || 'Kayıt Açık')}</strong></span>
                    </div>
                    <button class="btn-connect-sm" style="margin-top:6px; padding:7px; font-size:11.5px; display:inline-flex; align-items:center; justify-content:center; gap:6px;" onclick="handleEventRsvp('${e.id || 'convoy'}', '${escapeHtml(e.title)}')">
                        <svg class="inline-svg" viewBox="0 0 24 24" style="width:13px; height:13px; fill:currentColor;"><path d="M14.4 6L14 4H5v17h2v-7h5.6l.4 2h7V6z"/></svg>
                        <span>Konvoya Katıl (Kayıt Ol)</span>
                    </button>
                </div>
            `).join('')}
        </div>
    `;
}

window.handleEventRsvp = function (eventId, eventTitle) {
    if (window.soundFX && window.soundFX.playClick) {
        window.soundFX.playClick();
    }

    if (typeof window.isUserAuthenticated === 'function' && !window.isUserAuthenticated()) {
        if (typeof showToast === 'function') {
            showToast('Konvoya kaydolmak için önce TruckRoadMP hesabınızla giriş yapmalısınız!', 'error');
        }
        if (typeof closeNewsModal === 'function') {
            closeNewsModal();
        }
        if (typeof openAuthModal === 'function') {
            openAuthModal('login', 'Konvoy katılımınızı kaydetmek için lütfen hesabınızla giriş yapın.');
        }
        return;
    }

    const user = typeof window.getCurrentUser === 'function' ? window.getCurrentUser() : null;
    const name = (user && (user.displayName || user.username)) ? (user.displayName || user.username) : 'Sürücü';
    if (typeof showToast === 'function') {
        showToast(`Sayın ${name}, '${eventTitle || 'Konvoy'}' seferine kaydınız başarıyla oluşturuldu!`);
    }
};

function renderVersions() {
    const container = document.getElementById('versionsListContainer');
    if (!container) return;

    const VERSIONS = [
        {
            ver: 'v0.2.3-release',
            date: 'Kasım 2026 (Güncel)',
            isCurrent: true,
            notes: [
                '500m Mutlak İzolasyon: 500 metre menzilin dışındaki oyuncular haritada/radarda görünmez, TAB menüsünde listelenmez ve telsizde asla duyulmaz.',
                'SCS Telemetri Eklentisi (scs-telemetry.dll): Başlatıcı tarafından tüm Steam kütüphaneleri taranarak ETS2 bin/win_x64/plugins/ klasörüne tam otomatik yüklenir.',
                'CB Telsiz Mesafe Ses Sönümlemesi: Gerçekçi telsiz akustik azalması ve 500m mutlak sessizlik kesimi.',
                'Sunucu Dar Faz (Narrowphase) AOI Filtresi: 500m dışındaki oyunculara gereksiz paket gönderimi engellenerek CPU ve bant genişliği optimize edildi.',
                '130 km/s sunucu hız limiti ve sunucu yetkili anti-cheat koruması.'
            ]
        },
        {
            ver: 'v0.2.0-beta',
            date: 'Kasım 2026',
            isCurrent: false,
            notes: [
                'Yeni v0.2.0 Beta sürümü yayınlandı.',
                'Tüm yapay zeka sesleri yerine gerçek tır havalı freni, Scania V8 motor marşı ve telsiz mandal sesleri entegre edildi.',
                'DirectX 11 ImGui arayüzü eklendi (TAB Oyuncu Listesi, Chat kutusu).',
                'Rust tabanlı 60 Hz ultra-akıcı tick Dedicated Server motoru tamamlandı (16.6ms gecikmesiz senkron).',
                'SCS Telemetry SDK shared memory okuyucu entegre edildi.'
            ]
        },
        {
            ver: 'v0.1.0-alpha',
            date: 'Kasım 2026',
            isCurrent: false,
            notes: [
                'İlk çekirdek alfa prototipi test edildi.',
                'UDP ikili paket protokolü standartlaştırıldı.'
            ]
        }
    ];

    container.innerHTML = VERSIONS.map(v => `
        <div class="settings-group">
            <div style="display:flex; align-items:center; justify-content:space-between; margin-bottom:10px;">
                <div style="font-size:16px; font-weight:800; color:#fff;">
                    ${v.ver} 
                    ${v.isCurrent ? '<span style="background:var(--accent-red); color:#fff; font-size:10px; padding:2px 8px; border-radius:4px; margin-left:8px;">YÜKLÜ SÜRÜM</span>' : ''}
                </div>
                <div style="font-size:12px; color:var(--text-muted);">${v.date}</div>
            </div>
            <ul style="margin-left:20px; color:var(--text-main); font-size:13px; line-height:1.7;">
                ${v.notes.map(n => `<li>${n}</li>`).join('')}
            </ul>
        </div>
    `).join('');
}

// --------------------------------------------------------------------------
// Real Driver Takograf & Trip Computer Tracking
// --------------------------------------------------------------------------
function formatPlaytime(seconds) {
    if (!seconds || seconds <= 0) return '0 dk';
    const hrs = Math.floor(seconds / 3600);
    const mins = Math.floor((seconds % 3600) / 60);
    if (hrs === 0) {
        return `${mins} dk`;
    }
    if (mins === 0) {
        return `${hrs} saat`;
    }
    return `${hrs} sa ${mins} dk`;
}

function updateDriverStatsUI(stats) {
    if (!stats) return;

    const todayEl = document.getElementById('statTodayPlay');
    const weekEl = document.getElementById('statWeekPlay');
    const monthEl = document.getElementById('statMonthPlay');
    const monthKmEl = document.getElementById('statMonthDistanceKm') || document.getElementById('statDistanceKm');
    const sessionKmEl = document.getElementById('statSessionDistanceKm') || document.getElementById('statEarningsEuro');
    const statusDot = document.getElementById('tripStatusDot');
    const statusLabel = document.getElementById('tripStatusLabel');

    if (todayEl) todayEl.innerText = formatPlaytime(stats.todaySeconds);
    if (weekEl) weekEl.innerText = formatPlaytime(stats.weekSeconds);
    if (monthEl) monthEl.innerText = formatPlaytime(stats.monthSeconds);

    // Aylık toplam mesafe
    const monthKm = (stats.monthDistanceKm !== undefined) ? stats.monthDistanceKm : (stats.totalDistanceKm || 0);
    if (monthKmEl) monthKmEl.innerText = Number(Math.round(monthKm)).toLocaleString('tr-TR') + ' km';

    // Bu oturumda (oyunu açıp kapatmada) yapılan mesafe
    const sessionKm = stats.sessionDistanceKm || 0;
    if (sessionKmEl) {
        const displayVal = (sessionKm > 0 && sessionKm < 10) ? (Math.round(sessionKm * 10) / 10).toFixed(1) : Math.round(sessionKm);
        sessionKmEl.innerText = displayVal + ' km';
    }

    if (statusDot && statusLabel) {
        if (stats.isDriving) {
            statusDot.classList.add('driving');
            statusLabel.innerText = 'Yolda (Canlı Sefer Kaydediliyor)';
            statusLabel.style.color = '#2ed573';
        } else {
            statusDot.classList.remove('driving');
            statusLabel.innerText = 'Garajda Hazır • Takip Aktif';
            statusLabel.style.color = '#94a3b8';
        }
    }
}

async function initDriverTripComputer() {
    if (window.api && window.api.getDriverStats) {
        try {
            const stats = await window.api.getDriverStats();
            updateDriverStatsUI(stats);
        } catch (e) {
            console.error('Failed to get driver stats:', e);
        }

        if (window.api.onDriverStatsUpdate) {
            window.api.onDriverStatsUpdate((stats) => {
                updateDriverStatsUI(stats);
            });
        }
    }
}

// -----------------------------------------------------------------------------
// Advanced Settings Suite Controller (TruckersMP Style & Highly Optimized)
// -----------------------------------------------------------------------------
function initSettings() {
    initSettingsManager();
}

window.switchSettingsCategory = function(catId) {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();

    const navButtons = document.querySelectorAll('.settings-nav-btn');
    navButtons.forEach(btn => {
        if (btn.dataset.settingsTab === catId) {
            btn.classList.add('active');
        } else {
            btn.classList.remove('active');
        }
    });

    const categoryPanes = document.querySelectorAll('.settings-category-block');
    categoryPanes.forEach(pane => {
        if (pane.id === `settingsCat_${catId}`) {
            pane.style.display = 'block';
        } else {
            pane.style.display = 'none';
        }
    });
};

window.updateSettingsSliderDisplay = function(key, val, unit) {
    const el = document.getElementById(`val_${key}`);
    if (el) {
        if (unit === '%') {
            el.innerText = `%${val}`;
        } else {
            el.innerText = `${val} ${unit}`;
        }
    }
};

window.autoDetectEts2PathUI = async function() {
    if (window.api && window.api.autoDetectGamePath) {
        try {
            const res = await window.api.autoDetectGamePath();
            if (res && res.found) {
                const input = document.getElementById('inputEts2Path');
                if (input) input.value = res.path;
                if (typeof showToast === 'function') {
                    showToast(`ETS2 Kurulumu Tespit Edildi: ${res.path}`);
                }
            } else {
                if (typeof showToast === 'function') {
                    showToast('ETS2 standart Steam dizinlerinde bulunamadı. Lütfen yolu manuel girin.', 'error');
                }
            }
        } catch (e) {
            console.error('autoDetect error:', e);
        }
    }
};

window.browseEts2PathUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.selectEts2Folder) {
        const res = await window.api.selectEts2Folder();
        if (res && res.success && res.path) {
            const el = document.getElementById('inputEts2Path');
            if (el) el.value = res.path;
            if (typeof showToast === 'function') showToast(`ETS2 Dizini Güncellendi: ${res.path}`);
        }
    }
};

window.browseAtsPathUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.selectAtsFolder) {
        const res = await window.api.selectAtsFolder();
        if (res && res.success && res.path) {
            const el = document.getElementById('inputAtsPath');
            if (el) el.value = res.path;
            if (typeof showToast === 'function') showToast(`ATS Dizini Güncellendi: ${res.path}`);
        }
    }
};

window.openLauncherFolderUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.openLauncherFolder) await window.api.openLauncherFolder();
};

window.openAppDataFolderUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.openAppDataFolder) await window.api.openAppDataFolder();
};

window.openLogsFolderUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.openLogsFolder) await window.api.openLogsFolder();
};

window.saveSettingsFromUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();

    const newCfg = {
        ets2Path: (document.getElementById('inputEts2Path') || {}).value || '',
        launchArgs: (document.getElementById('inputLaunchArgs') || {}).value || '',
        atsPath: (document.getElementById('inputAtsPath') || {}).value || '',
        atsLaunchArgs: (document.getElementById('inputAtsLaunchArgs') || {}).value || '',
        closeOnLaunch: (document.getElementById('toggleCloseOnLaunch') || {}).checked !== false,
        seasonEffects: (document.getElementById('toggleSeasonEffects') || {}).checked !== false,
        steamValidation: true,
        autoLaunchServer: Boolean(document.getElementById('toggleAutoServer') && document.getElementById('toggleAutoServer').checked),

        playerDrawDistance: Number((document.getElementById('sliderPlayerDrawDistance') || {}).value || 400),
        headlightsLod: (document.getElementById('selectHeadlightsLod') || {}).value || 'medium',
        cabinAccessoriesRender: (document.getElementById('toggleCabinAccessories') || {}).checked === true,
        playerTagScale: Number((document.getElementById('sliderPlayerTagScale') || {}).value || 100),
        simplifiedPhysicsLod: (document.getElementById('toggleSimplifiedPhysics') || {}).checked !== false,

        masterVolume: Number((document.getElementById('sliderMasterVolume') || {}).value || 80),
        voiceChatVolume: Number((document.getElementById('sliderVoiceVolume') || {}).value || 85),
        radioBeepEffect: (document.getElementById('toggleRadioBeep') || {}).checked !== false,
        pushToTalkKey: ((document.getElementById('inputPttKey') || {}).value || 'V').toUpperCase(),
        micSensitivity: Number((document.getElementById('sliderMicSens') || {}).value || 70),

        tabMenuOpacity: Number((document.getElementById('sliderTabOpacity') || {}).value || 85),
        showPlayerPingSpeed: (document.getElementById('toggleTabPingSpeed') || {}).checked !== false,
        sortTabByDistance: (document.getElementById('selectTabSort') || {}).value !== 'name',
        speedLimiterOverlay: (document.getElementById('toggleSpeedLimiterOverlay') || {}).checked !== false,

        networkSmoothing: (document.getElementById('toggleNetworkSmoothing') || {}).checked !== false,
        packetCompression: (document.getElementById('togglePacketCompression') || {}).checked !== false,
        connectionTimeoutSec: Number((document.getElementById('selectTimeout') || {}).value || 10),

        startWithWindows: (document.getElementById('toggleStartWithWindows') || {}).checked === true,
        discordRpc: (document.getElementById('toggleDiscordRpc') || {}).checked !== false,
        soundEffects: (document.getElementById('toggleSoundEffects') || {}).checked !== false,
        theme: (document.getElementById('selectTheme') || {}).value || 'dark',
        language: (document.getElementById('selectLanguage') || {}).value || 'tr'
    };

    if (window.api && window.api.saveAppConfig) {
        try {
            await window.api.saveAppConfig(newCfg);
            if (typeof showToast === 'function') {
                showToast('Tüm sistem, grafik, ses ve ağ ayarlarınız başarıyla kaydedildi!');
            }
        } catch (e) {
            if (typeof showToast === 'function') {
                showToast('Ayar kaydetme hatası: ' + e.message, 'error');
            }
        }
    }
};

window.restoreDefaultSettings = async function() {
    if (!confirm('Tüm ayarları önerilen yüksek performanslı yarış & simülasyon varsayılanlarına sıfırlamak istiyor musunuz?')) {
        return;
    }

    const defaults = {
        launchArgs: '-nointro -unlimitedlog -64bit -mm_max_resource_size 50',
        steamValidation: true,
        autoLaunchServer: true,
        playerDrawDistance: 400,
        headlightsLod: 'medium',
        cabinAccessoriesRender: false,
        playerTagScale: 100,
        simplifiedPhysicsLod: true,
        masterVolume: 80,
        voiceChatVolume: 85,
        radioBeepEffect: true,
        pushToTalkKey: 'V',
        micSensitivity: 70,
        tabMenuOpacity: 85,
        showPlayerPingSpeed: true,
        sortTabByDistance: true,
        speedLimiterOverlay: true,
        networkSmoothing: true,
        packetCompression: true,
        connectionTimeoutSec: 10,
        startWithWindows: false,
        discordRpc: true,
        soundEffects: true,
        language: 'tr'
    };

    loadSettingsValuesToUI(defaults);
    await window.saveSettingsFromUI();
};

function loadSettingsValuesToUI(cfg) {
    if (!cfg) return;
    if (cfg.launcherPath && document.getElementById('inputLauncherPath')) document.getElementById('inputLauncherPath').value = cfg.launcherPath;
    if (cfg.ets2Path && document.getElementById('inputEts2Path')) document.getElementById('inputEts2Path').value = cfg.ets2Path;
    if (cfg.launchArgs && document.getElementById('inputLaunchArgs')) document.getElementById('inputLaunchArgs').value = cfg.launchArgs;
    if (cfg.atsPath && document.getElementById('inputAtsPath')) document.getElementById('inputAtsPath').value = cfg.atsPath;
    if (cfg.atsLaunchArgs && document.getElementById('inputAtsLaunchArgs')) document.getElementById('inputAtsLaunchArgs').value = cfg.atsLaunchArgs;
    if (document.getElementById('toggleCloseOnLaunch')) document.getElementById('toggleCloseOnLaunch').checked = cfg.closeOnLaunch !== false;
    if (document.getElementById('toggleSeasonEffects')) document.getElementById('toggleSeasonEffects').checked = cfg.seasonEffects !== false;
    if (document.getElementById('toggleSteamValidation')) document.getElementById('toggleSteamValidation').checked = true;
    if (document.getElementById('toggleAutoServer')) document.getElementById('toggleAutoServer').checked = cfg.autoLaunchServer !== false;

    if (cfg.theme && typeof window.setTheme === 'function') {
        window.setTheme(cfg.theme, false);
    }
    if (cfg.language && typeof window.setLanguage === 'function') {
        window.setLanguage(cfg.language, false);
    }

    if (cfg.playerDrawDistance && document.getElementById('sliderPlayerDrawDistance')) {
        document.getElementById('sliderPlayerDrawDistance').value = cfg.playerDrawDistance;
        window.updateSettingsSliderDisplay('playerDrawDistance', cfg.playerDrawDistance, 'm');
    }
    if (cfg.headlightsLod && document.getElementById('selectHeadlightsLod')) document.getElementById('selectHeadlightsLod').value = cfg.headlightsLod;
    if (document.getElementById('toggleCabinAccessories')) document.getElementById('toggleCabinAccessories').checked = cfg.cabinAccessoriesRender === true;
    if (cfg.playerTagScale && document.getElementById('sliderPlayerTagScale')) {
        document.getElementById('sliderPlayerTagScale').value = cfg.playerTagScale;
        window.updateSettingsSliderDisplay('playerTagScale', cfg.playerTagScale, '%');
    }
    if (document.getElementById('toggleSimplifiedPhysics')) document.getElementById('toggleSimplifiedPhysics').checked = cfg.simplifiedPhysicsLod !== false;

    if (cfg.masterVolume !== undefined && document.getElementById('sliderMasterVolume')) {
        document.getElementById('sliderMasterVolume').value = cfg.masterVolume;
        window.updateSettingsSliderDisplay('masterVolume', cfg.masterVolume, '%');
    }
    if (cfg.voiceChatVolume !== undefined && document.getElementById('sliderVoiceVolume')) {
        document.getElementById('sliderVoiceVolume').value = cfg.voiceChatVolume;
        window.updateSettingsSliderDisplay('voiceVolume', cfg.voiceChatVolume, '%');
    }
    if (document.getElementById('toggleRadioBeep')) document.getElementById('toggleRadioBeep').checked = cfg.radioBeepEffect !== false;
    if (cfg.pushToTalkKey && document.getElementById('inputPttKey')) document.getElementById('inputPttKey').value = cfg.pushToTalkKey;
    if (cfg.micSensitivity !== undefined && document.getElementById('sliderMicSens')) {
        document.getElementById('sliderMicSens').value = cfg.micSensitivity;
        window.updateSettingsSliderDisplay('micSens', cfg.micSensitivity, '%');
    }

    if (cfg.tabMenuOpacity !== undefined && document.getElementById('sliderTabOpacity')) {
        document.getElementById('sliderTabOpacity').value = cfg.tabMenuOpacity;
        window.updateSettingsSliderDisplay('tabOpacity', cfg.tabMenuOpacity, '%');
    }
    if (document.getElementById('toggleTabPingSpeed')) document.getElementById('toggleTabPingSpeed').checked = cfg.showPlayerPingSpeed !== false;
    if (document.getElementById('selectTabSort')) document.getElementById('selectTabSort').value = cfg.sortTabByDistance ? 'distance' : 'name';
    if (document.getElementById('toggleSpeedLimiterOverlay')) document.getElementById('toggleSpeedLimiterOverlay').checked = cfg.speedLimiterOverlay !== false;

    if (document.getElementById('toggleNetworkSmoothing')) document.getElementById('toggleNetworkSmoothing').checked = cfg.networkSmoothing !== false;
    if (document.getElementById('togglePacketCompression')) document.getElementById('togglePacketCompression').checked = cfg.packetCompression !== false;
    if (cfg.connectionTimeoutSec && document.getElementById('selectTimeout')) document.getElementById('selectTimeout').value = String(cfg.connectionTimeoutSec);

    if (document.getElementById('toggleStartWithWindows')) document.getElementById('toggleStartWithWindows').checked = cfg.startWithWindows === true;
    if (document.getElementById('toggleDiscordRpc')) document.getElementById('toggleDiscordRpc').checked = cfg.discordRpc !== false;
    if (document.getElementById('toggleSoundEffects')) document.getElementById('toggleSoundEffects').checked = cfg.soundEffects !== false;
    if (cfg.language && document.getElementById('selectLanguage')) document.getElementById('selectLanguage').value = cfg.language;
    if (cfg.theme && document.getElementById('selectTheme')) document.getElementById('selectTheme').value = cfg.theme;
}

async function initSettingsManager() {
    const selTheme = document.getElementById('selectTheme');
    if (selTheme && !selTheme._appBound) {
        selTheme._appBound = true;
        selTheme.addEventListener('change', (e) => {
            if (typeof window.setTheme === 'function') {
                window.setTheme(e.target.value, true);
            }
        });
    }

    const selLang = document.getElementById('selectLanguage');
    if (selLang && !selLang._appBound) {
        selLang._appBound = true;
        selLang.addEventListener('change', (e) => {
            if (typeof window.setLanguage === 'function') {
                window.setLanguage(e.target.value, true);
            }
        });
    }

    if (window.api && window.api.getAppConfig) {
        try {
            const cfg = await window.api.getAppConfig();
            loadSettingsValuesToUI(cfg);
        } catch (e) {
            console.error('Failed to load appConfig:', e);
        }
    }
}

// Version Mismatch & Auto-Updater UI Modals
let activeUpdateDownloadUrl = '';

function showVersionMismatchModal(customMsg, currentVer) {
    const modal = document.getElementById('versionMismatchModal');
    if (!modal) return;
    const bodyEl = document.getElementById('versionMismatchBody');
    const detailsEl = document.getElementById('versionMismatchDetails');
    if (bodyEl && customMsg) {
        bodyEl.innerText = customMsg;
    }
    if (detailsEl) {
        detailsEl.innerHTML = `Tespit Edilen Sürüm: <strong>${currentVer || 'Eski / Uyumsuz'}</strong><br>Gereken Minimum Sürüm: <strong>v1.50+</strong>`;
    }
    modal.classList.add('active');
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
}

function closeVersionMismatchModal() {
    const modal = document.getElementById('versionMismatchModal');
    if (modal) modal.classList.remove('active');
}

let activeUpdateTargetVersion = 'v0.3.0';

function showLauncherUpdateModal(info) {
    const modal = document.getElementById('launcherUpdateModal');
    if (!modal) return;
    const metaEl = document.getElementById('launcherUpdateMeta');
    if (metaEl && info) {
        metaEl.innerHTML = `Mevcut Sürüm: <strong>${info.currentVersion || 'v0.3.0'}</strong> | Yeni Sürüm: <strong style="color:#38bdf8;">${info.latestVersion || 'v0.3.0'}</strong>`;
    }
    activeUpdateDownloadUrl = (info && info.downloadUrl) ? info.downloadUrl : '';
    activeUpdateTargetVersion = (info && info.latestVersion) ? info.latestVersion : 'v0.3.0';
    modal.classList.add('active');
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
}

function closeLauncherUpdateModal() {
    const modal = document.getElementById('launcherUpdateModal');
    if (modal) modal.classList.remove('active');
}

async function handleStartLauncherUpdate() {
    const btn = document.getElementById('btnApplyUpdateAction');
    if (btn) {
        btn.disabled = true;
        btn.innerText = 'İndiriliyor...';
    }
    const pBox = document.getElementById('launcherUpdateProgressBox');
    if (pBox) pBox.style.display = 'block';

    try {
        if (window.api && window.api.applyUpdate) {
            const res = await window.api.applyUpdate(activeUpdateDownloadUrl, activeUpdateTargetVersion);
            if (res && res.success) {
                showToast('Güncelleme başarıyla kuruldu! Launcher yeniden başlatılıyor...', 'info');
                if (btn) {
                    btn.innerText = 'Yeniden Başlatılıyor...';
                }
                setTimeout(async () => {
                    if (window.api && window.api.restartLauncher) {
                        await window.api.restartLauncher();
                    } else {
                        closeLauncherUpdateModal();
                    }
                }, 1800);
            } else {
                showToast('Güncelleme uygulanamadı: ' + ((res && res.error) || 'Hata'), 'error');
                if (btn) {
                    btn.disabled = false;
                    btn.innerText = 'Şimdi Güncelle';
                }
            }
        }
    } catch (err) {
        showToast('Güncelleme hatası: ' + err.message, 'error');
        if (btn) {
            btn.disabled = false;
            btn.innerText = 'Şimdi Güncelle';
        }
    }
}

async function handleAutoFixEts2Version() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    const btn = document.getElementById('btnAutoFixEts2Version');
    if (btn) {
        btn.disabled = true;
        btn.innerText = 'Steam Güncellemesi Tetikleniyor...';
    }
    try {
        if (window.api && window.api.autoFixEts2Version) {
            const res = await window.api.autoFixEts2Version();
            if (res && res.success) {
                showToast(res.message || 'ETS2 beta kilidi sıfırlandı ve Steam otomatik güncellemesi başlatıldı!', 'info');
                closeVersionMismatchModal();
            } else {
                showToast((res && res.error) || 'Steam güncellemesi tetiklenemedi.', 'error');
            }
        }
    } catch (err) {
        showToast('Hata: ' + err.message, 'error');
    } finally {
        if (btn) {
            btn.disabled = false;
            btn.innerText = "ETS2'yi Otomatik Güncelle & Onar (Steam)";
        }
    }
}

window.showVersionMismatchModal = showVersionMismatchModal;
window.closeVersionMismatchModal = closeVersionMismatchModal;
window.showLauncherUpdateModal = showLauncherUpdateModal;
window.closeLauncherUpdateModal = closeLauncherUpdateModal;
window.handleStartLauncherUpdate = handleStartLauncherUpdate;
window.handleAutoFixEts2Version = handleAutoFixEts2Version;

