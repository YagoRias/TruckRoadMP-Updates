// TruckRoadMP - ETS2.LT Live Mod Portal & Local Mod Manager (Zero Placeholders)

let installedModList = [];
let activeModSubTab = 'ets2lt'; // 'ets2lt' or 'local'

document.addEventListener('DOMContentLoaded', () => {
    initModsManager();
});

async function initModsManager() {
    await refreshInstalledMods();
    renderInstalledModsUI();
    initEts2ltDownloadListener();
}

async function refreshInstalledMods() {
    if (!window.api || !window.api.getInstalledMods) return;
    try {
        const files = await window.api.getInstalledMods();
        installedModList = Array.isArray(files) ? files : [];

        const countEl = document.getElementById('installedModsCount');
        if (countEl) {
            countEl.innerText = `${installedModList.length} Mod Aktif`;
        }
    } catch (e) {
        console.error('Failed to get installed mods:', e);
        installedModList = [];
    }
}

function switchModSubTab(tabName) {
    activeModSubTab = tabName;

    const btnEts2lt = document.getElementById('subTabBtnEts2lt');
    const btnLocal = document.getElementById('subTabBtnLocal');
    const paneEts2lt = document.getElementById('paneEts2ltPortal');
    const paneLocal = document.getElementById('paneLocalMods');

    if (tabName === 'ets2lt') {
        if (btnEts2lt) btnEts2lt.classList.add('active');
        if (btnLocal) btnLocal.classList.remove('active');
        if (paneEts2lt) paneEts2lt.style.display = 'block';
        if (paneLocal) paneLocal.style.display = 'none';
    } else {
        if (btnEts2lt) btnEts2lt.classList.remove('active');
        if (btnLocal) btnLocal.classList.add('active');
        if (paneEts2lt) paneEts2lt.style.display = 'none';
        if (paneLocal) paneLocal.style.display = 'block';
        refreshInstalledMods().then(() => renderInstalledModsUI());
    }
}

function navigateEts2ltCategory(url) {
    const frame = document.getElementById('ets2ltFrame');
    if (frame) {
        frame.src = url;
    }
}

function searchEts2lt() {
    const input = document.getElementById('ets2ltSearchInput');
    if (!input || !input.value.trim()) return;
    const query = encodeURIComponent(input.value.trim());
    navigateEts2ltCategory(`https://ets2.lt/en/?s=${query}`);
}

function openEts2ltExternal() {
    const frame = document.getElementById('ets2ltFrame');
    const currentUrl = (frame && frame.src) ? frame.src : 'https://ets2.lt/';
    if (window.api && window.api.openExternal) {
        window.api.openExternal(currentUrl);
    }
}

