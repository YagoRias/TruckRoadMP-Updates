// TruckRoadMP Unified Settings & Configuration Manager

let currentConfig = {
    ets2Path: 'd:\\steam\\steamapps\\common\\Euro Truck Simulator 2',
    atsPath: 'd:\\steam\\steamapps\\common\\American Truck Simulator',
    launchArgs: '-nointro -unlimitedlog -64bit -mm_max_resource_size 50',
    atsLaunchArgs: '-nointro -64bit',
    autoLaunchServer: true,
    soundEffects: true,
    discordRpc: true,
    closeOnLaunch: true,
    seasonEffects: true,
    startWithWindows: false,
    theme: 'dark',
    language: 'tr',
    serverHost: 'olivia.hidencloud.com',
    serverPort: 24699,
    launcherPath: 'D:\\TruckRoadMP',
    vtcTag: '[TRMP]',
    vtcColor: '#38bdf8'
};

document.addEventListener('DOMContentLoaded', () => {
    initSettingsManager();
});

async function initSettingsManager() {
    if (!window.api) return;

    try {
        if (window.api.getAppConfig) {
            const loaded = await window.api.getAppConfig();
            if (loaded) {
                currentConfig = { ...currentConfig, ...loaded };
            }
        }
    } catch (e) {
        console.error('Failed to load settings:', e);
    }

    populateSettingsUI(currentConfig);
    bindSettingsEventListeners();
}

function populateSettingsUI(cfg) {
    if (!cfg) return;

    // Launcher Installation Path
    const launcherPathInput = document.getElementById('inputLauncherPath');
    if (launcherPathInput) {
        launcherPathInput.value = cfg.launcherPath || 'D:\\TruckRoadMP';
    }

    // VTC Sanal Şirket
    const vtcTagInput = document.getElementById('inputVtcTag');
    if (vtcTagInput) {
        vtcTagInput.value = cfg.vtcTag || '[TRMP]';
    }
    const vtcColorInput = document.getElementById('inputVtcColor');
    if (vtcColorInput) {
        vtcColorInput.value = cfg.vtcColor || '#38bdf8';
    }

    // Theme & Language
    const selTheme = document.getElementById('selectTheme');
    if (selTheme) {
        selTheme.value = cfg.theme || 'dark';
    }
    if (typeof window.setTheme === 'function') {
        window.setTheme(cfg.theme || 'dark', false);
    }

    const selLang = document.getElementById('selectLanguage');
    if (selLang) {
        selLang.value = cfg.language || 'tr';
    }
    if (typeof window.setLanguage === 'function') {
        window.setLanguage(cfg.language || 'tr', false);
    }

    // Checkboxes
    const chkClose = document.getElementById('toggleCloseOnLaunch');
    if (chkClose) chkClose.checked = cfg.closeOnLaunch !== false;

    const chkSeason = document.getElementById('toggleSeasonEffects');
    if (chkSeason) {
        chkSeason.checked = cfg.seasonEffects !== false;
        if (typeof window.setSeasonEffects === 'function') {
            window.setSeasonEffects(chkSeason.checked);
        }
    }

    const chkWin = document.getElementById('toggleStartWithWindows');
    if (chkWin) chkWin.checked = cfg.startWithWindows === true;

    const chkRpc = document.getElementById('toggleDiscordRpc');
    if (chkRpc) chkRpc.checked = cfg.discordRpc !== false;

    // ETS2 Settings
    const inputEts2 = document.getElementById('inputEts2Path');
    if (inputEts2 && cfg.ets2Path) inputEts2.value = cfg.ets2Path;

    const inputArgs = document.getElementById('inputLaunchArgs');
    if (inputArgs && cfg.launchArgs) inputArgs.value = cfg.launchArgs;

    // ATS Settings
    const inputAts = document.getElementById('inputAtsPath');
    if (inputAts && cfg.atsPath) inputAts.value = cfg.atsPath;

    const inputAtsArgs = document.getElementById('inputAtsLaunchArgs');
    if (inputAtsArgs && cfg.atsLaunchArgs) inputAtsArgs.value = cfg.atsLaunchArgs;

    // Audio SFX
    if (window.soundFX) {
        window.soundFX.enabled = cfg.soundEffects !== false;
    }
}

