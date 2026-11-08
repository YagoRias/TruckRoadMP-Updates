// TruckRoadMP - Official News & Announcements Controller

const NEWS_DATA = [
    {
        id: 'release-v032',
        tag: 'GÃœNCEL SÃœRÃœM',
        title: 'TruckRoadMP v0.3.4 YayÄ±nda: Ã–zel SÃ¼rÃ¼cÃ¼ Etiketleri & CanlÄ± Ping GÃ¶stergesi!',
        snippet: 'DirectX 11 TAB menÃ¼sÃ¼nde ve 3D tÄ±r isimliklerinde serbest etiket tanÄ±mlama, dinamik renk kodlamalÄ± canlÄ± ping ve Avrupa Dedicated sunucu altyapÄ±sÄ±yla yola Ã§Ä±kÄ±n!',
        date: '8 KasÄ±m 2026',
        author: 'TruckRoad GeliÅŸtirici Ekibi',
        fullText: `
            <p>TruckRoadMP topluluÄŸunun beklediÄŸi <strong>v0.3.4 Ãœretim SÃ¼rÃ¼mÃ¼</strong> resmi olarak yayÄ±nlandÄ±!</p>
            <br>
            <p><strong>v0.3.4 ile Gelen Yenilikler & Ä°yileÅŸtirmeler:</strong></p>
            <ul style="margin-left: 20px; line-height: 1.8;">
                <li><strong>Ã–zel SÃ¼rÃ¼cÃ¼ Etiketi (Custom Driver Tag):</strong> Oyuncular artÄ±k herhangi bir VTC ÅŸartÄ± olmaksÄ±zÄ±n diledikleri etiketi (Ã¶rn: [TRMP], [KAPLAN], [V8], [TÃœRKÄ°YE]) serbestÃ§e yazabilir, istedikleri Ã¶zel rengi (Mavi, YeÅŸil, AltÄ±n, KÄ±rmÄ±zÄ±, Mor vb.) seÃ§ebilirler.</li>
                <li><strong>3D TÄ±r ÃœstÃ¼ Ä°simlikte Renkli Tag:</strong> KarÅŸÄ±dan veya arkadan yaklaÅŸan tÃ¼m sÃ¼rÃ¼cÃ¼lerin tÄ±rlarÄ± Ã¼zerinde kendi seÃ§tikleri Ã¶zel etiket, belirledikleri parlayan renkle anlÄ±k olarak gÃ¶sterilir.</li>
                <li><strong>CanlÄ± Ping & Renk KodlamasÄ±:</strong> TAB menÃ¼sÃ¼nde hem sizin hem de Ã§evrenizdeki tÃ¼m sÃ¼rÃ¼cÃ¼lerin anlÄ±k sunucu gecikmesi yeÅŸil (&lt;80ms), sarÄ± (80-140ms) ve kÄ±rmÄ±zÄ± (&gt;140ms) renklerle hassas olarak listelenir.</li>
                <li><strong>Dedicated HidenCloud Sunucu (olivia.hidencloud.com:24699):</strong> 60 Hz yÃ¼ksek tick oranlÄ±, sÄ±fÄ±r gecikmeli Dedicated sunucumuz Avrupa lokasyonunda 7/24 kesintisiz hizmet vermektedir.</li>
                <li><strong>CB Telsiz & HÄ±zlÄ± YÃ¼k DaÄŸÄ±tÄ±cÄ±:</strong> Kanal 19 Ã¼zerinden 500 metre menzilli gerÃ§ek telsiz mandal sesleri ve tek tÄ±kla konvoy yÃ¼k rotasÄ± eÅŸitleme Ã¶zellikleri devrededir.</li>
            </ul>
        `
    },
    {
        id: 'grand-convoy',
        tag: 'BÃœYÃœK ETKÄ°NLÄ°K',
        title: 'BÃ¼yÃ¼k TÃ¼rkiye & Balkanlar AÃ§Ä±lÄ±ÅŸ Konvoyu',
        snippet: 'Ä°stanbul\'dan MÃ¼nih\'e uzanan dev konvoyumuza katÄ±lÄ±n. Resmi eskort araÃ§larÄ± ve hÄ±z rehberleri eÅŸliÄŸinde yÃ¼zlerce sÃ¼rÃ¼cÃ¼ bir arada.',
        date: 'Bu Cumartesi â€¢ 21:00 TSÄ°',
        author: 'TruckRoad Etkinlik Ekibi',
        fullText: `
            <p>TruckRoadMP topluluÄŸunun aÃ§Ä±lÄ±ÅŸÄ± ÅŸerefine dÃ¼zenlediÄŸimiz ilk bÃ¼yÃ¼k uluslararasÄ± konvoy baÅŸlÄ±yor!</p>
            <br>
            <p><strong>Rota & BuluÅŸma DetaylarÄ±:</strong></p>
            <ul style="margin-left: 20px; line-height: 1.8;">
                <li><strong>BuluÅŸma NoktasÄ±:</strong> Ä°stanbul (Lojistik ParkÄ± & Otogar Ã‡evresi)</li>
                <li><strong>GÃ¼zergah:</strong> Edirne KapÄ±kule &rarr; Sofya &rarr; Belgrad &rarr; Viyana &rarr; MÃ¼nih</li>
                <li><strong>Toplam Mesafe:</strong> YaklaÅŸÄ±k 1.450 km</li>
                <li><strong>Sunucu:</strong> TruckRoad Europe #1 (Simulation)</li>
                <li><strong>Gerekli Ekipman:</strong> Tam depo yakÄ±t, hasarsÄ±z Ã§ekici ve konvoy rotasÄ±</li>
            </ul>
            <br>
            <p>Konvoy boyunca TruckRoad eskort ekibi kavÅŸaklarÄ± ve tÃ¼nelleri koordine edecektir. TÃ¼m sÃ¼rÃ¼cÃ¼lerimizi aramÄ±zda gÃ¶rmekten mutluluk duyarÄ±z!</p>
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
    if (meta) meta.innerText = `${item.date} â€¢ ${item.author}`;
    if (body) body.innerHTML = item.fullText;

    const actionContainer = document.getElementById('newsModalActionContainer');
    if (actionContainer) {
        if (newsId === 'grand-convoy') {
            actionContainer.innerHTML = `
                <button class="btn-cockpit-action" style="padding:6px 16px; font-size:12px;" onclick="handleEventRsvp('grand-convoy', 'BÃ¼yÃ¼k TÃ¼rkiye & Balkanlar AÃ§Ä±lÄ±ÅŸ Konvoyu')">
                    <svg class="inline-svg" viewBox="0 0 24 24"><path d="M14.4 6L14 4H5v17h2v-7h5.6l.4 2h7V6z"/></svg> Konvoya KatÄ±l (KayÄ±t Ol)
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
