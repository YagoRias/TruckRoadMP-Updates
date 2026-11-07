let currentConfig = {
    ets2Path: 'd:\\steam\\steamapps\\common\\Euro Truck Simulator 2',
    autoLaunchServer: true,
    soundEffects: true,
    discordRpc: true,
    serverHost: 'olivia.hidencloud.com',
    serverPort: 24699
};

async function initSettings() {
    if (!window.api) return;

    try {
        const loaded = await window.api.getAppConfig();
        if (loaded) {
            currentConfig = { ...currentConfig, ...loaded };
        }

        const pathInput = document.getElementById('inputEts2Path');
        const autoServerToggle = document.getElementById('toggleAutoServer');
        const soundToggle = document.getElementById('toggleSound');
        const rpcToggle = document.getElementById('toggleDiscordRpc');

        if (pathInput) pathInput.value = currentConfig.ets2Path;
        if (autoServerToggle) autoServerToggle.checked = currentConfig.autoLaunchServer;
        if (soundToggle) soundToggle.checked = currentConfig.soundEffects;
        if (rpcToggle) rpcToggle.checked = currentConfig.discordRpc;

        if (window.soundFX) {
            window.soundFX.enabled = currentConfig.soundEffects;
        }
    } catch (e) {
        console.error('Failed to load settings:', e);
    }
}

async function saveSettingsFromUI() {
    window.soundFX.playClick();
    const pathInput = document.getElementById('inputEts2Path');
    const autoServerToggle = document.getElementById('toggleAutoServer');
    const soundToggle = document.getElementById('toggleSound');
    const rpcToggle = document.getElementById('toggleDiscordRpc');

    currentConfig.ets2Path = pathInput ? pathInput.value.trim() : currentConfig.ets2Path;
    currentConfig.autoLaunchServer = autoServerToggle ? autoServerToggle.checked : false;
    currentConfig.soundEffects = soundToggle ? soundToggle.checked : currentConfig.soundEffects;
    currentConfig.discordRpc = rpcToggle ? rpcToggle.checked : currentConfig.discordRpc;

    if (window.soundFX) {
        window.soundFX.enabled = currentConfig.soundEffects;
    }

    if (window.api && window.api.saveAppConfig) {
        await window.api.saveAppConfig(currentConfig);
        showToast('Ayarlar başarıyla kaydedildi!');
    }
}

async function autoDetectGamePath() {
    window.soundFX.playClick();
    if (!window.api) return;

    if (window.api.autoDetectAllGames) {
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
                await saveSettingsFromUI();
                return;
            }
        }
    }

    if (window.api.autoDetectGamePath) {
        const res = await window.api.autoDetectGamePath();
        if (res && res.found) {
            const el = document.getElementById('inputEts2Path');
            if (el) el.value = res.path;
            currentConfig.ets2Path = res.path;
            showToast(`ETS2 Bulundu: ${res.path}`);
            await saveSettingsFromUI();
        } else {
            showToast('Otomatik tespitte bulunamadı. Lütfen yolu manuel seçin.', 'warning');
        }
    }
}

function showToast(msg, type = 'success') {
    const toast = document.createElement('div');
    toast.style.position = 'fixed';
    toast.style.bottom = '90px';
    toast.style.right = '24px';
    if (type === 'error' || type === 'warning') {
        toast.style.background = 'linear-gradient(135deg, #ff2a44 0%, #c1121f 100%)';
        toast.style.color = '#ffffff';
        toast.style.border = '1px solid rgba(255, 255, 255, 0.25)';
    } else {
        toast.style.background = '#2ed573';
        toast.style.color = '#000000';
    }
    toast.style.fontWeight = '700';
    toast.style.padding = '10px 18px';
    toast.style.borderRadius = '8px';
    toast.style.boxShadow = '0 6px 18px rgba(0,0,0,0.45)';
    toast.style.zIndex = '9999';
    toast.style.transition = 'all 0.3s ease';
    toast.innerText = msg;
    document.body.appendChild(toast);

    setTimeout(() => {
        toast.style.opacity = '0';
        toast.style.transform = 'translateY(10px)';
        setTimeout(() => toast.remove(), 300);
    }, 2800);
}
