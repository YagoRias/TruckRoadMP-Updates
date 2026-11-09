// TruckRoadMP - Official News & Announcements Controller

const NEWS_DATA = [
    {
        id: 'release-v032',
        tag: 'GÃƒÅ“NCEL SÃƒÅ“RÃƒÅ“M',
        title: 'TruckRoadMP v0.3.5 YayÃ„Â±nda: Ãƒâ€“zel SÃƒÂ¼rÃƒÂ¼cÃƒÂ¼ Etiketleri & CanlÃ„Â± Ping GÃƒÂ¶stergesi!',
        snippet: 'DirectX 11 TAB menÃƒÂ¼sÃƒÂ¼nde ve 3D tÃ„Â±r isimliklerinde serbest etiket tanÃ„Â±mlama, dinamik renk kodlamalÃ„Â± canlÃ„Â± ping ve Avrupa Dedicated sunucu altyapÃ„Â±sÃ„Â±yla yola ÃƒÂ§Ã„Â±kÃ„Â±n!',
        date: '8 KasÃ„Â±m 2026',
        author: 'TruckRoad GeliÃ…Å¸tirici Ekibi',
        fullText: `
            <p>TruckRoadMP topluluÃ„Å¸unun beklediÃ„Å¸i <strong>v0.3.5 ÃƒÅ“retim SÃƒÂ¼rÃƒÂ¼mÃƒÂ¼</strong> resmi olarak yayÃ„Â±nlandÃ„Â±!</p>
            <br>
            <p><strong>v0.3.5 ile Gelen Yenilikler & Ã„Â°yileÃ…Å¸tirmeler:</strong></p>
            <ul style="margin-left: 20px; line-height: 1.8;">
                <li><strong>Ãƒâ€“zel SÃƒÂ¼rÃƒÂ¼cÃƒÂ¼ Etiketi (Custom Driver Tag):</strong> Oyuncular artÃ„Â±k herhangi bir VTC Ã…Å¸artÃ„Â± olmaksÃ„Â±zÃ„Â±n diledikleri etiketi (ÃƒÂ¶rn: [TRMP], [KAPLAN], [V8], [TÃƒÅ“RKÃ„Â°YE]) serbestÃƒÂ§e yazabilir, istedikleri ÃƒÂ¶zel rengi (Mavi, YeÃ…Å¸il, AltÃ„Â±n, KÃ„Â±rmÃ„Â±zÃ„Â±, Mor vb.) seÃƒÂ§ebilirler.</li>
                <li><strong>3D TÃ„Â±r ÃƒÅ“stÃƒÂ¼ Ã„Â°simlikte Renkli Tag:</strong> KarÃ…Å¸Ã„Â±dan veya arkadan yaklaÃ…Å¸an tÃƒÂ¼m sÃƒÂ¼rÃƒÂ¼cÃƒÂ¼lerin tÃ„Â±rlarÃ„Â± ÃƒÂ¼zerinde kendi seÃƒÂ§tikleri ÃƒÂ¶zel etiket, belirledikleri parlayan renkle anlÃ„Â±k olarak gÃƒÂ¶sterilir.</li>
                <li><strong>CanlÃ„Â± Ping & Renk KodlamasÃ„Â±:</strong> TAB menÃƒÂ¼sÃƒÂ¼nde hem sizin hem de ÃƒÂ§evrenizdeki tÃƒÂ¼m sÃƒÂ¼rÃƒÂ¼cÃƒÂ¼lerin anlÃ„Â±k sunucu gecikmesi yeÃ…Å¸il (&lt;80ms), sarÃ„Â± (80-140ms) ve kÃ„Â±rmÃ„Â±zÃ„Â± (&gt;140ms) renklerle hassas olarak listelenir.</li>
                <li><strong>Dedicated HidenCloud Sunucu (olivia.hidencloud.com:24699):</strong> 60 Hz yÃƒÂ¼ksek tick oranlÃ„Â±, sÃ„Â±fÃ„Â±r gecikmeli Dedicated sunucumuz Avrupa lokasyonunda 7/24 kesintisiz hizmet vermektedir.</li>
                <li><strong>CB Telsiz & HÃ„Â±zlÃ„Â± YÃƒÂ¼k DaÃ„Å¸Ã„Â±tÃ„Â±cÃ„Â±:</strong> Kanal 19 ÃƒÂ¼zerinden 500 metre menzilli gerÃƒÂ§ek telsiz mandal sesleri ve tek tÃ„Â±kla konvoy yÃƒÂ¼k rotasÃ„Â± eÃ…Å¸itleme ÃƒÂ¶zellikleri devrededir.</li>
            </ul>
        `
    },
    {
        id: 'grand-convoy',
        tag: 'BÃƒÅ“YÃƒÅ“K ETKÃ„Â°NLÃ„Â°K',
        title: 'BÃƒÂ¼yÃƒÂ¼k TÃƒÂ¼rkiye & Balkanlar AÃƒÂ§Ã„Â±lÃ„Â±Ã…Å¸ Konvoyu',
        snippet: 'Ã„Â°stanbul\'dan MÃƒÂ¼nih\'e uzanan dev konvoyumuza katÃ„Â±lÃ„Â±n. Resmi eskort araÃƒÂ§larÃ„Â± ve hÃ„Â±z rehberleri eÃ…Å¸liÃ„Å¸inde yÃƒÂ¼zlerce sÃƒÂ¼rÃƒÂ¼cÃƒÂ¼ bir arada.',
        date: 'Bu Cumartesi Ã¢â‚¬Â¢ 21:00 TSÃ„Â°',
        author: 'TruckRoad Etkinlik Ekibi',
        fullText: `
            <p>TruckRoadMP topluluÃ„Å¸unun aÃƒÂ§Ã„Â±lÃ„Â±Ã…Å¸Ã„Â± Ã…Å¸erefine dÃƒÂ¼zenlediÃ„Å¸imiz ilk bÃƒÂ¼yÃƒÂ¼k uluslararasÃ„Â± konvoy baÃ…Å¸lÃ„Â±yor!</p>
            <br>
            <p><strong>Rota & BuluÃ…Å¸ma DetaylarÃ„Â±:</strong></p>
            <ul style="margin-left: 20px; line-height: 1.8;">
                <li><strong>BuluÃ…Å¸ma NoktasÃ„Â±:</strong> Ã„Â°stanbul (Lojistik ParkÃ„Â± & Otogar Ãƒâ€¡evresi)</li>
                <li><strong>GÃƒÂ¼zergah:</strong> Edirne KapÃ„Â±kule &rarr; Sofya &rarr; Belgrad &rarr; Viyana &rarr; MÃƒÂ¼nih</li>
                <li><strong>Toplam Mesafe:</strong> YaklaÃ…Å¸Ã„Â±k 1.450 km</li>
                <li><strong>Sunucu:</strong> TruckRoad Europe #1 (Simulation)</li>
                <li><strong>Gerekli Ekipman:</strong> Tam depo yakÃ„Â±t, hasarsÃ„Â±z ÃƒÂ§ekici ve konvoy rotasÃ„Â±</li>
            </ul>
            <br>
            <p>Konvoy boyunca TruckRoad eskort ekibi kavÃ…Å¸aklarÃ„Â± ve tÃƒÂ¼nelleri koordine edecektir. TÃƒÂ¼m sÃƒÂ¼rÃƒÂ¼cÃƒÂ¼lerimizi aramÃ„Â±zda gÃƒÂ¶rmekten mutluluk duyarÃ„Â±z!</p>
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
    if (meta) meta.innerText = `${item.date} Ã¢â‚¬Â¢ ${item.author}`;
    if (body) body.innerHTML = item.fullText;

    const actionContainer = document.getElementById('newsModalActionContainer');
    if (actionContainer) {
        if (newsId === 'grand-convoy') {
            actionContainer.innerHTML = `
                <button class="btn-cockpit-action" style="padding:6px 16px; font-size:12px;" onclick="handleEventRsvp('grand-convoy', 'BÃƒÂ¼yÃƒÂ¼k TÃƒÂ¼rkiye & Balkanlar AÃƒÂ§Ã„Â±lÃ„Â±Ã…Å¸ Konvoyu')">
                    <svg class="inline-svg" viewBox="0 0 24 24"><path d="M14.4 6L14 4H5v17h2v-7h5.6l.4 2h7V6z"/></svg> Konvoya KatÃ„Â±l (KayÃ„Â±t Ol)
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