function bindSettingsEventListeners() {
    const selTheme = document.getElementById('selectTheme');
    if (selTheme && !selTheme._bound) {
        selTheme._bound = true;
        selTheme.addEventListener('change', (e) => {
            if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
            if (typeof window.setTheme === 'function') {
                window.setTheme(e.target.value, true);
            }
        });
    }

    const selLang = document.getElementById('selectLanguage');
    if (selLang && !selLang._bound) {
        selLang._bound = true;
        selLang.addEventListener('change', (e) => {
            if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
            if (typeof window.setLanguage === 'function') {
                window.setLanguage(e.target.value, true);
            }
        });
    }

    // Auto-save & instant feedback for all checkboxes in the Launcher card
    const toggleOptions = [
        {
            id: 'toggleCloseOnLaunch',
            prop: 'closeOnLaunch',
            trOn: 'Oyuna girildiğinde başlatıcı otomatik kapatılacak.',
            trOff: 'Oyuna girildiğinde başlatıcı açık kalacak.',
            enOn: 'Launcher will automatically close when game launches.',
            enOff: 'Launcher will remain open when game launches.'
        },
        {
            id: 'toggleSeasonEffects',
            prop: 'seasonEffects',
            trOn: 'Sezon etkileri (kar tanesi görseli) etkinleştirildi.',
            trOff: 'Sezon etkileri kapatıldı.',
            enOn: 'Seasonal snow effects enabled.',
            enOff: 'Seasonal snow effects disabled.',
            handler: (checked) => {
                if (typeof window.setSeasonEffects === 'function') {
                    window.setSeasonEffects(checked);
                }
            }
        },
        {
            id: 'toggleStartWithWindows',
            prop: 'startWithWindows',
            trOn: 'Windows ile birlikte başlatma etkinleştirildi.',
            trOff: 'Windows ile birlikte başlatma devre dışı bırakıldı.',
            enOn: 'Start with Windows enabled.',
            enOff: 'Start with Windows disabled.'
        },
        {
            id: 'toggleDiscordRpc',
            prop: 'discordRpc',
            trOn: 'Discord Zengin Varlık (RPC) etkinleştirildi.',
            trOff: 'Discord Zengin Varlık (RPC) devre dışı bırakıldı.',
            enOn: 'Discord Rich Presence (RPC) enabled.',
            enOff: 'Discord Rich Presence (RPC) disabled.'
        }
    ];

    toggleOptions.forEach(opt => {
        const el = document.getElementById(opt.id);
        if (el && !el._bound) {
            el._bound = true;
            el.addEventListener('change', async () => {
                if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
                currentConfig[opt.prop] = el.checked;
                if (opt.handler) opt.handler(el.checked);
                await window.saveSettingsFromUI(false);
                const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
                const msg = el.checked ? (isEn ? opt.enOn : opt.trOn) : (isEn ? opt.enOff : opt.trOff);
                showToast(msg);
            });
        }
    });
}

// -----------------------------------------------------------------------------
// Interactive Action Handlers
// -----------------------------------------------------------------------------

window.openLauncherFolderUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.openLauncherFolder) {
        await window.api.openLauncherFolder();
        showToast(typeof window.t === 'function' ? window.t('toast_folder_opened') : 'Başlatıcı klasörü açıldı.');
    }
};

window.browseLauncherPathUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.selectLauncherFolder) {
        try {
            const res = await window.api.selectLauncherFolder();
            if (res && res.success && res.path) {
                const el = document.getElementById('inputLauncherPath');
                if (el) el.value = res.path;
                currentConfig.launcherPath = res.path;
                showToast(`Kurulum Dizini Güncellendi: ${res.path}`);
                await window.saveSettingsFromUI(false);
            }
        } catch (e) {
            console.error('selectLauncherFolder error:', e);
        }
    } else {
        await window.openLauncherFolderUI();
    }
};

window.setVtcColorPreset = async function(colorHex) {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    const el = document.getElementById('inputVtcColor');
    if (el) el.value = colorHex;
    currentConfig.vtcColor = colorHex;
    await window.saveSettingsFromUI(false);
    showToast(`VTC Rengi Seçildi: ${colorHex}`);
};

