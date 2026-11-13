"""/fix akisini yeniden yazar.

Retail ETS2/ATS konsolunda "cheat" komutu YOKTUR (oyun "unknown command"
donuyor), bu yuzden eski akis hicbir sey onarmadan "tamir edildi" mesaji
veriyordu. Yeni akis:

  1) konsol denemesi (cheat komutu olan build'ler icin, zararsiz)
  2) kayit dosyasindaki hasar degerlerinin sifirlanmasi
  3) oyuncu ESC -> Hizli Yukleme (Quick Load) ile o kaydi yukler
  4) dogrulama yalnizca oyunun telemetriye YAZDIGI hasar degerlerine bakar,
     boylece "tamir edildi" mesaji ancak gercekten onarildiginda cikar.
"""
import re, sys

path = r"D:\TruckRoadMP\client\src\gui.cpp"
with open(path, "r", encoding="utf-8", newline="") as f:
    src = f.read()

start_marker = "void GuiOverlay::TriggerVehicleRepair(NetworkClient& net) {"
end_marker = "uint32_t GuiOverlay::get_repair_cooldown_remaining_sec() const {"

i = src.index(start_marker)
j = src.index(end_marker)

new_block = r'''void GuiOverlay::TriggerVehicleRepair(NetworkClient& net) {
    const uint64_t now = GetTickCount64();

    // 1) Cooldown - two minutes between two repairs.
    if (m_last_repair_tick > 0 && (now - m_last_repair_tick) < REPAIR_COOLDOWN_MS) {
        uint32_t remaining = static_cast<uint32_t>(
            (REPAIR_COOLDOWN_MS - (now - m_last_repair_tick) + 999) / 1000);
        net.add_local_alert_chat("[TruckRoadMP] Tamir için " + std::to_string(remaining) +
                                 " saniye beklemelisiniz.");
        return;
    }

    // 2) The repair may be used at ANY time - also while driving on the road.
    VehicleTelemetryData* target = m_active_telemetry;
    float wear_before = 0.0f;
    if (target) {
        wear_before = target->wear_engine + target->wear_transmission + target->wear_cabin +
                      target->wear_chassis + target->wear_wheels + target->wear_trailer;
    }

    // 3) The retail game does NOT expose the developer "cheat" commands - the
    //    console answers "unknown command" (verified in the client log). The
    //    attempt is kept because it costs nothing and some builds do expose it.
    ConsoleCommand::get().initialize();
    if (ConsoleCommand::get().is_available()) {
        ConsoleCommand::get().enqueue("cheat repair");
        ConsoleCommand::get().enqueue("cheat repair trailer");
    }

    // 4) The real repair: the wear values in the save file are set to zero.
    //    The player loads that save again (ESC -> "Hizli Yukleme" / Quick Load)
    //    and the game restores an undamaged truck.
    const bool save_patched = SiiInjector::get().quickload_repair();

    m_repair_pending_tick = now;
    m_repair_wear_before = wear_before;
    m_last_repair_tick = now;

    if (save_patched) {
        net.add_local_system_chat("[TruckRoadMP] Kayit dosyasindaki hasar degerleri sifirlandi.");
        net.add_local_system_chat("[TruckRoadMP] Degisikligin uygulanmasi icin ESC menusunden "
                                  "'Hizli Yukleme' (Quick Load) secenegini kullanin.");
    } else {
        net.add_local_alert_chat("[TruckRoadMP] Oyun kaydi bulunamadi - hasar kayit dosyasinda "
                                  "temizlenemedi.");
        net.add_local_alert_chat("[TruckRoadMP] Aracı bir serviste (garaj) tamir ettirin.");
    }
}

/// Verifies a pending repair. The check reads the wear values that the GAME
/// writes into the telemetry (the mod never writes them itself), so the
/// "repaired" message is only shown when the game really reports an undamaged
/// truck - the old implementation cleared its own copy of the telemetry and
/// therefore always reported a success.
void GuiOverlay::update_repair_status(NetworkClient& net, const VehicleTelemetryData& telemetry) {
    if (m_repair_pending_tick == 0) return;

    const uint64_t now = GetTickCount64();
    const float wear_now = telemetry.wear_engine + telemetry.wear_transmission + telemetry.wear_cabin +
                           telemetry.wear_chassis + telemetry.wear_wheels + telemetry.wear_trailer;

    if (wear_now <= 0.001f) {
        m_repair_pending_tick = 0;
        net.add_local_system_chat("[TruckRoadMP] Aracınız başarıyla tamir edildi!");
        return;
    }

    // The player still has to load the patched save (ESC -> Quick Load).
    if ((now - m_repair_pending_tick) < 120000) {
        return;
    }

    m_repair_pending_tick = 0;
    net.add_local_alert_chat("[TruckRoadMP] Tamir uygulanmadi: ESC menusunden 'Hizli Yukleme' "
                              "(Quick Load) ile tekrar deneyin.");
}

'''

src = src[:i] + new_block + src[j:]

with open(path, "w", encoding="utf-8", newline="") as f:
    f.write(src)

print("tamir akisi yeniden yazildi")
