const { spawn } = require('child_process');
const path = require('path');
const fs = require('fs');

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
