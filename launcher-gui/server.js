// Lightweight native Node.js HTTP & API server for TruckRoadMP Launcher
const http = require('http');
const fs = require('fs');
const path = require('path');
const { exec, spawn } = require('child_process');
const dgram = require('dgram');

const PORT = 28888;
const ROOT_DIR = path.resolve(__dirname, '..');
const BIN_DIR = path.join(ROOT_DIR, 'bin');
const LAUNCHER_EXE = path.join(BIN_DIR, 'truckroad-launcher.exe');
const SERVER_EXE = path.join(BIN_DIR, 'truckroad-server.exe');
const CLIENT_DLL = path.join(BIN_DIR, 'TruckRoadClient.dll');
const CONFIG_FILE = path.join(__dirname, 'truckroad_config.json');

function loadConfig() {
    try {
        if (fs.existsSync(CONFIG_FILE)) {
            return JSON.parse(fs.readFileSync(CONFIG_FILE, 'utf-8'));
        }
    } catch (e) {}
    return {
        ets2Path: 'd:\\steam\\steamapps\\common\\Euro Truck Simulator 2',
        autoLaunchServer: true,
        soundEffects: true,
        discordRpc: true,
        serverHost: '127.0.0.1',
        serverPort: 7777
    };
}

let appConfig = loadConfig();

function saveConfig(cfg) {
    try {
        fs.writeFileSync(CONFIG_FILE, JSON.stringify(cfg, null, 2), 'utf-8');
    } catch (e) {}
}

const MIME_TYPES = {
    '.html': 'text/html',
    '.css': 'text/css',
    '.js': 'text/javascript',
    '.svg': 'image/svg+xml',
    '.png': 'image/png',
    '.json': 'application/json'
};

const server = http.createServer(async (req, res) => {
    // CORS
    res.setHeader('Access-Control-Allow-Origin', '*');
    res.setHeader('Access-Control-Allow-Methods', 'GET, POST, OPTIONS');
    res.setHeader('Access-Control-Allow-Headers', 'Content-Type');

    if (req.method === 'OPTIONS') {
        res.writeHead(204);
        res.end();
        return;
    }

    const url = new URL(req.url, `http://${req.headers.host}`);

    // API Routes
    if (url.pathname === '/api/ping') {
        const socket = dgram.createSocket('udp4');
        const startTime = Date.now();
        let answered = false;

        const timeout = setTimeout(() => {
            if (!answered) {
                answered = true;
                socket.close();
                res.writeHead(200, { 'Content-Type': 'application/json' });
                res.end(JSON.stringify({ online: false, pingMs: 0 }));
            }
        }, 800);

        const pingPkt = Buffer.alloc(17);
        pingPkt.writeUInt32LE(0x504D5254, 0); // "TRMP"
        pingPkt.writeUInt8(0x03, 4);          // Ping
        pingPkt.writeUInt32LE(1, 5);
        pingPkt.writeBigUInt64LE(BigInt(startTime), 9);

        socket.on('message', () => {
            if (!answered) {
                answered = true;
                clearTimeout(timeout);
                const pingMs = Date.now() - startTime;
                socket.close();
                res.writeHead(200, { 'Content-Type': 'application/json' });
                res.end(JSON.stringify({ online: true, pingMs }));
            }
        });

        socket.on('error', () => {
            if (!answered) {
                answered = true;
                clearTimeout(timeout);
                socket.close();
                res.writeHead(200, { 'Content-Type': 'application/json' });
                res.end(JSON.stringify({ online: false, pingMs: 0 }));
            }
        });

        socket.send(pingPkt, 7777, '127.0.0.1');
        return;
    }

    if (url.pathname === '/api/launch') {
        // Start local server if not running
        if (appConfig.autoLaunchServer && fs.existsSync(SERVER_EXE)) {
            exec('netstat -ano | findstr ":7777"', (err, stdout) => {
                if (err || !stdout.includes(':7777')) {
                    const s = spawn(SERVER_EXE, [], { detached: true, stdio: 'ignore', cwd: BIN_DIR });
                    s.unref();
                }
            });
        }

        // Check if game running
        exec('tasklist /FI "IMAGENAME eq eurotrucks2.exe" /NH', async (_err, stdout) => {
            const isRunning = stdout.toLowerCase().includes('eurotrucks2.exe');
            if (!isRunning) {
                exec('start steam://rungameid/227300');
            }

            // Wait 2s and trigger injector
            setTimeout(() => {
                if (fs.existsSync(LAUNCHER_EXE)) {
                    exec(`"${LAUNCHER_EXE}"`, { cwd: BIN_DIR });
                }
            }, 3000);

            res.writeHead(200, { 'Content-Type': 'application/json' });
            res.end(JSON.stringify({ success: true, message: 'Oyun ve TruckRoad başlatılıyor...' }));
        });
        return;
    }

    if (url.pathname === '/api/verify') {
        const checks = [
            { name: 'Dedicated Sunucu (truckroad-server.exe)', exists: fs.existsSync(SERVER_EXE) },
            { name: 'Oyun Enjektörü (truckroad-launcher.exe)', exists: fs.existsSync(LAUNCHER_EXE) },
            { name: 'DirectX 11 Client DLL (TruckRoadClient.dll)', exists: fs.existsSync(CLIENT_DLL) },
            { name: 'ETS2 Ana Klasörü', exists: fs.existsSync(appConfig.ets2Path) }
        ];
        res.writeHead(200, { 'Content-Type': 'application/json' });
        res.end(JSON.stringify({ allOk: checks.every(c => c.exists), checks }));
        return;
    }

    if (url.pathname === '/api/config') {
        if (req.method === 'POST') {
            let body = '';
            req.on('data', chunk => body += chunk);
            req.on('end', () => {
                try {
                    const newCfg = JSON.parse(body);
                    appConfig = { ...appConfig, ...newCfg };
                    saveConfig(appConfig);
                } catch (e) {}
                res.writeHead(200, { 'Content-Type': 'application/json' });
                res.end(JSON.stringify({ success: true }));
            });
            return;
        }
        res.writeHead(200, { 'Content-Type': 'application/json' });
        res.end(JSON.stringify(appConfig));
        return;
    }

    if (url.pathname === '/api/close') {
        res.writeHead(200, { 'Content-Type': 'application/json' });
        res.end(JSON.stringify({ closed: true }));
        setTimeout(() => process.exit(0), 500);
        return;
    }

    // Static Files with Strict Path Traversal Prevention
    const srcRoot = path.resolve(__dirname, 'src');
    const safeRel = path.normalize(url.pathname === '/' ? '/index.html' : url.pathname).replace(/^(\.\.[\/\\])+/, '');
    let filePath = path.resolve(srcRoot, '.' + safeRel);
    if (!filePath.startsWith(srcRoot) || !fs.existsSync(filePath)) {
        res.writeHead(404);
        res.end('File Not Found');
        return;
    }

    const ext = path.extname(filePath).toLowerCase();
    const contentType = MIME_TYPES[ext] || 'application/octet-stream';

    fs.readFile(filePath, (err, content) => {
        if (err) {
            res.writeHead(500);
            res.end('Server Error');
        } else {
            res.writeHead(200, { 'Content-Type': contentType });
            res.end(content);
        }
    });
});

server.listen(PORT, '127.0.0.1', () => {
    console.log(`[TRUCKROAD] Launcher Web Server active on http://127.0.0.1:${PORT}`);
});
