// TruckRoadMP - Official News & Announcements Controller

const NEWS_DATA = [
    {
        id: 'alpha-launch',
        tag: 'YENİ SÜRÜM',
        title: 'TruckRoadMP v0.2.0 Beta - Türkiye & Avrupa Yayında!',
        snippet: '60 Hz ultra yüksek hızlı E-Spor sunucu motoru, kesintisiz ProMods 2.70 haritası ve Türkiye özel konvoy altyapısıyla yola çıkmaya hazır mısınız?',
        date: '6 Kasım 2026',
        author: 'TruckRoad Geliştirici Ekibi',
        fullText: `
            <p>Aylardır üzerinde titizlikle çalıştığımız bağımsız çok oyunculu platformumuz <strong>TruckRoadMP</strong>'nin v0.2.0 Beta sürümünü duyurmaktan büyük mutluluk duyuyoruz!</p>
            <br>
            <p><strong>TruckRoadMP Neler Getiriyor?</strong></p>
            <ul style="margin-left: 20px; line-height: 1.8;">
                <li><strong>60 Hz E-Spor Seviyesi Yüksek Tick Senkronizasyonu (16.6ms):</strong> SCS Telemetry SDK üzerinden doğrudan okunan 60 Hz veri akışı ile tırlarda senkronizasyon kayması, sıçrama veya gecikme kesinlikle yaşanmaz; 60 FPS monitör yenileme hızıyla birebir senkronize çalışır.</li>
                <li><strong>Gelişmiş Alan Bölümleme (500m Grid AOI):</strong> Sunucumuz haritayı 500 metrelik dinamik hücrelere böler; sadece yakınınızdaki araçlar yüksek öncelikle senkronize edilir.</li>
                <li><strong>DirectX 11 Entegre Arayüz:</strong> Oyundan çıkmadan TAB tuşu ile çevredeki sürücüleri görebilir, mesafe ve hızlarını takip edebilir, canlı sohbet yapabilirsiniz.</li>
                <li><strong>Tam ProMods & DLC Uyumu:</strong> Avrupa ve Türkiye harita paketleri ile %100 uyumluluk.</li>
            </ul>
        `
    },
    {
        id: 'grand-convoy',
        tag: 'BÜYÜK ETKİNLİK',
        title: 'Büyük Türkiye & Balkanlar Açılış Konvoyu',
        snippet: 'İstanbul\'dan Münih\'e uzanan dev konvoyumuza katılın. Resmi eskort araçları ve hız rehberleri eşliğinde yüzlerce sürücü bir arada.',
        date: 'Bu Cumartesi • 21:00 TSİ',
        author: 'TruckRoad Etkinlik Ekibi',
        fullText: `
            <p>TruckRoadMP topluluğunun açılışı şerefine düzenlediğimiz ilk büyük uluslararası konvoy başlıyor!</p>
            <br>
            <p><strong>Rota & Buluşma Detayları:</strong></p>
            <ul style="margin-left: 20px; line-height: 1.8;">
                <li><strong>Buluşma Noktası:</strong> İstanbul (Lojistik Parkı & Otogar Çevresi)</li>
                <li><strong>Güzergah:</strong> Edirne Kapıkule &rarr; Sofya &rarr; Belgrad &rarr; Viyana &rarr; Münih</li>
                <li><strong>Toplam Mesafe:</strong> Yaklaşık 1.450 km</li>
                <li><strong>Sunucu:</strong> TruckRoad Europe #1 (Simulation)</li>
                <li><strong>Gerekli Ekipman:</strong> Tam depo yakıt, hasarsız çekici ve konvoy rotası</li>
            </ul>
            <br>
            <p>Konvoy boyunca TruckRoad eskort ekibi kavşakları ve tünelleri koordine edecektir. Tüm sürücülerimizi aramızda görmekten mutluluk duyarız!</p>
        `
    }
];

function openNewsModal(newsId) {
    if (window.soundFX && window.soundFX.playClick) {
        window.soundFX.playClick();
    }
    const item = NEWS_DATA.find(n => n.id === newsId);
    if (!item) return;

    const modal = document.getElementById('newsModal');
    const title = document.getElementById('newsModalTitle');
    const meta = document.getElementById('newsModalMeta');
    const body = document.getElementById('newsModalBody');

    if (title) title.innerText = item.title;
    if (meta) meta.innerText = `${item.date} • ${item.author}`;
    if (body) body.innerHTML = item.fullText;

    const actionContainer = document.getElementById('newsModalActionContainer');
    if (actionContainer) {
        if (newsId === 'grand-convoy') {
            actionContainer.innerHTML = `
                <button class="btn-cockpit-action" style="padding:6px 16px; font-size:12px;" onclick="handleEventRsvp('grand-convoy', 'Büyük Türkiye & Balkanlar Açılış Konvoyu')">
                    <svg class="inline-svg" viewBox="0 0 24 24"><path d="M14.4 6L14 4H5v17h2v-7h5.6l.4 2h7V6z"/></svg> Konvoya Katıl (Kayıt Ol)
                </button>
            `;
        } else {
            actionContainer.innerHTML = '';
        }
    }

    if (modal) modal.classList.add('active');
}

function closeNewsModal() {
    if (window.soundFX && window.soundFX.playClick) {
        window.soundFX.playClick();
    }
    const modal = document.getElementById('newsModal');
    if (modal) modal.classList.remove('active');
}

function renderNewsCards(containerId) {
    // Dynamic cards already structured in index.html with rich templates
}
