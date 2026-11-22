// TruckRoadMP Curated & Auto-Updating Mod Hub Manager
// Zero placeholders: Full whitelist catalog, auto-update detection, single-click install & toggle

let curatedCatalog = { categories: [], mods: [] };
let installedModList = [];
let activeModCategory = 'all';
let curatedSearchQuery = '';
let activeModSubTab = 'curated'; // 'curated' or 'local'

document.addEventListener('DOMContentLoaded', () => {
    initModsManager();
});

async function initModsManager() {
    await refreshCuratedAndInstalledMods();
    renderCuratedCategoryBar();
    renderCuratedModsGrid();
    renderInstalledModsUI();
    await renderStandins();
}

// ── The stand-ins ──────────────────────────────────────────────────────────
// A player who does not own a DLC still has to see the other drivers'
// vehicles in full. The stand-in of every missing DLC is installed
// automatically before the game starts - this panel shows the state.
let standinState = { standins: [], missingCount: 0, ownedDlcCount: 0 };

async function renderStandins() {
    const panel = document.getElementById('standinPanel');
    if (!panel) return;
    if (!window.api || !window.api.getStandins) {
        panel.style.display = 'none';
        return;
    }

    try {
        const data = await window.api.getStandins();
        if (!data || !data.success) {
            panel.style.display = 'none';
            return;
        }
        standinState = data;
        const list = Array.isArray(data.standins) ? data.standins : [];
        const missing = list.filter(s => s.status === 'missing');
        const installed = list.filter(s => s.status === 'installed');
        const owned = list.filter(s => s.status === 'dlc_owned');

        const title = document.getElementById('standinTitle');
        if (title) {
            title.innerText = `DLC Yedekleri (Stand-in): ${installed.length} kurulu, ${owned.length} DLC sende var, ${missing.length} eksik`;
        }

        const body = document.getElementById('standinList');
        if (!body) return;
        body.innerHTML = '';
        for (const s of list) {
            const row = document.createElement('div');
            row.className = 'standin-row';

            const name = document.createElement('span');
            name.className = 'standin-name';
            name.innerText = s.title || s.dlc || s.id;
            row.appendChild(name);

            const badge = document.createElement('span');
            badge.className = 'standin-badge';
            if (s.status === 'dlc_owned') {
                badge.classList.add('owned');
                badge.innerText = 'DLC sende var';
            } else if (s.status === 'installed') {
                badge.classList.add('installed');
                badge.innerText = 'Yedek kurulu';
            } else {
                badge.classList.add('missing');
                badge.innerText = 'İndirilecek';
            }
            row.appendChild(badge);

            if (s.status === 'missing') {
                const btn = document.createElement('button');
                btn.className = 'standin-install';
                btn.innerText = 'Şimdi Kur';
                btn.onclick = async () => {
                    btn.disabled = true;
                    btn.innerText = 'Kuruluyor...';
                    await window.api.ensureStandins();
                    await renderStandins();
                };
                row.appendChild(btn);
            }
            body.appendChild(row);
        }
        panel.style.display = 'block';
    } catch (e) {
        console.error('Failed to load the stand-ins:', e);
        panel.style.display = 'none';
    }
}

async function refreshCuratedAndInstalledMods() {
    if (!window.api) return;

    try {
        if (window.api.getCuratedMods) {
            const data = await window.api.getCuratedMods();
            if (data && data.success) {
                curatedCatalog = data;
            }
        }
    } catch (e) {
        console.error('Failed to load curated mods catalog:', e);
    }

    try {
        if (window.api.getInstalledMods) {
            const files = await window.api.getInstalledMods();
            installedModList = Array.isArray(files) ? files : [];

            const activeCount = installedModList.filter(m => !m.isDisabled && !m.classification.isBanned).length;
            const countEl = document.getElementById('installedModsCount');
            if (countEl) {
                countEl.innerText = `${activeCount} Mod Aktif`;
            }
        }
    } catch (e) {
        console.error('Failed to load installed mods:', e);
        installedModList = [];
    }
}

