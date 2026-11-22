// Master Launcher UI Controller

document.addEventListener('DOMContentLoaded', () => {
    initAppVersion();
    initWindowControls();
    initTabRouting();
    initPlayButton();
    initVerificationModal();
    initCommunityLinks();

    // Render contents
    renderNewsCards('newsContainer');
    renderServerCards('serversContainer');
    renderEvents();

    // Start services
    initSettings();
    startServerMonitoring();
    initDriverTripComputer();
});

// --------------------------------------------------------------------------
// Dynamic App Version Synchronization
// --------------------------------------------------------------------------
async function initAppVersion() {
    let currentVer = window.__TRMP_VERSION__ || 'v0.3.12';
    if (window.api && window.api.getAppVersion) {
        try {
            const res = await window.api.getAppVersion();
            if (typeof res === 'string') {
                currentVer = res;
            } else if (res && res.version) {
                currentVer = res.version;
            }
        } catch (e) {
            console.warn('Failed to fetch app version:', e);
        }
    }
    window.__TRMP_VERSION__ = currentVer;

    const hudBadge = document.getElementById('hudAppVersionBadge');
    if (hudBadge) {
        hudBadge.innerText = `${currentVer} Kararlı`;
    }

    const modalCurVer = document.getElementById('currentLauncherVersionText');
    if (modalCurVer) {
        modalCurVer.innerText = currentVer;
    }

    document.querySelectorAll('.trmp-app-version').forEach(el => {
        el.innerText = `${currentVer} Kararlı`;
    });
}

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

        // OYNA: kisa ve kisisik tik sesi (eski "ignition" sesi kaldirildi).
        if (window.soundFX && window.soundFX.playStart) {
            window.soundFX.playStart();
        } else if (window.soundFX && window.soundFX.playClick) {
            window.soundFX.playClick();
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

                // Check "close launcher on launch" preference:
                // Hide the launcher window while keeping the background process alive so
                // Local\TruckRoadMP_Session_SharedMem & periodic ticket refresh stay active
                // for truckroad.dll; the launcher exits automatically when the game closes.
                const chkClose = document.getElementById('toggleCloseOnLaunch');
                const shouldClose = chkClose ? chkClose.checked : true;
                if (shouldClose && window.api) {
                    console.log('[Launcher]: Game is in-game. Hiding launcher to background for session ticket persistence...');
                    setTimeout(() => {
                        if (window.api.hideForGame) {
                            window.api.hideForGame();
                        } else if (window.api.minimizeWindow) {
                            window.api.minimizeWindow();
                        }
                    }, 1500);
                }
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
// Universal Dropdown Behavior Binder (Guaranteed Single-Active Instance)
// --------------------------------------------------------------------------
let activeDropdownItem = null;
let dropdownCloseTimer = null;

function closeAllDropdowns() {
    if (dropdownCloseTimer) {
        clearTimeout(dropdownCloseTimer);
        dropdownCloseTimer = null;
    }
    document.querySelectorAll('.dropdown-item.is-open').forEach(el => {
        el.classList.remove('is-open');
        delete el.dataset.pinned;
    });
    activeDropdownItem = null;
}
window.closeAllDropdowns = closeAllDropdowns;

function openDropdown(item) {
    if (!item) return;
    if (dropdownCloseTimer) {
        clearTimeout(dropdownCloseTimer);
        dropdownCloseTimer = null;
    }
    // Close any other open dropdown first!
    if (activeDropdownItem && activeDropdownItem !== item) {
        activeDropdownItem.classList.remove('is-open');
        delete activeDropdownItem.dataset.pinned;
    }
    item.classList.add('is-open');
    activeDropdownItem = item;
}

function scheduleCloseDropdown(item) {
    if (!item) return;
    if (dropdownCloseTimer) clearTimeout(dropdownCloseTimer);
    dropdownCloseTimer = setTimeout(() => {
        if (activeDropdownItem === item) {
            item.classList.remove('is-open');
            delete item.dataset.pinned;
            activeDropdownItem = null;
        }
    }, 180);
}

window.bindDropdownBehavior = function(item) {
    if (!item || item.dataset.dropdownBound === 'true') return;
    item.dataset.dropdownBound = 'true';

    const btn = item.querySelector('.topbar-link-btn, .user-pill-btn');

    // 1. Click to toggle
    if (btn) {
        btn.addEventListener('click', (e) => {
            e.stopPropagation();
            if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
            if (item.classList.contains('is-open')) {
                closeAllDropdowns();
            } else {
                openDropdown(item);
            }
        });
    }

    // 2. Mouse enter on item (button or its open menu)
    item.addEventListener('mouseenter', () => {
        openDropdown(item);
    });

    // 3. Mouse leave with smooth buffer
    item.addEventListener('mouseleave', () => {
        scheduleCloseDropdown(item);
    });
};

function initCommunityLinks() {
    document.querySelectorAll('.dropdown-item').forEach(item => {
        window.bindDropdownBehavior(item);
    });

    // Close on click outside
    document.addEventListener('click', (e) => {
        if (!e.target.closest('.dropdown-item')) {
            closeAllDropdowns();
        }
    });

    // Close on Escape key
    document.addEventListener('keydown', (e) => {
        if (e.key === 'Escape') {
            closeAllDropdowns();
        }
    });

    // Handle external links inside dropdowns with event delegation
    document.addEventListener('click', (e) => {
        const ext = e.target.closest('[data-external]');
        if (ext) {
            e.preventDefault();
            if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
            closeAllDropdowns();
            const url = ext.getAttribute('data-external');
            if (url && window.api && window.api.openExternal) {
                window.api.openExternal(url);
            }
        }
    });
}

// --------------------------------------------------------------------------
// Events & Cargo Logistics Fleet Data (Zero Placeholders)
// --------------------------------------------------------------------------
const DEFAULT_EVENTS = [];

function renderEvents(eventsList = null) {
    const container = document.getElementById('eventsGridContainer');
    if (!container) return;

    const list = (eventsList && eventsList.length > 0) ? eventsList : DEFAULT_EVENTS;

    if (list.length === 0) {
        container.innerHTML = `
            <div style="text-align: center; padding: 50px 24px; background: rgba(13, 22, 38, 0.6); border: 1px dashed rgba(255, 255, 255, 0.12); border-radius: 12px; margin-top: 14px;">
                <svg width="48" height="48" viewBox="0 0 24 24" fill="#94a3b8" style="margin-bottom: 14px; opacity: 0.5;"><path d="M19 4h-1V2h-2v2H8V2H6v2H5c-1.11 0-1.99.9-1.99 2L3 20a2 2 0 002 2h14c1.1 0 2-.9 2-2V6c0-1.1-.9-2-2-2zm0 16H5V10h14v10zm0-12H5V6h14v2z"/></svg>
                <div style="font-size: 16px; font-weight: 600; color: #fff; margin-bottom: 6px;">Planlanmış Resmi Konvoy Bulunmuyor</div>
                <div style="font-size: 12.5px; color: #94a3b8; max-width: 480px; margin: 0 auto; line-height: 1.5;">
                    Şu anda planlanmış aktif bir topluluk etkinliği veya resmi konvoy seferi bulunmamaktadır. Yeni seferler ve resmi konvoy takvimi belirlendiğinde bu ekrandan duyurulacaktır.
                </div>
            </div>
        `;
        return;
    }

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

// Mesafe gosterimi: 1 km altinda metre, kisa mesafede ondalik km.
function formatDistance(km) {
    const v = Number(km) || 0;
    if (v > 0 && v < 1) {
        return Math.round(v * 1000).toLocaleString('tr-TR') + ' m';
    }
    if (v > 0 && v < 100) {
        return (Math.round(v * 10) / 10).toLocaleString('tr-TR') + ' km';
    }
    return Math.round(v).toLocaleString('tr-TR') + ' km';
}

function updateDriverStatsUI(stats) {
    if (!stats) return;

    const todayEl = document.getElementById('statTodayPlay');
    const weekEl = document.getElementById('statWeekPlay');
    const monthEl = document.getElementById('statMonthPlay');
    const totalPlayEl = document.getElementById('statTotalPlay');
    const monthKmEl = document.getElementById('statMonthDistanceKm');
    const totalKmEl = document.getElementById('statTotalDistanceKm');
    const sessionKmEl = document.getElementById('statSessionDistanceKm');
    const statusDot = document.getElementById('tripStatusDot');
    const statusLabel = document.getElementById('tripStatusLabel');

    if (todayEl) todayEl.innerText = formatPlaytime(stats.todaySeconds);
    if (weekEl) weekEl.innerText = formatPlaytime(stats.weekSeconds);
    if (monthEl) monthEl.innerText = formatPlaytime(stats.monthSeconds);
    // Toplam oynama suresi (hicbir zaman sifirlanmaz)
    if (totalPlayEl) totalPlayEl.innerText = formatPlaytime(stats.totalSeconds || 0);

    // Aylık mesafe
    const monthKm = (stats.monthDistanceKm !== undefined) ? stats.monthDistanceKm : (stats.totalDistanceKm || 0);
    if (monthKmEl) monthKmEl.innerText = formatDistance(monthKm);

    // Toplam mesafe (tum zamanlar)
    if (totalKmEl) totalKmEl.innerText = formatDistance(stats.totalDistanceKm || 0);

    // Bu oturumda (oyunu açıp kapatmada) yapılan mesafe
    if (sessionKmEl) sessionKmEl.innerText = formatDistance(stats.sessionDistanceKm || 0);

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

// Settings management is handled by js/settings.js with full i18n support.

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

let activeUpdateTargetVersion = window.__TRMP_VERSION__ || 'v0.3.12';

function showLauncherUpdateModal(info) {
    const modal = document.getElementById('launcherUpdateModal');
    if (!modal) return;
    const metaEl = document.getElementById('launcherUpdateMeta');
    const curVer = (info && info.currentVersion) || window.__TRMP_VERSION__ || 'v0.3.12';
    const newVer = (info && info.latestVersion) || curVer;
    if (metaEl) {
        metaEl.innerHTML = `Mevcut Sürüm: <strong>${curVer}</strong> | Yeni Sürüm: <strong style="color:#38bdf8;">${newVer}</strong>`;
    }
    activeUpdateDownloadUrl = (info && info.downloadUrl) ? info.downloadUrl : '';
    activeUpdateTargetVersion = newVer;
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

