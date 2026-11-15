const { spawn } = require('child_process');
const path = require('path');
const fs = require('fs');

// -----------------------------------------------------------------------------
// Load .env BEFORE spawning the server.
//
// The server reads TRMP_REQUIRE_SESSION_TOKEN / TRMP_SESSION_TOKEN_GRACE_SECS /
// TRMP_SERVER_KEY_FILE from its environment. The .env file must therefore be
// loaded here, before the child process is created - otherwise the session
// token would silently stay optional.
// -----------------------------------------------------------------------------
const envPath = path.join(__dirname, '.env');
if (fs.existsSync(envPath)) {
    const lines = fs.readFileSync(envPath, 'utf-8').split('\n');
    for (const line of lines) {
        const trimmed = line.trim();
        if (!trimmed || trimmed.startsWith('#')) continue;
        const match = trimmed.match(/^([\w.-]+)\s*=\s*(.*)$/);
        if (!match) continue;
        const key = match[1];
        let val = (match[2] || '').trim();
        if ((val.startsWith('"') && val.endsWith('"')) || (val.startsWith("'") && val.endsWith("'"))) {
            val = val.slice(1, -1);
        }
        if (!process.env[key]) process.env[key] = val;
    }
}

console.log(`[VDS RUNNER] Detected Node.js platform: ${process.platform}, architecture: ${process.arch}`);

// Select binary based on host architecture (ARM64 vs x64)
let binName = 'truckroad-server-arm64';
if (process.arch === 'x64') {
  binName = 'truckroad-server-x64';
}

// Fallback check
if (!fs.existsSync(path.join(__dirname, binName))) {
  if (fs.existsSync(path.join(__dirname, 'truckroad-server-arm64'))) {
    binName = 'truckroad-server-arm64';
  } else if (fs.existsSync(path.join(__dirname, 'truckroad-server-x64'))) {
    binName = 'truckroad-server-x64';
  } else if (fs.existsSync(path.join(__dirname, 'truckroad-server-linux'))) {
    binName = 'truckroad-server-linux';
  }
}

const binPath = path.join(__dirname, binName);
console.log(`[VDS RUNNER] Selected binary: ${binName}`);

try {
  fs.chmodSync(binPath, '755');
} catch (e) {
  console.log('Chmod notice:', e.message);
}

const port = process.env.SERVER_PORT || process.env.PORT || '24699';
console.log(`============================================================`);
console.log(`[VDS RUNNER] Starting TruckRoad Dedicated Server on port ${port}...`);
console.log(`============================================================`);

// Initialize Discord Bot & Automated Hourly Snapshot Backups in background
try {
  require('./bot.js');
} catch (e) {
  console.log('[VDS RUNNER] Bot init notice:', e.message);
}

const server = spawn(binPath, ['--port', port], {
  stdio: 'inherit',
  env: process.env
});

server.on('exit', (code) => {
  console.log(`[VDS RUNNER] Server process exited with code ${code}`);
  process.exit(code || 0);
});

server.on('error', (err) => {
  console.error('[VDS RUNNER] Failed to start server binary:', err);
});