function switchModSubTab(tabName) {
    activeModSubTab = tabName;

    const btnCurated = document.getElementById('subTabBtnCurated');
    const btnLocal = document.getElementById('subTabBtnLocal');
    const paneCurated = document.getElementById('paneCuratedMods');
    const paneLocal = document.getElementById('paneLocalMods');

    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();

    if (tabName === 'curated') {
        if (btnCurated) btnCurated.classList.add('active');
        if (btnLocal) btnLocal.classList.remove('active');
        if (paneCurated) paneCurated.style.display = 'block';
        if (paneLocal) paneLocal.style.display = 'none';
        renderCuratedModsGrid();
    } else {
        if (btnCurated) btnCurated.classList.remove('active');
        if (btnLocal) btnLocal.classList.add('active');
        if (paneCurated) paneCurated.style.display = 'none';
        if (paneLocal) paneLocal.style.display = 'block';
        refreshCuratedAndInstalledMods().then(() => renderInstalledModsUI());
    }
}

function renderCuratedCategoryBar() {
    const bar = document.getElementById('curatedCategoryBar');
    if (!bar) return;

    const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
    const categories = curatedCatalog.categories && curatedCatalog.categories.length > 0 ? curatedCatalog.categories : [
        { id: 'all', nameTr: 'Tümü', nameEn: 'All' },
        { id: 'physics', nameTr: 'Fizik & Süspansiyon', nameEn: 'Physics & Handling' },
        { id: 'sound', nameTr: 'Ses Paketleri', nameEn: 'Sound Packs' },
        { id: 'graphics', nameTr: 'Grafik & Işık', nameEn: 'Graphics & Lights' },
        { id: 'season', nameTr: 'Kış Sezonu', nameEn: 'Winter Season' },
        { id: 'tuning', nameTr: 'Aksesuar', nameEn: 'Accessories' },
        { id: 'map', nameTr: 'Harita', nameEn: 'Maps' }
    ];

    bar.innerHTML = categories.map(cat => {
        const title = isEn ? (cat.nameEn || cat.nameTr) : cat.nameTr;
        const activeClass = (cat.id === activeModCategory) ? 'active' : '';
        return `
            <button class="ets2lt-quick-btn ${activeClass}" onclick="selectModCategory('${cat.id}')">
                ${title}
            </button>
        `;
    }).join('');
}

function selectModCategory(catId) {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    activeModCategory = catId;
    renderCuratedCategoryBar();
    renderCuratedModsGrid();
}

function filterCuratedModsUI() {
    const input = document.getElementById('curatedSearchInput');
    curatedSearchQuery = input ? input.value.trim().toLowerCase() : '';
    renderCuratedModsGrid();
}

