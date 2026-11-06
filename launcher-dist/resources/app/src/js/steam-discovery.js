// TruckRoadMP - Multi-Drive Steam & Game Auto-Discovery Engine
// Parses libraryfolders.vdf across all drives to auto-locate ETS2 & ATS installs without user browsing.

const fs = require('fs');
const path = require('path');
const { execSync } = require('child_process');

function getSteamRoot() {
  if (process.platform === 'win32') {
    try {
      const reg = execSync('reg.exe query "HKCU\\Software\\Valve\\Steam" /v SteamPath', {
        encoding: 'utf8',
        windowsHide: true,
        stdio: ['ignore', 'pipe', 'ignore']
      });
      const match = reg.match(/SteamPath\s+REG_SZ\s+(.+)/i);
      if (match && match[1]) {
        const p = match[1].trim().replace(/\//g, '\\');
        if (fs.existsSync(p)) return p;
      }
    } catch (_) {}

    try {
      const reg2 = execSync('reg.exe query "HKCU\\Software\\Valve\\Steam\\ActiveProcess" /v SteamClientDll', {
        encoding: 'utf8',
        windowsHide: true,
        stdio: ['ignore', 'pipe', 'ignore']
      });
      const match2 = reg2.match(/SteamClientDll\s+REG_SZ\s+(.+)/i);
      if (match2 && match2[1]) {
        const p2 = path.dirname(match2[1].trim());
        if (fs.existsSync(p2)) return p2;
      }
    } catch (_) {}

    // Fallbacks
    for (const fb of ['C:\\Program Files (x86)\\Steam', 'C:\\Steam', 'D:\\Steam', 'E:\\Steam']) {
      if (fs.existsSync(path.join(fb, 'steamapps'))) return fb;
    }
  } else {
    const home = require('os').homedir();
    for (const rel of ['.local/share/Steam', '.steam/steam', '.steam/root']) {
      const p = path.join(home, rel);
      if (fs.existsSync(path.join(p, 'steamapps'))) return p;
    }
  }
  return null;
}

function getSteamLibraries(steamRoot) {
  const root = steamRoot || getSteamRoot();
  if (!root) return [];

  const libraries = [root];
  const vdfPath = path.join(root, 'steamapps', 'libraryfolders.vdf');

  if (fs.existsSync(vdfPath)) {
    try {
      const content = fs.readFileSync(vdfPath, 'utf8');
      const matches = content.matchAll(/"path"\s+"([^"]+)"/g);
      for (const m of matches) {
        if (m && m[1]) {
          const libPath = m[1].replace(/\\\\/g, '\\');
          if (fs.existsSync(libPath)) {
            libraries.push(libPath);
          }
        }
      }
    } catch (e) {
      console.warn('[SteamDiscovery] Failed to parse libraryfolders.vdf:', e.message);
    }
  }

  return [...new Set(libraries)];
}

function findSteamGame(appId, exeName, steamRoot) {
  const libs = getSteamLibraries(steamRoot);

  for (const lib of libs) {
    const manifestPath = path.join(lib, 'steamapps', `appmanifest_${appId}.acf`);
    if (!fs.existsSync(manifestPath)) continue;

    try {
      const acf = fs.readFileSync(manifestPath, 'utf8');
      const installMatch = acf.match(/"installdir"\s+"([^"]+)"/i);
      const installDir = installMatch ? installMatch[1] : null;
      if (!installDir) continue;

      const gameRoot = path.join(lib, 'steamapps', 'common', installDir);
      if (!fs.existsSync(gameRoot)) continue;

      // Check standard 64-bit executable locations
      const possibleExes = [
        path.join(gameRoot, 'bin', 'win_x64', exeName),
        path.join(gameRoot, 'bin', exeName),
        path.join(gameRoot, exeName)
      ];

      for (const exePath of possibleExes) {
        if (fs.existsSync(exePath)) {
          return {
            found: true,
            appId,
            gameRoot,
            exePath,
            libraryPath: lib
          };
        }
      }
    } catch (_) {}
  }

  return { found: false, appId, gameRoot: null, exePath: null, libraryPath: null };
}

function autoDetectAllGames() {
  const steamRoot = getSteamRoot();
  const libraries = getSteamLibraries(steamRoot);
  const ets2 = findSteamGame('227300', 'eurotrucks2.exe', steamRoot);
  const ats = findSteamGame('270880', 'amtrucks.exe', steamRoot);

  return {
    steamRoot,
    libraries,
    ets2,
    ats
  };
}

module.exports = {
  getSteamRoot,
  getSteamLibraries,
  findSteamGame,
  autoDetectAllGames
};
