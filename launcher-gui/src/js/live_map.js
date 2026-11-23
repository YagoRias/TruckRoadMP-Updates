// TruckRoadMP Live Map — Real Calibrated ETS 2 Dark-Carbon Map + Strict Dirty-Flag Canvas 2D Engine
// ZERO continuous requestAnimationFrame loop! Draws ONLY on asset load, data update, user input, resize, or tab activation.
(function () {
  const MAP_IMAGE_URL = 'assets/map/europe_base.webp';
  const MAP_META_URL = 'assets/map/europe_map_meta.json';

  const DEFAULT_BOUNDS = {
    minX: -76000,
    maxX: 84000,
    minZ: -74000,
    maxZ: 86000,
    width: 4096,
    height: 4096
  };

  const DEFAULT_CAM_X = 3000;
  const DEFAULT_CAM_Z = 2000;
  const DEFAULT_ZOOM = 1.0;
  const MIN_ZOOM = 0.55;
  const MAX_ZOOM = 28.0;

  // The calibrated raster is a 160 km SQUARE that carries a wide sea margin.
  // Framing the whole square leaves the continent floating in the middle of the
  // canvas, so the view scale is derived from the real European LANDMASS
  // extent instead - the map then fills the frame the way the reference build
  // does. The world <-> raster-pixel calibration itself is untouched.
  const VIEW_BOUNDS = {
    minX: -61000,
    maxX: 68000,
    minZ: -64500,
    maxZ: 78000
  };
  // How much the landmass may overflow the canvas vertically on a wide window.
  // 1.45 makes the continent fill ~85 % of a wide canvas while still keeping
  // Oslo / Istanbul / Madrid on screen; on a squarer canvas the width limit
  // kicks in and the landmass fills the frame completely.
  const VIEW_VERTICAL_OVERFLOW = 1.45;

  // Local server probe ports (HAT 3: dual local port). Both are scanned so the
  // whichever one is actually running becomes the selectable (green) local entry.
  const LOCAL_PROBE_PORTS = [24699, 7777];
  const LOCAL_PROBE_HOST = '127.0.0.1';

  function makeEmptySnapshot(defaultHost = '', defaultPort = 24699) {
    return {
      host: defaultHost,
      port: defaultPort,
      online: false,
      pingMs: 0,
      players_online: 0,
      max_players: 128,
      game_time_minutes: 720,
      weather: 'clear',
      speed_limit_kph: 130,
      players: [],
      events: []
    };
  }

  function isLoopbackHost(host) {
    const h = String(host || '').trim().toLowerCase();
    return h === '127.0.0.1' || h === 'localhost' || h === '::1';
  }

  function isLocalProbePort(port) {
    const p = Number(port);
    return p === 24699 || p === 7777;
  }

  function parseHostPort(input, defaultPort = 24699) {
    const trimmed = String(input || '').trim();
    if (!trimmed) return null;
    const colonIdx = trimmed.lastIndexOf(':');
    if (colonIdx > 0) {
      const host = trimmed.slice(0, colonIdx).trim();
      const portStr = trimmed.slice(colonIdx + 1).trim();
      if (!host || /\s/.test(host) || !/^\d+$/.test(portStr)) return null;
      const port = Number(portStr);
      if (!Number.isInteger(port) || port < 1 || port > 65535) return null;
      return { host, port };
    }
    if (/\s/.test(trimmed)) return null;
    return { host: trimmed, port: defaultPort };
  }

  function normalizeSnapshot(raw) {
    if (!raw) return makeEmptySnapshot();
    const d = raw.data || {};
    return {
      host: raw.host || '',
      port: Number(raw.port) || 24699,
      online: Boolean(raw.online),
      pingMs: Number(raw.pingMs) || 0,
      players_online: Number(d.players_online) || 0,
      max_players: Number(d.max_players) || 128,
      game_time_minutes: Number(d.game_time_minutes ?? 720),
      weather: d.weather || 'clear',
      speed_limit_kph: Number(d.speed_limit_kph) || 130,
      players: Array.isArray(d.players) ? d.players : [],
      events: Array.isArray(d.events) ? d.events : []
    };
  }

  const assets = {
    img: null,
    imgLoaded: false,
    imgLoading: false,
    metaLoaded: false,
    metaLoading: false,
    bounds: Object.assign({}, DEFAULT_BOUNDS),
    cities: [],
    countries: [],
    ncz: []
  };

  const state = {
    canvas: null,
    ctx: null,
    active: false,
    suspended: false,
    serverKey: 'europe1', // 'europe1' | 'local' | 'custom' | 'events'
    userPickedServer: false,
    customAddress: localStorage.getItem('trmp_map_custom_addr') || '',
    listTab: 'players',   // 'players' | 'events'
    search: '',
    selectedId: null,
    selectedType: null,
    hoveredItem: null,
    dragging: false,
    dragStartX: 0,
    dragStartY: 0,
    camStartX: 0,
    camStartZ: 0,
    // Camera in exact ETS2 world coordinates (X = West->East, Z = North->South)
    camX: DEFAULT_CAM_X,
    camZ: DEFAULT_CAM_Z,
    zoom: DEFAULT_ZOOM,
    layers: {
      players: true,
      events: true,
      cities: true,
      roads: true,
      ncz: true
    },
    snapshots: {
      europe1: makeEmptySnapshot('olivia.hidencloud.com', 24699),
      local: makeEmptySnapshot('127.0.0.1', 24699),
      custom: makeEmptySnapshot('', 24699)
    },
    directory: makeEmptySnapshot(),
    localScanPromise: null,
    localScanToken: 0
  };

  function loadMapAssetsOnce() {
    if (!assets.imgLoading && !assets.imgLoaded) {
      assets.imgLoading = true;
      const img = new Image();
      img.decoding = 'async';
      img.onload = () => {
        assets.img = img;
        assets.imgLoaded = true;
        assets.imgLoading = false;
        if (state.active && !state.suspended) {
          drawMap();
        }
      };
      img.onerror = () => {
        assets.imgLoading = false;
      };
      img.src = MAP_IMAGE_URL;
    }

    if (!assets.metaLoading && !assets.metaLoaded) {
      assets.metaLoading = true;
      fetch(MAP_META_URL)
        .then((res) => (res.ok ? res.json() : null))
        .then((meta) => {
          assets.metaLoading = false;
          if (!meta || typeof meta !== 'object') return;
          if (meta.bounds && typeof meta.bounds === 'object') {
            assets.bounds = {
              minX: Number(meta.bounds.minX ?? DEFAULT_BOUNDS.minX),
              maxX: Number(meta.bounds.maxX ?? DEFAULT_BOUNDS.maxX),
              minZ: Number(meta.bounds.minZ ?? DEFAULT_BOUNDS.minZ),
              maxZ: Number(meta.bounds.maxZ ?? DEFAULT_BOUNDS.maxZ),
              width: Number(meta.bounds.width ?? DEFAULT_BOUNDS.width),
              height: Number(meta.bounds.height ?? DEFAULT_BOUNDS.height)
            };
          }
          assets.cities = Array.isArray(meta.cities) ? meta.cities : [];
          assets.countries = Array.isArray(meta.countries) ? meta.countries : [];
          assets.ncz = Array.isArray(meta.ncz) ? meta.ncz : [];
          assets.metaLoaded = true;
          if (state.active && !state.suspended) {
            renderSidebarList();
            drawMap();
          }
        })
        .catch(() => {
          assets.metaLoading = false;
        });
    }
  }

  function getActiveDirectory() {
    if (state.serverKey === 'local') return state.snapshots.local;
    if (state.serverKey === 'custom') return state.snapshots.custom;
    if (state.serverKey === 'europe1') return state.snapshots.europe1;
    return makeEmptySnapshot();
  }

  /**
   * Probe every local server port (24699 + 7777) exactly once and keep the
   * first one that answers. Fully event driven: no timers, no rAF loop, so the
   * idle CPU budget stays untouched. Returns the winning port (or null).
   */
  async function scanLocalServers() {
    if (!window.api || typeof window.api.getLiveDirectory !== 'function') return null;
    // Concurrent callers share the same in-flight scan (no duplicate IPC storms).
    if (state.localScanPromise) return state.localScanPromise;

    const token = ++state.localScanToken;
    state.localScanPromise = (async () => {
      try {
        const probes = await Promise.all(
          LOCAL_PROBE_PORTS.map(async (port) => {
            try {
              const res = await window.api.getLiveDirectory(LOCAL_PROBE_HOST, port);
              return res && res.online ? { port, res } : null;
            } catch (_) {
              return null;
            }
          })
        );
        if (token !== state.localScanToken) return null;

        const winner = probes.find(Boolean);
        if (winner) {
          const snap = normalizeSnapshot(winner.res);
          snap.host = LOCAL_PROBE_HOST;
          snap.port = winner.port;
          state.snapshots.local = snap;
        } else {
          // Nothing answered: keep the tab readable but mark it offline.
          state.snapshots.local = makeEmptySnapshot(
            LOCAL_PROBE_HOST,
            state.snapshots.local.port || LOCAL_PROBE_PORTS[0]
          );
        }
        if (state.active && !state.suspended) {
          renderSidebarList();
          drawMap();
        }
        return winner ? winner.port : null;
      } catch (_) {
        return null;
      } finally {
        if (token === state.localScanToken) state.localScanPromise = null;
      }
    })();

    return state.localScanPromise;
  }

  // Exact linear ETS 2 world (X, Z) -> calibrated map image pixel (px, py)
  function worldToImagePixel(wx, wz) {
    const b = assets.bounds;
    const u = (wx - b.minX) / (b.maxX - b.minX);
    const v = (wz - b.minZ) / (b.maxZ - b.minZ);
    return {
      u,
      v,
      px: u * b.width,
      py: v * b.height
    };
  }

  function getViewScale(width, height) {
    const spanX = VIEW_BOUNDS.maxX - VIEW_BOUNDS.minX;
    const spanZ = VIEW_BOUNDS.maxZ - VIEW_BOUNDS.minZ;
    // Fit the European landmass: width-limited, but allowed to overflow the
    // canvas vertically a little so a wide window still shows the whole
    // continent instead of a small island in the middle of the frame.
    const baseScale = Math.min(width / spanX, (height * VIEW_VERTICAL_OVERFLOW) / spanZ);
    return baseScale * state.zoom;
  }

  function worldToScreen(wx, wz, width, height) {
    const s = getViewScale(width, height);
    return {
      x: width * 0.5 + (wx - state.camX) * s,
      y: height * 0.5 + (wz - state.camZ) * s,
      scale: s
    };
  }

  function screenToWorld(sx, sy, width, height) {
    const s = getViewScale(width, height);
    return {
      x: state.camX + (sx - width * 0.5) / s,
      z: state.camZ + (sy - height * 0.5) / s
    };
  }

  function clampCamera() {
    const b = assets.bounds;
    const padX = (b.maxX - b.minX) * 0.15;
    const padZ = (b.maxZ - b.minZ) * 0.15;
    state.camX = Math.max(b.minX - padX, Math.min(b.maxX + padX, state.camX));
    state.camZ = Math.max(b.minZ - padZ, Math.min(b.maxZ + padZ, state.camZ));
  }

  function getActivePlayers() {
    const dir = getActiveDirectory();
    if (state.serverKey === 'events' || !dir || !dir.online) return [];
    return Array.isArray(dir.players) ? dir.players : [];
  }

  function getActiveEvents() {
    const dir = getActiveDirectory();
    if (state.serverKey === 'events' || !dir || !dir.online) return [];
    return Array.isArray(dir.events) ? dir.events : [];
  }

  function formatTtl(sec) {
    const s = Math.max(0, Math.floor(Number(sec) || 0));
    const m = Math.floor(s / 60);
    const r = s % 60;
    return `${m}:${r < 10 ? '0' : ''}${r}`;
  }

  function formatClock(minutes) {
    const total = ((Math.floor(Number(minutes) || 720) % 1440) + 1440) % 1440;
    const hh = String(Math.floor(total / 60)).padStart(2, '0');
    const mm = String(total % 60).padStart(2, '0');
    return `${hh}:${mm}`;
  }

  function weatherLabel(w) {
    const t = window.t || ((k) => k);
    switch (String(w || 'clear').toLowerCase()) {
      case 'cloudy': return t('weather_cloudy');
      case 'rain': return t('weather_rain');
      case 'storm': return t('weather_storm');
      default: return t('weather_clear');
    }
  }

  function eventKindLabel(kind) {
    const t = window.t || ((k) => k);
    switch (String(kind || 'accident').toLowerCase()) {
      case 'roadwork': return t('event_roadwork');
      case 'police': return t('event_police');
      default: return t('event_accident');
    }
  }

  function eventKindColor(kind) {
    switch (String(kind || 'accident').toLowerCase()) {
      case 'roadwork': return '#F59E0B';
      case 'police': return '#38BDF8';
      default: return '#EF4444';
    }
  }

  function boxesOverlap(a, b) {
    return !(a.x2 < b.x1 || a.x1 > b.x2 || a.y2 < b.y1 || a.y1 > b.y2);
  }

  function drawStrokedText(ctx, text, x, y, fill, stroke, lineWidth) {
    ctx.lineJoin = 'round';
    ctx.miterLimit = 2;
    ctx.strokeStyle = stroke;
    ctx.lineWidth = lineWidth;
    ctx.strokeText(text, x, y);
    ctx.fillStyle = fill;
    ctx.fillText(text, x, y);
  }

  function drawMap() {
    if (!state.active || state.suspended || !state.canvas || !state.ctx) return;

    const canvas = state.canvas;
    const rect = canvas.getBoundingClientRect();
    if (rect.width <= 0 || rect.height <= 0) return;

    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const targetW = Math.round(rect.width * dpr);
    const targetH = Math.round(rect.height * dpr);
    if (canvas.width !== targetW || canvas.height !== targetH) {
      canvas.width = targetW;
      canvas.height = targetH;
    }

    const ctx = state.ctx;
    ctx.save();
    ctx.scale(dpr, dpr);
    const W = rect.width;
    const H = rect.height;
    const b = assets.bounds;

    // 1. Deep Obsidian Sea Background
    ctx.fillStyle = '#0A1118';
    ctx.fillRect(0, 0, W, H);

    // 2. Calibrated Real ETS 2 Base Map Image (exact linear bounds alignment)
    if (assets.imgLoaded && assets.img) {
      const tl = worldToScreen(b.minX, b.minZ, W, H);
      const br = worldToScreen(b.maxX, b.maxZ, W, H);
      const drawW = br.x - tl.x;
      const drawH = br.y - tl.y;

      ctx.save();
      ctx.imageSmoothingEnabled = true;
      ctx.imageSmoothingQuality = 'high';
      if (!state.layers.roads) {
        ctx.globalAlpha = 0.32;
      }
      ctx.drawImage(assets.img, tl.x, tl.y, drawW, drawH);
      ctx.restore();
    } else {
      // Subtle marine grid fallback only while WebP is decoding on first open
      ctx.strokeStyle = 'rgba(255, 255, 255, 0.035)';
      ctx.lineWidth = 1;
      for (let gx = -70000; gx <= 80000; gx += 10000) {
        const p = worldToScreen(gx, 0, W, H);
        if (p.x >= 0 && p.x <= W) {
          ctx.beginPath();
          ctx.moveTo(p.x, 0);
          ctx.lineTo(p.x, H);
          ctx.stroke();
        }
      }
      for (let gz = -70000; gz <= 80000; gz += 10000) {
        const p = worldToScreen(0, gz, W, H);
        if (p.y >= 0 && p.y <= H) {
          ctx.beginPath();
          ctx.moveTo(0, p.y);
          ctx.lineTo(W, p.y);
          ctx.stroke();
        }
      }
    }

    // 3. Optional NCZ Safe-Zone Markers (visible at medium/close zoom when NCZ layer is checked)
    if (state.layers.ncz && assets.ncz.length > 0 && state.zoom >= 2.2) {
      const s = getViewScale(W, H);
      const alpha = Math.min(1.0, (state.zoom - 2.0) / 2.2);
      ctx.save();
      for (let i = 0; i < assets.ncz.length; i++) {
        const z = assets.ncz[i];
        const p = worldToScreen(z[0], z[1], W, H);
        if (p.x < -24 || p.x > W + 24 || p.y < -24 || p.y > H + 24) continue;
        const rad = Math.max(3.2, Math.min(28, (Number(z[2]) || 65) * s));
        const isService = z[3] === 1;
        ctx.fillStyle = isService
          ? `rgba(56, 189, 248, ${(0.14 * alpha).toFixed(3)})`
          : `rgba(16, 185, 129, ${(0.12 * alpha).toFixed(3)})`;
        ctx.strokeStyle = isService
          ? `rgba(56, 189, 248, ${(0.52 * alpha).toFixed(3)})`
          : `rgba(16, 185, 129, ${(0.45 * alpha).toFixed(3)})`;
        ctx.lineWidth = state.zoom >= 6 ? 1.25 : 0.9;
        ctx.beginPath();
        ctx.arc(p.x, p.y, rad, 0, Math.PI * 2);
        ctx.fill();
        ctx.stroke();
      }
      ctx.restore();
    }

    // 4. Country Names (Far -> Medium Zoom Watermarks)
    if (state.layers.cities && assets.countries.length > 0 && state.zoom < 3.4) {
      const countryAlpha = state.zoom <= 1.6 ? 0.34 : Math.max(0, 0.34 * (1 - (state.zoom - 1.6) / 1.8));
      if (countryAlpha > 0.02) {
        ctx.save();
        ctx.font = '700 10.5px "Inter", "Segoe UI", sans-serif';
        ctx.textAlign = 'center';
        ctx.textBaseline = 'middle';
        ctx.fillStyle = `rgba(148, 163, 184, ${countryAlpha.toFixed(3)})`;
        for (let i = 0; i < assets.countries.length; i++) {
          const co = assets.countries[i];
          const p = worldToScreen(co.x, co.z, W, H);
          if (p.x < -60 || p.x > W + 60 || p.y < -20 || p.y > H + 20) continue;
          ctx.fillText(String(co.name || '').toUpperCase(), p.x, p.y);
        }
        ctx.restore();
      }
    }

    // 5. Real ETS 2 Cities with LOD Filtering + Collision Avoidance
    if (state.layers.cities && assets.cities.length > 0) {
      const placedBoxes = [];
      const zoom = state.zoom;
      const padX = zoom >= 4.5 ? 5 : 8;
      const padY = zoom >= 4.5 ? 3 : 5;

      ctx.save();
      ctx.textAlign = 'center';
      ctx.textBaseline = 'bottom';

      for (let i = 0; i < assets.cities.length; i++) {
        const c = assets.cities[i];
        const isHub = Boolean(c.hub);
        const pop = Number(c.pop) || 0;

        // Cities whose anchor has no real ETS 2 road content behind it (DLC
        // regions absent from this map extract) stay searchable in the sidebar
        // but are NOT painted on the canvas — otherwise they would appear as
        // phantom dots floating on open sea.
        if (c.backed === false) continue;

        // LOD filter:
        // Far (< 1.8): top continental hubs only
        // Medium (1.8 .. 4.5): hubs + major cities (pop >= 150k)
        // Close (>= 4.5): all nearby ETS 2 cities
        if (zoom < 1.8 && !isHub) continue;
        if (zoom >= 1.8 && zoom < 4.5 && !isHub && pop < 150000) continue;

        const p = worldToScreen(c.x, c.z, W, H);
        if (p.x < -40 || p.x > W + 40 || p.y < -24 || p.y > H + 24) continue;

        const fontSize = isHub ? (zoom >= 4 ? 12 : 11) : (zoom >= 6 ? 11 : 10);
        const fontWeight = isHub ? '700' : '600';
        ctx.font = `${fontWeight} ${fontSize}px "Inter", "Segoe UI", sans-serif`;

        const textW = ctx.measureText(c.name).width;
        const box = {
          x1: p.x - textW * 0.5 - padX,
          y1: p.y - fontSize - 7 - padY,
          x2: p.x + textW * 0.5 + padX,
          y2: p.y - 3 + padY
        };

        let collides = false;
        for (let j = 0; j < placedBoxes.length; j++) {
          if (boxesOverlap(box, placedBoxes[j])) {
            collides = true;
            break;
          }
        }
        if (collides) continue;
        placedBoxes.push(box);

        // City dot
        const dotR = isHub ? 2.8 : 2.1;
        ctx.fillStyle = isHub ? '#F8FAFC' : 'rgba(203, 213, 225, 0.78)';
        ctx.strokeStyle = '#0A1118';
        ctx.lineWidth = 1.5;
        ctx.beginPath();
        ctx.arc(p.x, p.y, dotR, 0, Math.PI * 2);
        ctx.fill();
        ctx.stroke();

        // City label with crisp dark obsidian halo
        drawStrokedText(
          ctx,
          c.name,
          p.x,
          p.y - 6,
          isHub ? 'rgba(241, 245, 249, 0.92)' : 'rgba(203, 213, 225, 0.78)',
          'rgba(10, 17, 24, 0.88)',
          3.0
        );
      }
      ctx.restore();
    }

    // 6. Road Events (DOS Warning Triangles)
    if (state.layers.events) {
      const events = getActiveEvents();
      for (let i = 0; i < events.length; i++) {
        const ev = events[i];
        const p = worldToScreen(ev.x, ev.z, W, H);
        if (p.x < -20 || p.x > W + 20 || p.y < -20 || p.y > H + 20) continue;

        const isSel = state.selectedType === 'event' && state.selectedId === ev.id;
        const color = eventKindColor(ev.kind);
        const r = isSel ? 9.5 : 7.2;

        if (isSel) {
          ctx.strokeStyle = '#F8FAFC';
          ctx.lineWidth = 2;
          ctx.beginPath();
          ctx.arc(p.x, p.y, 14.5, 0, Math.PI * 2);
          ctx.stroke();
        }

        ctx.fillStyle = color;
        ctx.strokeStyle = '#0A1118';
        ctx.lineWidth = 1.4;
        ctx.beginPath();
        ctx.moveTo(p.x, p.y - r);
        ctx.lineTo(p.x + r * 0.9, p.y + r * 0.75);
        ctx.lineTo(p.x - r * 0.9, p.y + r * 0.75);
        ctx.closePath();
        ctx.fill();
        ctx.stroke();

        ctx.fillStyle = '#0A1118';
        ctx.font = '800 9px "Segoe UI", sans-serif';
        ctx.textAlign = 'center';
        ctx.textBaseline = 'alphabetic';
        ctx.fillText('!', p.x, p.y + 4);
      }
    }

    // 7. Live Players (Directional Heading Arrows + NCZ Halo)
    if (state.layers.players) {
      const players = getActivePlayers();
      for (let i = 0; i < players.length; i++) {
        const pl = players[i];
        const p = worldToScreen(pl.x, pl.z, W, H);
        if (p.x < -24 || p.x > W + 24 || p.y < -24 || p.y > H + 24) continue;

        const isSel = state.selectedType === 'player' && state.selectedId === pl.id;

        if (pl.ncz && state.layers.ncz) {
          ctx.strokeStyle = 'rgba(16, 185, 129, 0.78)';
          ctx.fillStyle = 'rgba(16, 185, 129, 0.18)';
          ctx.lineWidth = 1.5;
          ctx.beginPath();
          ctx.arc(p.x, p.y, isSel ? 13.5 : 10.5, 0, Math.PI * 2);
          ctx.fill();
          ctx.stroke();
        }

        if (isSel) {
          ctx.strokeStyle = '#FBBF24';
          ctx.lineWidth = 2;
          ctx.beginPath();
          ctx.arc(p.x, p.y, 16, 0, Math.PI * 2);
          ctx.stroke();
        }

        ctx.save();
        ctx.translate(p.x, p.y);
        ctx.rotate(Number(pl.yaw) || 0);

        const sz = isSel ? 7.8 : 6.4;
        ctx.fillStyle = isSel ? '#FBBF24' : '#F59E0B';
        ctx.strokeStyle = '#0A1118';
        ctx.lineWidth = 1.5;
        ctx.beginPath();
        ctx.moveTo(0, -sz * 1.25);
        ctx.lineTo(sz * 0.85, sz);
        ctx.lineTo(0, sz * 0.52);
        ctx.lineTo(-sz * 0.85, sz);
        ctx.closePath();
        ctx.fill();
        ctx.stroke();
        ctx.restore();

        if (isSel || state.zoom >= 2.2) {
          ctx.font = '700 11px "Inter", "Segoe UI", sans-serif';
          ctx.textAlign = 'center';
          ctx.textBaseline = 'bottom';
          drawStrokedText(
            ctx,
            pl.name || `#${pl.id}`,
            p.x,
            p.y - 12,
            '#F8FAFC',
            'rgba(10, 17, 24, 0.92)',
            3.0
          );
        }
      }
    }

    ctx.restore();
  }

  function syncServerTabButtons() {
    const tab = document.getElementById('mapSrvEurope1');
    const local = document.getElementById('mapSrvLocal');
    const custom = document.getElementById('mapSrvCustom');
    const events = document.getElementById('mapSrvEvents');

    tab?.classList.toggle('active', state.serverKey === 'europe1');
    local?.classList.toggle('active', state.serverKey === 'local');
    custom?.classList.toggle('active', state.serverKey === 'custom');
    events?.classList.toggle('active', state.serverKey === 'events');

    // Green = the endpoint answered a 0x17 live-directory query.
    tab?.classList.toggle('online', state.snapshots.europe1.online);
    local?.classList.toggle('online', state.snapshots.local.online);
    custom?.classList.toggle('online', state.snapshots.custom.online);
  }

  function renderSidebarList() {
    const listEl = document.getElementById('mapEntityList');
    const headingEl = document.getElementById('mapListHeading');
    const countEl = document.getElementById('mapListCount');
    const srvCountEl = document.getElementById('mapSrvEurope1Count');
    const srvLocalCountEl = document.getElementById('mapSrvLocalCount');
    const srvCustomCountEl = document.getElementById('mapSrvCustomCount');
    const t = window.t || ((k) => k);

    state.directory = getActiveDirectory();
    syncServerTabButtons();

    if (srvCountEl) {
      srvCountEl.textContent = state.snapshots.europe1.online
        ? String(state.snapshots.europe1.players_online || 0)
        : t('status_offline');
    }
    if (srvLocalCountEl) {
      if (state.snapshots.local.online) {
        const localPort = state.snapshots.local.port || 24699;
        srvLocalCountEl.textContent = `${state.snapshots.local.players_online || 0} · :${localPort}`;
      } else {
        srvLocalCountEl.textContent = t('status_offline');
      }
    }
    if (srvCustomCountEl) {
      if (state.snapshots.custom.online) {
        const cp = state.snapshots.custom.port;
        srvCustomCountEl.textContent = cp
          ? `${state.snapshots.custom.players_online || 0} · :${cp}`
          : String(state.snapshots.custom.players_online || 0);
      } else if (state.customAddress) {
        srvCustomCountEl.textContent = state.customAddress;
      } else {
        srvCustomCountEl.textContent = 'IP:Port';
      }
    }

    // Update world pill
    const clockEl = document.getElementById('mapWorldClock');
    const weatherEl = document.getElementById('mapWorldWeather');
    const limitEl = document.getElementById('mapWorldLimit');
    if (clockEl) clockEl.textContent = formatClock(state.directory.game_time_minutes);
    if (weatherEl) weatherEl.textContent = weatherLabel(state.directory.weather);
    if (limitEl) limitEl.textContent = `${state.directory.speed_limit_kph || 130} km/s`;

    if (!listEl) return;

    const q = state.search.trim().toLowerCase();

    if (state.listTab === 'players') {
      if (headingEl) headingEl.textContent = t('map_players_online');
      const matchedCities = q
        ? assets.cities.filter((c) => String(c.name || '').toLowerCase().includes(q)).slice(0, 18)
        : [];

      // Even if server is offline, allow searching & jumping to real ETS 2 cities!
      if ((state.serverKey === 'events' || !state.directory.online) && matchedCities.length === 0) {
        if (countEl) countEl.textContent = '0';
        listEl.innerHTML = `<div style="padding:18px 8px; font-size:12.5px; color:var(--text-muted); text-align:center;">${t('map_server_offline')}</div>`;
        return;
      }

      const players = getActivePlayers().filter((p) => !q || String(p.name || '').toLowerCase().includes(q));
      if (countEl) countEl.textContent = String(players.length);

      let html = '';
      if (matchedCities.length > 0) {
        html += matchedCities.map((c) => `
          <div class="map-row-item" onclick="window.LiveMap.focusPoint(${c.x}, ${c.z}, 5.2)">
            <div class="map-row-icon" style="color:#94A3B8; background:rgba(148,163,184,0.12);">
              <svg width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M21 10c0 7-9 13-9 13s-9-6-9-13a9 9 0 0 1 18 0z"/><circle cx="12" cy="10" r="3"/></svg>
            </div>
            <div class="map-row-meta">
              <div class="map-row-name">${escapeHtmlSafe(c.name)}</div>
              <div class="map-row-sub">${t('map_layer_cities')}</div>
            </div>
          </div>
        `).join('');
      }

      if (players.length === 0 && matchedCities.length === 0) {
        listEl.innerHTML = `<div style="padding:20px 8px; font-size:12.5px; color:var(--text-muted); text-align:center;">${t('map_empty_players')}</div>`;
        return;
      }

      html += players.map((pl) => {
        const deg = Math.round(((Number(pl.yaw) || 0) * 180) / Math.PI);
        const selClass = (state.selectedType === 'player' && state.selectedId === pl.id) ? ' selected' : '';
        return `
          <div class="map-row-item${selClass}" onclick="window.LiveMap.focusPlayer(${Number(pl.id)})">
            <div class="map-row-icon">
              <svg width="14" height="14" viewBox="0 0 24 24" fill="currentColor" style="transform:rotate(${deg}deg);"><polygon points="12 2 19 21 12 17 5 21 12 2"/></svg>
            </div>
            <div class="map-row-meta">
              <div class="map-row-name">${escapeHtmlSafe(pl.name || ('Driver #' + pl.id))}</div>
              <div class="map-row-sub">
                <span>${Math.round(Number(pl.speed) || 0)} km/s</span>
                ${pl.ncz ? `<span class="ncz-pill">${t('map_ncz_short')}</span>` : ''}
              </div>
            </div>
          </div>
        `;
      }).join('');
      listEl.innerHTML = html;
    } else {
      if (headingEl) headingEl.textContent = t('map_events_active');
      if (state.serverKey === 'events' || !state.directory.online) {
        if (countEl) countEl.textContent = '0';
        listEl.innerHTML = `<div style="padding:18px 8px; font-size:12.5px; color:var(--text-muted); text-align:center;">${t('map_server_offline')}</div>`;
        return;
      }
      const events = getActiveEvents().filter((ev) => !q || eventKindLabel(ev.kind).toLowerCase().includes(q));
      if (countEl) countEl.textContent = String(events.length);

      if (events.length === 0) {
        listEl.innerHTML = `<div style="padding:20px 8px; font-size:12.5px; color:var(--text-muted); text-align:center;">${t('map_empty_events')}</div>`;
        return;
      }

      listEl.innerHTML = events.map((ev) => {
        const col = eventKindColor(ev.kind);
        const selClass = (state.selectedType === 'event' && state.selectedId === ev.id) ? ' selected' : '';
        return `
          <div class="map-row-item${selClass}" onclick="window.LiveMap.focusEvent(${Number(ev.id)})">
            <div class="map-row-icon" style="color:${col}; background:rgba(239,68,68,0.12);">
              <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2"><path d="M10.29 3.86 1.82 18a2 2 0 0 0 1.71 3h16.94a2 2 0 0 0 1.71-3L13.71 3.86a2 2 0 0 0-3.42 0z"/><line x1="12" y1="9" x2="12" y2="13"/><line x1="12" y1="17" x2="12.01" y2="17"/></svg>
            </div>
            <div class="map-row-meta">
              <div class="map-row-name">${escapeHtmlSafe(eventKindLabel(ev.kind))}</div>
              <div class="map-row-sub">TTL ${formatTtl(ev.ttl)}</div>
            </div>
          </div>
        `;
      }).join('');
    }
  }

  function escapeHtmlSafe(str) {
    return String(str ?? '')
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;');
  }

  function hitTest(mx, my, width, height) {
    if (state.layers.players) {
      const players = getActivePlayers();
      for (let i = 0; i < players.length; i++) {
        const pl = players[i];
        const p = worldToScreen(pl.x, pl.z, width, height);
        const dx = mx - p.x;
        const dy = my - p.y;
        if (dx * dx + dy * dy <= 169) {
          return { type: 'player', item: pl, sx: p.x, sy: p.y };
        }
      }
    }
    if (state.layers.events) {
      const events = getActiveEvents();
      for (let i = 0; i < events.length; i++) {
        const ev = events[i];
        const p = worldToScreen(ev.x, ev.z, width, height);
        const dx = mx - p.x;
        const dy = my - p.y;
        if (dx * dx + dy * dy <= 169) {
          return { type: 'event', item: ev, sx: p.x, sy: p.y };
        }
      }
    }
    return null;
  }

  function updateTooltip(hit, mx, my) {
    const tip = document.getElementById('mapTooltip');
    if (!tip) return;
    if (!hit) {
      tip.style.display = 'none';
      return;
    }
    const t = window.t || ((k) => k);
    if (hit.type === 'player') {
      const pl = hit.item;
      tip.innerHTML = `
        <div style="font-weight:700; margin-bottom:2px;">${escapeHtmlSafe(pl.name || ('Driver #' + pl.id))}</div>
        <div style="color:var(--text-secondary);">${Math.round(Number(pl.speed) || 0)} km/s${pl.ncz ? ' · <span style="color:#10B981;">' + t('map_ncz_short') + '</span>' : ''}</div>
      `;
    } else {
      const ev = hit.item;
      tip.innerHTML = `
        <div style="font-weight:700; color:${eventKindColor(ev.kind)}; margin-bottom:2px;">${escapeHtmlSafe(eventKindLabel(ev.kind))}</div>
        <div style="color:var(--text-secondary);">TTL: ${formatTtl(ev.ttl)}</div>
      `;
    }
    tip.style.left = `${Math.min(mx + 14, (state.canvas?.clientWidth || 600) - 210)}px`;
    tip.style.top = `${Math.max(my - 12, 12)}px`;
    tip.style.display = 'block';
  }

  function zoomAtScreenPoint(mx, my, width, height, factor) {
    const before = screenToWorld(mx, my, width, height);
    state.zoom = Math.max(MIN_ZOOM, Math.min(MAX_ZOOM, state.zoom * factor));
    const after = screenToWorld(mx, my, width, height);
    state.camX += before.x - after.x;
    state.camZ += before.z - after.z;
    clampCamera();
    drawMap();
  }

  function bindEvents() {
    const canvas = state.canvas;
    if (!canvas || canvas._bound) return;
    canvas._bound = true;

    canvas.addEventListener('mousedown', (e) => {
      if (e.button !== 0) return;
      state.dragging = true;
      state.dragStartX = e.clientX;
      state.dragStartY = e.clientY;
      state.camStartX = state.camX;
      state.camStartZ = state.camZ;
      canvas.style.cursor = 'grabbing';
    });

    window.addEventListener('mousemove', (e) => {
      if (!state.active || state.suspended) return;
      const rect = canvas.getBoundingClientRect();
      const mx = e.clientX - rect.left;
      const my = e.clientY - rect.top;

      if (state.dragging) {
        const s = getViewScale(rect.width, rect.height);
        state.camX = state.camStartX - (e.clientX - state.dragStartX) / s;
        state.camZ = state.camStartZ - (e.clientY - state.dragStartY) / s;
        clampCamera();
        drawMap();
        return;
      }

      if (mx >= 0 && my >= 0 && mx <= rect.width && my <= rect.height) {
        const hit = hitTest(mx, my, rect.width, rect.height);
        updateTooltip(hit, mx, my);
      } else {
        updateTooltip(null, 0, 0);
      }
    });

    window.addEventListener('mouseup', () => {
      if (state.dragging) {
        state.dragging = false;
        if (state.canvas) state.canvas.style.cursor = 'grab';
      }
    });

    canvas.addEventListener('click', (e) => {
      if (Math.abs(e.clientX - state.dragStartX) > 5 || Math.abs(e.clientY - state.dragStartY) > 5) return;
      const rect = canvas.getBoundingClientRect();
      const hit = hitTest(e.clientX - rect.left, e.clientY - rect.top, rect.width, rect.height);
      if (hit) {
        state.selectedType = hit.type;
        state.selectedId = hit.item.id;
        renderSidebarList();
        drawMap();
      }
    });

    canvas.addEventListener('dblclick', (e) => {
      if (!state.active || state.suspended) return;
      e.preventDefault();
      const rect = canvas.getBoundingClientRect();
      zoomAtScreenPoint(e.clientX - rect.left, e.clientY - rect.top, rect.width, rect.height, 1.9);
    });

    canvas.addEventListener('wheel', (e) => {
      if (!state.active || state.suspended) return;
      e.preventDefault();
      const rect = canvas.getBoundingClientRect();
      const factor = e.deltaY < 0 ? 1.2 : 0.83;
      zoomAtScreenPoint(e.clientX - rect.left, e.clientY - rect.top, rect.width, rect.height, factor);
    }, { passive: false });

    const searchInput = document.getElementById('mapSearchInput');
    if (searchInput) {
      searchInput.addEventListener('input', (e) => {
        state.search = e.target.value || '';
        renderSidebarList();
      });
    }

    const customInput = document.getElementById('mapCustomHostInput');
    if (customInput) {
      if (state.customAddress && !customInput.value) {
        customInput.value = state.customAddress;
      }
      customInput.addEventListener('keydown', (e) => {
        if (e.key === 'Enter') {
          e.preventDefault();
          window.LiveMap?.connectCustomServer();
        }
      });
    }

    window.addEventListener('resize', () => {
      if (state.active && !state.suspended) drawMap();
    });
  }

  function init() {
    state.canvas = document.getElementById('liveMapCanvas');
    if (state.canvas) {
      state.ctx = state.canvas.getContext('2d');
      state.canvas.style.cursor = 'grab';
      bindEvents();
    }
    loadMapAssetsOnce();
  }

  function applyUpdateData(payload) {
    if (!payload) return;
    if (payload.servers && typeof payload.servers === 'object') {
      if (payload.servers.europe1) {
        state.snapshots.europe1 = normalizeSnapshot(payload.servers.europe1);
      }
      if (payload.servers.local) {
        state.snapshots.local = normalizeSnapshot(payload.servers.local);
      }
      if (payload.servers.custom) {
        state.snapshots.custom = normalizeSnapshot(payload.servers.custom);
      }
    } else {
      const snap = normalizeSnapshot(payload);
      const h = String(payload.host || '').toLowerCase();
      const p = Number(payload.port) || 24699;
      if (isLoopbackHost(h) && isLocalProbePort(p)) {
        state.snapshots.local = snap;
      } else if (!h || (h === 'olivia.hidencloud.com' && p === 24699)) {
        state.snapshots.europe1 = snap;
      } else {
        state.snapshots.custom = snap;
      }
    }

    // Auto-select Local Server (24699 or 7777) when Europe 1 is offline and Local is online
    if (
      !state.userPickedServer &&
      state.serverKey === 'europe1' &&
      !state.snapshots.europe1.online &&
      state.snapshots.local.online
    ) {
      state.serverKey = 'local';
    }

    state.directory = getActiveDirectory();
    if (state.active && !state.suspended) {
      renderSidebarList();
      drawMap();
    }
  }

  window.LiveMap = {
    init,
    parseHostPort,
    worldToImagePixel,
    getMeta() {
      return {
        bounds: assets.bounds,
        citiesCount: assets.cities.length,
        countriesCount: assets.countries.length,
        nczCount: assets.ncz.length,
        imageLoaded: assets.imgLoaded,
        metaLoaded: assets.metaLoaded
      };
    },
    setActive(isActive) {
      state.active = Boolean(isActive);
      if (state.active) {
        loadMapAssetsOnce();
        if (!state.suspended) {
          renderSidebarList();
          drawMap();
          // Auto-scan both local server ports so the live one turns selectable/green.
          scanLocalServers().catch(() => {});
        }
      }
    },
    onTabVisible() {
      this.setActive(true);
    },
    setSuspended(isSuspended) {
      state.suspended = Boolean(isSuspended);
      if (!state.suspended && state.active) {
        drawMap();
      }
    },
    updateData: applyUpdateData,
    updateDirectory: applyUpdateData,
    selectServer(key) {
      state.userPickedServer = true;
      state.serverKey = key;
      state.selectedId = null;
      state.selectedType = null;
      syncServerTabButtons();

      if (!state.suspended && window.api?.getLiveDirectory) {
        if (key === 'local') {
          // Probe BOTH local ports (24699 + 7777) — the one that answers 0x17 wins.
          scanLocalServers().then(() => {
            const snap = state.snapshots.local;
            if (snap.online) window.LiveMap.updateData(snap);
          }).catch(() => {});
        } else if (key === 'europe1') {
          window.api.getLiveDirectory('olivia.hidencloud.com', 24699).then((res) => {
            if (res) window.LiveMap.updateData(res);
          }).catch(() => {});
        } else if (key === 'custom') {
          const inp = document.getElementById('mapCustomHostInput');
          const parsed = parseHostPort(inp?.value || state.customAddress, 24699);
          if (parsed) {
            window.api.getLiveDirectory(parsed.host, parsed.port, { isCustom: true }).then((res) => {
              if (res) window.LiveMap.updateData(res);
            }).catch(() => {});
          } else if (inp) {
            inp.focus();
          }
        }
      }

      renderSidebarList();
      drawMap();
    },
    async connectCustomServer(rawAddr) {
      const inp = document.getElementById('mapCustomHostInput');
      const candidate = rawAddr !== undefined ? rawAddr : (inp ? inp.value : state.customAddress);
      const parsed = parseHostPort(candidate, 24699);
      if (!parsed) {
        if (window.showToast) {
          window.showToast('Lütfen geçerli bir IP:Port adresi girin (örn: 127.0.0.1:24699).', 'error');
        }
        return false;
      }

      const formatted = `${parsed.host}:${parsed.port}`;
      state.customAddress = formatted;
      localStorage.setItem('trmp_map_custom_addr', formatted);
      if (inp) inp.value = formatted;

      state.userPickedServer = true;
      if (isLoopbackHost(parsed.host) && isLocalProbePort(parsed.port)) {
        state.serverKey = 'local';
      } else if (parsed.host.toLowerCase() === 'olivia.hidencloud.com' && parsed.port === 24699) {
        state.serverKey = 'europe1';
      } else {
        state.serverKey = 'custom';
      }
      syncServerTabButtons();

      if (window.api?.getLiveDirectory) {
        try {
          // Immediate 0x17 live-directory pull from the typed endpoint.
          const res = await window.api.getLiveDirectory(parsed.host, parsed.port, { isCustom: true });
          if (res) {
            window.LiveMap.updateData(res);
            const online = Boolean(res.online || (res.data && res.data.players_online !== undefined));
            if (window.showToast) {
              window.showToast(
                online
                  ? `${formatted} bağlantısı kuruldu.`
                  : `${formatted} yanıt vermiyor (çevrimdışı).`,
                online ? 'success' : 'error'
              );
            }
          } else if (window.showToast) {
            window.showToast(`${formatted} yanıt vermiyor (çevrimdışı).`, 'error');
          }
        } catch (_) {
          if (window.showToast) {
            window.showToast(`${formatted} bağlantısı kurulamadı.`, 'error');
          }
        }
      }
      renderSidebarList();
      drawMap();
      return true;
    },
    setListTab(tab) {
      state.listTab = tab;
      document.getElementById('mapSubTabPlayers')?.classList.toggle('active', tab === 'players');
      document.getElementById('mapSubTabEvents')?.classList.toggle('active', tab === 'events');
      renderSidebarList();
    },
    focusPlayer(id) {
      const pl = getActivePlayers().find((p) => Number(p.id) === Number(id));
      if (!pl) return;
      state.selectedType = 'player';
      state.selectedId = pl.id;
      state.camX = Number(pl.x) || 0;
      state.camZ = Number(pl.z) || 0;
      state.zoom = Math.max(state.zoom, 6.0);
      clampCamera();
      renderSidebarList();
      drawMap();
    },
    focusEvent(id) {
      const ev = getActiveEvents().find((e) => Number(e.id) === Number(id));
      if (!ev) return;
      state.selectedType = 'event';
      state.selectedId = ev.id;
      state.camX = Number(ev.x) || 0;
      state.camZ = Number(ev.z) || 0;
      state.zoom = Math.max(state.zoom, 5.0);
      clampCamera();
      renderSidebarList();
      drawMap();
    },
    focusPoint(wx, wz, zoomLevel) {
      state.camX = Number(wx) || 0;
      state.camZ = Number(wz) || 0;
      state.zoom = Math.max(MIN_ZOOM, Math.min(MAX_ZOOM, zoomLevel || 5.2));
      clampCamera();
      drawMap();
    },
    zoomBy(factor) {
      state.zoom = Math.max(MIN_ZOOM, Math.min(MAX_ZOOM, state.zoom * factor));
      drawMap();
    },
    resetView() {
      state.camX = DEFAULT_CAM_X;
      state.camZ = DEFAULT_CAM_Z;
      state.zoom = DEFAULT_ZOOM;
      state.selectedId = null;
      state.selectedType = null;
      renderSidebarList();
      drawMap();
    },
    toggleLayersMenu() {
      document.getElementById('mapLayersPopover')?.classList.toggle('open');
    },
    setLayer(name, enabled) {
      state.layers[name] = Boolean(enabled);
      drawMap();
    },
    toggleSidebar() {
      const sb = document.getElementById('mapSidebar');
      const txt = document.getElementById('btnToggleMapListText');
      if (!sb) return;
      const collapsed = sb.classList.toggle('collapsed');
      const t = window.t || ((k) => k);
      if (txt) txt.textContent = collapsed ? t('map_show_list') : t('map_hide_list');
      drawMap();
    },
    refreshLabels() {
      renderSidebarList();
      drawMap();
    }
  };

  document.addEventListener('DOMContentLoaded', init);
})();