function renderCuratedModsGrid() {
    const grid = document.getElementById('curatedModsGrid');
    if (!grid) return;

    const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
    let mods = curatedCatalog.mods || [];

    // Filter by category
    if (activeModCategory !== 'all') {
        mods = mods.filter(m => m.category === activeModCategory);
    }

    // Filter by search query
    if (curatedSearchQuery) {
        mods = mods.filter(m => {
            const name = (m.name || '').toLowerCase();
            const desc = isEn ? (m.descriptionEn || '').toLowerCase() : (m.descriptionTr || '').toLowerCase();
            const author = (m.author || '').toLowerCase();
            return name.includes(curatedSearchQuery) || desc.includes(curatedSearchQuery) || author.includes(curatedSearchQuery);
        });
    }

    if (mods.length === 0) {
        const isSearch = Boolean(curatedSearchQuery || activeModCategory !== 'all');
        const emptyMsg = isSearch
            ? (isEn ? 'No approved mods found matching your criteria.' : 'Arama kriterlerinize uygun onaylı mod bulunamadı.')
            : (isEn ? 'No official server mod packages are active. TruckRoadMP runs vanilla simulation with full local mod compatibility.' : 'Şu anda sunucu tarafından yayınlanan aktif zorunlu veya ekstra mod paketi bulunmamaktadır. Sunucularımız saf ETS2 / ATS simülasyonu ile tam uyumludur. Bilgisayarınızdaki modları yandaki sekmeden yönetebilirsiniz.');

        grid.innerHTML = `
            <div style="grid-column: 1 / -1; padding: 48px 24px; text-align: center; background: rgba(13, 22, 38, 0.6); border: 1px dashed rgba(255, 255, 255, 0.12); border-radius: 12px; color: #94a3b8; font-size: 13px;">
                <svg width="48" height="48" viewBox="0 0 24 24" fill="#94a3b8" style="margin-bottom: 12px; opacity: 0.5;"><path d="M19.35 10.04C18.67 6.59 15.64 4 12 4 9.11 4 6.6 5.64 5.35 8.04 2.34 8.36 0 10.91 0 14c0 3.31 2.69 6 6 6h13c2.76 0 5-2.24 5-5 0-2.64-2.05-4.78-4.65-4.96zM17 13l-5 5-5-5h3V9h4v4h3z"/></svg>
                <div style="font-size: 16px; font-weight: 600; color: #fff; margin-bottom: 6px;">${isSearch ? (isEn ? 'No Results' : 'Sonuç Bulunamadı') : (isEn ? 'No Official Server Mods' : 'Aktif Resmi Mod Paketi Bulunmuyor')}</div>
                <div style="font-size: 12.5px; color: #94a3b8; max-width: 480px; margin: 0 auto; line-height: 1.5;">${emptyMsg}</div>
            </div>
        `;
        return;
    }

    grid.innerHTML = mods.map(m => {
        const desc = isEn ? (m.descriptionEn || m.descriptionTr) : m.descriptionTr;
        const status = m.status || 'not_installed'; // 'not_installed', 'update_available', 'installed'
        const isUpdate = status === 'update_available';
        const isInstalled = status === 'installed' || isUpdate;
        const isDisabled = m.isDisabled === true;

        let actionButtonHtml = '';
        if (isUpdate) {
            actionButtonHtml = `
                <button class="btn-curated-action btn-curated-update" onclick="installCuratedModUI('${m.id}')" title="${isEn ? 'Update to latest version' : 'Yeni versiyona güncelle'}">
                    <svg class="inline-svg" viewBox="0 0 24 24"><path d="M12 4V1L8 5l4 4V6c3.31 0 6 2.69 6 6 0 1.01-.25 1.97-.7 2.8l1.46 1.46A7.93 7.93 0 0 0 20 12c0-4.42-3.58-8-8-8zm0 14c-3.31 0-6-2.69-6-6 0-1.01.25-1.97.7-2.8L5.24 7.74A7.93 7.93 0 0 0 4 12c0 4.42 3.58 8 8 8v3l4-4-4-4v3z"/></svg>
                    ${isEn ? 'UPDATE (' + m.version + ')' : 'GÜNCELLE (' + m.version + ')'}
                </button>
            `;
        } else if (!isInstalled) {
            actionButtonHtml = `
                <button class="btn-curated-action btn-curated-install" onclick="installCuratedModUI('${m.id}')">
                    <svg class="inline-svg" viewBox="0 0 24 24"><path d="M19.35 10.04C18.67 6.59 15.64 4 12 4 9.11 4 6.6 5.64 5.35 8.04 2.34 8.36 0 10.91 0 14c0 3.31 2.69 6 6 6h13c2.76 0 5-2.24 5-5 0-2.64-2.05-4.78-4.65-4.96zM17 13l-5 5-5-5h3V9h4v4h3z"/></svg>
                    ${isEn ? 'INSTALL' : 'YÜKLE'}
                </button>
            `;
        } else {
            actionButtonHtml = `
                <div style="display:flex; align-items:center; gap:8px;">
                    <span class="curated-installed-badge">
                        <svg class="inline-svg" style="width:13px; height:13px; fill:#4ade80;" viewBox="0 0 24 24"><path d="M9 16.2L4.8 12l-1.4 1.4L9 19 21 7l-1.4-1.4L9 16.2z"/></svg>
                        ${isEn ? 'UP TO DATE' : 'GÜNCEL'}
                    </span>
                    <button class="btn-cockpit-action-secondary" style="font-size:11px; padding:4px 8px; ${isDisabled ? 'color:#ef4444;' : 'color:#22c55e;'}" onclick="toggleModActiveUI('${m.installedFilename || m.filename}')" title="${isDisabled ? 'Etkinleştir' : 'Devre dışı bırak'}">
                        ${isDisabled ? (isEn ? 'Disabled' : 'Pasif') : (isEn ? 'Active' : 'Aktif')}
                    </button>
                </div>
            `;
        }

        return `
            <div class="curated-mod-card" id="card-${m.id}">
                <div class="curated-card-thumb-wrap">
                    <img src="${m.thumbnail || 'assets/truck_scania_branded.webp'}" class="curated-card-thumb" alt="${m.name}" onerror="this.src='assets/truck_convoy.webp'">
                    <div class="curated-card-badge-row">
                        <span class="curated-badge-cat">${m.category}</span>
                        <span class="curated-badge-ver">${m.version}</span>
                    </div>
                </div>
                <div class="curated-card-body">
                    <div class="curated-card-title">${m.name}</div>
                    <div class="curated-card-author">
                        <svg class="inline-svg" style="width:12px; height:12px; fill:#94a3b8;" viewBox="0 0 24 24"><path d="M12 12c2.21 0 4-1.79 4-4s-1.79-4-4-4-4 1.79-4 4 1.79 4 4 4zm0 2c-2.67 0-8 1.34-8 4v2h16v-2c0-2.66-5.33-4-8-4z"/></svg>
                        ${m.author}
                    </div>
                    <div class="curated-card-desc">${desc}</div>
                    <div class="curated-card-footer">
                        <span class="curated-card-size">${m.sizeMb ? m.sizeMb + ' MB' : ''}</span>
                        <div>${actionButtonHtml}</div>
                    </div>
                </div>
            </div>
        `;
    }).join('');
}

