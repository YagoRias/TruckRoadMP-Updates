// Fallback API Bridge for non-WebView browser preview (never overrides native wry preload)
if (!window.api) {
  const listeners = {};
  window.__trmp_emit = function (ev, data) {
    (listeners[ev] || []).forEach((cb) => {
      try { cb(data); } catch (_) {}
    });
  };
  window.__trmp_ipc_emit = window.__trmp_emit;

  window.api = {
    minimizeWindow: () => {},
    maximizeWindow: () => {},
    hideForGame: () => {
      if (window.__trmp_setSuspended) window.__trmp_setSuspended(true);
    },
    closeWindow: () => window.close(),
    launchGame: async () => ({ success: false, error: 'Native launcher required.' }),
    checkGameStatus: async () => ({ inGame: false }),
    onGameStatusUpdate: (cb) => { (listeners['game-status-update'] = listeners['game-status-update'] || []).push(cb); },
    pingServer: async () => ({ online: false, pingMs: 0 }),
    getLiveDirectory: async () => ({ online: false, pingMs: 0, data: null }),
    onLiveDirectoryUpdate: (cb) => { (listeners['live-directory-updated'] = listeners['live-directory-updated'] || []).push(cb); },
    verifyFiles: async () => ({ allOk: true, checks: [] }),
    checkTelemetry: async () => ({ success: true, installed: true }),
    findInSteam: async () => ({ success: true, detected: { ets2: { found: false }, ats: { found: false } } }),
    saveLaunchParams: async (p) => ({ success: true, ...p }),
    getBackgrounds: async () => ({ success: true, backgrounds: [] }),
    getChangelog: async () => ({ success: true, version: 'v0.3.13', entries: [] }),
    getDiagnostics: async () => ({ success: true, version: 'v0.3.13', ets2Linked: false, atsLinked: false, telemetryInstalled: false }),
    getAppConfig: async () => ({
      ets2Path: 'C:\\Program Files (x86)\\Steam\\steamapps\\common\\Euro Truck Simulator 2',
      atsPath: '',
      launchArgs: '-nointro -unlimitedlog -64bit -rdevice dx11',
      language: 'tr',
      closeOnLaunch: true,
      discordRpc: true,
      startWithWindows: false,
      soundEffects: true,
      vtcTag: '[TRMP]',
      serverHost: 'olivia.hidencloud.com',
      serverPort: 24699
    }),
    saveAppConfig: async () => ({ success: true }),
    autoDetectGamePath: async () => ({ found: false, path: '' }),
    autoDetectAllGames: async () => ({ success: true, detected: { ets2: { found: false }, ats: { found: false } } }),
    getDriverStats: async () => ({ todaySeconds: 0, totalSeconds: 0, totalDistanceKm: 0, isDriving: false }),
    onDriverStatsUpdate: (cb) => { (listeners['driver-stats-updated'] = listeners['driver-stats-updated'] || []).push(cb); },
    openModFolder: async () => {},
    openLauncherFolder: async () => {},
    openAppDataFolder: async () => {},
    openLogsFolder: async () => {},
    selectEts2Folder: async () => ({ success: false, canceled: true }),
    selectAtsFolder: async () => ({ success: false, canceled: true }),
    installLiveStreams: async () => ({ success: true, stationCount: 10 }),
    authLogin: async () => ({ success: false, error: 'Native launcher required.' }),
    authRegister: async () => ({ success: false, error: 'Native launcher required.' }),
    authLogout: async () => ({ success: true }),
    getAuthSession: async () => ({ authenticated: false, user: null }),
    detectLocalSteam: async () => ({ detected: false }),
    authSteamLocal: async () => ({ success: false, error: 'Native launcher required.' }),
    checkForUpdates: async () => ({ success: true, updateAvailable: false, currentVersion: 'v0.3.13', latestVersion: 'v0.3.13' }),
    getAppVersion: async () => ({ success: true, version: 'v0.3.13' }),
    applyUpdate: async () => ({ success: false }),
    restartLauncher: async () => {},
    onUpdateStatus: (cb) => { (listeners['launcher-update-status'] = listeners['launcher-update-status'] || []).push(cb); },
    openExternal: (url) => window.open(url, '_blank')
  };
}
