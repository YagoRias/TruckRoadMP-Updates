"""Launcher istatistik panelini gunceller:

- "TOPLAM OYNAMA" (toplam oynama suresi) ve "TOPLAM MESAFE" hucreleri eklenir.
- Mesafe degerleri km altinda metre, kisa mesafede ondalik gosterilir.
- Etiketler data-i18n ile cevrilebilir hale gelir.
- OYNA butonunda uzun "ignition" sesi yerine kisa ve kisisik bir tik sesi kullanilir.

Hem Rust launcher (src/) hem Electron launcher (launcher-gui/src/) icin calisir.
"""
import io, os, sys

ROOTS = [r"D:\TruckRoadMP\src", r"D:\TruckRoadMP\launcher-gui\src"]

HTML_OLD = """        <div class="trip-stats-grid">
          <div class="trip-stat-cell">
            <span class="stat-meta">BUG\u00dcN OYNAMA</span>
            <span class="stat-num" id="statTodayPlay">0 dk</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta">BU HAFTA</span>
            <span class="stat-num" id="statWeekPlay">0 dk</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta">BU AY</span>
            <span class="stat-num" id="statMonthPlay">0 dk</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta">AYLIK TOPLAM</span>
            <span class="stat-num highlight-cyan" id="statMonthDistanceKm">0 km</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta">BU OTURUM</span>
            <span class="stat-num highlight-gold" id="statSessionDistanceKm">0 km</span>
          </div>
        </div>
"""

HTML_NEW = """        <div class="trip-stats-grid">
          <div class="trip-stat-cell">
            <span class="stat-meta" data-i18n="stat_today">BUG\u00dcN OYNAMA</span>
            <span class="stat-num" id="statTodayPlay">0 dk</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta" data-i18n="stat_week">BU HAFTA</span>
            <span class="stat-num" id="statWeekPlay">0 dk</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta" data-i18n="stat_month">BU AY</span>
            <span class="stat-num" id="statMonthPlay">0 dk</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta" data-i18n="stat_total_play">TOPLAM OYNAMA</span>
            <span class="stat-num highlight-cyan" id="statTotalPlay">0 dk</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta" data-i18n="stat_month_km">AYLIK MESAFE</span>
            <span class="stat-num highlight-cyan" id="statMonthDistanceKm">0 km</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta" data-i18n="stat_total_km_all">TOPLAM MESAFE</span>
            <span class="stat-num highlight-cyan" id="statTotalDistanceKm">0 km</span>
          </div>
          <div class="trip-stat-divider"></div>
          <div class="trip-stat-cell">
            <span class="stat-meta" data-i18n="stat_session">BU OTURUM</span>
            <span class="stat-num highlight-gold" id="statSessionDistanceKm">0 km</span>
          </div>
        </div>
"""

JS_OLD = """function updateDriverStatsUI(stats) {
    if (!stats) return;

    const todayEl = document.getElementById('statTodayPlay');
    const weekEl = document.getElementById('statWeekPlay');
    const monthEl = document.getElementById('statMonthPlay');
    const monthKmEl = document.getElementById('statMonthDistanceKm');
    const sessionKmEl = document.getElementById('statSessionDistanceKm');
    const statusDot = document.getElementById('tripStatusDot');
    const statusLabel = document.getElementById('tripStatusLabel');

    if (todayEl) todayEl.innerText = formatPlaytime(stats.todaySeconds);
    if (weekEl) weekEl.innerText = formatPlaytime(stats.weekSeconds);
    if (monthEl) monthEl.innerText = formatPlaytime(stats.monthSeconds);

    // Aylık toplam mesafe
    const monthKm = (stats.monthDistanceKm !== undefined) ? stats.monthDistanceKm : (stats.totalDistanceKm || 0);
    if (monthKmEl) {
        const displayMonth = (monthKm > 0 && monthKm < 10) ? (Math.round(monthKm * 10) / 10).toFixed(1) : Math.round(monthKm).toLocaleString('tr-TR');
        monthKmEl.innerText = displayMonth + ' km';
    }

    // Bu oturumda (oyunu açıp kapatmada) yapılan mesafe
    const sessionKm = stats.sessionDistanceKm || 0;
    if (sessionKmEl) {
        const displayVal = (sessionKm > 0 && sessionKm < 10) ? (Math.round(sessionKm * 10) / 10).toFixed(1) : Math.round(sessionKm).toLocaleString('tr-TR');
        sessionKmEl.innerText = displayVal + ' km';
    }
"""