window.installLiveStreamsUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (!window.api || !window.api.installLiveStreams) {
        showToast('Kabin radyosu arayüzü hazır değil.', 'warning');
        return;
    }
    try {
        const res = await window.api.installLiveStreams();
        if (res && res.success) {
            const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
            const msg = isEn
                ? `Installed ${res.stationCount || 10} live radio stations to Documents/Euro Truck Simulator 2/live_streams.sii! Press 'R' in-game to listen.`
                : `10 adet canlı tır radyosu ETS2/ATS belgeler klasörünüze başarıyla yüklendi! Oyunda 'R' tuşuna basarak hemen dinleyebilirsiniz.`;
            showToast(msg);
        } else {
            showToast('Radyo kurulum hatası: ' + (res.error || 'Bilinmeyen hata'), 'error');
        }
    } catch (e) {
        showToast('Radyo kurulum hatası: ' + e.message, 'error');
    }
};

window.openAppDataFolderUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.openAppDataFolder) {
        await window.api.openAppDataFolder();
        showToast(typeof window.t === 'function' ? window.t('toast_folder_opened') : 'Uygulama verileri klasörü açıldı.');
    }
};

window.openLogsFolderUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.openLogsFolder) {
        await window.api.openLogsFolder();
        showToast(typeof window.t === 'function' ? window.t('toast_folder_opened') : 'Günlükler (Logs) klasörü açıldı.');
    }
};

window.browseEts2PathUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.selectEts2Folder) {
        try {
            const res = await window.api.selectEts2Folder();
            if (res && res.success && res.path) {
                const el = document.getElementById('inputEts2Path');
                if (el) el.value = res.path;
                currentConfig.ets2Path = res.path;
                showToast(`ETS2 Dizini Seçildi: ${res.path}`);
                await window.saveSettingsFromUI(false);
            }
        } catch (e) {
            console.error('selectEts2Folder error:', e);
        }
    }
};

window.autoDetectEts2PathUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (!window.api) return;

    if (window.api.autoDetectAllGames) {
        try {
            const res = await window.api.autoDetectAllGames();
            if (res && res.success && res.detected) {
                let foundNames = [];
                if (res.detected.ets2 && res.detected.ets2.found) {
                    const el = document.getElementById('inputEts2Path');
                    if (el) el.value = res.detected.ets2.gameRoot;
                    currentConfig.ets2Path = res.detected.ets2.gameRoot;
                    foundNames.push('ETS2');
                }
                if (res.detected.ats && res.detected.ats.found) {
                    const elAts = document.getElementById('inputAtsPath');
                    if (elAts) elAts.value = res.detected.ats.gameRoot;
                    currentConfig.atsPath = res.detected.ats.gameRoot;
                    foundNames.push('ATS');
                }
                if (foundNames.length > 0) {
                    showToast(`Steam Kütüphaneleri Tarandı: ${foundNames.join(' & ')} otomatik bulundu!`);
                    await window.saveSettingsFromUI(false);
                    return;
                }
            }
        } catch (e) {
            console.error('autoDetectAllGames error:', e);
        }
    }

    if (window.api.autoDetectGamePath) {
        try {
            const res = await window.api.autoDetectGamePath();
            if (res && res.found) {
                const el = document.getElementById('inputEts2Path');
                if (el) el.value = res.path;
                currentConfig.ets2Path = res.path;
                showToast(`ETS2 Bulundu: ${res.path}`);
                await window.saveSettingsFromUI(false);
            } else {
                showToast('Otomatik tespitte bulunamadı. Lütfen yolu manuel seçin.', 'warning');
            }
        } catch (e) {
            console.error('autoDetectGamePath error:', e);
        }
    }
};

window.browseAtsPathUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.selectAtsFolder) {
        try {
            const res = await window.api.selectAtsFolder();
            if (res && res.success && res.path) {
                const el = document.getElementById('inputAtsPath');
                if (el) el.value = res.path;
                currentConfig.atsPath = res.path;
                showToast(`ATS Dizini Seçildi: ${res.path}`);
                await window.saveSettingsFromUI(false);
            }
        } catch (e) {
            console.error('selectAtsFolder error:', e);
        }
    }
};

