// TruckRoadMP Authentication, Steam Verification & Account Modal Controller
// Preserves 100% of Steam verification, TOFU registration sync, and local vault session logic.
(function () {
  let currentUser = null;
  let activeAuthTab = 'login';
  let cachedLocalSteam = null;
  let verifiedSteamForReg = null;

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

  function toast(msg, type = 'success') {
    if (typeof window.showToast === 'function') {
      window.showToast(msg, type);
    }
  }

  async function initAuthSystem() {
    if (!window.api || !window.api.getAuthSession) {
      renderAuthUI(null);
      return;
    }
    try {
      const session = await window.api.getAuthSession();
      currentUser = (session && session.authenticated && session.user) ? session.user : null;
    } catch (_) {
      currentUser = null;
    }
    renderAuthUI(currentUser);
  }

  function renderAuthUI(user) {
    const sidebarBtn = document.getElementById('sidebarUserBtn');
    const sidebarInitials = document.getElementById('sidebarUserInitials');
    const topbarLabel = document.getElementById('topbarAuthLabel');
    const settingsLogoutBtn = document.getElementById('btnSettingsLogout');
    const signedPane = document.getElementById('authSignedInPane');
    const formsPane = document.getElementById('authFormsPane');
    const t = window.t || ((k) => k);

    if (user && user.username) {
      const displayName = user.displayName || user.username;
      const initials = displayName.slice(0, 2).toUpperCase();
      if (sidebarBtn) {
        sidebarBtn.classList.add('signed-in');
        sidebarBtn.title = `${displayName} (${user.steamId64 || 'Steam'})`;
      }
      if (sidebarInitials) sidebarInitials.textContent = initials;
      if (topbarLabel) topbarLabel.textContent = displayName;
      if (settingsLogoutBtn) settingsLogoutBtn.style.display = 'inline-flex';

      const sName = document.getElementById('authSignedName');
      const sMeta = document.getElementById('authSignedMeta');
      const sSid = document.getElementById('authSignedSteamId');
      if (sName) sName.textContent = displayName;
      if (sMeta) sMeta.textContent = `${user.vtc || 'TruckRoad VTC'} · ${user.role || 'Sürücü'} · ${user.email || ''}`;
      if (sSid) sSid.textContent = user.steamId64 ? `SteamID64: ${user.steamId64}` : '';

      if (signedPane) signedPane.style.display = 'flex';
      if (formsPane) formsPane.style.display = 'none';
    } else {
      if (sidebarBtn) {
        sidebarBtn.classList.remove('signed-in');
        sidebarBtn.title = t('btn_sign_in');
      }
      if (sidebarInitials) {
        sidebarInitials.innerHTML = `<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M20 21v-2a4 4 0 0 0-4-4H8a4 4 0 0 0-4 4v2"/><circle cx="12" cy="7" r="4"/></svg>`;
      }
      if (topbarLabel) topbarLabel.textContent = t('btn_sign_in');
      if (settingsLogoutBtn) settingsLogoutBtn.style.display = 'none';

      if (signedPane) signedPane.style.display = 'none';
      if (formsPane) formsPane.style.display = 'flex';
    }
  }

  function showAuthError(msg, isInfo = false) {
    const errBox = document.getElementById('authErrorMsg');
    if (!errBox) return;
    errBox.textContent = msg;
    errBox.style.display = 'block';
    if (isInfo) {
      errBox.style.borderColor = 'rgba(245, 158, 11, 0.45)';
      errBox.style.color = '#FDE68A';
      errBox.style.background = 'rgba(245, 158, 11, 0.1)';
    } else {
      errBox.style.borderColor = 'rgba(239, 68, 68, 0.4)';
      errBox.style.color = '#FCA5A5';
      errBox.style.background = 'rgba(239, 68, 68, 0.14)';
    }
  }

  function clearAuthInputs() {
    ['loginEmail', 'loginPassword', 'regPassword', 'regPasswordConfirm'].forEach((id) => {
      const el = document.getElementById(id);
      if (el) el.value = '';
    });
  }

  function openAuthModal(mode = 'login', warningMsg = null) {
    const modal = document.getElementById('authModal');
    if (!modal) return;
    renderAuthUI(currentUser);
    clearAuthInputs();
    if (!currentUser) {
      switchAuthTab(mode);
      if (warningMsg) showAuthError(warningMsg, false);
    }
    modal.classList.add('active');
    if (!currentUser) {
      checkSteamStatusOnModalOpen().catch(() => {});
    }
  }

  function closeAuthModal() {
    const modal = document.getElementById('authModal');
    if (modal) modal.classList.remove('active');
    clearAuthInputs();
  }

  function switchAuthTab(tab) {
    activeAuthTab = tab === 'register' ? 'register' : 'login';
    const tabLogin = document.getElementById('authTabLogin');
    const tabReg = document.getElementById('authTabRegister');
    const formLogin = document.getElementById('formLogin');
    const formReg = document.getElementById('formRegister');
    const errBox = document.getElementById('authErrorMsg');
    const titleEl = document.getElementById('steamAuthTitle');
    const subEl = document.getElementById('steamAuthSub');
    const btnSteamText = document.getElementById('btnSteamLocalText');

    if (errBox) errBox.style.display = 'none';
    if (tabLogin) tabLogin.classList.toggle('active', activeAuthTab === 'login');
    if (tabReg) tabReg.classList.toggle('active', activeAuthTab === 'register');
    if (formLogin) formLogin.style.display = activeAuthTab === 'login' ? 'flex' : 'none';
    if (formReg) formReg.style.display = activeAuthTab === 'register' ? 'flex' : 'none';

    if (activeAuthTab === 'login') {
      if (titleEl) titleEl.textContent = 'Zorunlu Steam & ETS 2 Doğrulaması';
      if (subEl) subEl.textContent = 'Giriş yapabilmek için Steam istemcinizin açık olması ve ETS 2 lisansınız şarttır.';
      if (btnSteamText) btnSteamText.textContent = 'Steam Hesabını Doğrula';
    } else {
      if (titleEl) titleEl.textContent = 'Zorunlu Steam & ETS 2 ile Sürücü Kaydı';
      if (subEl) subEl.textContent = 'Kayıt için Steam & ETS 2 lisansınız doğrulanır ve hesabınız sunucuya (TOFU) otomatik bağlanır.';
      if (btnSteamText) btnSteamText.textContent = 'Steam Hesabını Doğrula & Bağla';
    }

    checkSteamStatusOnModalOpen().catch(() => {});
  }

  async function checkSteamStatusOnModalOpen() {
    const box = document.getElementById('steamLocalDetectBox');
    const nameEl = document.getElementById('steamLocalPersona');
    const badgeEl = document.getElementById('steamLocalEts2Badge');
    const ptEl = document.getElementById('steamLocalPlaytimeBadge');
    const btn = document.getElementById('btnSteamLocalLogin');
    const btnText = document.getElementById('btnSteamLocalText');

    if (!window.api || !window.api.detectLocalSteam) return;

    try {
      const steam = await window.api.detectLocalSteam();
      cachedLocalSteam = steam;
      if (steam && steam.detected) {
        if (box) box.style.display = 'flex';
        if (nameEl) nameEl.textContent = `${steam.personaName || steam.accountName || 'Steam'} (${steam.steamId64})`;
        if (badgeEl) {
          badgeEl.textContent = steam.ets2Owned
            ? 'Euro Truck Simulator 2 Lisansı: Doğrulandı'
            : 'Steam hesabında ETS 2 lisansı bulunamadı!';
          badgeEl.style.color = steam.ets2Owned ? '#10B981' : '#EF4444';
        }
        if (ptEl) {
          const hrs = steam.ets2PlaytimeHours || 0;
          ptEl.textContent = steam.hasMinPlaytime
            ? `Oynama Süresi: ${hrs} saat (2+ saat şartı sağlandı)`
            : `Oynama Süresi: ${hrs} saat (en az 2 saat gerekli)`;
          ptEl.style.color = steam.hasMinPlaytime ? '#FBBF24' : '#EF4444';
        }
        if (activeAuthTab === 'register') {
          if (steam.ets2Owned && steam.hasMinPlaytime) {
            activateSteamForRegistration(steam);
            if (btnText) btnText.textContent = `Steam Onaylandı (${steam.personaName})`;
            if (btn) btn.disabled = false;
          } else {
            if (btnText) btnText.textContent = 'ETS 2 Lisansı / 2 Saat Şartı Eksik';
            if (btn) btn.disabled = true;
          }
        } else {
          if (btnText) btnText.textContent = `Steam Hesabını Doğrula (${steam.personaName || 'Aktif'})`;
          if (btn) btn.disabled = !steam.ets2Owned;
        }
      } else {
        if (box) box.style.display = 'none';
      }
    } catch (_) {
      if (box) box.style.display = 'none';
    }
  }

  function activateSteamForRegistration(steam) {
    verifiedSteamForReg = steam;
    const userField = document.getElementById('regUsername');
    if (userField && !userField.value.trim() && steam && steam.personaName) {
      userField.value = steam.personaName.replace(/[^a-zA-Z0-9._-]/g, '_').slice(0, 20);
    }
  }

  async function handleSteamLocalAction() {
    if (activeAuthTab === 'register') {
      if (!cachedLocalSteam || !cachedLocalSteam.detected) {
        await checkSteamStatusOnModalOpen();
      }
      if (cachedLocalSteam && cachedLocalSteam.ets2Owned && cachedLocalSteam.hasMinPlaytime) {
        activateSteamForRegistration(cachedLocalSteam);
        toast('Steam & ETS 2 doğrulandı! Hesap bilgilerinizi girin.');
        document.getElementById('regEmail')?.focus();
      } else {
        showAuthError('Kayıt için açık Steam istemcisi, ETS 2 lisansı ve en az 2 saat oynama süresi gerekir.');
      }
      return;
    }

    const btn = document.getElementById('btnSteamLocalLogin');
    const btnText = document.getElementById('btnSteamLocalText');
    const prev = btnText ? btnText.textContent : 'Steam Hesabını Doğrula';
    if (btn) btn.disabled = true;
    if (btnText) btnText.textContent = 'Doğrulanıyor...';

    try {
      const res = await window.api.authSteamLocal();
      if (res && res.success && res.hasAccount) {
        showAuthError(`Steam doğrulandı (${res.displayName || res.username}). Giriş yapmak için e-posta ve şifrenizi girin.`, true);
        document.getElementById('loginEmail')?.focus();
      } else if (res && res.code === 'REGISTRATION_REQUIRED') {
        switchAuthTab('register');
        if (res.steamInfo) activateSteamForRegistration(res.steamInfo);
        showAuthError('Bu Steam hesabına bağlı kayıt bulunamadı. Kullanıcı adı, e-posta ve şifre belirleyerek kayıt olun.');
        document.getElementById('regEmail')?.focus();
      } else {
        showAuthError((res && res.error) || 'Steam doğrulaması başarısız oldu.');
      }
    } catch (err) {
      showAuthError('Steam doğrulama hatası: ' + (err.message || err));
    } finally {
      if (btn) btn.disabled = false;
      if (btnText) btnText.textContent = prev;
    }
  }

  async function handleLoginSubmit(e) {
    e.preventDefault();
    const emailField = document.getElementById('loginEmail');
    const passField = document.getElementById('loginPassword');
    const btn = document.getElementById('btnLoginSubmit');
    const email = emailField ? emailField.value.trim() : '';
    const password = passField ? passField.value : '';

    if (!email || !password) {
      showAuthError('Lütfen e-posta adresinizi ve şifrenizi girin.');
      return;
    }
    if (!cachedLocalSteam || !cachedLocalSteam.detected) {
      await checkSteamStatusOnModalOpen();
    }
    if (!cachedLocalSteam || !cachedLocalSteam.detected) {
      showAuthError('Giriş yapabilmek için Steam istemciniz açık olmalıdır.');
      return;
    }

    if (btn) { btn.disabled = true; btn.textContent = 'Doğrulanıyor...'; }
    try {
      const res = await window.api.authLogin({ email, username: email, password, rememberMe: true });
      if (res && res.success && res.user) {
        currentUser = res.user;
        clearAuthInputs();
        renderAuthUI(currentUser);
        closeAuthModal();
        toast(`Hoş geldin, ${currentUser.displayName || currentUser.username}!`);
      } else {
        showAuthError((res && res.error) || 'Giriş yapılamadı. Bilgilerinizi kontrol edin.');
      }
    } catch (_) {
      showAuthError('Kimlik doğrulama servisine bağlanılamadı.');
    } finally {
      if (btn) { btn.disabled = false; btn.textContent = 'Giriş Yap'; }
    }
  }

  async function handleRegisterSubmit(e) {
    e.preventDefault();
    const username = (document.getElementById('regUsername')?.value || '').trim();
    const email = (document.getElementById('regEmail')?.value || '').trim();
    const password = document.getElementById('regPassword')?.value || '';
    const passwordConfirm = document.getElementById('regPasswordConfirm')?.value || '';
    const btn = document.getElementById('btnRegSubmit');

    if (!username || !email || !password || !passwordConfirm) {
      showAuthError('Lütfen tüm alanları eksiksiz doldurun.');
      return;
    }
    if (password !== passwordConfirm) {
      showAuthError('Girdiğiniz şifreler eşleşmiyor.');
      return;
    }
    if (!cachedLocalSteam || !cachedLocalSteam.detected) {
      await checkSteamStatusOnModalOpen();
    }
    if (!cachedLocalSteam || !cachedLocalSteam.detected) {
      showAuthError('Kayıt olabilmek için Steam istemciniz açık olmalıdır.');
      return;
    }

    if (btn) { btn.disabled = true; btn.textContent = 'Hesap Oluşturuluyor...'; }
    try {
      const res = await window.api.authRegister({
        username,
        email,
        password,
        passwordConfirm,
        steamData: verifiedSteamForReg || cachedLocalSteam || null
      });
      if (res && res.success && res.user) {
        currentUser = res.user;
        clearAuthInputs();
        renderAuthUI(currentUser);
        closeAuthModal();
        toast(`Kaydınız tamamlandı! Hoş geldin, ${currentUser.displayName || currentUser.username}!`);
      } else {
        showAuthError((res && res.error) || 'Kayıt oluşturulamadı.');
      }
    } catch (err) {
      showAuthError('Kayıt hatası: ' + (err.message || err));
    } finally {
      if (btn) { btn.disabled = false; btn.textContent = 'Hesap Oluştur'; }
    }
  }

  async function handleLogout(e) {
    if (e) { e.preventDefault(); e.stopPropagation(); }
    try {
      await window.api.authLogout();
    } catch (_) {}
    currentUser = null;
    renderAuthUI(null);
    closeAuthModal();
    toast('Oturum kapatıldı.');
  }

  window.initAuthSystem = initAuthSystem;
  window.renderAuthUI = renderAuthUI;
  window.openAuthModal = openAuthModal;
  window.closeAuthModal = closeAuthModal;
  window.switchAuthTab = switchAuthTab;
  window.handleSteamLocalAction = handleSteamLocalAction;
  window.handleLoginSubmit = handleLoginSubmit;
  window.handleRegisterSubmit = handleRegisterSubmit;
  window.handleLogout = handleLogout;
  window.escapeHtml = escapeHtml;

  document.addEventListener('DOMContentLoaded', initAuthSystem);
})();
