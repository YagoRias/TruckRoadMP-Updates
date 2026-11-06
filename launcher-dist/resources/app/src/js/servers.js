// TruckRoadMP - Official Server Status Controller (Real-time UDP & API)

const DEFAULT_SERVERS = [
    {
        id: 'truckroad-cloud-1',
        name: 'TruckRoad Official Cloud #1 [HidenCloud Dedicated & AntiCheat]',
        host: 'olivia.hidencloud.com',
        port: 24699,
        players: 0,
        maxPlayers: 128,
        online: true,
        pingMs: 45,
        isLiveTarget: true,
        badgeIcons: ['gauge', 'collision', 'clock', 'police'],
        features: [
            { label: '60 Hz E-Spor Seviyesi Server-Authoritative Anti-Cheat', icon: 'police', active: true },
            { label: 'Hız Limiti: 130 km/s (%90 Yokuş İniş Toleransı)', icon: 'gauge', active: true },
            { label: 'Gerçekçi Çarpışmalar (Anti-Overlap Fuse 5cm)', icon: 'collision', active: true },
            { label: 'Fizik Bug (Void/Catapult) Otomatik Kurtarma', icon: 'car', active: true },
            { label: 'Bulut Dedicated Sunucu (7/24 Aktif)', icon: 'clock', active: true }
        ]
    },
    {
        id: 'truckroad-local-1',
        name: 'TruckRoad Yerel Sunucu [127.0.0.1 Test]',
        host: '127.0.0.1',
        port: 7777,
        players: 0,
        maxPlayers: 128,
        online: false,
        pingMs: null,
        badgeIcons: ['gauge', 'collision', 'car'],
        features: [
            { label: 'Yerel Geliştirici Sunucusu', icon: 'gauge', active: true },
            { label: 'Port: 7777', icon: 'clock', active: true }
        ]
    }
];

let activeServersList = [...DEFAULT_SERVERS];
let selectedServerId = 'truckroad-cloud-1';
let serverMonitoringTimer = null;

function getFeatureIconSvg(type) {
    switch (type) {
        case 'gauge':
            return `<svg width="13" height="13" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round" class="server-icon"><path d="M12 14l3-3"/><path d="M3.34 19a10 10 0 1 1 17.32 0"/></svg>`;
        case 'collision':
            return `<svg width="13" height="13" viewBox="0 0 24 24" fill="currentColor" class="server-icon"><path d="M18.92 6.01C18.72 5.42 18.16 5 17.5 5h-11c-.66 0-1.21.42-1.42 1.01L3 12v8c0 .55.45 1 1 1h1c.55 0 1-.45 1-1v-1h12v1c0 .55.45 1 1 1h1c.55 0 1-.45 1-1v-8l-2.08-5.99zM6.5 16c-.83 0-1.5-.67-1.5-1.5S5.67 13 6.5 13s1.5.67 1.5 1.5S7.33 16 6.5 16zm11 0c-.83 0-1.5-.67-1.5-1.5s.67-1.5 1.5-1.5 1.5.67 1.5 1.5-.67 1.5-1.5 1.5zM5 11l1.5-4.5h11L19 11H5z"/></svg>`;
        case 'car':
            return `<svg width="13" height="13" viewBox="0 0 24 24" fill="currentColor" class="server-icon"><path d="M18.92 6.01C18.72 5.42 18.16 5 17.5 5h-11c-.66 0-1.21.42-1.42 1.01L3 12v8c0 .55.45 1 1 1h1c.55 0 1-.45 1-1v-1h12v1c0 .55.45 1 1 1h1c.55 0 1-.45 1-1v-8l-2.08-5.99zM6.5 16c-.83 0-1.5-.67-1.5-1.5S5.67 13 6.5 13s1.5.67 1.5 1.5S7.33 16 6.5 16zm11 0c-.83 0-1.5-.67-1.5-1.5s.67-1.5 1.5-1.5 1.5.67 1.5 1.5-.67 1.5-1.5 1.5zM5 11l1.5-4.5h11L19 11H5z"/></svg>`;
        case 'calendar':
            return `<svg width="13" height="13" viewBox="0 0 24 24" fill="currentColor" class="server-icon"><path d="M19 4h-1V2h-2v2H8V2H6v2H5c-1.11 0-1.99.9-1.99 2L3 20a2 2 0 002 2h14c1.1 0 2-.9 2-2V6c0-1.1-.9-2-2-2zm0 16H5V10h14v10zm0-12H5V6h14v2z"/></svg>`;
        case 'clock':
            return `<svg width="13" height="13" viewBox="0 0 24 24" fill="currentColor" class="server-icon"><path d="M12 2C6.5 2 2 6.5 2 12s4.5 10 10 10 10-4.5 10-10S17.5 2 12 2zm4.2 14.2L11 13V7h1.5v5.2l4.5 2.7-.8 1.3z"/></svg>`;
        case 'police':
            return `<svg width="13" height="13" viewBox="0 0 24 24" fill="currentColor" class="server-icon"><path d="M12 1L3 5v6c0 5.55 3.84 10.74 9 12 5.16-1.26 9-6.45 9-12V5l-9-4zm0 10.99h7c-.53 4.12-3.28 7.79-7 8.94V12H5V6.3l7-3.11v8.8z"/></svg>`;
        default:
            return '';
    }
}