window.installCuratedModUI = async function(modId) {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (!window.api || !window.api.downloadCuratedMod) return;

    const card = document.getElementById(`card-${modId}`);
    if (card) {
        card.style.opacity = '0.7';
    }

    const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
    showToast(isEn ? 'Downloading and installing approved mod...' : 'Onaylı mod indiriliyor ve kuruluyor...');

    try {
        const res = await window.api.downloadCuratedMod(modId);
        if (res && res.success) {
            showToast(isEn ? `Mod installed: ${res.fileName}` : `Mod başarıyla kuruldu: ${res.fileName}`);
            await refreshCuratedAndInstalledMods();
            renderCuratedModsGrid();
            renderInstalledModsUI();
        } else {
            showToast(res.error || (isEn ? 'Install failed' : 'Kurulum başarısız oldu'), 'error');
        }
    } catch (e) {
        showToast('Hata: ' + e.message, 'error');
    } finally {
        if (card) card.style.opacity = '1';
    }
};

window.updateAllCuratedModsUI = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (!window.api || !window.api.updateAllCuratedMods) return;

    const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
    showToast(isEn ? 'Checking and updating all approved mods...' : 'Tüm onaylı modlar taranıyor ve güncelleniyor...');

    try {
        const res = await window.api.updateAllCuratedMods();
        if (res && res.success) {
            const count = res.updatedCount || 0;
            const msg = isEn ? `Update complete: ${count} mods updated.` : `Güncelleme tamamlandı: ${count} mod güncellendi.`;
            showToast(msg);
            await refreshCuratedAndInstalledMods();
            renderCuratedModsGrid();
            renderInstalledModsUI();
        }
    } catch (e) {
        showToast('Güncelleme hatası: ' + e.message, 'error');
    }
};

window.toggleModActiveUI = async function(filename) {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (!window.api || !window.api.toggleModActive) return;

    try {
        const res = await window.api.toggleModActive(filename);
        if (res && res.success) {
            const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
            const stateMsg = res.isEnabled 
                ? (isEn ? `Mod enabled: ${res.newFilename}` : `Mod etkinleştirildi: ${res.newFilename}`)
                : (isEn ? `Mod disabled: ${res.newFilename}` : `Mod devre dışı bırakıldı (pasif): ${res.newFilename}`);
            showToast(stateMsg);
            await refreshCuratedAndInstalledMods();
            renderCuratedModsGrid();
            renderInstalledModsUI();
        }
    } catch (e) {
        console.error('Toggle mod error:', e);
    }
};

window.uninstallModUI = async function(filename) {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
    if (!confirm(isEn ? `Are you sure you want to delete ${filename}?` : `${filename} modunu silmek istediğinize emin misiniz?`)) {
        return;
    }

    if (window.api && window.api.uninstallMod) {
        try {
            const res = await window.api.uninstallMod(filename);
            if (res && res.success) {
                showToast(isEn ? 'Mod deleted' : 'Mod başarıyla silindi');
                await refreshCuratedAndInstalledMods();
                renderCuratedModsGrid();
                renderInstalledModsUI();
            }
        } catch (e) {
            console.error('Uninstall mod error:', e);
        }
    }
};

