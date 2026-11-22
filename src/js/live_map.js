// TruckRoadMP Live Map — Strict Dirty-Flag Canvas 2D Engine
// ZERO continuous requestAnimationFrame loop! Draws ONLY on data update, user input, resize, or tab activation.
(function () {
  // ETS2 approximate world coordinate bounds (X = West->East, Z = North->South)
  const WORLD_MIN_X = -68000;
  const WORLD_MAX_X = 62000;
  const WORLD_MIN_Z = -74000;
  const WORLD_MAX_Z = 56000;

  // Simplified dark European landmass polygons in ETS2 world coords [x, z]
  const LANDMASS_POLYGONS = [
    // Mainland Europe (Iberia -> France -> Benelux -> Germany -> Poland -> Balkans -> Turkey -> Italy -> Alps)
    [
      [-58000, 42000], [-60000, 26000], [-48000, 18000], [-42000, 14000], [-38000, 2000],
      [-32000, -4000], [-22000, -10000], [-14000, -15000], [-6000, -21000], [2000, -24000],
      [14000, -24000], [26000, -28000], [36000, -34000], [45000, -36000], [54000, -22000],
      [56000, 4000], [52000, 24000], [47000, 32000], [36000, 34000], [28000, 28000],
      [22000, 36000], [16000, 22000], [10000, 14000], [14000, 26000], [18000, 38000],
      [11000, 44000], [4000, 32000], [-2000, 20000], [-10000, 20000], [-22000, 26000],
      [-34000, 32000], [-42000, 44000], [-52000, 46000]
    ],
    // Great Britain
    [
      [-40000, -10000], [-36000, -20000], [-32000, -34000], [-25000, -36000],
      [-22000, -24000], [-21000, -13000], [-26000, -9000], [-34000, -8000]
    ],
    // Scandinavia (Norway / Sweden / Finland)
    [
      [-6000, -34000], [-2000, -48000], [8000, -64000], [22000, -69000],
      [34000, -64000], [38000, -48000], [30000, -36000], [22000, -38000],
      [17000, -48000], [12000, -36000], [4000, -32000]
    ],
    // Denmark
    [
      [-5000, -24000], [-3000, -32000], [3000, -31000], [2000, -24000]
    ]
  ];

  // Major ETS2 Cities in world coordinates
  const CITIES = [
    { name: 'Calais', x: -24500, z: -7200, major: true },
    { name: 'Duisburg', x: -13600, z: -8400, major: true },
    { name: 'Rotterdam', x: -18800, z: -10200, major: true },
    { name: 'Amsterdam', x: -17500, z: -12400, major: true },
    { name: 'Brussels', x: -19500, z: -6800, major: false },
    { name: 'London', x: -28500, z: -11800, major: true },
    { name: 'Paris', x: -24200, z: 1200, major: true },
    { name: 'Lyon', x: -16500, z: 11200, major: false },
    { name: 'Hamburg', x: -4500, z: -17600, major: true },
    { name: 'Berlin', x: 5200, z: -13500, major: true },
    { name: 'Frankfurt', x: -8200, z: -3200, major: false },
    { name: 'Munich', x: -2100, z: 4200, major: true },
    { name: 'Zurich', x: -9400, z: 7200, major: false },
    { name: 'Milan', x: -6800, z: 15200, major: true },
    { name: 'Rome', x: 3800, z: 27800, major: true },
    { name: 'Prague', x: 7400, z: -3400, major: true },
    { name: 'Vienna', x: 12600, z: 3600, major: true },
    { name: 'Warsaw', x: 24500, z: -13200, major: true },
    { name: 'Gdansk', x: 20500, z: -21400, major: false },
    { name: 'Budapest', x: 19200, z: 6800, major: true },
    { name: 'Belgrade', x: 24800, z: 14800, major: false },
    { name: 'Sofia', x: 32400, z: 20800, major: false },
    { name: 'Istanbul', x: 44600, z: 26800, major: true },
    { name: 'Copenhagen', x: 3400, z: -26800, major: true },
    { name: 'Oslo', x: 400, z: -41200, major: true },
    { name: 'Stockholm', x: 14600, z: -41800, major: true },
    { name: 'Madrid', x: -47500, z: 29500, major: true },
    { name: 'Barcelona', x: -32200, z: 25600, major: false }
  ];

  // Key highway corridors connecting major ETS2 cities
  const CORRIDORS = [
    ['London', 'Calais'], ['Calais', 'Brussels'], ['Brussels', 'Duisburg'],
    ['Calais', 'Duisburg'], ['Rotterdam', 'Duisburg'], ['Amsterdam', 'Rotterdam'],
    ['Duisburg', 'Hamburg'], ['Duisburg', 'Frankfurt'], ['Hamburg', 'Berlin'],
    ['Hamburg', 'Copenhagen'], ['Copenhagen', 'Oslo'], ['Copenhagen', 'Stockholm'],
    ['Oslo', 'Stockholm'], ['Berlin', 'Warsaw'], ['Berlin', 'Prague'],
    ['Warsaw', 'Gdansk'], ['Prague', 'Vienna'], ['Frankfurt', 'Munich'],
    ['Munich', 'Vienna'], ['Munich', 'Milan'], ['Zurich', 'Milan'],
    ['Milan', 'Rome'], ['Calais', 'Paris'], ['Paris', 'Lyon'],
    ['Lyon', 'Milan'], ['Lyon', 'Barcelona'], ['Barcelona', 'Madrid'],
    ['Vienna', 'Budapest'], ['Budapest', 'Belgrade'], ['Belgrade', 'Sofia'],
    ['Sofia', 'Istanbul']
  ];

  const cityByName = {};
  CITIES.forEach((c) => { cityByName[c.name] = c; });

  function makeEmptySnapshot() {
    return {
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
    // Camera in ETS2 world coordinates
    camX: -2000,
    camZ: -4000,
    zoom: 1.0,
    layers: {
      players: true,
      events: true,
      cities: true,
      roads: true,
      ncz: true
    },
    snapshots: {
      europe1: makeEmptySnapshot(),
      local: makeEmptySnapshot(),
      custom: makeEmptySnapshot()
    },
    directory: makeEmptySnapshot()
  };

  function getActiveDirectory() {
    if (state.serverKey === 'local') return state.snapshots.local;
    if (state.serverKey === 'custom') return state.snapshots.custom;
    if (state.serverKey === 'europe1') return state.snapshots.europe1;
    return makeEmptySnapshot();
  }

  function worldToScreen(wx, wz, width, height) {
    const baseScale = Math.min(width / (WORLD_MAX_X - WORLD_MIN_X), height / (WORLD_MAX_Z - WORLD_MIN_Z)) * 1.15;
    const s = baseScale * state.zoom;
    return {
      x: width * 0.5 + (wx - state.camX) * s,
      y: height * 0.5 + (wz - state.camZ) * s,
      scale: s
    };
  }

  function screenToWorld(sx, sy, width, height) {
    const baseScale = Math.min(width / (WORLD_MAX_X - WORLD_MIN_X), height / (WORLD_MAX_Z - WORLD_MIN_Z)) * 1.15;
    const s = baseScale * state.zoom;
    return {
      x: state.camX + (sx - width * 0.5) / s,
      z: state.camZ + (sy - height * 0.5) / s
    };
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

    // 1. Dark Sea Background + Subtle Coordinate Grid
    ctx.fillStyle = '#0D1218';
    ctx.fillRect(0, 0, W, H);

    ctx.strokeStyle = 'rgba(255, 255, 255, 0.03)';
    ctx.lineWidth = 1;
    const gridStep = 10000;
    for (let gx = -60000; gx <= 60000; gx += gridStep) {
      const p = worldToScreen(gx, 0, W, H);
      if (p.x >= 0 && p.x <= W) {
        ctx.beginPath();
        ctx.moveTo(p.x, 0);
        ctx.lineTo(p.x, H);
        ctx.stroke();
      }
    }
    for (let gz = -70000; gz <= 50000; gz += gridStep) {
      const p = worldToScreen(0, gz, W, H);
      if (p.y >= 0 && p.y <= H) {
        ctx.beginPath();
        ctx.moveTo(0, p.y);
        ctx.lineTo(W, p.y);
        ctx.stroke();
      }
    }

    // 2. Dark European Continent Silhouettes
    ctx.fillStyle = '#151B24';
    ctx.strokeStyle = 'rgba(255, 255, 255, 0.09)';
    ctx.lineWidth = 1.25;
    LANDMASS_POLYGONS.forEach((poly) => {
      ctx.beginPath();
      poly.forEach(([wx, wz], idx) => {
        const pt = worldToScreen(wx, wz, W, H);
        if (idx === 0) ctx.moveTo(pt.x, pt.y);
        else ctx.lineTo(pt.x, pt.y);
      });
      ctx.closePath();
      ctx.fill();
      ctx.stroke();
    });

    // 3. Highway Corridors
    if (state.layers.roads) {
      ctx.strokeStyle = 'rgba(245, 158, 11, 0.17)';
      ctx.lineWidth = Math.max(1.2, Math.min(2.6, 1.3 * Math.sqrt(state.zoom)));
      ctx.beginPath();
      CORRIDORS.forEach(([a, b]) => {
        const ca = cityByName[a];
        const cb = cityByName[b];
        if (!ca || !cb) return;
        const pa = worldToScreen(ca.x, ca.z, W, H);
        const pb = worldToScreen(cb.x, cb.z, W, H);
        ctx.moveTo(pa.x, pa.y);
        ctx.lineTo(pb.x, pb.y);
      });
      ctx.stroke();
    }

    // 4. Cities
    if (state.layers.cities) {
      ctx.font = '600 10.5px "Inter", "Segoe UI", sans-serif';
      ctx.textAlign = 'center';
      CITIES.forEach((c) => {
        if (!c.major && state.zoom < 1.35) return;
        const p = worldToScreen(c.x, c.z, W, H);
        if (p.x < -30 || p.x > W + 30 || p.y < -20 || p.y > H + 20) return;

        ctx.fillStyle = c.major ? 'rgba(248, 250, 252, 0.55)' : 'rgba(148, 163, 184, 0.45)';
        ctx.beginPath();
        ctx.arc(p.x, p.y, c.major ? 2.6 : 2.0, 0, Math.PI * 2);
        ctx.fill();

        ctx.fillStyle = c.major ? 'rgba(226, 232, 240, 0.72)' : 'rgba(148, 163, 184, 0.55)';
        ctx.fillText(c.name, p.x, p.y - 6);
      });
    }

    // 5. Road Events (Warning Triangles)
    if (state.layers.events) {
      const events = getActiveEvents();
      events.forEach((ev) => {
        const p = worldToScreen(ev.x, ev.z, W, H);
        if (p.x < -20 || p.x > W + 20 || p.y < -20 || p.y > H + 20) return;

        const isSel = state.selectedType === 'event' && state.selectedId === ev.id;
        const color = eventKindColor(ev.kind);
        const r = isSel ? 9 : 7;

        if (isSel) {
          ctx.strokeStyle = '#F8FAFC';
          ctx.lineWidth = 2;
          ctx.beginPath();
          ctx.arc(p.x, p.y, 14, 0, Math.PI * 2);
          ctx.stroke();
        }

        ctx.fillStyle = color;
        ctx.beginPath();
        ctx.moveTo(p.x, p.y - r);
        ctx.lineTo(p.x + r * 0.9, p.y + r * 0.75);
        ctx.lineTo(p.x - r * 0.9, p.y + r * 0.75);
        ctx.closePath();
        ctx.fill();

        ctx.fillStyle = '#0B0D11';
        ctx.font = '800 9px "Segoe UI", sans-serif';
        ctx.textAlign = 'center';
        ctx.fillText('!', p.x, p.y + 4);
      });
    }

    // 6. Live Players (Directional Heading Arrows + NCZ Halo)
    if (state.layers.players) {
      const players = getActivePlayers();
      players.forEach((pl) => {
        const p = worldToScreen(pl.x, pl.z, W, H);
        if (p.x < -20 || p.x > W + 20 || p.y < -20 || p.y > H + 20) return;

        const isSel = state.selectedType === 'player' && state.selectedId === pl.id;

        if (pl.ncz && state.layers.ncz) {
          ctx.strokeStyle = 'rgba(16, 185, 129, 0.7)';
          ctx.fillStyle = 'rgba(16, 185, 129, 0.16)';
          ctx.lineWidth = 1.4;
          ctx.beginPath();
          ctx.arc(p.x, p.y, isSel ? 13 : 10, 0, Math.PI * 2);
          ctx.fill();
          ctx.stroke();
        }

        if (isSel) {
          ctx.strokeStyle = '#FBBF24';
          ctx.lineWidth = 2;
          ctx.beginPath();
          ctx.arc(p.x, p.y, 15, 0, Math.PI * 2);
          ctx.stroke();
        }

        ctx.save();
        ctx.translate(p.x, p.y);
        ctx.rotate(Number(pl.yaw) || 0);

        const sz = isSel ? 7.5 : 6.2;
        ctx.fillStyle = isSel ? '#FBBF24' : '#F59E0B';
        ctx.strokeStyle = '#0B0D11';
        ctx.lineWidth = 1.4;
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
          ctx.fillStyle = '#F8FAFC';
          ctx.fillText(pl.name || `#${pl.id}`, p.x, p.y - 14);
        }
      });
    }

    ctx.restore();
  }

  function syncServerTabButtons() {
    document.getElementById('mapSrvEurope1')?.classList.toggle('active', state.serverKey === 'europe1');
    document.getElementById('mapSrvLocal')?.classList.toggle('active', state.serverKey === 'local');
    document.getElementById('mapSrvCustom')?.classList.toggle('active', state.serverKey === 'custom');
    document.getElementById('mapSrvEvents')?.classList.toggle('active', state.serverKey === 'events');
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
      srvLocalCountEl.textContent = state.snapshots.local.online
        ? String(state.snapshots.local.players_online || 0)
        : t('status_offline');
    }
    if (srvCustomCountEl) {
      if (state.snapshots.custom.online) {
        srvCustomCountEl.textContent = String(state.snapshots.custom.players_online || 0);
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

    if (state.serverKey === 'events' || !state.directory.online) {
      if (headingEl) headingEl.textContent = state.listTab === 'players' ? t('map_players_online') : t('map_events_active');
      if (countEl) countEl.textContent = '0';
      listEl.innerHTML = `<div style="padding:18px 8px; font-size:12.5px; color:var(--text-muted); text-align:center;">${t('map_server_offline')}</div>`;
      return;
    }

    if (state.listTab === 'players') {
      if (headingEl) headingEl.textContent = t('map_players_online');
      const players = getActivePlayers().filter((p) => !q || String(p.name || '').toLowerCase().includes(q));
      const matchedCities = q ? CITIES.filter((c) => c.name.toLowerCase().includes(q)) : [];
      if (countEl) countEl.textContent = String(players.length);

      let html = '';
      if (matchedCities.length > 0) {
        html += matchedCities.map((c) => `
          <div class="map-row-item" onclick="window.LiveMap.focusPoint(${c.x}, ${c.z}, 2.4)">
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
        if (dx * dx + dy * dy <= 144) {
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
        if (dx * dx + dy * dy <= 144) {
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
    });

    window.addEventListener('mousemove', (e) => {
      if (!state.active || state.suspended) return;
      const rect = canvas.getBoundingClientRect();
      const mx = e.clientX - rect.left;
      const my = e.clientY - rect.top;

      if (state.dragging) {
        const baseScale = Math.min(rect.width / (WORLD_MAX_X - WORLD_MIN_X), rect.height / (WORLD_MAX_Z - WORLD_MIN_Z)) * 1.15;
        const s = baseScale * state.zoom;
        state.camX = state.camStartX - (e.clientX - state.dragStartX) / s;
        state.camZ = state.camStartZ - (e.clientY - state.dragStartY) / s;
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
      state.dragging = false;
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

    canvas.addEventListener('wheel', (e) => {
      if (!state.active || state.suspended) return;
      e.preventDefault();
      const rect = canvas.getBoundingClientRect();
      const mx = e.clientX - rect.left;
      const my = e.clientY - rect.top;
      const before = screenToWorld(mx, my, rect.width, rect.height);
      const factor = e.deltaY < 0 ? 1.18 : 0.85;
      state.zoom = Math.max(0.55, Math.min(10.0, state.zoom * factor));
      const after = screenToWorld(mx, my, rect.width, rect.height);
      state.camX += before.x - after.x;
      state.camZ += before.z - after.z;
      drawMap();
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
      bindEvents();
    }
  }

  window.LiveMap = {
    init,
    parseHostPort,
    setActive(isActive) {
      state.active = Boolean(isActive);
      if (state.active && !state.suspended) {
        renderSidebarList();
        drawMap();
      }
    },
    setSuspended(isSuspended) {
      state.suspended = Boolean(isSuspended);
      if (!state.suspended && state.active) {
        drawMap();
      }
    },
    updateData(payload) {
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
        if ((h === '127.0.0.1' || h === 'localhost') && p === 24699) {
          state.snapshots.local = snap;
        } else if (!h || (h === 'olivia.hidencloud.com' && p === 24699)) {
          state.snapshots.europe1 = snap;
        } else {
          state.snapshots.custom = snap;
        }
      }

      // Auto-select Local Server (`127.0.0.1:24699`) when Europe 1 is offline and Local is online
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
    },
    selectServer(key) {
      state.userPickedServer = true;
      state.serverKey = key;
      state.selectedId = null;
      state.selectedType = null;
      syncServerTabButtons();

      if (!state.suspended && window.api?.getLiveDirectory) {
        if (key === 'local') {
          window.api.getLiveDirectory('127.0.0.1', 24699).then((res) => {
            if (res) window.LiveMap.updateData(res);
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
      if ((parsed.host === '127.0.0.1' || parsed.host.toLowerCase() === 'localhost') && parsed.port === 24699) {
        state.serverKey = 'local';
      } else if (parsed.host.toLowerCase() === 'olivia.hidencloud.com' && parsed.port === 24699) {
        state.serverKey = 'europe1';
      } else {
        state.serverKey = 'custom';
      }
      syncServerTabButtons();

      if (window.api?.getLiveDirectory) {
        try {
          const res = await window.api.getLiveDirectory(parsed.host, parsed.port, { isCustom: true });
          if (res) window.LiveMap.updateData(res);
        } catch (_) {}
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
      state.zoom = Math.max(state.zoom, 2.8);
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
      state.zoom = Math.max(state.zoom, 2.5);
      renderSidebarList();
      drawMap();
    },
    focusPoint(wx, wz, zoomLevel) {
      state.camX = Number(wx) || 0;
      state.camZ = Number(wz) || 0;
      state.zoom = zoomLevel || 2.4;
      drawMap();
    },
    zoomBy(factor) {
      state.zoom = Math.max(0.55, Math.min(10.0, state.zoom * factor));
      drawMap();
    },
    resetView() {
      state.camX = -2000;
      state.camZ = -4000;
      state.zoom = 1.0;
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
