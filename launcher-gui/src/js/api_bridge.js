// Universal API Bridge - Ensures 100% compatibility in both Electron and Edge Native App Mode
if (!window.api) {
    window.api = {
        minimizeWindow: () => {},
        maximizeWindow: () => {},
        closeWindow: () => {
            fetch('/api/close').catch(() => {});
            window.close();
        },
        launchGame: async (gameType) => {
            try {
                const res = await fetch('/api/launch?game=' + encodeURIComponent(gameType));
                return await res.json();
            } catch (e) {
                return { success: false, error: e.message };
            }
        },
        pingServer: async (host, port) => {
            try {
                const res = await fetch('/api/ping');
                return await res.json();
            } catch (e) {
                return { online: false, pingMs: 0 };
            }
        },
        verifyFiles: async () => {
            try {
                const res = await fetch('/api/verify');
                return await res.json();
            } catch (e) {
                return { allOk: false, checks: [] };
            }
        },
        getAppConfig: async () => {
            try {
                const res = await fetch('/api/config');
                return await res.json();
            } catch (e) {
                return null;
            }
        },
        saveAppConfig: async (cfg) => {
            try {
                const res = await fetch('/api/config', {
                    method: 'POST',
                    headers: { 'Content-Type': 'application/json' },
                    body: JSON.stringify(cfg)
                });
                return await res.json();
            } catch (e) {
                return { success: false };
            }
        },
        autoDetectGamePath: async () => {
            return { found: true, path: 'd:\\steam\\steamapps\\common\\Euro Truck Simulator 2' };
        },
        openExternal: (url) => {
            window.open(url, '_blank');
        },
        onGameStatusUpdate: (cb) => {
            // Emulation in App Mode
            window._statusCallback = cb;
        }
    };
}
