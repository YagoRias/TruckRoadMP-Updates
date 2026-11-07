// TruckRoadMP Dynamic Theme Manager (Dark & Light)

window.setTheme = function(theme, notify = true) {
    const validTheme = (theme === 'light') ? 'light' : 'dark';
    localStorage.setItem('tr_theme', validTheme);

    if (validTheme === 'light') {
        document.documentElement.setAttribute('data-theme', 'light');
        document.body.classList.add('theme-light');
        document.body.classList.remove('theme-dark');
    } else {
        document.documentElement.setAttribute('data-theme', 'dark');
        document.body.classList.add('theme-dark');
        document.body.classList.remove('theme-light');
    }

    const sel = document.getElementById('selectTheme');
    if (sel && sel.value !== validTheme) {
        sel.value = validTheme;
    }

    if (window.api && window.api.saveAppConfig) {
        window.api.saveAppConfig({ theme: validTheme }).catch(() => {});
    }

    if (notify && typeof showToast === 'function') {
        const isEn = typeof window.getCurrentLanguage === 'function' && window.getCurrentLanguage() === 'en';
        const msg = validTheme === 'light' 
            ? (isEn ? 'Theme changed: Light' : 'Tema değiştirildi: Açık') 
            : (isEn ? 'Theme changed: Dark' : 'Tema değiştirildi: Karanlık');
        showToast(msg);
    }
};

window.getCurrentTheme = function() {
    return localStorage.getItem('tr_theme') || 'dark';
};

document.addEventListener('DOMContentLoaded', () => {
    const savedTheme = localStorage.getItem('tr_theme') || 'dark';
    window.setTheme(savedTheme, false);
});