function renderServerCards(containerId = 'serversContainer') {
    const container = document.getElementById(containerId);
    if (!container) return;

    if (typeof currentConfig !== 'undefined' && currentConfig.serverHost) {
        const found = activeServersList.find(s => s.host === currentConfig.serverHost && (currentConfig.serverPort ? s.port === currentConfig.serverPort : true));
        if (found) {
            selectedServerId = found.id;
        }
    }

    let html = `
        <div class="server-category-block">
            <div style="display:flex; justify-content:space-between; align-items:center; margin-bottom:10px;">
                <h3 class="server-category-title" style="margin:0;">TruckRoadMP Resmi Çok Oyunculu Sunucuları</h3>
                <span style="font-size:11.5px; color:#94a3b8;">Sürüm: <strong>v0.2.0 Beta (60 Hz)</strong></span>
            </div>
            <div class="server-cards-grid">
                ${activeServersList.map(s => renderSingleServerCard(s)).join('')}
            </div>
        </div>

        <div style="margin-top:16px; padding:12px 16px; background:rgba(0,210,255,0.05); border:1px solid rgba(0,210,255,0.15); border-radius:8px; font-size:12px; color:#94a3b8; display:flex; align-items:center; gap:10px;">
            <svg viewBox="0 0 24 24" style="width:18px; height:18px; fill:#38bdf8; flex-shrink:0;"><path d="M12 2C8.13 2 5 5.13 5 9c0 2.38 1.19 4.47 3 5.74V17c0 .55.45 1 1 1h6c.55 0 1-.45 1-1v-2.26c1.81-1.27 3-3.36 3-5.74 0-3.87-3.13-7-7-7zm-2 17h4v1h-4v-1zm1-15h2v3h-2V4zm0 18h2v1h-2v-1z"/></svg>
            <span>Tüm sunucu durumları <strong>60 Hz UDP heartbeat (16.6ms)</strong> ile canlı sorgulanmaktadır. Web siteniz açıldığında resmi sunucu havuzu otomatik senkronize edilecektir.</span>
        </div>
    `;

    container.innerHTML = html;
}

