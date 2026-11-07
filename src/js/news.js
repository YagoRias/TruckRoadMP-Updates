// TruckRoadMP - Official News & Announcements Controller

const NEWS_DATA = [
    {
        id: 'release-v032',
        tag: 'GÜNCEL SÜRÜM',
        title: 'TruckRoadMP v0.3.2 Yayında: Özel Sürücü Etiketleri & Canlı Ping Göstergesi!',
        snippet: 'DirectX 11 TAB menüsünde ve 3D tır isimliklerinde serbest etiket tanımlama, dinamik renk kodlamalı canlı ping ve Avrupa Dedicated sunucu altyapısıyla yola çıkın!',
        date: '8 Kasım 2026',
        author: 'TruckRoad Geliştirici Ekibi',
        fullText: `
            <p>TruckRoadMP topluluğunun beklediği <strong>v0.3.2 Üretim Sürümü</strong> resmi olarak yayınlandı!</p>
            <br>
            <p><strong>v0.3.2 ile Gelen Yenilikler & İyileştirmeler:</strong></p>
            <ul style="margin-left: 20px; line-height: 1.8;">
                <li><strong>Özel Sürücü Etiketi (Custom Driver Tag):</strong> Oyuncular artık herhangi bir VTC şartı olmaksızın diledikleri etiketi (örn: [TRMP], [KAPLAN], [V8], [TÜRKİYE]) serbestçe yazabilir, istedikleri özel rengi (Mavi, Yeşil, Altın, Kırmızı, Mor vb.) seçebilirler.</li>
                <li><strong>3D Tır Üstü İsimlikte Renkli Tag:</strong> Karşıdan veya arkadan yaklaşan tüm sürücülerin tırları üzerinde kendi seçtikleri özel etiket, belirledikleri parlayan renkle anlık olarak gösterilir.</li>
                <li><strong>Canlı Ping & Renk Kodlaması:</strong> TAB menüsünde hem sizin hem de çevrenizdeki tüm sürücülerin anlık sunucu gecikmesi yeşil (&lt;80ms), sarı (80-140ms) ve kırmızı (&gt;140ms) renklerle hassas olarak listelenir.</li>
                <li><strong>Dedicated HidenCloud Sunucu (olivia.hidencloud.com:24699):</strong> 60 Hz yüksek tick oranlı, sıfır gecikmeli Dedicated sunucumuz Avrupa lokasyonunda 7/24 kesintisiz hizmet vermektedir.</li>
                <li><strong>CB Telsiz & Hızlı Yük Dağıtıcı:</strong> Kanal 19 üzerinden 500 metre menzilli gerçek telsiz mandal sesleri ve tek tıkla konvoy yük rotası eşitleme özellikleri devrededir.</li>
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