function renderInstalledModsUI() {
    const container = document.getElementById('installedModsContainer');
    if (!container) return;

    if (installedModList.length === 0) {
        container.innerHTML = `
            <div style="padding: 18px; background: rgba(255, 255, 255, 0.03); border: 1px solid rgba(255, 255, 255, 0.08); border-radius: 8px; font-size: 12px; color: #94a3b8; display: flex; align-items: center; justify-content: space-between;">
                <span><svg class="inline-svg" viewBox="0 0 24 24"><path d="M10 4H4c-1.1 0-1.99.9-1.99 2L2 18c0 1.1.9 2 2 2h16c1.1 0 2-.9 2-2V8c0-1.1-.9-2-2-2h-8l-2-2z"/></svg> ETS2 mod klasörünüzde henüz harici bir mod bulunmuyor. ETS2.LT portalından tek tıkla mod kurabilir veya dosyalarınızı buraya sürükleyebilirsiniz.</span>
                <button class="btn-cockpit-action-secondary" style="padding: 5px 14px; font-size: 11.5px;" onclick="openEts2ModFolder()">
                    Mod Klasörünü Aç
                </button>
            </div>
        `;
        return;
    }

    container.innerHTML = `
        <div class="mods-catalog-grid">
            ${installedModList.map(m => {
                const cls = m.classification || { label: 'Yerel Mod Dosyası', status: 'safe', isBanned: false, desc: 'Aktif mod' };
                let badgeClass = 'mod-badge-safe';
                if (cls.isMandatory) badgeClass = 'mod-badge-auto';
                else if (cls.status === 'warning') badgeClass = 'mod-badge-warning';
                else if (cls.status === 'banned') badgeClass = 'mod-badge-banned';

                return `
                    <div class="mod-card ${cls.isBanned ? 'banned' : 'installed'}">
                        <div class="mod-card-header">
                            <div>
                                <div class="mod-title">${escapeModName(m.fileName)}</div>
                                <div class="mod-author-line">
                                    <span class="mod-badge-pill ${badgeClass}">${cls.label}</span>
                                    <span style="color:#64748b; margin-left:4px;">• ${m.sizeMB} MB</span>
                                    ${m.md5 ? `<span style="color:#38bdf8; font-family:monospace; font-size:10px; margin-left:6px; background:rgba(56,189,248,0.1); padding:2px 6px; border-radius:4px;" title="Worker Thread MD5: ${m.md5}">[MD5] ${m.md5.substring(0, 8)}…</span>` : ''}
                                </div>
                            </div>
                            <div class="mod-size-pill">${m.sizeMB} MB</div>
                        </div>

                        <div class="mod-desc" style="font-size:11.5px; color:#94a3b8; line-height:1.4;">
                            ${escapeModName(cls.desc || 'Bu mod ETS2 mod dizininizde bulunmaktadır.')}
                        </div>

                        ${cls.isBanned ? `
                            <div style="padding: 6px 10px; background: rgba(255, 71, 87, 0.12); border: 1px solid rgba(255, 71, 87, 0.3); border-radius: 5px; font-size: 11px; color: #ff6b81; display:flex; align-items:center; gap:6px;">
                                <span style="font-weight:700; color:#ef4444;">[KURAL DIŞI]</span>
                                <span>Bu mod çok oyunculuya girildiğinde sunucu kuralları gereği otomatik izole edilecektir.</span>
                            </div>
                        ` : ''}

                        <div class="mod-card-footer">
                            <div class="mod-status-indicator">
                                <span class="status-dot ${cls.isBanned ? 'gray' : 'green'}"></span>
                                <span style="color:${cls.isMandatory ? '#00d2ff' : (cls.isBanned ? '#ff4757' : '#2ed573')}; font-weight:700;">
                                    ${cls.isMandatory ? '● Otomatik Kurulu & Güncel' : (cls.isBanned ? 'İzole Edilecek' : 'Kurulu & Aktif')}
                                </span>
                            </div>
                            <div class="mod-action-buttons">
                                ${cls.isMandatory ? `
                                    <button class="btn-mod-auto-sync" data-mod-sync="${escapeModName(m.fileName)}" onclick="handleModSyncBtn(this)" title="Mod bütünlüğünü doğrular ve sunucuyla eşitler">
                                        Doğrula &amp; Güncelle
                                    </button>
                                ` : `
                                    <button class="btn-mod-uninstall" data-mod-uninstall="${escapeModName(m.fileName)}" onclick="handleModUninstallBtn(this)" title="Modu mod dizininden tamamen siler">
                                        Sil
                                    </button>
                                `}
                            </div>
                        </div>
                    </div>
                `;
            }).join('')}
        </div>
    `;
}

window.handleModSyncBtn = function(btn) {
    const fn = btn.getAttribute('data-mod-sync');
    if (fn) forceUpdateCoreMod(fn);
};

window.handleModUninstallBtn = function(btn) {
    const fn = btn.getAttribute('data-mod-uninstall');
    if (fn) uninstallMod(fn);
};

async function forceUpdateCoreMod(fileName) {
    if (window.api && window.api.syncMandatoryMods) {
        try {
            await window.api.syncMandatoryMods();
            await refreshInstalledMods();
            renderInstalledModsUI();
            if (typeof showToast === 'function') {
                showToast(`'${fileName}' doğrulandı ve en güncel sürüme eşitlendi.`);
            }
        } catch (e) {
            if (typeof showToast === 'function') {
                showToast('Mod doğrulama hatası: ' + e.message, 'error');
            }
        }
    }
}

