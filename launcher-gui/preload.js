const { contextBridge, ipcRenderer, webUtils } = require('electron');

contextBridge.exposeInMainWorld('api', {
    // Window controls
    minimizeWindow: () => ipcRenderer.send('window-minimize'),
    maximizeWindow: () => ipcRenderer.send('window-maximize'),
    closeWindow: () => ipcRenderer.send('window-close'),

    // Game lifecycle (Official Licensed Steam & Valve Anti-Cheat Protected)
    launchGame: (gameType) => ipcRenderer.invoke('launch-game', gameType),
    checkGameStatus: () => ipcRenderer.invoke('check-game-status'),
    onGameStatusUpdate: (callback) => {
        ipcRenderer.on('game-status-update', (_event, data) => callback(data));
    },

    // Dedicated server status & ping
    pingServer: (host, port) => ipcRenderer.invoke('ping-server', { host, port }),
    startLocalServer: () => ipcRenderer.invoke('start-local-server'),
    checkServerRunning: () => ipcRenderer.invoke('check-server-running'),

    // Files & Integrity
    verifyFiles: () => ipcRenderer.invoke('verify-files'),
    getAppConfig: () => ipcRenderer.invoke('get-app-config'),
    saveAppConfig: (config) => ipcRenderer.invoke('save-app-config', config),
    autoDetectGamePath: () => ipcRenderer.invoke('auto-detect-game-path'),

    // Driver Takograf & Stats
    getDriverStats: () => ipcRenderer.invoke('get-driver-stats'),
    onDriverStatsUpdate: (callback) => {
        ipcRenderer.on('driver-stats-updated', (_event, data) => callback(data));
    },

    // Mods Manager (Drag-and-Drop installer & Directory manager)
    getInstalledMods: () => ipcRenderer.invoke('get-installed-mods'),
    syncMandatoryMods: () => ipcRenderer.invoke('sync-mandatory-mods'),
    sanitizeModsForMultiplayer: () => ipcRenderer.invoke('sanitize-mods-for-multiplayer'),
    restoreDisabledMods: () => ipcRenderer.invoke('restore-disabled-mods'),
    downloadMod: (modData) => ipcRenderer.invoke('download-mod', modData),
    uninstallMod: (filename) => ipcRenderer.invoke('uninstall-mod', filename),
    openModFolder: () => ipcRenderer.invoke('open-mod-folder'),
    installDroppedMod: (file) => {
        let filePath = file && file.path ? file.path : '';
        try {
            if (webUtils && typeof webUtils.getPathForFile === 'function') {
                const utilPath = webUtils.getPathForFile(file);
                if (utilPath) filePath = utilPath;
            }
        } catch (e) {}
        return ipcRenderer.invoke('install-local-mod', filePath);
    },
    onModDownloadProgress: (callback) => {
        ipcRenderer.on('mod-download-progress', (_event, data) => callback(data));
    },
    onEts2ltDownloadStarted: (callback) => {
        ipcRenderer.on('ets2lt-mod-download-started', (_event, data) => callback(data));
    },
    onEts2ltDownloadCompleted: (callback) => {
        ipcRenderer.on('ets2lt-mod-download-completed', (_event, data) => callback(data));
    },

    // Folder Navigation & File System Helpers
    openModFolder: () => ipcRenderer.invoke('open-mod-folder'),
    openLauncherFolder: () => ipcRenderer.invoke('open-launcher-folder'),
    openAppDataFolder: () => ipcRenderer.invoke('open-appdata-folder'),
    openLogsFolder: () => ipcRenderer.invoke('open-logs-folder'),
    selectEts2Folder: () => ipcRenderer.invoke('select-ets2-folder'),
    selectAtsFolder: () => ipcRenderer.invoke('select-ats-folder'),

    // Authentication & Strict Ban Security
    authLogin: (credentials) => ipcRenderer.invoke('auth-login', credentials),
    authRegister: (userData) => ipcRenderer.invoke('auth-register', userData),
    authLogout: () => ipcRenderer.invoke('auth-logout'),
    getAuthSession: () => ipcRenderer.invoke('get-auth-session'),

    // Official Steam Verification & 1-Click Authentication
    detectLocalSteam: () => ipcRenderer.invoke('steam-detect-local'),
    authSteamLocal: () => ipcRenderer.invoke('steam-auth-local'),
    authSteamWeb: () => ipcRenderer.invoke('steam-auth-web'),

    // Reverse Engineering Enhancements: Multi-Library Discovery, Worker Hashing & Session Tickets
    autoDetectAllGames: () => ipcRenderer.invoke('auto-detect-all-games'),
    hashModFile: (filePath) => ipcRenderer.invoke('hash-mod-file', filePath),
    hashWorkshopFolder: (folderPath) => ipcRenderer.invoke('hash-workshop-folder', folderPath),
    getLaunchTicket: () => ipcRenderer.invoke('get-launch-ticket'),

    // Auto-Updater & Game Version Guard
    checkForUpdates: () => ipcRenderer.invoke('check-for-updates'),
    applyUpdate: (url, targetVer) => ipcRenderer.invoke('apply-update', url, targetVer),
    restartLauncher: () => ipcRenderer.invoke('restart-launcher'),
    getGameVersion: (gameType) => ipcRenderer.invoke('get-game-version', gameType),
    autoFixEts2Version: () => ipcRenderer.invoke('auto-fix-ets2-version'),
    onUpdateStatus: (callback) => {
        ipcRenderer.on('launcher-update-status', (_event, data) => callback(data));
    },

    // External Browser Links
    openExternal: (url) => ipcRenderer.send('open-external', url)
});