window.saveSettingsFromUI = async function(notify = true) {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();

    const pathInput = document.getElementById('inputEts2Path');
    const launchArgsInput = document.getElementById('inputLaunchArgs');
    const atsPathInput = document.getElementById('inputAtsPath');
    const atsLaunchArgsInput = document.getElementById('inputAtsLaunchArgs');
    const selTheme = document.getElementById('selectTheme');
    const selLang = document.getElementById('selectLanguage');

    const chkClose = document.getElementById('toggleCloseOnLaunch');
    const chkSeason = document.getElementById('toggleSeasonEffects');
    const chkWin = document.getElementById('toggleStartWithWindows');
    const chkRpc = document.getElementById('toggleDiscordRpc');
    const vtcTagInput = document.getElementById('inputVtcTag');
    const vtcColorInput = document.getElementById('inputVtcColor');

    const newCfg = {
        ets2Path: pathInput ? pathInput.value.trim() : currentConfig.ets2Path,
        launchArgs: launchArgsInput ? launchArgsInput.value.trim() : currentConfig.launchArgs,
        atsPath: atsPathInput ? atsPathInput.value.trim() : currentConfig.atsPath,
        atsLaunchArgs: atsLaunchArgsInput ? atsLaunchArgsInput.value.trim() : currentConfig.atsLaunchArgs,
        theme: selTheme ? selTheme.value : currentConfig.theme,
        language: selLang ? selLang.value : currentConfig.language,
        closeOnLaunch: chkClose ? chkClose.checked : currentConfig.closeOnLaunch,
        seasonEffects: chkSeason ? chkSeason.checked : currentConfig.seasonEffects,
        startWithWindows: chkWin ? chkWin.checked : currentConfig.startWithWindows,
        discordRpc: chkRpc ? chkRpc.checked : currentConfig.discordRpc,
        vtcTag: vtcTagInput ? vtcTagInput.value.trim() : (currentConfig.vtcTag || '[TRMP]'),
        vtcColor: vtcColorInput ? vtcColorInput.value.trim() : (currentConfig.vtcColor || '#38bdf8'),
        steamValidation: true,
        autoLaunchServer: true
    };

    currentConfig = { ...currentConfig, ...newCfg };

    if (window.api && window.api.saveAppConfig) {
        try {
            await window.api.saveAppConfig(newCfg);
            if (notify) {
                const msg = typeof window.t === 'function' ? window.t('toast_saved') : 'Tüm ayarlar başarıyla kaydedildi!';
                showToast(msg);
            }
        } catch (e) {
            showToast('Ayar kaydetme hatası: ' + e.message, 'error');
        }
    }
};

window.restoreDefaultSettings = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    const confirmMsg = typeof window.t === 'function' && window.getCurrentLanguage() === 'en'
        ? 'Do you want to reset all settings to recommended defaults?'
        : 'Tüm ayarları önerilen varsayılan değerlere sıfırlamak istiyor musunuz?';

    if (!confirm(confirmMsg)) {
        return;
    }

    const defaults = {
        launchArgs: '-nointro -unlimitedlog -64bit -mm_max_resource_size 50',
        atsLaunchArgs: '-nointro -64bit',
        steamValidation: true,
        autoLaunchServer: true,
        closeOnLaunch: true,
        seasonEffects: true,
        startWithWindows: false,
        theme: 'dark',
        language: 'tr',
        discordRpc: true,
        soundEffects: true
    };

    populateSettingsUI(defaults);
    await window.saveSettingsFromUI(false);

    const msg = typeof window.t === 'function' ? window.t('toast_reset') : 'Tüm ayarlar varsayılana sıfırlandı.';
    showToast(msg);
};

function showToast(msg, type = 'success') {
    const existing = document.querySelector('.custom-tr-toast');
    if (existing) existing.remove();

    const toast = document.createElement('div');
    toast.className = 'custom-tr-toast';
    toast.style.position = 'fixed';
    toast.style.bottom = '90px';
    toast.style.right = '24px';

    if (type === 'error' || type === 'warning') {
        toast.style.background = 'linear-gradient(135deg, #ff2a44 0%, #c1121f 100%)';
        toast.style.color = '#ffffff';
        toast.style.border = '1px solid rgba(255, 255, 255, 0.25)';
    } else {
        toast.style.background = 'linear-gradient(135deg, #2ed573 0%, #10b981 100%)';
        toast.style.color = '#000000';
        toast.style.border = '1px solid rgba(0, 0, 0, 0.15)';
    }

    toast.style.fontWeight = '700';
    toast.style.fontSize = '12px';
    toast.style.padding = '10px 18px';
    toast.style.borderRadius = '8px';
    toast.style.boxShadow = '0 6px 20px rgba(0,0,0,0.35)';
    toast.style.zIndex = '99999';
    toast.style.transition = 'all 0.3s ease';
    toast.innerText = msg;
    document.body.appendChild(toast);

    setTimeout(() => {
        toast.style.opacity = '0';
        toast.style.transform = 'translateY(10px)';
        setTimeout(() => toast.remove(), 300);
    }, 2800);
}

window.showToast = showToast;