async function uninstallMod(fileName) {
    if (!confirm(`'${fileName}' dosyasını mod klasöründen silmek istediğinize emin misiniz?`)) {
        return;
    }
    try {
        const res = await window.api.uninstallMod(fileName);
        if (res && res.success) {
            await refreshInstalledMods();
            renderInstalledModsUI();
            if (typeof showToast === 'function') showToast('Mod kaldırıldı.');
        } else {
            alert('Mod silinemedi: ' + (res && res.error));
        }
    } catch (e) {
        console.error('Uninstall error:', e);
    }
}

async function openEts2ModFolder() {
    if (window.api && window.api.openModFolder) {
        await window.api.openModFolder();
    }
}

async function runModSecurityScan() {
    await refreshInstalledMods();
    renderInstalledModsUI();

    const bannedCount = installedModList.filter(m => m.classification && m.classification.isBanned).length;
    const safeCount = installedModList.length - bannedCount;

    if (bannedCount > 0) {
        if (typeof showToast === 'function') {
            showToast(`[GÜVENLİK TARAMASI] ${safeCount} onaylı mod, ${bannedCount} kural dışı mod tespit edildi. Bu modlar multiplayer'da izole edilecektir.`, 'error');
        }
    } else {
        if (typeof showToast === 'function') {
            showToast(`[GÜVENLİK TARAMASI BAŞARILI] Yüklü ${installedModList.length} modun tümü TruckRoadMP kurallarına uygundur!`);
        }
    }
}

function initEts2ltDownloadListener() {
    if (window.api && window.api.onEts2ltDownloadStarted) {
        window.api.onEts2ltDownloadStarted((data) => {
            if (typeof showToast === 'function') {
                showToast(`[ETS2.LT] '${data.filename}' indiriliyor ve doğrudan mod klasörünüze kuruluyor...`);
            }
        });
    }

    if (window.api && window.api.onEts2ltDownloadCompleted) {
        window.api.onEts2ltDownloadCompleted(async (data) => {
            if (typeof showToast === 'function') {
                showToast(`[ETS2.LT] '${data.filename}' başarıyla kuruldu ve ETS2'ye eklendi!`);
            }
            await refreshInstalledMods();
            renderInstalledModsUI();
        });
    }
}

function escapeModName(str) {
    return String(str || '').replace(/[&<>"']/g, (m) => ({
        '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#039;'
    })[m]);
}

function handleModDragOver(e) {
    e.preventDefault();
    e.stopPropagation();
    const el = document.getElementById('modDropzone');
    if (el) el.classList.add('drag-active');
}

function handleModDragLeave(e) {
    e.preventDefault();
    e.stopPropagation();
    const el = document.getElementById('modDropzone');
    if (el) el.classList.remove('drag-active');
}

async function handleModDrop(e) {
    e.preventDefault();
    e.stopPropagation();
    const el = document.getElementById('modDropzone');
    if (el) el.classList.remove('drag-active');

    const files = e.dataTransfer.files;
    if (!files || files.length === 0) return;

    for (const f of files) {
        const name = (f.name || '').toLowerCase();
        if (!name.endsWith('.scs') && !name.endsWith('.zip')) {
            if (typeof showToast === 'function') {
                showToast(`'${f.name}' geçersiz: Sadece .scs ve .zip mod dosyaları yüklenebilir!`, 'error');
            }
            continue;
        }

        try {
            const res = await window.api.installDroppedMod(f);
            if (res && res.success) {
                if (typeof showToast === 'function') {
                    showToast(`'${res.fileName}' başarıyla kuruldu!`);
                }
            } else {
                if (typeof showToast === 'function') {
                    showToast('Hata: ' + ((res && res.error) || 'Yüklenemedi'), 'error');
                }
            }
        } catch (err) {
            if (typeof showToast === 'function') {
                showToast('Mod yükleme hatası: ' + err.message, 'error');
            }
        }
    }

    await refreshInstalledMods();
    renderInstalledModsUI();
}
