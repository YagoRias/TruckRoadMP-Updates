"""Hiz sinirini oturum basinda yeniden uygular ve gorsel uyari ekler.

- Oyun motoru hiz sinirlayici degerini arac olusturulurken okuyor; bu yuzden
  deger her oturum basinda tekrar gonderilir.
- Limit asildiginda HUD'da kirmizi uyari + periyodik sohbet mesaji gosterilir.
"""
import sys

# ---------------------------------------------------------------- hook.cpp
hook = r"D:\TruckRoadMP\client\src\hook.cpp"
with open(hook, "r", encoding="utf-8", newline="") as f:
    s = f.read()

anchor = """        s_ghost_until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        HookLog("Entered active drive mode: cabin camera switch scheduled.");
"""

addition = """        s_ghost_until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        HookLog("Entered active drive mode: cabin camera switch scheduled.");

        // The engine reads the speed limiter when the truck is created, so the
        // server-authoritative limit is applied again for every new session.
        {
            char limit_buf[64];
            snprintf(limit_buf, sizeof(limit_buf), "uset g_truck_speed_limit \\"%.0f\\"",
                     TRUCKROAD_SPEED_LIMIT_KPH);
            ConsoleCommand::get().enqueue(limit_buf);
            ConsoleCommand::get().enqueue("uset g_use_speed_limiter \\"1\\"");
            ConsoleCommand::get().enqueue("uset g_hud_speed_limit \\"1\\"");
            HookLog(std::string("Speed limiter re-applied for the new session: ") + limit_buf);
        }
"""

if anchor not in s:
    print("UYARI: hook anchor bulunamadi")
    sys.exit(1)
s = s.replace(anchor, addition, 1)

with open(hook, "w", encoding="utf-8", newline="") as f:
    f.write(s)
print("hook.cpp: oturum basinda hiz siniri yeniden uygulaniyor")

# ---------------------------------------------------------------- gui.cpp
gui = r"D:\TruckRoadMP\client\src\gui.cpp"
with open(gui, "r", encoding="utf-8", newline="") as f:
    g = f.read()

anchor2 = """        if (telemetry.speed_kph > TRUCKROAD_SPEED_LIMIT_KPH + 1.0f) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.95f, 0.24f, 0.24f, 1.0f), "! %s !",
                               loc("HIZ LIMITI", "SPEED LIMIT"));
        }
"""

addition2 = """        if (telemetry.speed_kph > TRUCKROAD_SPEED_LIMIT_KPH + 1.0f) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.95f, 0.24f, 0.24f, 1.0f), "! %s !",
                               loc("HIZ LIMITI", "SPEED LIMIT"));

            // The driver is warned in the chat as well - the server kicks a
            // player that stays above the limit.
            static auto s_last_limit_warning = std::chrono::steady_clock::now();
            auto now_warn = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::seconds>(now_warn - s_last_limit_warning).count() >= 15) {
                s_last_limit_warning = now_warn;
                net.add_local_alert_chat("[TruckRoadMP] Hız limiti aşıldı (130 km/h). Sunucu hız ihlalini tespit ederse geri çeker.");
            }
        }
"""

if anchor2 not in g:
    print("UYARI: gui anchor bulunamadi")
    sys.exit(1)
g = g.replace(anchor2, addition2, 1)

with open(gui, "w", encoding="utf-8", newline="") as f:
    f.write(g)
print("gui.cpp: hiz limiti uyarisi eklendi")