JS_NEW = """// Mesafe gosterimi: 1 km altinda metre, kisa mesafede ondalik km.
function formatDistance(km) {
    const v = Number(km) || 0;
    if (v > 0 && v < 1) {
        return Math.round(v * 1000).toLocaleString('tr-TR') + ' m';
    }
    if (v > 0 && v < 100) {
        return (Math.round(v * 10) / 10).toLocaleString('tr-TR') + ' km';
    }
    return Math.round(v).toLocaleString('tr-TR') + ' km';
}

function updateDriverStatsUI(stats) {
    if (!stats) return;

    const todayEl = document.getElementById('statTodayPlay');
    const weekEl = document.getElementById('statWeekPlay');
    const monthEl = document.getElementById('statMonthPlay');
    const totalPlayEl = document.getElementById('statTotalPlay');
    const monthKmEl = document.getElementById('statMonthDistanceKm');
    const totalKmEl = document.getElementById('statTotalDistanceKm');
    const sessionKmEl = document.getElementById('statSessionDistanceKm');
    const statusDot = document.getElementById('tripStatusDot');
    const statusLabel = document.getElementById('tripStatusLabel');

    if (todayEl) todayEl.innerText = formatPlaytime(stats.todaySeconds);
    if (weekEl) weekEl.innerText = formatPlaytime(stats.weekSeconds);
    if (monthEl) monthEl.innerText = formatPlaytime(stats.monthSeconds);
    // Toplam oynama suresi (hicbir zaman sifirlanmaz)
    if (totalPlayEl) totalPlayEl.innerText = formatPlaytime(stats.totalSeconds || 0);

    // Aylık mesafe
    const monthKm = (stats.monthDistanceKm !== undefined) ? stats.monthDistanceKm : (stats.totalDistanceKm || 0);
    if (monthKmEl) monthKmEl.innerText = formatDistance(monthKm);

    // Toplam mesafe (tum zamanlar)
    if (totalKmEl) totalKmEl.innerText = formatDistance(stats.totalDistanceKm || 0);

    // Bu oturumda (oyunu açıp kapatmada) yapılan mesafe
    if (sessionKmEl) sessionKmEl.innerText = formatDistance(stats.sessionDistanceKm || 0);
"""

I18N_TR_OLD = """        stat_today: 'BUG\u00dcN OYNAMA',
        stat_week: 'BU HAFTA',
        stat_month: 'BU AY',
        stat_total_km: 'AYLIK TOPLAM',
        stat_session: 'BU OTURUM',"""
I18N_TR_NEW = """        stat_today: 'BUG\u00dcN OYNAMA',
        stat_week: 'BU HAFTA',
        stat_month: 'BU AY',
        stat_total_play: 'TOPLAM OYNAMA',
        stat_total_km: 'AYLIK MESAFE',
        stat_month_km: 'AYLIK MESAFE',
        stat_total_km_all: 'TOPLAM MESAFE',
        stat_session: 'BU OTURUM',"""

I18N_EN_OLD = """        stat_today: 'PLAYTIME TODAY',
        stat_week: 'THIS WEEK',
        stat_month: 'THIS MONTH',
        stat_total_km: 'MONTHLY TOTAL',
        stat_session: 'THIS SESSION',"""
I18N_EN_NEW = """        stat_today: 'PLAYTIME TODAY',
        stat_week: 'THIS WEEK',
        stat_month: 'THIS MONTH',
        stat_total_play: 'TOTAL PLAYTIME',
        stat_total_km: 'MONTHLY DISTANCE',
        stat_month_km: 'MONTHLY DISTANCE',
        stat_total_km_all: 'TOTAL DISTANCE',
        stat_session: 'THIS SESSION',"""

AUDIO_OLD = """    playIgnition() {"""
AUDIO_NEW = """    // "OYNA" butonu: kisa ve kisisik bir tik sesi (uzun marş sesi kullanilmaz).
    playStart() {
        if (!this.enabled) return;
        if (this.playBuffer('click', 0.22)) return;

        try {
            const a = new Audio(this.soundPaths.click);
            a.volume = 0.22;
            a.play().catch(() => {});
        } catch (_) {}
    }

    playIgnition() {"""

PLAY_OLD = """        if (window.soundFX && window.soundFX.playIgnition) {
            window.soundFX.playIgnition();
        } else {
            window.soundFX.playAirBrake();
        }"""
PLAY_NEW = """        // OYNA: kisa ve kisisik tik sesi (eski "ignition" sesi kaldirildi).
        if (window.soundFX && window.soundFX.playStart) {
            window.soundFX.playStart();
        } else if (window.soundFX && window.soundFX.playClick) {
            window.soundFX.playClick();
        }"""


def patch(path, pairs, required=True):
    with io.open(path, "r", encoding="utf-8", newline="") as f:
        data = f.read()
    # Dosyanin satir sonu stiline gore desenleri uyarla (LF / CRLF).
    crlf = "\r\n" in data
    def conv(t):
        return t.replace("\n", "\r\n") if crlf else t
    changed = False
    for old, new in pairs:
        o, n = conv(old), conv(new)
        if o in data:
            data = data.replace(o, n, 1)
            changed = True
        elif required:
            print("  ! bulunamadi: %s (%s)" % (old.splitlines()[0][:60], os.path.basename(path)))
    if changed:
        with io.open(path, "w", encoding="utf-8", newline="") as f:
            f.write(data)
    return changed


for root in ROOTS:
    print("== %s ==" % root)
    patch(os.path.join(root, "index.html"), [(HTML_OLD, HTML_NEW)])
    patch(os.path.join(root, "js", "app.js"), [(JS_OLD, JS_NEW), (PLAY_OLD, PLAY_NEW)])
    patch(os.path.join(root, "js", "i18n.js"), [(I18N_TR_OLD, I18N_TR_NEW), (I18N_EN_OLD, I18N_EN_NEW)])
    patch(os.path.join(root, "js", "audio.js"), [(AUDIO_OLD, AUDIO_NEW)])

print("bitti")
