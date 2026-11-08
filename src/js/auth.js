// TruckRoadMP Authentication & Secure Web Account Manager

let currentUser = null;

function escapeHtml(str) {
    return String(str ?? '')
        .replace(/&/g, '&amp;')
        .replace(/</g, '&lt;')
        .replace(/>/g, '&gt;')
        .replace(/"/g, '&quot;')
        .replace(/'/g, '&#039;');
}

window.isUserAuthenticated = function () {
    return Boolean(currentUser && currentUser.username);
};

window.getCurrentUser = function () {
    return currentUser;
};

document.addEventListener('DOMContentLoaded', () => {
    initAuthSystem();
});

async function initAuthSystem() {
    if (!window.api || !window.api.getAuthSession) {
        renderAuthUI(null);
        return;
    }

    try {
        const session = await window.api.getAuthSession();
        if (session && session.authenticated && session.user) {
            currentUser = session.user;
            renderAuthUI(currentUser);
        } else {
            currentUser = null;
            renderAuthUI(null);
        }
    } catch (e) {
        console.error('[Auth] Failed to load session:', e);
        currentUser = null;
        renderAuthUI(null);
    }
}

function renderAuthUI(user) {
    const container = document.getElementById('userAuthSection');
    if (!container) return;

    if (!user) {
        container.innerHTML = `
            <button class="btn-topbar-login" id="btnTopbarLogin" onclick="window.openAuthModal('login')" title="TruckRoadMP Hesabınızla Giriş Yapın">
                <svg viewBox="0 0 24 24"><path d="M12 12c2.21 0 4-1.79 4-4s-1.79-4-4-4-4 1.79-4 4 1.79 4 4 4zm0 2c-2.67 0-8 1.34-8 4v2h16v-2c0-2.66-5.33-4-8-4z"/></svg>
                <span>GİRİŞ YAP</span>
            </button>
        `;
        const btn = document.getElementById('btnTopbarLogin');
        if (btn) {
            btn.addEventListener('click', (e) => {
                e.preventDefault();
                e.stopPropagation();
                window.openAuthModal('login');
            });
        }
    } else {
        const safeName = escapeHtml(user.displayName || user.username);
        const isSteam = user.verifiedSteam || user.authProvider === 'steam';
        const safeRole = isSteam ? 'Steam Onaylı Sürücü' : escapeHtml(user.role || 'Sürücü');
        const safeCountry = escapeHtml(user.country || 'TR');
        const safeVtc = escapeHtml(user.vtc || 'TruckRoad VTC');
        const steamBadge = isSteam ? '<span style="color:#38bdf8; font-size:10.5px; margin-left:4px;" title="Steam ve ETS2 Lisansı Doğrulandı">[STEAM]</span>' : '';

        container.innerHTML = `
            <div class="user-profile-badge dropdown-item">
                <button class="user-pill-btn" title="${safeName} - ${safeRole}">
                    <span class="user-avatar-dot" style="${isSteam ? 'background:#38bdf8; box-shadow:0 0 6px #38bdf8;' : ''}"></span>
                    <span class="user-country-tag">${safeCountry}</span>
                    <span class="user-name-text">${safeName}</span>
                    ${steamBadge}
                    <span class="dropdown-caret"><svg width="9" height="9" viewBox="0 0 24 24" fill="currentColor"><path d="M7 10l5 5 5-5z"/></svg></span>
                </button>
                <div class="dropdown-menu user-dropdown">
                    <div class="user-dropdown-header">
                        <div class="user-dh-name">${safeName} ${isSteam ? '<span style="color:#38bdf8; font-size:11px;">[VAC]</span>' : ''}</div>
                        <div class="user-dh-sub">${safeVtc} • ${safeRole}</div>
                        ${user.steamId64 ? `<div style="font-size:10px; color:#64748b; margin-top:2px;">SteamID: ${escapeHtml(user.steamId64)}</div>` : ''}
                    </div>
                    <div class="user-dh-divider"></div>
                    <a href="#" data-external="https://truckroadmp.com/profile">Web Profilini Gör</a>
                    <a href="#" data-external="https://truckroadmp.com/vtc">Şirketim (VTC)</a>
                    <a href="#" onclick="handleLogout(event)" style="color:#ff4757;">Oturumu Kapat</a>
                </div>
            </div>
        `;

        // Bind dropdown hover/pin behavior immediately to dynamically injected badge
        const badgeItem = container.querySelector('.dropdown-item');
        if (badgeItem && typeof window.bindDropdownBehavior === 'function') {
            window.bindDropdownBehavior(badgeItem);
        }

        // Bind external link handlers inside user dropdown
        container.querySelectorAll('[data-external]').forEach(el => {
            el.addEventListener('click', (e) => {
                e.preventDefault();
                if (window.soundFX) window.soundFX.playClick();
                if (typeof window.closeAllDropdowns === 'function') {
                    window.closeAllDropdowns();
                } else {
                    const item = el.closest('.dropdown-item');
                    if (item) item.classList.remove('is-open');
                }
                const url = el.getAttribute('data-external');
                if (url && window.api && window.api.openExternal) {
                    window.api.openExternal(url);
                }
            });
        });
    }

    updatePlayButtonAuthState();
}

function updatePlayButtonAuthState() {
    const playBtn = document.getElementById('btnPlayMaster');
    if (!playBtn) return;

    if (!window.isUserAuthenticated()) {
        playBtn.title = 'Oyuna girmek için önce giriş yapmalısınız';
    } else {
        playBtn.title = `TruckRoadMP Başlat (${currentUser.displayName})`;
    }
}

function openAuthModal(mode = 'login', warningMsg = null) {
    const modal = document.getElementById('authModal');
    if (!modal) return;

    // Clear login inputs so they are never auto-filled or pre-populated
    const loginEmail = document.getElementById('loginEmail') || document.getElementById('loginUsername');
    const loginPass = document.getElementById('loginPassword');
    if (loginEmail) loginEmail.value = '';
    if (loginPass) loginPass.value = '';

    try {
        switchAuthTab(mode);
    } catch (e) {
        console.error('Error in switchAuthTab:', e);
    }

    const errBox = document.getElementById('authErrorMsg');
    if (errBox) {
        if (warningMsg) {
            errBox.innerText = warningMsg;
            errBox.style.display = 'block';
        } else {
            errBox.style.display = 'none';
        }
    }

    modal.style.display = 'flex';
    modal.classList.add('active');
    modal.classList.add('open');

    try {
        checkSteamStatusOnModalOpen();
    } catch (e) {
        console.error('Error in checkSteamStatusOnModalOpen:', e);
    }
}

function closeAuthModal() {
    const modal = document.getElementById('authModal');
    if (modal) {
        modal.style.display = 'none';
        modal.classList.remove('active');
        modal.classList.remove('open');
    }

    // Clear sensitive password and email inputs from DOM memory (prevent auto-fill retention)
    const loginEmail = document.getElementById('loginEmail') || document.getElementById('loginUsername');
    const loginPass = document.getElementById('loginPassword');
    const regPass = document.getElementById('regPassword');
    const regPassConfirm = document.getElementById('regPasswordConfirm');
    if (loginEmail) loginEmail.value = '';
    if (loginPass) loginPass.value = '';
    if (regPass) regPass.value = '';
    if (regPassConfirm) regPassConfirm.value = '';
}

let activeAuthTab = 'login';
let verifiedSteamForReg = null;

function switchAuthTab(tab) {
    activeAuthTab = tab;
    const tabLogin = document.getElementById('authTabLogin');
    const tabRegister = document.getElementById('authTabRegister');
    const formLogin = document.getElementById('formLogin');
    const formRegister = document.getElementById('formRegister');
    const errBox = document.getElementById('authErrorMsg');
    const titleEl = document.getElementById('steamAuthTitle');
    const subEl = document.getElementById('steamAuthSub');
    const dividerText = document.getElementById('authDividerText');
    const btnSteamText = document.getElementById('btnSteamLocalText');

    if (errBox) errBox.style.display = 'none';

    if (tab === 'login') {
        if (tabLogin) tabLogin.classList.add('active');
        if (tabRegister) tabRegister.classList.remove('active');
        if (formLogin) formLogin.style.display = 'flex';
        if (formRegister) formRegister.style.display = 'none';
        if (titleEl) titleEl.innerText = 'Zorunlu Steam & ETS2 Doğrulaması';
        if (subEl) subEl.innerText = 'TruckRoadMP\'ye giriş yapabilmek için Steam istemcinizin açık olması ve ETS2 lisansınız şarttır.';
        if (dividerText) dividerText.innerText = 'HESAP GİRİŞİ (E-POSTA & ŞİFRE ZORUNLUDUR)';
        if (btnSteamText) btnSteamText.innerText = 'Steam Hesabını Doğrula';

        // Clear login inputs when switching to login tab
        const loginEmail = document.getElementById('loginEmail') || document.getElementById('loginUsername');
        const loginPass = document.getElementById('loginPassword');
        if (loginEmail) loginEmail.value = '';
        if (loginPass) loginPass.value = '';
    } else {
        if (tabLogin) tabLogin.classList.remove('active');
        if (tabRegister) tabRegister.classList.add('active');
        if (formLogin) formLogin.style.display = 'none';
        if (formRegister) formRegister.style.display = 'flex';
        if (titleEl) titleEl.innerText = 'Zorunlu Steam & ETS2 ile Sürücü Kaydı';
        if (subEl) subEl.innerText = 'Kayıt olabilmek için Steam hesabınız ve ETS2 lisansınız doğrulanmalı; kullanıcı adı, e-posta ve şifreniz belirlenmelidir.';
        if (dividerText) dividerText.innerText = 'HESAP BİLGİLERİNİ OLUŞTURUN (E-POSTA & ŞİFRE ZORUNLUDUR)';
        if (btnSteamText) btnSteamText.innerText = 'Steam Hesabını Doğrula & Bağla';
    }

    checkSteamStatusOnModalOpen();
}

async function handleLoginSubmit(e) {
    e.preventDefault();
    const emailField = document.getElementById('loginEmail') || document.getElementById('loginUsername');
    const passField = document.getElementById('loginPassword');
    const rememberBox = document.getElementById('loginRemember');
    const btn = document.getElementById('btnLoginSubmit');
    const errBox = document.getElementById('authErrorMsg');

    const email = emailField ? emailField.value.trim() : '';
    const password = passField ? passField.value : '';
    const rememberMe = rememberBox ? rememberBox.checked : true;

    if (!email || !password) {
        showAuthError('Lütfen kayıtlı e-posta adresinizi ve şifrenizi girin.');
        if (emailField && !email) emailField.focus();
        else if (passField) passField.focus();
        return;
    }

    if (!email.includes('@') || !email.includes('.')) {
        showAuthError('Lütfen geçerli bir e-posta adresi girin (örn: surucu@domain.com).');
        if (emailField) emailField.focus();
        return;
    }

    if (!cachedLocalSteam || !cachedLocalSteam.detected) {
        await checkSteamStatusOnModalOpen();
    }
    if (!cachedLocalSteam || !cachedLocalSteam.detected) {
        showAuthError('Giriş yapabilmek için bilgisayarınızda Steam açık ve çalışır durumda olmalıdır! Steamsiz giriş yapılamaz.');
        return;
    }
    if (!cachedLocalSteam.ets2Owned) {
        showAuthError('Steam hesabınızda Euro Truck Simulator 2 lisansı bulunamadı! Lisanssız giriş yapılamaz.');
        return;
    }
    if (!cachedLocalSteam.hasMinPlaytime) {
        showAuthError(`Euro Truck Simulator 2 oynama süreniz yetersiz (${cachedLocalSteam.ets2PlaytimeHours || 0} saat)! Giriş yapabilmek için en az 2 saat oynamış olmalısınız.`);
        return;
    }

    if (btn) {
        btn.disabled = true;
        btn.innerText = 'Doğrulanıyor...';
    }
    if (errBox) errBox.style.display = 'none';

    try {
        const res = await window.api.authLogin({ email, username: email, password, rememberMe });
        if (res && res.success && res.user) {
            currentUser = res.user;
            if (passField) passField.value = '';
            if (emailField) emailField.value = '';
            renderAuthUI(currentUser);
            closeAuthModal();
            showToast(`Hoş geldin, ${currentUser.displayName}!`);
        } else {
            showAuthError((res && res.error) || 'Giriş yapılamadı. E-posta veya şifrenizi kontrol edin.');
        }
    } catch (err) {
        showAuthError('Kimlik doğrulama servisine bağlanırken hata oluştu.');
    } finally {
        if (btn) {
            btn.disabled = false;
            btn.innerText = 'GİRİŞ YAP (E-POSTA & ŞİFRE İLE)';
        }
    }
}

async function handleRegisterSubmit(e) {
    e.preventDefault();
    const userField = document.getElementById('regUsername');
    const emailField = document.getElementById('regEmail');
    const passField = document.getElementById('regPassword');
    const passConfirmField = document.getElementById('regPasswordConfirm');
    const btn = document.getElementById('btnRegSubmit');

    const username = userField ? userField.value.trim() : '';
    const email = emailField ? emailField.value.trim() : '';
    const password = passField ? passField.value : '';
    const passwordConfirm = passConfirmField ? passConfirmField.value : '';

    if (!cachedLocalSteam || !cachedLocalSteam.detected) {
        await checkSteamStatusOnModalOpen();
    }
    if (!cachedLocalSteam || !cachedLocalSteam.detected) {
        showAuthError('Kayıt olabilmek için bilgisayarınızda Steam açık ve çalışır durumda olmalıdır! Steamsiz kayıt oluşturulamaz.');
        return;
    }
    if (!cachedLocalSteam.ets2Owned) {
        showAuthError('Steam hesabınızda Euro Truck Simulator 2 lisansı bulunamadı! Lisanssız kayıt yapılamaz.');
        return;
    }
    if (!cachedLocalSteam.hasMinPlaytime) {
        showAuthError(`Euro Truck Simulator 2 oynama süreniz yetersiz (${cachedLocalSteam.ets2PlaytimeHours || 0} saat)! Kayıt olabilmek için en az 2 saat oynamış olmalısınız.`);
        return;
    }

    if (!username || !email || !password || !passwordConfirm) {
        showAuthError('Lütfen tüm zorunlu alanları (Kullanıcı Adı, E-Posta, Şifre ve Şifre Tekrar) eksiksiz doldurun.');
        return;
    }

    if (username.length < 3 || username.length > 20) {
        showAuthError('Kullanıcı adı 3 ile 20 karakter arasında olmalıdır.');
        return;
    }

    if (!/^[a-zA-Z0-9._-]+$/.test(username)) {
        showAuthError('Kullanıcı adı yalnızca harf, rakam, alt çizgi, nokta ve tire içerebilir.');
        return;
    }

    if (!/^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(email) || email.length < 5 || email.length > 80) {
        showAuthError('Lütfen geçerli bir e-posta adresi girin (örn: surucu@domain.com).');
        return;
    }

    if (password !== passwordConfirm) {
        showAuthError('Girdiğiniz şifreler birbiriyle eşleşmiyor! Lütfen şifrenizi her iki alanda da aynı girin.');
        return;
    }

    if (password.length < 6) {
        showAuthError('Şifreniz en az 6 karakter uzunluğunda olmalıdır.');
        return;
    }

    const steamDataToSend = verifiedSteamForReg || cachedLocalSteam || null;

    if (btn) {
        btn.disabled = true;
        btn.innerText = 'Hesap Oluşturuluyor...';
    }

    try {
        const res = await window.api.authRegister({
            username,
            email,
            password,
            passwordConfirm,
            steamData: steamDataToSend
        });

        if (res && res.success && res.user) {
            currentUser = res.user;
            if (passField) passField.value = '';
            if (passConfirmField) passConfirmField.value = '';
            renderAuthUI(currentUser);
            closeAuthModal();
            showToast(`Kaydınız tamamlandı! Hoş geldin, ${currentUser.displayName}! (SteamID: ${currentUser.steamId64})`);
        } else {
            showAuthError((res && res.error) || 'Kayıt oluşturulamadı.');
        }
    } catch (err) {
        showAuthError('Kayıt servisine bağlanırken hata oluştu: ' + (err.message || err));
    } finally {
        if (btn) {
            btn.disabled = false;
            btn.innerText = 'HESAP OLUŞTUR';
        }
    }
}

async function handleLogout(e) {
    if (e) {
        e.preventDefault();
        e.stopPropagation();
    }
    if (typeof window.closeAllDropdowns === 'function') {
        window.closeAllDropdowns();
    } else {
        document.querySelectorAll('.dropdown-item').forEach(item => {
            item.classList.remove('is-open');
        });
    }
    try {
        await window.api.authLogout();
        currentUser = null;
        renderAuthUI(null);
        showToast('Güvenli çıkış yapıldı.');
    } catch (err) {
        console.error('Logout error:', err);
    }
}

function showAuthError(msg) {
    const errBox = document.getElementById('authErrorMsg');
    if (errBox) {
        errBox.innerText = msg;
        errBox.style.display = 'block';
    }
}

// -----------------------------------------------------------------------------
// Official Steam Verification & 1-Click Login / Register Handlers
// -----------------------------------------------------------------------------
let cachedLocalSteam = null;

async function checkSteamStatusOnModalOpen() {
    const box = document.getElementById('steamLocalDetectBox');
    const nameEl = document.getElementById('steamLocalPersona');
    const badgeEl = document.getElementById('steamLocalEts2Badge');
    const ptBadgeEl = document.getElementById('steamLocalPlaytimeBadge');
    const btn = document.getElementById('btnSteamLocalLogin');
    const btnText = document.getElementById('btnSteamLocalText');

    if (!window.api || !window.api.detectLocalSteam) return;

    try {
        const steam = await window.api.detectLocalSteam();
        cachedLocalSteam = steam;

        if (steam && steam.detected) {
            if (box) box.style.display = 'block';
            if (nameEl) nameEl.innerText = `${steam.personaName || steam.accountName || 'Steam Oyuncusu'} (${steam.steamId64})`;

            if (badgeEl) {
                if (steam.ets2Owned) {
                    badgeEl.innerText = 'Euro Truck Simulator 2 Lisansı: [DOĞRULANDI]';
                    badgeEl.style.color = '#2ed573';
                } else {
                    badgeEl.innerText = '[HATA] Steam hesabında Euro Truck Simulator 2 lisansı bulunamadı!';
                    badgeEl.style.color = '#ff4757';
                }
            }

            if (ptBadgeEl) {
                const hours = steam.ets2PlaytimeHours || 0;
                if (steam.hasMinPlaytime) {
                    ptBadgeEl.innerHTML = `Oynama Süresi: <strong>${hours} Saat</strong> (En az 2 Saat Şartı: [SAĞLANDI])`;
                    ptBadgeEl.style.color = '#38bdf8';
                } else {
                    ptBadgeEl.innerHTML = `[YETERSİZ] Oynama Süresi: <strong>${hours} Saat</strong> (En az 2 saat şartı karşılanmadı)`;
                    ptBadgeEl.style.color = '#f87171';
                }
            }

            if (activeAuthTab === 'register') {
                if (steam.ets2Owned && steam.hasMinPlaytime) {
                    activateSteamForRegistration(steam);
                    if (btnText) btnText.innerText = `Steam & ETS2 Onaylandı (${steam.personaName} • ${steam.ets2PlaytimeHours} Saat)`;
                    if (btn) btn.disabled = false;
                } else {
                    lockRegistrationStep2('Steam hesabınızda ETS2 lisansı veya 2 saatlik oynama süresi karşılanmadı.');
                    if (btnText) btnText.innerText = `[ŞARTLAR KARŞILANMADI] (En az 2 Saat ETS2 Şartı)`;
                    if (btn) btn.disabled = true;
                }
            } else {
                // Login Tab
                if (btnText) btnText.innerText = `Steam Hesabını Doğrula (${steam.personaName || 'Aktif Hesap'})`;
                if (btn) btn.disabled = !steam.ets2Owned;
            }
        } else {
            if (box) box.style.display = 'none';
            if (activeAuthTab === 'register') {
                lockRegistrationStep2('Aktif bir Steam hesabı bulunamadı. Lütfen Steam istemcisini açın veya Web OpenID ile doğrulayın.');
            }
        }
    } catch (e) {
        if (box) box.style.display = 'none';
    }
}

function activateSteamForRegistration(steam) {
    verifiedSteamForReg = steam;
    const lockNotice = document.getElementById('regSteamLockNotice');
    const fieldsGroup = document.getElementById('regFieldsGroup');
    const btnReg = document.getElementById('btnRegSubmit');
    const userField = document.getElementById('regUsername');

    if (lockNotice) lockNotice.style.display = 'none';
    if (fieldsGroup) fieldsGroup.classList.remove('locked');
    if (btnReg) btnReg.disabled = false;

    if (userField && !userField.value.trim() && steam.personaName) {
        userField.value = steam.personaName.replace(/[^a-zA-Z0-9_\-\.]/g, '_').slice(0, 24);
    }
}

function lockRegistrationStep2(reason) {
    const lockNotice = document.getElementById('regSteamLockNotice');
    const fieldsGroup = document.getElementById('regFieldsGroup');
    const btnReg = document.getElementById('btnRegSubmit');

    if (lockNotice) {
        lockNotice.style.display = 'none';
    }
    if (fieldsGroup) fieldsGroup.classList.remove('locked');
    if (btnReg) btnReg.disabled = false;
}

async function handleSteamLocalAction() {
    if (activeAuthTab === 'login') {
        return handleSteamLocalLogin();
    } else {
        if (!cachedLocalSteam || !cachedLocalSteam.detected) {
            await checkSteamStatusOnModalOpen();
        }
        if (cachedLocalSteam && cachedLocalSteam.ets2Owned && cachedLocalSteam.hasMinPlaytime) {
            activateSteamForRegistration(cachedLocalSteam);
            showToast('Steam & ETS2 (2+ Saat) Başarıyla Doğrulandı! Lütfen hesap bilgilerinizi oluşturun.');
            const emailInput = document.getElementById('regEmail');
            if (emailInput) emailInput.focus();
        } else if (cachedLocalSteam && !cachedLocalSteam.ets2Owned) {
            showAuthError('Steam hesabınızda Euro Truck Simulator 2 lisansı bulunamadı!');
        } else if (cachedLocalSteam && !cachedLocalSteam.hasMinPlaytime) {
            showAuthError(`ETS2 oynama süreniz yetersiz (${cachedLocalSteam.ets2PlaytimeHours || 0} saat). Kayıt için en az 2 saat oynamış olmalısınız!`);
        }
    }
}

async function handleSteamLocalLogin() {
    const btn = document.getElementById('btnSteamLocalLogin');
    const btnText = document.getElementById('btnSteamLocalText');
    const prevText = btnText ? btnText.innerText : 'Steam Hesabını Doğrula';

    if (btn) {
        btn.disabled = true;
    }
    if (btnText) {
        btnText.innerText = 'Steam Lisansı Doğrulanıyor...';
    }

    const errBox = document.getElementById('authErrorMsg');
    if (errBox) errBox.style.display = 'none';

    try {
        const res = await window.api.authSteamLocal();
        if (res && res.success && res.hasAccount) {
            // DO NOT auto-fill email or password inputs! Keep them blank as requested.
            const emailInput = document.getElementById('loginEmail') || document.getElementById('loginUsername');
            const passInput = document.getElementById('loginPassword');
            if (emailInput) {
                emailInput.focus();
            } else if (passInput) {
                passInput.focus();
            }
            showToast(`Steam Doğrulandı (${res.displayName || res.username})! Lütfen e-posta ve şifrenizi girin.`);
            if (errBox) {
                errBox.innerText = `Steam hesabınız (${res.displayName || res.username}) başarıyla doğrulandı. Lütfen giriş yapmak için kayıtlı e-posta adresinizi ve şifrenizi girin.`;
                errBox.style.display = 'block';
                errBox.style.borderColor = '#38bdf8';
                errBox.style.color = '#38bdf8';
                errBox.style.background = 'rgba(56, 189, 248, 0.1)';
            }
        } else if (res && res.code === 'REGISTRATION_REQUIRED') {
            switchAuthTab('register');
            if (res.steamInfo) {
                activateSteamForRegistration(res.steamInfo);
            }
            showToast('Zorunlu Kayıt: Lütfen kullanıcı adınızı, e-postanızı ve şifrenizi belirleyin!');
            const userInput = document.getElementById('regUsername');
            if (userInput && (!userInput.value || !userInput.value.trim())) {
                userInput.value = (res.steamInfo && res.steamInfo.personaName ? res.steamInfo.personaName.replace(/[^a-zA-Z0-9_\-\.]/g, '_').slice(0, 20) : '');
            }
            const emailInput = document.getElementById('regEmail');
            if (emailInput) emailInput.focus();
            showAuthError('Bu Steam hesabına bağlı bir kayıt bulunamadı! TruckRoadMP oynamak için Kullanıcı Adı, E-Posta ve Şifre ile kayıt olmalısınız.');
        } else {
            showAuthError((res && res.error) || 'Steam doğrulaması başarısız oldu.');
        }
    } catch (err) {
        showAuthError('Steam doğrulama servisinde hata: ' + (err.message || err));
    } finally {
        if (btn) btn.disabled = false;
        if (btnText) btnText.innerText = prevText;
    }
}

async function handleSteamWebLogin() {
    const errBox = document.getElementById('authErrorMsg');
    if (errBox) errBox.style.display = 'none';

    try {
        const res = await window.api.authSteamWeb();
        if (res && res.success && res.user) {
            if (activeAuthTab === 'register') {
                const steamData = {
                    steamId64: res.user.steamId64,
                    personaName: res.user.displayName,
                    ets2Owned: true,
                    hasMinPlaytime: true,
                    ets2PlaytimeHours: 2.0,
                    ets2PlaytimeMinutes: 120
                };
                activateSteamForRegistration(steamData);
                showToast(`Steam Web Doğrulandı (${res.user.displayName})! Şimdi hesap bilgilerinizi oluşturabilirsiniz.`);
            } else {
                // In login mode, Steam Web OpenID verifies identity, but STILL requires email and password
                showToast(`Steam Web Doğrulandı (${res.user.displayName})! Lütfen e-posta ve şifrenizi girin.`);
                const emailInput = document.getElementById('loginEmail') || document.getElementById('loginUsername');
                if (emailInput) emailInput.focus();
            }
        } else if (res && res.code === 'REGISTRATION_REQUIRED') {
            switchAuthTab('register');
            if (res.steamInfo) {
                activateSteamForRegistration(res.steamInfo);
            }
            showToast('Zorunlu Kayıt: Lütfen kullanıcı adınızı ve e-postanızı belirleyin!');
            const userInput = document.getElementById('regUsername');
            if (userInput && (!userInput.value || !userInput.value.trim())) {
                userInput.value = (res.steamInfo && res.steamInfo.personaName ? res.steamInfo.personaName.replace(/[^a-zA-Z0-9_\-\.]/g, '_').slice(0, 20) : '');
            }
            const emailInput = document.getElementById('regEmail');
            if (emailInput) emailInput.focus();
            showAuthError('Kayıt Olmanız Gerekmektedir! TruckRoadMP oynamak için Kullanıcı Adı ve E-Posta ile kayıt olmalısınız.');
        } else {
            showAuthError((res && res.error) || 'Steam web doğrulaması tamamlanamadı.');
        }
    } catch (err) {
        showAuthError('Steam bağlantısı sağlanamadı: ' + (err.message || err));
    }
}

// Ensure global accessibility for HTML inline onclick handlers
window.openAuthModal = openAuthModal;
window.closeAuthModal = closeAuthModal;
window.switchAuthTab = switchAuthTab;
window.handleSteamLocalAction = handleSteamLocalAction;
window.handleLoginSubmit = handleLoginSubmit;
window.handleRegisterSubmit = handleRegisterSubmit;
window.handleLogout = handleLogout;