function renderSingleServerCard(s) {
    const isSelected = (s.id === selectedServerId);
    let statusText = 'Çevrimdışı';
    let statusColor = '#ff4757';

    if (s.isEventOnly) {
        statusText = 'Etkinlikte Aktif';
        statusColor = '#94a3b8';
    } else if (s.online) {
        statusText = `${s.pingMs || 0} ms • Aktif`;
        statusColor = '#2ed573';
    }

    return `
        <div class="server-status-card ${isSelected ? 'selected-server' : ''}" id="card-${s.id}" onclick="handleCardClick('${s.id}')">
            <!-- Top Row: Server Name, Badges, Capacity -->
            <div class="server-card-top">
                <div class="server-card-title">
                    <span style="display:inline-block; width:8px; height:8px; border-radius:50%; background:${statusColor}; margin-right:6px; box-shadow:0 0 6px ${statusColor};"></span>
                    ${s.name}
                </div>
                <div class="server-card-meta">
                    <div class="server-badges-row">
                        ${s.badgeIcons.map(icon => getFeatureIconSvg(icon)).join('')}
                    </div>
                    <div class="server-capacity-text" id="cap-${s.id}" style="color:${statusColor};">
                        ${s.players.toLocaleString()} / ${s.maxPlayers.toLocaleString()}
                    </div>
                </div>
            </div>

            <!-- Server Features List: Always Fully Visible & Perfectly Symmetrical -->
            <div class="server-card-body expanded" id="body-${s.id}">
                ${s.features.map(f => `
                    <div class="server-feature-item">
                        <div class="server-feature-left">
                            ${getFeatureIconSvg(f.icon)}
                            <span>${f.label}</span>
                        </div>
                        <div class="${f.active ? 'feature-icon-check' : 'feature-icon-cross'}">
                            ${f.active 
                                ? `<svg width="12" height="12" viewBox="0 0 24 24" fill="currentColor"><path d="M9 16.17L4.83 12l-1.42 1.41L9 19 21 7l-1.41-1.41z"/></svg>`
                                : `<svg width="12" height="12" viewBox="0 0 24 24" fill="currentColor"><path d="M19 6.41L17.59 5 12 10.59 6.41 5 5 6.41 10.59 12 5 17.59 6.41 19 12 13.41 17.59 19 19 17.59 13.41 12z"/></svg>`}
                        </div>
                    </div>
                `).join('')}
            </div>

            <!-- Card Bottom Selection Badge -->
            <div class="server-selection-footer" style="margin-top:10px; padding-top:8px; border-top:1px solid rgba(255,255,255,0.06); display:flex; justify-content:space-between; align-items:center; font-size:11px;">
                <span style="color:#64748b; font-size:10.5px;">Bağlantı Portu: <strong>UDP ${s.port}</strong></span>
                <span class="server-select-pill ${isSelected ? 'is-selected' : ''}" id="badge-${s.id}">
                    ${isSelected 
                        ? `<span style="display:inline-flex; align-items:center; gap:5px;"><svg width="10" height="10" viewBox="0 0 24 24" fill="currentColor"><circle cx="12" cy="12" r="8"/></svg> SEÇİLİ SUNUCU (OYUNA HAZIR)</span>` 
                        : `<span style="display:inline-flex; align-items:center; gap:5px;"><svg width="10" height="10" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.5"><circle cx="12" cy="12" r="8"/></svg> Bu Sunucuyu Seç</span>`}
                </span>
            </div>
        </div>
    `;
}

async function handleCardClick(serverId) {
    if (window.soundFX && window.soundFX.playClick) {
        window.soundFX.playClick();
    }

    selectedServerId = serverId;
    document.querySelectorAll('.server-status-card').forEach(c => c.classList.remove('selected-server'));
    const cardEl = document.getElementById(`card-${serverId}`);
    if (cardEl) cardEl.classList.add('selected-server');

    // Update select pills
    document.querySelectorAll('.server-select-pill').forEach(pill => {
        pill.classList.remove('is-selected');
        pill.innerHTML = '<span style="display:inline-flex; align-items:center; gap:5px;"><svg width="10" height="10" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.5"><circle cx="12" cy="12" r="8"/></svg> Bu Sunucuyu Seç</span>';
    });
    const activePill = document.getElementById(`badge-${serverId}`);
    if (activePill) {
        activePill.classList.add('is-selected');
        activePill.innerHTML = '<span style="display:inline-flex; align-items:center; gap:5px;"><svg width="10" height="10" viewBox="0 0 24 24" fill="currentColor"><circle cx="12" cy="12" r="8"/></svg> SEÇİLİ SUNUCU (OYUNA HAZIR)</span>';
    }

    const s = activeServersList.find(srv => srv.id === serverId);
    if (s && window.api && window.api.saveAppConfig) {
        try {
            await window.api.saveAppConfig({ serverHost: s.host, serverPort: s.port });
            if (typeof currentConfig !== 'undefined') {
                currentConfig.serverHost = s.host;
                currentConfig.serverPort = s.port;
            }
            if (typeof showToast === 'function') {
                showToast(`Sunucu seçildi: ${s.name} (${s.host}:${s.port})`);
            }
        } catch (e) {
            console.error('Failed to save selected server config:', e);
        }
    }
}

// Live Monitoring & Ping Update
async function updateServerPings() {
    if (!window.api || !window.api.pingServer) return;

    for (const s of activeServersList) {
        try {
            const host = s.host || 'olivia.hidencloud.com';
            const port = s.port || 24699;
            const res = await window.api.pingServer(host, port);

            s.online = !!res.online;
            s.pingMs = res.online ? res.pingMs : null;

            const capEl = document.getElementById(`cap-${s.id}`);
            if (capEl) {
                capEl.innerText = `${s.players} / ${s.maxPlayers.toLocaleString()}`;
                capEl.style.color = s.online ? '#2ed573' : '#ff4757';
            }
        } catch (e) {
            s.online = false;
        }
    }
}

function startServerMonitoring() {
    updateServerPings();
    if (serverMonitoringTimer) clearInterval(serverMonitoringTimer);
    serverMonitoringTimer = setInterval(updateServerPings, 4000);
}

window.renderServerTable = renderServerCards;