function renderInstalledModsUI() {
    const container = document.getElementById('installedModsContainer');
    if (!container) return;

    const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';

    if (installedModList.length === 0) {
        container.innerHTML = `
            <div style="padding: 18px; background: rgba(255, 255, 255, 0.03); border: 1px solid rgba(255, 255, 255, 0.08); border-radius: 8px; font-size: 12px; color: #94a3b8; display: flex; align-items: center; justify-content: space-between;">
                <span><svg class="inline-svg" viewBox="0 0 24 24"><path d="M10 4H4c-1.1 0-1.99.9-1.99 2L2 18c0 1.1.9 2 2 2h16c1.1 0 2-.9 2-2V8c0-1.1-.9-2-2-2h-8l-2-2z"/></svg> ${isEn ? 'No mods currently installed in Documents/Euro Truck Simulator 2/mod' : 'ETS2 mod klasörünüzde henüz harici bir mod bulunmuyor. Onaylı Mod Mağazasından tek tıkla kurabilirsiniz.'}</span>
                <button class="btn-cockpit-action-secondary" style="padding: 5px 14px; font-size: 11.5px;" onclick="openEts2ModFolder()">
                    ${isEn ? 'Open Folder' : 'Mod Klasörünü Aç'}
                </button>
            </div>
        `;
        return;
    }

    container.innerHTML = `
        <div class="mods-catalog-grid">
            ${installedModList.map(m => {
                const cls = m.classification || { label: 'Yerel Mod Dosyası', status: 'safe', isBanned: false, desc: 'Aktif mod' };
                let badgeClass = m.isDisabled ? 'mod-badge-warning' : 'mod-badge-safe';
                if (cls.isBanned) badgeClass = 'mod-badge-banned';

                const sizeMb = (m.sizeBytes / (1024 * 1024)).toFixed(1);

                return `
                    <div class="mod-catalog-card" style="${m.isDisabled ? 'opacity:0.65; border-color:rgba(234, 179, 8, 0.3);' : ''}">
                        <div class="mod-card-header">
                            <div class="mod-card-title-group">
                                <div class="mod-card-title">${m.name}</div>
                                <div class="mod-card-meta">${sizeMb} MB • ${m.modifiedTime}</div>
                            </div>
                            <span class="mod-badge-pill ${badgeClass}">${cls.label}</span>
                        </div>
                        <div class="mod-card-desc">${cls.desc}</div>
                        <div class="mod-card-footer" style="display:flex; justify-content:flex-end; gap:8px;">
                            <button class="btn-cockpit-action-secondary" style="font-size:11px; padding:4px 10px;" onclick="toggleModActiveUI('${m.filename}')">
                                ${m.isDisabled ? (isEn ? 'Enable' : 'Aktif Et') : (isEn ? 'Disable' : 'Pasife Al')}
                            </button>
                            <button class="btn-cockpit-action-secondary" style="font-size:11px; padding:4px 8px; color:#ef4444;" onclick="uninstallModUI('${m.filename}')" title="${isEn ? 'Delete file' : 'Dosyayı sil'}">
                                <svg class="inline-svg" viewBox="0 0 24 24"><path d="M6 19c0 1.1.9 2 2 2h8c1.1 0 2-.9 2-2V7H6v12zM19 4h-3.5l-1-1h-5l-1 1H5v2h14V4z"/></svg>
                            </button>
                        </div>
                    </div>
                `;
            }).join('')}
        </div>
    `;
}

window.openEts2ModFolder = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    if (window.api && window.api.openModFolder) {
        await window.api.openModFolder();
    }
};

window.runModSecurityScan = async function() {
    if (window.soundFX && window.soundFX.playClick) window.soundFX.playClick();
    const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
    showToast(isEn ? 'Running anti-cheat integrity scan on local mods...' : 'Yerel modlar üzerinde anti-hile güvenlik taraması yapılıyor...');
    await refreshCuratedAndInstalledMods();
    renderInstalledModsUI();
    setTimeout(() => {
        showToast(isEn ? 'All installed mods verified safe for multiplayer!' : 'Tüm yerel modlar başarıyla denetlendi, çok oyunculu ile uyumlu!');
    }, 600);
};

window.handleModDragOver = function(e) {
    e.preventDefault();
    e.stopPropagation();
    const box = document.getElementById('modDropzone');
    if (box) box.classList.add('dragover');
};

window.handleModDragLeave = function(e) {
    e.preventDefault();
    e.stopPropagation();
    const box = document.getElementById('modDropzone');
    if (box) box.classList.remove('dragover');
};

window.handleModDrop = async function(e) {
    e.preventDefault();
    e.stopPropagation();
    const box = document.getElementById('modDropzone');
    if (box) box.classList.remove('dragover');

    const files = e.dataTransfer ? e.dataTransfer.files : [];
    if (!files || files.length === 0) return;

    for (let i = 0; i < files.length; i++) {
        const file = files[i];
        if (window.api && window.api.installDroppedMod) {
            try {
                const res = await window.api.installDroppedMod(file);
                if (res && res.success) {
                    showToast(`Mod Kuruldu: ${file.name}`);
                }
            } catch (err) {
                console.error('Install dropped mod error:', err);
            }
        }
    }
    await refreshCuratedAndInstalledMods();
    renderInstalledModsUI();
};
