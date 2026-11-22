#include "lobby_ui.hpp"
#include "hook.hpp"
#include "net_client.hpp"
#include "telemetry.hpp"

#include <ws2tcpip.h>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <unordered_set>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"

namespace TruckRoad {
namespace lobby {

namespace {

// Brand Palette — TruckRoadMP Original Dark Carbon + Warm Amber-Orange
constexpr ImU32 kColCarbonBg       = IM_COL32(11, 13, 17, 255);    // #0B0D11
constexpr ImU32 kColGlassPanel     = IM_COL32(14, 18, 25, 230);    // #0E1219 ~90%
constexpr ImU32 kColCardSurface    = IM_COL32(26, 32, 44, 224);    // #1A202C ~88%
constexpr ImU32 kColCardHover      = IM_COL32(34, 42, 58, 240);
constexpr ImU32 kColBorderSubtle   = IM_COL32(255, 255, 255, 22);  // rgba(255,255,255,0.08)
constexpr ImU32 kColBorderAmber    = IM_COL32(245, 158, 11, 185);  // #F59E0B
constexpr ImU32 kColAmber          = IM_COL32(245, 158, 11, 255);  // #F59E0B
constexpr ImU32 kColOrange         = IM_COL32(234, 88, 12, 255);   // #EA580C
constexpr ImU32 kColAmberLight     = IM_COL32(251, 191, 36, 255);  // #FBBF24
constexpr ImU32 kColEmerald        = IM_COL32(16, 185, 129, 255);  // #10B981
constexpr ImU32 kColCoral          = IM_COL32(239, 68, 68, 255);   // #EF4444
constexpr ImU32 kColTextPrimary    = IM_COL32(248, 250, 252, 255); // #F8FAFC
constexpr ImU32 kColTextSecondary  = IM_COL32(178, 190, 206, 255);
constexpr ImU32 kColTextMuted      = IM_COL32(120, 134, 154, 255);

std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool HasImageExtension(const std::string& filename) {
    const std::string low = ToLowerAscii(filename);
    auto ends_with = [&](const char* ext) {
        const size_t n = std::strlen(ext);
        return low.size() >= n && low.compare(low.size() - n, n, ext) == 0;
    };
    return ends_with(".jpg") || ends_with(".jpeg") || ends_with(".png");
}

std::string StripExtension(const std::string& filename) {
    size_t dot = filename.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return filename;
    return filename.substr(0, dot);
}

std::string GetDllDirectory() {
    HMODULE self_mod = nullptr;
    if (GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(&GetDllDirectory), &self_mod) && self_mod) {
        char dll_path[MAX_PATH] = {0};
        if (GetModuleFileNameA(self_mod, dll_path, MAX_PATH) > 0) {
            std::string full(dll_path);
            size_t slash = full.find_last_of("\\/");
            if (slash != std::string::npos) {
                return full.substr(0, slash);
            }
        }
    }
    return "";
}

std::string GetAppDataLauncherDir() {
    char appData[MAX_PATH] = {0};
    if (GetEnvironmentVariableA("APPDATA", appData, sizeof(appData)) > 0 && appData[0] != '\0') {
        std::string dir = std::string(appData) + "\\truckroad-launcher";
        CreateDirectoryA(dir.c_str(), nullptr);
        return dir;
    }
    return "";
}

bool IsDevLocalServerEnabled() {
    char buf[32] = {0};
    if (GetEnvironmentVariableA("TRMP_DEV_MODE", buf, sizeof(buf)) > 0 && std::string(buf) == "1") {
        return true;
    }
    buf[0] = '\0';
    if (GetEnvironmentVariableA("TRMP_LOCAL_SERVER", buf, sizeof(buf)) > 0 && std::string(buf) == "1") {
        return true;
    }
    return false;
}

bool IsAmericanTruckSimulatorExe() {
    char exe_path[MAX_PATH] = {0};
    if (GetModuleFileNameA(nullptr, exe_path, MAX_PATH) > 0) {
        const std::string low = ToLowerAscii(exe_path);
        if (low.find("amtrucks.exe") != std::string::npos) {
            return true;
        }
    }
    return false;
}

int BackgroundSortPriority(bool is_ats, const std::string& lower_id) {
    if (is_ats) {
        if (lower_id.find("ats_highway_dusk") != std::string::npos) return 0;
        if (lower_id.find("ats_") != std::string::npos || lower_id.find("ats") != std::string::npos) return 1;
        if (lower_id.find("ets2") != std::string::npos) return 3;
        return 2;
    }
    // ETS 2: European trucks first (ets2_sunset -> ets2_convoy_night -> other ets2 -> other -> ats)
    if (lower_id.find("ets2_sunset") != std::string::npos) return 0;
    if (lower_id.find("ets2_convoy") != std::string::npos) return 1;
    if (lower_id.find("ets2") != std::string::npos) return 2;
    if (lower_id.find("ats") != std::string::npos) return 4;
    return 3;
}

uint64_t EpochNowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

void PushOptionalFont(ImFont* font) {
    if (font) ImGui::PushFont(font);
}

void PopOptionalFont(ImFont* font) {
    if (font) ImGui::PopFont();
}

/// Draws the right-side driver counter block of a server card:
/// a LARGE "X / 128" value (hero font in bright amber when the server is live —
/// muted grey when the card is secondary/offline), a small dim caption line
/// ("sürücü çevrimiçi" + ping, or "Çevrimdışı") and an emerald -> amber -> coral
/// capacity bar directly underneath the counter.
void DrawDriverCounterBlock(ImDrawList* draw,
                            const LobbyFonts& fonts,
                            uint32_t players_online,
                            uint32_t max_players,
                            uint32_t ping_ms,
                            bool live,
                            bool is_english,
                            float right_x,
                            float card_top) {
    char num_buf[24];
    char cap_buf[24];
    snprintf(num_buf, sizeof(num_buf), "%u", players_online);
    snprintf(cap_buf, sizeof(cap_buf), " / %u", max_players);

    ImFont* cap_font  = fonts.bold ? fonts.bold : fonts.regular;
    ImFont* hero_font = fonts.hero ? fonts.hero : (fonts.heading ? fonts.heading : fonts.bold);
    ImFont* dim_font  = fonts.heading ? fonts.heading : (fonts.bold ? fonts.bold : fonts.regular);

    PushOptionalFont(cap_font);
    const ImVec2 cap_sz = ImGui::CalcTextSize(cap_buf);
    PopOptionalFont(cap_font);

    // Live cards get the big hero number, secondary/offline cards a smaller muted one.
    ImFont* num_font = live ? hero_font : dim_font;
    PushOptionalFont(num_font);
    const ImVec2 num_sz = ImGui::CalcTextSize(num_buf);
    const float num_y = card_top + (live ? 8.0f : 18.0f);
    const float num_x = right_x - cap_sz.x - num_sz.x;
    const ImU32 num_col = live ? kColAmberLight : IM_COL32(104, 116, 134, 255);
    draw->AddText(ImVec2(num_x + 1.5f, num_y + 1.5f), IM_COL32(0, 0, 0, live ? 175 : 70), num_buf);
    draw->AddText(ImVec2(num_x, num_y), num_col, num_buf);
    PopOptionalFont(num_font);

    // "/ 128" capacity suffix sitting on the counter baseline.
    PushOptionalFont(cap_font);
    draw->AddText(ImVec2(right_x - cap_sz.x, num_y + num_sz.y - cap_sz.y),
                  live ? kColTextSecondary : IM_COL32(92, 104, 120, 255), cap_buf);
    PopOptionalFont(cap_font);

    // Small, dim caption line kept separate from the big number.
    char cap_line[64];
    if (!live) {
        snprintf(cap_line, sizeof(cap_line), "%s", is_english ? "Offline" : "Çevrimdışı");
    } else if (ping_ms > 0) {
        snprintf(cap_line, sizeof(cap_line), "%s  ·  %u ms",
                 is_english ? "drivers online" : "sürücü çevrimiçi", ping_ms);
    } else {
        snprintf(cap_line, sizeof(cap_line), "%s",
                 is_english ? "drivers online" : "sürücü çevrimiçi");
    }
    PushOptionalFont(fonts.regular);
    const ImVec2 cap_line_sz = ImGui::CalcTextSize(cap_line);
    const float cap_line_y = num_y + num_sz.y + 3.0f;
    draw->AddText(ImVec2(right_x - cap_line_sz.x, cap_line_y), kColTextMuted, cap_line);
    PopOptionalFont(fonts.regular);

    // Capacity bar right under the counter: emerald -> amber -> orange -> coral.
    const float bar_w = 168.0f;
    const float bar_x = right_x - bar_w;
    const float bar_y = cap_line_y + cap_line_sz.y + 6.0f;
    const float bar_h = 6.0f;
    draw->AddRectFilled(ImVec2(bar_x, bar_y), ImVec2(right_x, bar_y + bar_h),
                        live ? IM_COL32(255, 255, 255, 30) : IM_COL32(255, 255, 255, 14), 3.0f);

    float ratio = DriverCapacityRatio(players_online, max_players);
    if (ratio < 0.05f) ratio = 0.05f;
    const DriverCapacityTier tier = DriverCapacityTierFor(ratio);
    const ImU32 fill_l = (tier == DriverCapacityTier::Low)    ? kColEmerald
                        : (tier == DriverCapacityTier::Medium) ? kColAmber
                                                              : kColOrange;
    const ImU32 fill_r = (tier == DriverCapacityTier::Low)    ? kColAmber
                        : (tier == DriverCapacityTier::Medium) ? kColOrange
                                                              : kColCoral;
    draw->AddRectFilledMultiColor(ImVec2(bar_x, bar_y), ImVec2(bar_x + bar_w * ratio, bar_y + bar_h),
                                  fill_l, fill_r, fill_r, fill_l);
}

/// Draws a rounded horizontal gradient button using ImDrawList + ImGui::InvisibleButton.
bool GradientActionButton(const char* id, const char* label, ImVec2 size,
                          ImU32 col_left, ImU32 col_right, ImU32 col_hover_left, ImU32 col_hover_right,
                          ImU32 text_col, ImFont* font, float rounding = 8.0f) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + size.x, p0.y + size.y);

    bool pressed = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    bool active  = ImGui::IsItemActive();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 cL = hovered ? col_hover_left : col_left;
    ImU32 cR = hovered ? col_hover_right : col_right;
    if (active) {
        cL = col_right;
        cR = col_right;
    }

    // Soft glow behind primary button on hover
    if (hovered) {
        dl->AddRectFilled(ImVec2(p0.x - 2.0f, p0.y - 2.0f), ImVec2(p1.x + 2.0f, p1.y + 2.0f),
                          IM_COL32(245, 158, 11, 45), rounding + 2.0f);
    }

    // Gradient fill via vertical slices or clipped multicolor quad
    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilledMultiColor(p0, p1, cL, cR, cR, cL);
    dl->PopClipRect();
    // Smooth rounded frame outline
    dl->AddRect(p0, p1, IM_COL32(255, 255, 255, hovered ? 55 : 28), rounding, 0, 1.0f);

    // Mask corners slightly using subtle border highlight (ImGui multi-color quad is rectangular)
    // Draw crisp centered label
    PushOptionalFont(font);
    ImVec2 tsz = ImGui::CalcTextSize(label);
    ImVec2 tpos(p0.x + (size.x - tsz.x) * 0.5f, p0.y + (size.y - tsz.y) * 0.5f);
    dl->AddText(ImVec2(tpos.x, tpos.y + 1.0f), IM_COL32(0, 0, 0, 95), label);
    dl->AddText(tpos, text_col, label);
    PopOptionalFont(font);

    return pressed;
}

bool GlassOutlineButton(const char* id, const char* label, ImVec2 size,
                        ImU32 border_col, ImU32 hover_border_col, ImU32 text_col,
                        ImFont* font, float rounding = 8.0f) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 p1(p0.x + size.x, p0.y + size.y);

    bool pressed = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    bool active  = ImGui::IsItemActive();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 fill = active  ? IM_COL32(36, 44, 60, 235)
               : hovered ? IM_COL32(30, 37, 52, 225)
                         : IM_COL32(20, 25, 36, 200);
    dl->AddRectFilled(p0, p1, fill, rounding);
    dl->AddRect(p0, p1, hovered ? hover_border_col : border_col, rounding, 0, hovered ? 1.5f : 1.0f);

    PushOptionalFont(font);
    ImVec2 tsz = ImGui::CalcTextSize(label);
    ImVec2 tpos(p0.x + (size.x - tsz.x) * 0.5f, p0.y + (size.y - tsz.y) * 0.5f);
    dl->AddText(tpos, text_col, label);
    PopOptionalFont(font);

    return pressed;
}

} // namespace

// ============================================================================
// LobbyUiRuntime lifecycle
// ============================================================================

LobbyUiRuntime::LobbyUiRuntime() = default;

LobbyUiRuntime::~LobbyUiRuntime() {
    shutdown();
}

void LobbyUiRuntime::initialize(const LobbyFonts& fonts) {
    m_fonts = fonts;

    m_is_ats = IsAmericanTruckSimulatorExe();
    m_ctrl.set_is_ats(m_is_ats);

    const bool dev_mode = IsDevLocalServerEnabled();
    m_ctrl.init_servers(dev_mode);

    std::string launcher_dir = GetAppDataLauncherDir();
    if (!launcher_dir.empty()) {
        m_ctrl.load_preferences(launcher_dir + "\\lobby_prefs.json");
    }

    if (!m_ctrl.custom_host_port().empty()) {
        std::strncpy(m_custom_addr_buf, m_ctrl.custom_host_port().c_str(), sizeof(m_custom_addr_buf) - 1);
        m_custom_addr_buf[sizeof(m_custom_addr_buf) - 1] = '\0';
    }

    m_ctrl.set_network_callbacks(
        [this]() {
            if (m_active_net) {
                m_active_net->disconnect_clean();
            }
        },
        [this](const std::string& host, uint16_t port,
               const std::string& user, uint64_t sid, const std::string& ticket) {
            if (m_active_net) {
                m_active_net->connect(host, port, user, sid, ticket);
            }
        });

    // Build poll target list (includes dual local 127.0.0.1:24699 + 127.0.0.1:7777 unconditionally!)
    {
        std::lock_guard<std::mutex> lock(m_poll_data_mutex);
        m_poll_targets.clear();
        const auto& servers = m_ctrl.servers();
        for (size_t i = 0; i < servers.size(); ++i) {
            if (servers[i].queryable && !servers[i].host.empty() && servers[i].port != 0) {
                m_poll_targets.push_back(PollTarget{
                    i, servers[i].host, servers[i].port, servers[i].is_local_auto
                });
            }
        }
    }

    start_poller();
}

void LobbyUiRuntime::on_device_init(ID3D11Device* device) {
    release_textures();
    m_device = device;
    if (device) {
        load_brand_logo(device);
        scan_and_load_backgrounds(device);
    } else {
        m_ctrl.set_backgrounds({});
    }
}

void LobbyUiRuntime::on_device_lost() {
    release_textures();
    m_device = nullptr;
}

void LobbyUiRuntime::shutdown() {
    stop_poller();
    release_textures();
    m_device = nullptr;
}

void LobbyUiRuntime::set_player_identity(const std::string& name, uint64_t steam_id) {
    m_ctrl.set_player_identity(name, steam_id);
}

void LobbyUiRuntime::set_initial_server_target(const std::string& host, uint16_t port) {
    m_ctrl.sync_selected_server_by_target(host, port);
}

bool LobbyUiRuntime::handle_escape(bool in_game) {
    if (!m_ctrl.is_open(in_game)) {
        return false;
    }
    if (m_ctrl.is_exit_confirm_open()) {
        m_ctrl.set_exit_confirm_open(false);
        return true;
    }
    if (m_ctrl.state() == LobbyState::ServerSelect) {
        m_ctrl.back_to_welcome(in_game);
        return true;
    }
    // On Welcome screen, ESC does not accidentally exit game; stays swallowed while lobby owns UI.
    return true;
}

bool LobbyUiRuntime::reopen_lobby(bool in_game, LobbyState target) {
    if (!m_ctrl.reopen(in_game, target)) {
        return false;
    }
    trigger_immediate_poll();
    return true;
}

bool LobbyUiRuntime::hit_test_reopen_pill(float x, float y) const {
    if (!m_reopen_pill_visible) return false;
    return (x >= m_reopen_pill_min.x && x <= m_reopen_pill_max.x &&
            y >= m_reopen_pill_min.y && y <= m_reopen_pill_max.y);
}

// ============================================================================
// DX11 Texture Loader (stb_image -> ID3D11ShaderResourceView*)
// ============================================================================

// Builds an immutable RGBA texture + shader resource view from raw pixels.
// Shared by the wallpaper loader and the embedded brand mark.
bool CreateDx11TextureFromRgba(ID3D11Device* device, const unsigned char* rgba, int w, int h,
                               ID3D11ShaderResourceView*& out_srv) {
    out_srv = nullptr;
    if (!device || !rgba || w <= 0 || h <= 0) return false;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(w);
    desc.Height = static_cast<UINT>(h);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = rgba;
    initData.SysMemPitch = static_cast<UINT>(w * 4);

    ID3D11Texture2D* texture = nullptr;
    HRESULT hr = device->CreateTexture2D(&desc, &initData, &texture);
    if (FAILED(hr) || !texture) {
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    ID3D11ShaderResourceView* srv = nullptr;
    hr = device->CreateShaderResourceView(texture, &srvDesc, &srv);
    texture->Release();

    if (FAILED(hr) || !srv) {
        return false;
    }
    out_srv = srv;
    return true;
}

void LobbyUiRuntime::release_textures() {
    for (auto& tex : m_textures) {
        if (tex.srv) {
            tex.srv->Release();
            tex.srv = nullptr;
        }
    }
    m_textures.clear();
    if (m_brand_logo_srv) {
        m_brand_logo_srv->Release();
        m_brand_logo_srv = nullptr;
        m_brand_logo_w = 0;
        m_brand_logo_h = 0;
    }
}

bool LobbyUiRuntime::load_dx11_texture_from_file(ID3D11Device* device, const std::string& path,
                                                 LoadedBackgroundTexture& out_tex) {
    out_tex = LoadedBackgroundTexture{};
    if (!device || path.empty()) return false;

    int w = 0;
    int h = 0;
    int channels = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (!pixels || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        if (pixels) stbi_image_free(pixels);
        return false;
    }

    ID3D11ShaderResourceView* srv = nullptr;
    const bool ok = CreateDx11TextureFromRgba(device, pixels, w, h, srv);
    stbi_image_free(pixels);
    if (!ok) return false;

    out_tex.path = path;
    out_tex.srv = srv;
    out_tex.width = w;
    out_tex.height = h;
    return true;
}

// ============================================================================
// Brand Mark (embedded RCDATA -> stb_image -> ID3D11ShaderResourceView)
// ============================================================================

bool LobbyUiRuntime::load_brand_logo(ID3D11Device* device) {
    if (!device) return false;
    if (m_brand_logo_srv) return true;

    HRSRC hRes = FindResourceA(nullptr, MAKEINTRESOURCEA(1), RT_RCDATA);
    if (!hRes) return false;
    HGLOBAL hGlob = LoadResource(nullptr, hRes);
    if (!hGlob) return false;
    const void* data = LockResource(hGlob);
    const size_t size = SizeofResource(nullptr, hRes);
    if (!data || size == 0) return false;

    int w = 0;
    int h = 0;
    int channels = 0;
    unsigned char* pixels =
        stbi_load_from_memory(static_cast<const stbi_uc*>(data), static_cast<int>(size), &w, &h, &channels, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return false;
    }

    ID3D11ShaderResourceView* srv = nullptr;
    const bool ok = CreateDx11TextureFromRgba(device, pixels, w, h, srv);
    stbi_image_free(pixels);
    if (!ok) return false;

    m_brand_logo_srv = srv;
    m_brand_logo_w = w;
    m_brand_logo_h = h;
    return true;
}

void LobbyUiRuntime::scan_and_load_backgrounds(ID3D11Device* device) {
    std::vector<std::string> search_dirs;
    const std::string dll_dir = GetDllDirectory();
    if (!dll_dir.empty()) {
        search_dirs.push_back(dll_dir + "\\assets\\backgrounds");
        search_dirs.push_back(dll_dir + "\\..\\assets\\backgrounds");
        search_dirs.push_back(dll_dir + "\\..\\..\\assets\\backgrounds");
    }
    search_dirs.push_back("assets\\backgrounds");

    const std::string app_dir = GetAppDataLauncherDir();
    if (!app_dir.empty()) {
        search_dirs.push_back(app_dir + "\\backgrounds");
    }

    std::unordered_set<std::string> seen_names;
    std::vector<BackgroundOption> image_options;

    for (const auto& dir : search_dirs) {
        const std::string pattern = dir + "\\*";
        WIN32_FIND_DATAA fd{};
        HANDLE hFind = FindFirstFileA(pattern.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) {
            continue;
        }
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                continue;
            }
            const std::string fname(fd.cFileName);
            if (!HasImageExtension(fname)) {
                continue;
            }
            const std::string key = ToLowerAscii(fname);
            if (seen_names.count(key) > 0) {
                continue;
            }

            const std::string full_path = dir + "\\" + fname;
            LoadedBackgroundTexture loaded{};
            if (load_dx11_texture_from_file(device, full_path, loaded)) {
                seen_names.insert(key);
                m_textures.push_back(loaded);
                const std::string nice_name = StripExtension(fname);
                image_options.push_back(BackgroundOption{
                    key, nice_name, nice_name, full_path, 0, true
                });
            }
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }

    // Sort scanned image options so ETS 2 prefers European truck wallpapers first
    // (ets2_sunset.jpg at index 0, then ets2_convoy_night.jpg), and ATS prefers
    // ats_highway_dusk.jpg at index 0!
    std::stable_sort(image_options.begin(), image_options.end(),
                     [this](const BackgroundOption& a, const BackgroundOption& b) {
                         const int pa = BackgroundSortPriority(m_is_ats, a.id);
                         const int pb = BackgroundSortPriority(m_is_ats, b.id);
                         if (pa != pb) return pa < pb;
                         return a.id < b.id;
                     });

    m_ctrl.set_backgrounds(std::move(image_options));
}

const LoadedBackgroundTexture* LobbyUiRuntime::find_loaded_texture(const std::string& path) const {
    if (path.empty()) return nullptr;
    for (const auto& t : m_textures) {
        if (t.path == path && t.srv != nullptr) {
            return &t;
        }
    }
    return nullptr;
}

const LoadedBackgroundTexture* LobbyUiRuntime::find_loaded_texture_containing(const char* needle) const {
    if (!needle || needle[0] == '\0') return nullptr;
    const std::string low_needle = ToLowerAscii(needle);
    for (const auto& t : m_textures) {
        if (t.srv != nullptr && ToLowerAscii(t.path).find(low_needle) != std::string::npos) {
            return &t;
        }
    }
    return nullptr;
}

const LoadedBackgroundTexture* LobbyUiRuntime::pick_card_texture(const LobbyServerEntry& srv,
                                                                 size_t visual_idx,
                                                                 float& out_band_center_v) const {
    out_band_center_v = 0.56f;
    if (m_textures.empty()) {
        return nullptr;
    }

    const LoadedBackgroundTexture* tex = nullptr;
    if (srv.id == "eu1") {
        // Server 2 — Traffic (roads.bin AI): convoy night trucks
        tex = find_loaded_texture_containing("ets2_convoy_night");
        out_band_center_v = 0.56f;
    } else if (srv.id == "local") {
        // Local Server: crisp golden highway showcase
        tex = m_is_ats ? find_loaded_texture_containing("ats_highway_dusk")
                       : find_loaded_texture_containing("ets2_sunset");
        out_band_center_v = 0.54f;
    } else if (srv.id == "server1") {
        // Server 1 — Europe (No AI): European sunset highway (distinct vertical band)
        tex = find_loaded_texture_containing("ets2_sunset");
        out_band_center_v = 0.64f;
    } else if (srv.id == "events") {
        // Server 3 — Events: dusk / dimmed night strip
        tex = find_loaded_texture_containing("ats_highway_dusk");
        if (!tex) tex = find_loaded_texture_containing("ets2_convoy_night");
        out_band_center_v = 0.60f;
    }

    if (!tex) {
        tex = &m_textures[visual_idx % m_textures.size()];
        out_band_center_v = 0.48f + 0.08f * static_cast<float>(visual_idx % 3);
    }
    return (tex && tex->srv && tex->width > 0 && tex->height > 0) ? tex : nullptr;
}

// ============================================================================
// Non-Blocking UDP Live Directory Poller (0x17 / 0x18)
// ============================================================================

void LobbyUiRuntime::start_poller() {
    if (m_poll_running.load()) return;
    m_poll_running.store(true);
    m_poll_active.store(true);
    m_poll_force_now.store(true);
    m_poll_thread = std::thread(&LobbyUiRuntime::poller_thread_func, this);
}

void LobbyUiRuntime::stop_poller() {
    if (!m_poll_running.load()) return;
    m_poll_running.store(false);
    m_poll_active.store(false);
    m_poll_cv.notify_all();
    if (m_poll_thread.joinable()) {
        m_poll_thread.join();
    }
}

void LobbyUiRuntime::ForceRefreshNow() {
    m_poll_force_now.store(true);
    m_poll_cv.notify_all();
}

void LobbyUiRuntime::trigger_immediate_poll() {
    ForceRefreshNow();
}

void LobbyUiRuntime::poller_thread_func() {
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock != INVALID_SOCKET) {
        u_long non_blocking = 1;
        ioctlsocket(sock, FIONBIO, &non_blocking);
        #ifndef SIO_UDP_CONNRESET
        #define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
        #endif
        BOOL conn_reset = FALSE;
        DWORD bytes_ret = 0;
        WSAIoctl(sock, SIO_UDP_CONNRESET, &conn_reset, sizeof(conn_reset), nullptr, 0, &bytes_ret, nullptr, nullptr);
    }

    std::vector<uint8_t> rx_buf(16384);
    std::unordered_map<std::string, in_addr> dns_cache;
    uint32_t sequence = 1;

    auto drain_socket = [&]() {
        if (sock == INVALID_SOCKET) return;
        sockaddr_in dummy{};
        int dummy_len = sizeof(dummy);
        while (recvfrom(sock, reinterpret_cast<char*>(rx_buf.data()),
                        static_cast<int>(rx_buf.size()), 0,
                        reinterpret_cast<sockaddr*>(&dummy), &dummy_len) > 0) {
        }
    };

    auto publish_results = [&](std::vector<PollResult>&& batch) {
        if (batch.empty()) return;
        std::lock_guard<std::mutex> lk(m_poll_data_mutex);
        for (auto& item : batch) {
            bool replaced = false;
            for (auto& existing : m_poll_results) {
                if (existing.index == item.index && existing.is_local_dual == item.is_local_dual) {
                    existing = std::move(item);
                    replaced = true;
                    break;
                }
            }
            if (!replaced) {
                m_poll_results.push_back(std::move(item));
            }
        }
        m_poll_results_dirty = true;
    };

    while (m_poll_running.load()) {
        // Sleep completely when lobby is hidden (0 CPU, 0 UDP packets during driving!)
        if (!m_poll_active.load()) {
            std::unique_lock<std::mutex> lk(m_poll_cv_mutex);
            m_poll_cv.wait_for(lk, std::chrono::milliseconds(200), [this]() {
                return !m_poll_running.load() || m_poll_active.load() || m_poll_force_now.load();
            });
            continue;
        }

        m_poll_force_now.store(false);

        std::vector<PollTarget> targets;
        {
            std::lock_guard<std::mutex> lk(m_poll_data_mutex);
            targets = m_poll_targets;
        }

        // --------------------------------------------------------------------
        // Phase 1: Instant Dual Local Port Probe (127.0.0.1:24699 + 127.0.0.1:7777)
        // Zero DNS latency -> detects running local server in <20ms!
        // --------------------------------------------------------------------
        for (const auto& t : targets) {
            if (!t.is_local_dual || !m_poll_running.load() || !m_poll_active.load()) continue;

            PollResult local_res{};
            local_res.index = t.index;
            local_res.is_local_dual = true;

            const std::array<uint16_t, 2> local_ports = { kDefaultServerPort, kLegacyLocalServerPort };
            local_res.local_candidates.resize(local_ports.size());
            for (size_t k = 0; k < local_ports.size(); ++k) {
                local_res.local_candidates[k].port = local_ports[k];
                local_res.local_candidates[k].responded = false;
            }

            if (sock != INVALID_SOCKET) {
                drain_socket();
                const auto t_start = std::chrono::steady_clock::now();
                for (uint16_t p : local_ports) {
                    sockaddr_in addr{};
                    addr.sin_family = AF_INET;
                    addr.sin_port = htons(p);
                    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
                    const auto pkt = BuildLiveDirectoryQueryBytes(sequence++, EpochNowMs());
                    sendto(sock, reinterpret_cast<const char*>(pkt.data()),
                           static_cast<int>(pkt.size()), 0,
                           reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
                }

                // Loopback responds in <5ms; wait up to 90ms (or 25ms after first reply)
                auto deadline = t_start + std::chrono::milliseconds(90);
                size_t replies_seen = 0;
                while (m_poll_running.load() && m_poll_active.load() && replies_seen < local_ports.size()) {
                    auto now = std::chrono::steady_clock::now();
                    if (now >= deadline) break;
                    auto rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();

                    fd_set readfds;
                    FD_ZERO(&readfds);
                    FD_SET(sock, &readfds);
                    timeval tv{};
                    tv.tv_sec = 0;
                    tv.tv_usec = static_cast<long>((std::min<long long>)(rem_ms, 25) * 1000);

                    int ready = select(0, &readfds, nullptr, nullptr, &tv);
                    if (ready <= 0) continue;

                    while (true) {
                        sockaddr_in from{};
                        int from_len = sizeof(from);
                        int got = recvfrom(sock, reinterpret_cast<char*>(rx_buf.data()),
                                           static_cast<int>(rx_buf.size()), 0,
                                           reinterpret_cast<sockaddr*>(&from), &from_len);
                        if (got <= 0) break;
                        if (got < 7) continue;

                        const uint16_t from_port = ntohs(from.sin_port);
                        const uint32_t ping_ms = static_cast<uint32_t>(
                            std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t_start).count());
                        LiveDirectorySnapshot snap{};
                        if (!ParseLiveDirectoryPacket(rx_buf.data(), static_cast<size_t>(got), ping_ms, snap)) {
                            continue;
                        }
                        for (auto& cand : local_res.local_candidates) {
                            if (cand.port == from_port && !cand.responded) {
                                cand.responded = true;
                                cand.snapshot = std::move(snap);
                                ++replies_seen;
                                // Shorten deadline after first reply so we don't stall waiting on an unused port
                                auto fast_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
                                if (fast_deadline < deadline) {
                                    deadline = fast_deadline;
                                }
                                break;
                            }
                        }
                    }
                }
            }

            std::vector<PollResult> local_batch;
            local_batch.push_back(std::move(local_res));
            publish_results(std::move(local_batch));
        }

        // --------------------------------------------------------------------
        // Phase 2: Parallel Remote Server Probes (single non-blocking round)
        // --------------------------------------------------------------------
        struct PendingRemote {
            size_t index = 0;
            uint32_t ip_nbo = 0;
            uint16_t port = 0;
            bool resolved = false;
            bool responded = false;
            LiveDirectorySnapshot snapshot{};
        };

        std::vector<PendingRemote> remotes;
        for (const auto& t : targets) {
            if (t.is_local_dual) continue;
            if (!m_poll_running.load() || !m_poll_active.load()) break;

            PendingRemote pr{};
            pr.index = t.index;
            pr.port = t.port;

            in_addr resolved_addr{};
            if (inet_pton(AF_INET, t.host.c_str(), &resolved_addr) == 1) {
                pr.ip_nbo = resolved_addr.s_addr;
                pr.resolved = true;
            } else {
                auto it = dns_cache.find(t.host);
                if (it != dns_cache.end()) {
                    pr.ip_nbo = it->second.s_addr;
                    pr.resolved = true;
                } else {
                    struct addrinfo hints{}, *ai = nullptr;
                    hints.ai_family = AF_INET;
                    hints.ai_socktype = SOCK_DGRAM;
                    if (getaddrinfo(t.host.c_str(), nullptr, &hints, &ai) == 0 && ai) {
                        resolved_addr = reinterpret_cast<sockaddr_in*>(ai->ai_addr)->sin_addr;
                        freeaddrinfo(ai);
                        dns_cache[t.host] = resolved_addr;
                        pr.ip_nbo = resolved_addr.s_addr;
                        pr.resolved = true;
                    }
                }
            }
            remotes.push_back(std::move(pr));
        }

        if (!remotes.empty() && sock != INVALID_SOCKET && m_poll_running.load() && m_poll_active.load()) {
            drain_socket();
            size_t expected_replies = 0;
            const auto t_start = std::chrono::steady_clock::now();
            for (const auto& pr : remotes) {
                if (!pr.resolved) continue;
                sockaddr_in addr{};
                addr.sin_family = AF_INET;
                addr.sin_port = htons(pr.port);
                addr.sin_addr.s_addr = pr.ip_nbo;
                const auto pkt = BuildLiveDirectoryQueryBytes(sequence++, EpochNowMs());
                sendto(sock, reinterpret_cast<const char*>(pkt.data()),
                       static_cast<int>(pkt.size()), 0,
                       reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
                ++expected_replies;
            }

            if (expected_replies > 0) {
                const auto deadline = t_start + std::chrono::milliseconds(400);
                size_t got_replies = 0;
                while (m_poll_running.load() && m_poll_active.load() && got_replies < expected_replies) {
                    auto now = std::chrono::steady_clock::now();
                    if (now >= deadline) break;
                    auto rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();

                    fd_set readfds;
                    FD_ZERO(&readfds);
                    FD_SET(sock, &readfds);
                    timeval tv{};
                    tv.tv_sec = 0;
                    tv.tv_usec = static_cast<long>((std::min<long long>)(rem_ms, 50) * 1000);

                    int ready = select(0, &readfds, nullptr, nullptr, &tv);
                    if (ready <= 0) continue;

                    while (true) {
                        sockaddr_in from{};
                        int from_len = sizeof(from);
                        int got = recvfrom(sock, reinterpret_cast<char*>(rx_buf.data()),
                                           static_cast<int>(rx_buf.size()), 0,
                                           reinterpret_cast<sockaddr*>(&from), &from_len);
                        if (got <= 0) break;
                        if (got < 7) continue;

                        const uint32_t from_ip = from.sin_addr.s_addr;
                        const uint16_t from_port = ntohs(from.sin_port);
                        const uint32_t ping_ms = static_cast<uint32_t>(
                            std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t_start).count());
                        LiveDirectorySnapshot snap{};
                        if (!ParseLiveDirectoryPacket(rx_buf.data(), static_cast<size_t>(got), ping_ms, snap)) {
                            continue;
                        }
                        for (auto& pr : remotes) {
                            if (pr.resolved && !pr.responded &&
                                pr.ip_nbo == from_ip && pr.port == from_port) {
                                pr.responded = true;
                                pr.snapshot = std::move(snap);
                                ++got_replies;
                                break;
                            }
                        }
                    }
                }
            }
        }

        if (!remotes.empty()) {
            std::vector<PollResult> remote_batch;
            remote_batch.reserve(remotes.size());
            for (auto& pr : remotes) {
                PollResult res{};
                res.index = pr.index;
                res.is_local_dual = false;
                res.responded = pr.responded;
                res.snapshot = std::move(pr.snapshot);
                remote_batch.push_back(std::move(res));
            }
            publish_results(std::move(remote_batch));
        }

        // Throttle to once every 4 seconds while lobby is open (wakes immediately on ForceRefreshNow)
        std::unique_lock<std::mutex> lk(m_poll_cv_mutex);
        m_poll_cv.wait_for(lk, std::chrono::seconds(4), [this]() {
            return !m_poll_running.load() || !m_poll_active.load() || m_poll_force_now.load();
        });
    }

    if (sock != INVALID_SOCKET) {
        closesocket(sock);
    }
}

void LobbyUiRuntime::drain_poll_results(const NetworkClient& net) {
    std::vector<PollResult> pending;
    {
        std::lock_guard<std::mutex> lk(m_poll_data_mutex);
        if (!m_poll_results_dirty) return;
        pending.swap(m_poll_results);
        m_poll_results_dirty = false;
    }

    const std::string active_host = net.get_host();
    const uint16_t active_port = net.get_port();
    const bool net_connected = net.is_connected();

    for (const auto& r : pending) {
        if (r.is_local_dual) {
            const bool connected_local = net_connected && active_host == "127.0.0.1";
            m_ctrl.apply_dual_local_probe(r.local_candidates, connected_local, active_port);
        } else if (r.responded && r.snapshot.valid) {
            m_ctrl.apply_live_snapshot(r.index, r.snapshot);
        } else if (r.index < m_ctrl.servers().size()) {
            const auto& srv = m_ctrl.servers()[r.index];
            const bool is_connected_target =
                net_connected && srv.host == active_host && srv.port == active_port;
            m_ctrl.mark_server_probe_offline(r.index, is_connected_target);
        }
    }
}

// ============================================================================
// Procedural Highway Background & Image Canvas
// ============================================================================

void LobbyUiRuntime::draw_procedural_highway(ImDrawList* draw, float w, float h, int theme_idx) {
    const float horizon_y = h * 0.62f;

    // 1. Multi-stop cinematic sky gradient
    ImU32 sky_top, sky_mid, sky_horizon, ground_top, ground_bot, sun_core, sun_halo, road_stripe;
    if (theme_idx == 1) {
        // Midnight Autobahn
        sky_top     = IM_COL32(7, 10, 18, 255);
        sky_mid     = IM_COL32(15, 22, 38, 255);
        sky_horizon = IM_COL32(52, 35, 28, 255);
        ground_top  = IM_COL32(16, 18, 26, 255);
        ground_bot  = IM_COL32(9, 11, 15, 255);
        sun_core    = IM_COL32(251, 191, 36, 120);
        sun_halo    = IM_COL32(234, 88, 12, 34);
        road_stripe = IM_COL32(245, 158, 11, 175);
    } else if (theme_idx == 2) {
        // Twilight Convoy
        sky_top     = IM_COL32(14, 12, 22, 255);
        sky_mid     = IM_COL32(48, 26, 28, 255);
        sky_horizon = IM_COL32(142, 62, 24, 255);
        ground_top  = IM_COL32(22, 16, 18, 255);
        ground_bot  = IM_COL32(10, 11, 15, 255);
        sun_core    = IM_COL32(253, 186, 116, 190);
        sun_halo    = IM_COL32(234, 88, 12, 48);
        road_stripe = IM_COL32(251, 191, 36, 195);
    } else {
        // Golden Sunset Highway (default TruckRoadMP signature)
        sky_top     = IM_COL32(12, 14, 22, 255);
        sky_mid     = IM_COL32(68, 28, 14, 255);
        sky_horizon = IM_COL32(218, 104, 20, 255);
        ground_top  = IM_COL32(28, 18, 14, 255);
        ground_bot  = IM_COL32(10, 12, 16, 255);
        sun_core    = IM_COL32(255, 232, 155, 235);
        sun_halo    = IM_COL32(245, 158, 11, 56);
        road_stripe = IM_COL32(251, 191, 36, 215);
    }

    draw->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(w, horizon_y * 0.52f),
                                  sky_top, sky_top, sky_mid, sky_mid);
    draw->AddRectFilledMultiColor(ImVec2(0.0f, horizon_y * 0.52f), ImVec2(w, horizon_y),
                                  sky_mid, sky_mid, sky_horizon, sky_horizon);

    // 2. Glowing sun & atmospheric radial bloom on the left-center horizon
    const ImVec2 sun_pos(w * 0.31f, horizon_y - h * 0.015f);
    const float sun_r = h * 0.085f;
    draw->AddCircleFilled(sun_pos, sun_r * 3.8f, IM_COL32(234, 88, 12, 20), 48);
    draw->AddCircleFilled(sun_pos, sun_r * 2.5f, sun_halo, 48);
    draw->AddCircleFilled(sun_pos, sun_r * 1.45f, IM_COL32(245, 158, 11, 88), 48);
    draw->AddCircleFilled(sun_pos, sun_r, sun_core, 48);

    // Subtle atmospheric cloud bands
    for (int i = 0; i < 6; ++i) {
        const float cy = h * (0.14f + 0.075f * i);
        const float cx = w * (0.12f + 0.16f * ((i * 3) % 5));
        const float cw = w * (0.18f + 0.04f * (i % 3));
        const float ch = h * 0.014f;
        draw->AddRectFilled(ImVec2(cx - cw * 0.5f, cy), ImVec2(cx + cw * 0.5f, cy + ch),
                            IM_COL32(255, 180, 90, 18 + (i % 2) * 10), ch * 0.5f);
    }

    // 3. Distant horizon mountain & treeline silhouette
    ImVec2 ridge[14] = {
        ImVec2(0.0f, horizon_y + 4.0f),
        ImVec2(0.0f, horizon_y - h * 0.055f),
        ImVec2(w * 0.08f, horizon_y - h * 0.085f),
        ImVec2(w * 0.17f, horizon_y - h * 0.040f),
        ImVec2(w * 0.25f, horizon_y - h * 0.020f),
        ImVec2(w * 0.37f, horizon_y - h * 0.018f),
        ImVec2(w * 0.46f, horizon_y - h * 0.052f),
        ImVec2(w * 0.58f, horizon_y - h * 0.078f),
        ImVec2(w * 0.70f, horizon_y - h * 0.045f),
        ImVec2(w * 0.82f, horizon_y - h * 0.090f),
        ImVec2(w * 0.93f, horizon_y - h * 0.062f),
        ImVec2(w, horizon_y - h * 0.075f),
        ImVec2(w, horizon_y + 4.0f),
        ImVec2(0.0f, horizon_y + 4.0f)
    };
    for (int i = 1; i < 11; ++i) {
        draw->AddQuadFilled(
            ridge[i], ridge[i + 1],
            ImVec2(ridge[i + 1].x, horizon_y + 4.0f),
            ImVec2(ridge[i].x, horizon_y + 4.0f),
            IM_COL32(18, 14, 16, 240));
    }

    // 4. Foreground terrain below horizon
    draw->AddRectFilledMultiColor(ImVec2(0.0f, horizon_y), ImVec2(w, h),
                                  ground_top, ground_top, ground_bot, ground_bot);

    // 5. Perspective European highway sweeping from horizon to bottom-left/center
    const float vp_x = w * 0.30f;
    const float vp_y = horizon_y;
    const ImVec2 road_tl(vp_x - w * 0.016f, vp_y);
    const ImVec2 road_tr(vp_x + w * 0.018f, vp_y);
    const ImVec2 road_bl(w * 0.02f, h);
    const ImVec2 road_br(w * 0.62f, h);

    // Asphalt surface with warm sun reflection near horizon
    draw->AddQuadFilled(road_tl, road_tr, road_br, road_bl, IM_COL32(22, 24, 30, 255));
    draw->AddQuadFilled(
        ImVec2(vp_x - w * 0.011f, vp_y),
        ImVec2(vp_x + w * 0.011f, vp_y),
        ImVec2(w * 0.44f, h),
        ImVec2(w * 0.14f, h),
        IM_COL32(245, 158, 11, theme_idx == 1 ? 14 : 30));

    // Highway edge lines (guardrail / shoulder markings)
    draw->AddLine(road_tl, road_bl, IM_COL32(255, 220, 170, 95), 2.0f);
    draw->AddLine(road_tr, road_br, IM_COL32(255, 220, 170, 95), 2.0f);

    // Perspective dashed centerline
    const int dashes = 8;
    for (int i = 0; i < dashes; ++i) {
        const float t0 = std::pow(static_cast<float>(i) / dashes, 2.1f);
        const float t1 = std::pow(static_cast<float>(i + 0.52f) / dashes, 2.1f);
        const float y0 = vp_y + (h - vp_y) * t0;
        const float y1 = vp_y + (h - vp_y) * t1;
        const float x0 = vp_x + (w * 0.31f - vp_x) * t0;
        const float x1 = vp_x + (w * 0.31f - vp_x) * t1;
        const float half_w0 = 1.0f + 3.5f * t0;
        const float half_w1 = 1.0f + 4.5f * t1;
        draw->AddQuadFilled(
            ImVec2(x0 - half_w0, y0), ImVec2(x0 + half_w0, y0),
            ImVec2(x1 + half_w1, y1), ImVec2(x1 - half_w1, y1),
            road_stripe);
    }

    // Subtle stylized truck cab silhouette accents in right-mid distance (original geometric art)
    const float tr_x = w * 0.52f;
    const float tr_y = horizon_y + h * 0.06f;
    draw->AddCircleFilled(ImVec2(tr_x - 14.0f, tr_y), 4.0f, IM_COL32(239, 68, 68, 190));
    draw->AddCircleFilled(ImVec2(tr_x + 14.0f, tr_y), 4.0f, IM_COL32(239, 68, 68, 190));
    draw->AddCircleFilled(ImVec2(tr_x - 14.0f, tr_y), 14.0f, IM_COL32(239, 68, 68, 36));
    draw->AddCircleFilled(ImVec2(tr_x + 14.0f, tr_y), 14.0f, IM_COL32(239, 68, 68, 36));
}

void LobbyUiRuntime::draw_background_canvas(ImDrawList* draw, float w, float h, bool darker_scrim) {
    const auto& bg = m_ctrl.active_background();
    const LoadedBackgroundTexture* tex = bg.is_image ? find_loaded_texture(bg.path) : nullptr;

    if (tex && tex->srv && tex->width > 0 && tex->height > 0) {
        // Aspect-fill ("cover") crop UVs so background never stretches on ultrawide/4:3
        const float screen_ar = w / (h > 1.0f ? h : 1.0f);
        const float tex_ar = static_cast<float>(tex->width) / static_cast<float>(tex->height);
        ImVec2 uv0(0.0f, 0.0f);
        ImVec2 uv1(1.0f, 1.0f);
        if (screen_ar > tex_ar) {
            const float visible_h = tex_ar / screen_ar;
            uv0.y = (1.0f - visible_h) * 0.5f;
            uv1.y = 1.0f - uv0.y;
        } else {
            const float visible_w = screen_ar / tex_ar;
            uv0.x = (1.0f - visible_w) * 0.5f;
            uv1.x = 1.0f - uv0.x;
        }
        draw->AddImage(reinterpret_cast<ImTextureID>(tex->srv), ImVec2(0.0f, 0.0f), ImVec2(w, h), uv0, uv1);
    } else {
        draw_procedural_highway(draw, w, h, bg.theme_idx);
    }

    // Cinematic dark vignette & contrast scrim
    if (darker_scrim) {
        draw->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(w, h), IM_COL32(11, 13, 17, 178));
    } else {
        // Top & bottom subtle gradient scrim + right-side legibility scrim
        draw->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(w, h * 0.22f),
                                      IM_COL32(11, 13, 17, 155), IM_COL32(11, 13, 17, 155),
                                      IM_COL32(11, 13, 17, 0), IM_COL32(11, 13, 17, 0));
        draw->AddRectFilledMultiColor(ImVec2(0.0f, h * 0.72f), ImVec2(w, h),
                                      IM_COL32(11, 13, 17, 0), IM_COL32(11, 13, 17, 0),
                                      IM_COL32(11, 13, 17, 200), IM_COL32(11, 13, 17, 210));
        draw->AddRectFilledMultiColor(ImVec2(w * 0.58f, 0.0f), ImVec2(w, h),
                                      IM_COL32(11, 13, 17, 0), IM_COL32(11, 13, 17, 150),
                                      IM_COL32(11, 13, 17, 150), IM_COL32(11, 13, 17, 0));
    }
}

void LobbyUiRuntime::draw_brand_header(ImDrawList* draw, float x, float y, bool show_back_button,
                                       bool is_english, bool& out_back_clicked) {
    out_back_clicked = false;

    // Real TRUCKROAD MP brand mark (embedded in the DLL). Falls back to the
    // procedural emblem only when the resource could not be decoded.
    const float badge = 36.0f;
    const ImVec2 b0(x, y);
    const ImVec2 b1(x + badge, y + badge);
    if (m_brand_logo_srv && m_brand_logo_w > 0 && m_brand_logo_h > 0) {
        draw->AddImageRounded(reinterpret_cast<ImTextureID>(m_brand_logo_srv), b0, b1,
                              ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32(255, 255, 255, 255), 6.0f);
        // A faint dark plate behind the mark keeps the white TR readable on
        // bright wallpapers.
        draw->AddRect(b0, b1, IM_COL32(255, 255, 255, 28), 6.0f, 0, 1.0f);
    } else {
        draw->AddRectFilled(b0, b1, kColOrange, 8.0f);
        draw->AddRectFilled(ImVec2(x + 2.0f, y + 2.0f), ImVec2(x + badge - 2.0f, y + badge * 0.55f),
                            IM_COL32(245, 158, 11, 210), 6.0f);
        draw->AddRect(b0, b1, IM_COL32(255, 255, 255, 65), 8.0f, 0, 1.0f);

        // Stylized road-chevron "TR" mark inside emblem
        const float cx = x + badge * 0.5f;
        const float cy = y + badge * 0.5f;
        draw->AddTriangleFilled(
            ImVec2(cx, y + 8.0f),
            ImVec2(x + badge - 8.0f, y + badge - 9.0f),
            ImVec2(x + 8.0f, y + badge - 9.0f),
            IM_COL32(11, 13, 17, 235));
        draw->AddLine(ImVec2(cx, y + 14.0f), ImVec2(cx, y + badge - 9.0f), kColAmberLight, 2.2f);
        (void)cy;
    }

    // Wordmark + subtitle
    PushOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);
    draw->AddText(ImVec2(x + badge + 12.0f, y - 1.0f), kColTextPrimary, "TruckRoad");
    ImVec2 tr_sz = ImGui::CalcTextSize("TruckRoad");
    draw->AddText(ImVec2(x + badge + 12.0f + tr_sz.x, y - 1.0f), kColAmber, "MP");
    PopOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);

    PushOptionalFont(m_fonts.regular);
    draw->AddText(ImVec2(x + badge + 13.0f, y + 24.0f), kColTextMuted,
                  m_is_ats ? "AMERICAN TRUCK SIMULATOR" : "EURO TRUCK SIMULATOR 2");
    PopOptionalFont(m_fonts.regular);

    if (show_back_button) {
        ImGui::SetCursorScreenPos(ImVec2(x, y + 52.0f));
        const char* back_lbl = is_english ? "←  Back" : "←  Geri";
        if (GlassOutlineButton("##lobby_back_btn", back_lbl, ImVec2(108.0f, 34.0f),
                               kColBorderSubtle, kColBorderAmber, kColTextPrimary, m_fonts.bold, 7.0f)) {
            out_back_clicked = true;
        }
    }
}

// ============================================================================
// Screen 1 — Fullscreen Welcome & Account Panel
// ============================================================================

void LobbyUiRuntime::render_welcome_screen(NetworkClient& net, float w, float h, bool is_english) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw_background_canvas(draw, w, h, false);

    // Top-left brand
    bool dummy_back = false;
    draw_brand_header(draw, 44.0f, 32.0f, false, is_english, dummy_back);

    // Bottom-left cinematic brand footer
    {
        const float bx = 44.0f;
        const float by = h - 122.0f;
        PushOptionalFont(m_fonts.regular);
        const char* overline = is_english
            ? "ETS 2 & ATS  ·  TruckRoadMP Multiplayer"
            : "ETS 2 & ATS  ·  TruckRoadMP Çok Oyunculu";
        draw->AddText(ImVec2(bx, by), kColAmberLight, overline);
        PopOptionalFont(m_fonts.regular);

        PushOptionalFont(m_fonts.hero ? m_fonts.hero : m_fonts.heading);
        draw->AddText(ImVec2(bx + 1.0f, by + 23.0f), IM_COL32(0, 0, 0, 140), "TruckRoadMP");
        draw->AddText(ImVec2(bx, by + 22.0f), kColTextPrimary, "TruckRoadMP");
        ImVec2 hero_sz = ImGui::CalcTextSize("TruckRoadMP");
        PopOptionalFont(m_fonts.hero ? m_fonts.hero : m_fonts.heading);

        // Version pill next to hero title
        const float px = bx + hero_sz.x + 14.0f;
        const float py = by + 34.0f;
        PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
        ImVec2 vsz = ImGui::CalcTextSize(kLobbyVersionString);
        draw->AddRectFilled(ImVec2(px, py), ImVec2(px + vsz.x + 18.0f, py + vsz.y + 8.0f),
                            IM_COL32(245, 158, 11, 34), 6.0f);
        draw->AddRect(ImVec2(px, py), ImVec2(px + vsz.x + 18.0f, py + vsz.y + 8.0f),
                      IM_COL32(245, 158, 11, 140), 6.0f, 0, 1.0f);
        draw->AddText(ImVec2(px + 9.0f, py + 4.0f), kColAmberLight, kLobbyVersionString);
        PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);

        PushOptionalFont(m_fonts.regular);
        draw->AddText(ImVec2(bx, h - 38.0f), kColTextMuted,
                      is_english ? "TruckRoadMP  ·  Original Multiplayer Mod"
                                 : "TruckRoadMP  ·  Özgün Çok Oyunculu Mod");
        PopOptionalFont(m_fonts.regular);
    }

    // Right-side dark translucent glass panel
    const float panel_w = (std::min)(420.0f, (std::max)(340.0f, w * 0.27f));
    const float margin_r = (std::max)(36.0f, w * 0.045f);
    const float panel_h = (std::min)(h - 110.0f, 640.0f);
    const float panel_x = w - panel_w - margin_r;
    const float panel_y = (h - panel_h) * 0.5f - 14.0f;
    const ImVec2 p0(panel_x, panel_y);
    const ImVec2 p1(panel_x + panel_w, panel_y + panel_h);

    // Subtle drop shadow + glass surface + top warm amber accent hairline
    draw->AddRectFilled(ImVec2(p0.x - 8.0f, p0.y - 6.0f), ImVec2(p1.x + 8.0f, p1.y + 12.0f),
                        IM_COL32(0, 0, 0, 95), 18.0f);
    draw->AddRectFilled(p0, p1, kColGlassPanel, 14.0f);
    draw->AddRectFilledMultiColor(ImVec2(p0.x + 14.0f, p0.y), ImVec2(p1.x - 14.0f, p0.y + 2.5f),
                                  kColAmber, kColOrange, kColOrange, kColAmber);
    draw->AddRect(p0, p1, kColBorderSubtle, 14.0f, 0, 1.0f);

    const float pad = 26.0f;
    const float inner_w = panel_w - pad * 2.0f;
    float cur_y = panel_y + pad + 4.0f;

    // 1. Greeting
    const std::string driver_name = !m_ctrl.player_name().empty() ? m_ctrl.player_name() : net.get_player_name();
    const std::string greeting = is_english
        ? ("Welcome, " + driver_name + ".")
        : ("Hoş geldin, " + driver_name + ".");

    PushOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);
    draw->AddText(ImVec2(panel_x + pad, cur_y), kColTextPrimary, greeting.c_str());
    cur_y += ImGui::GetTextLineHeight() + 8.0f;
    PopOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);

    PushOptionalFont(m_fonts.regular);
    const char* sub_msg = m_is_ats
        ? (is_english ? "Continue to ATS, then load your career to drive on your selected server."
                      : "ATS'ye geç, ardından seçili sunucuda sürmek için kariyerini yükle.")
        : (is_english ? "Continue to ETS 2, then load your career to drive on your selected server."
                      : "ETS 2'ye geç, ardından seçili sunucuda sürmek için kariyerini yükle.");
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(panel_x + pad, cur_y),
                  kColTextSecondary, sub_msg, nullptr, inner_w);
    cur_y += ImGui::GetTextLineHeight() * 2.4f + 12.0f;
    PopOptionalFont(m_fonts.regular);

    // 2. Account Card
    {
        const float card_h = 92.0f;
        const ImVec2 c0(panel_x + pad, cur_y);
        const ImVec2 c1(panel_x + pad + inner_w, cur_y + card_h);
        draw->AddRectFilled(c0, c1, kColCardSurface, 10.0f);
        draw->AddRect(c0, c1, kColBorderSubtle, 10.0f, 0, 1.0f);

        // Avatar badge with warm amber ring + player initial
        const ImVec2 av_center(c0.x + 34.0f, c0.y + card_h * 0.5f);
        draw->AddCircleFilled(av_center, 22.0f, IM_COL32(36, 44, 60, 255), 32);
        draw->AddCircle(av_center, 22.0f, kColAmber, 32, 2.0f);
        char initial[2] = { driver_name.empty() ? 'T' : static_cast<char>(std::toupper(static_cast<unsigned char>(driver_name[0]))), '\0' };
        PushOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);
        ImVec2 isz = ImGui::CalcTextSize(initial);
        draw->AddText(ImVec2(av_center.x - isz.x * 0.5f, av_center.y - isz.y * 0.5f), kColAmberLight, initial);
        PopOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);

        // Username + Steam connected indicator
        const float tx = c0.x + 68.0f;
        PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
        draw->AddText(ImVec2(tx, c0.y + 16.0f), kColTextPrimary, driver_name.c_str());
        PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);

        const uint64_t sid = m_ctrl.steam_id() != 0 ? m_ctrl.steam_id() : net.get_steam_id();
        PushOptionalFont(m_fonts.regular);
        draw->AddCircleFilled(ImVec2(tx + 5.0f, c0.y + 47.0f), 4.5f, kColEmerald, 16);
        draw->AddText(ImVec2(tx + 15.0f, c0.y + 39.0f), kColEmerald,
                      is_english ? "Steam connected" : "Steam bağlandı");
        char sid_buf[64];
        snprintf(sid_buf, sizeof(sid_buf), "Steam ID %llu", static_cast<unsigned long long>(sid));
        draw->AddText(ImVec2(tx, c0.y + 60.0f), kColTextMuted, sid_buf);
        PopOptionalFont(m_fonts.regular);

        cur_y += card_h + 16.0f;
    }

    // 3. Selected Server Summary Card
    const auto& sel = m_ctrl.selected_server();
    {
        const float card_h = 122.0f;
        const ImVec2 c0(panel_x + pad, cur_y);
        const ImVec2 c1(panel_x + pad + inner_w, cur_y + card_h);
        draw->AddRectFilled(c0, c1, kColCardSurface, 10.0f);
        draw->AddRect(c0, c1, IM_COL32(245, 158, 11, 70), 10.0f, 0, 1.0f);

        PushOptionalFont(m_fonts.regular);
        draw->AddText(ImVec2(c0.x + 16.0f, c0.y + 13.0f), kColAmberLight,
                      is_english ? sel.region_tag_en.c_str() : sel.region_tag_tr.c_str());
        const char* ai_badge = FormatAiTrafficBadge(sel.ai_traffic, is_english);
        ImVec2 ai_sz = ImGui::CalcTextSize(ai_badge);
        const float ai_x = c1.x - 16.0f - (ai_sz.x + 14.0f);
        const float ai_y = c0.y + 11.0f;
        const ImU32 ai_bg = sel.ai_traffic ? IM_COL32(16, 185, 129, 34) : IM_COL32(148, 163, 184, 28);
        const ImU32 ai_bd = sel.ai_traffic ? IM_COL32(16, 185, 129, 130) : IM_COL32(148, 163, 184, 95);
        const ImU32 ai_fg = sel.ai_traffic ? kColEmerald : kColTextSecondary;
        draw->AddRectFilled(ImVec2(ai_x, ai_y), ImVec2(ai_x + ai_sz.x + 14.0f, ai_y + ai_sz.y + 4.0f), ai_bg, 5.0f);
        draw->AddRect(ImVec2(ai_x, ai_y), ImVec2(ai_x + ai_sz.x + 14.0f, ai_y + ai_sz.y + 4.0f), ai_bd, 5.0f, 0, 1.0f);
        draw->AddText(ImVec2(ai_x + 7.0f, ai_y + 2.0f), ai_fg, ai_badge);
        PopOptionalFont(m_fonts.regular);

        PushOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);
        draw->AddText(ImVec2(c0.x + 16.0f, c0.y + 34.0f), kColTextPrimary, sel.display_name.c_str());
        PopOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);

        // Live online count + status dot
        const bool is_live_online = sel.online || (net.is_connected() && net.get_host() == sel.host && net.get_port() == sel.port);
        const ImU32 status_col = is_live_online ? kColEmerald : kColCoral;
        draw->AddCircleFilled(ImVec2(c0.x + 21.0f, c0.y + 78.0f), 4.5f, status_col, 16);

        char count_buf[96];
        if (sel.has_live_response && sel.online) {
            snprintf(count_buf, sizeof(count_buf), "%u / %u %s  ·  %u ms",
                     sel.players_online, sel.max_players,
                     is_english ? "drivers online" : "sürücü çevrimiçi",
                     sel.ping_ms);
        } else if (net.is_connected() && net.get_host() == sel.host && net.get_port() == sel.port) {
            snprintf(count_buf, sizeof(count_buf), "%s  ·  %u ms",
                     is_english ? "Connected to server" : "Sunucuya bağlandı",
                     net.get_ping_ms());
        } else if (is_live_online) {
            snprintf(count_buf, sizeof(count_buf), "%s (0 / %u)",
                     is_english ? "Ready to connect" : "Bağlanmaya hazır",
                     sel.max_players);
        } else {
            snprintf(count_buf, sizeof(count_buf), "%s", is_english ? "Offline" : "Çevrimdışı");
        }

        PushOptionalFont(m_fonts.regular);
        draw->AddText(ImVec2(c0.x + 33.0f, c0.y + 70.0f), kColTextSecondary, count_buf);
        PopOptionalFont(m_fonts.regular);

        // Capacity bar
        const float bar_x0 = c0.x + 16.0f;
        const float bar_x1 = c1.x - 16.0f;
        const float bar_y0 = c0.y + 98.0f;
        const float bar_y1 = bar_y0 + 5.0f;
        draw->AddRectFilled(ImVec2(bar_x0, bar_y0), ImVec2(bar_x1, bar_y1), IM_COL32(255, 255, 255, 18), 3.0f);
        if (is_live_online) {
            float ratio = (sel.max_players > 0)
                ? (std::min)(1.0f, static_cast<float>(sel.players_online) / static_cast<float>(sel.max_players))
                : 0.0f;
            if (ratio < 0.04f) ratio = 0.04f;
            const float fill_x = bar_x0 + (bar_x1 - bar_x0) * ratio;
            draw->AddRectFilledMultiColor(ImVec2(bar_x0, bar_y0), ImVec2(fill_x, bar_y1),
                                          kColAmber, kColOrange, kColOrange, kColAmber);
        }

        cur_y += card_h + 18.0f;
    }

    // 4. Primary Action Buttons (or sleek non-blocking auth progress pill)
    const ConnectFlowState flow_st = m_ctrl.connect_flow_state();
    const bool is_connecting_now =
        (flow_st == ConnectFlowState::RequestingTicket || flow_st == ConnectFlowState::Handshaking);

    ImGui::SetCursorScreenPos(ImVec2(panel_x + pad, cur_y));
    const char* play_label = is_connecting_now
        ? (flow_st == ConnectFlowState::RequestingTicket
            ? (is_english ? "Requesting server authorization..." : "Sunucudan onay alınıyor...")
            : (is_english ? "Connecting to server..." : "Sunucuya bağlanılıyor..."))
        : (m_is_ats
            ? (is_english ? "Continue to ATS" : "ATS'ye Geç")
            : (is_english ? "Continue to ETS 2" : "ETS 2'ye Geç"));

    if (GradientActionButton("##lobby_enter_ets2", play_label, ImVec2(inner_w, 46.0f),
                             kColAmber, kColOrange,
                             IM_COL32(251, 191, 36, 255), IM_COL32(245, 118, 22, 255),
                             IM_COL32(15, 18, 24, 255), m_fonts.bold, 9.0f) && !is_connecting_now) {
        if (net.is_connected() && !sel.host.empty() && net.get_host() == sel.host && net.get_port() == sel.port) {
            m_ctrl.dismiss();
        } else if (m_ctrl.can_select_server(m_ctrl.selected_server_index())) {
            m_ctrl.begin_connect_server(m_ctrl.selected_server_index(), false, GetTickCount64(), is_english);
        } else {
            m_ctrl.open_server_select(false);
            trigger_immediate_poll();
        }
    }
    cur_y += 58.0f;

    ImGui::SetCursorScreenPos(ImVec2(panel_x + pad, cur_y));
    const char* select_srv_label = is_english ? "Select Server" : "Sunucu Seç";
    if (GlassOutlineButton("##lobby_open_servers", select_srv_label, ImVec2(inner_w, 42.0f),
                           IM_COL32(245, 158, 11, 120), kColAmber, kColTextPrimary, m_fonts.bold, 9.0f)) {
        m_ctrl.open_server_select(false);
        trigger_immediate_poll();
    }
    cur_y += 58.0f;

    // 5. Server feature chips / rules summary inside panel
    draw->AddLine(ImVec2(panel_x + pad, cur_y), ImVec2(panel_x + pad + inner_w, cur_y), kColBorderSubtle, 1.0f);
    cur_y += 14.0f;
    PushOptionalFont(m_fonts.regular);
    const char* spec_line1 = is_english
        ? "60 Hz Sync  ·  roads.bin AI Traffic  ·  130 km/h Limit"
        : "60 Hz Senkron  ·  roads.bin AI Trafik  ·  130 km/s Sınır";
    const char* spec_line2 = is_english
        ? "Ed25519 Verified Session  ·  Press F9 in menu to reopen"
        : "Ed25519 Doğrulanmış Oturum  ·  Menüde F9 ile tekrar aç";
    draw->AddText(ImVec2(panel_x + pad, cur_y), kColTextSecondary, spec_line1);
    draw->AddText(ImVec2(panel_x + pad, cur_y + 22.0f), kColTextMuted, spec_line2);
    PopOptionalFont(m_fonts.regular);

    // 6. Bottom-right action bar (Change Background + Exit Game)
    {
        const float btn_h = 34.0f;
        const float exit_w = 128.0f;
        const float bg_w = 186.0f;
        const float gap = 12.0f;
        const float bar_y = h - 52.0f;
        const float exit_x = w - margin_r - exit_w;
        const float bg_x = exit_x - gap - bg_w;

        ImGui::SetCursorScreenPos(ImVec2(bg_x, bar_y));
        const char* bg_label = is_english ? "Change Background" : "Arka Planı Değiştir";
        if (GlassOutlineButton("##lobby_cycle_bg", bg_label, ImVec2(bg_w, btn_h),
                               kColBorderSubtle, kColBorderAmber, kColTextSecondary, m_fonts.regular, 7.0f)) {
            m_ctrl.cycle_background();
            const auto& active_bg = m_ctrl.active_background();
            m_bg_toast_text = (is_english ? "Background: " : "Arka plan: ") +
                              (is_english ? active_bg.label_en : active_bg.label_tr);
            m_bg_toast_until_tick = GetTickCount64() + 2600;
        }

        ImGui::SetCursorScreenPos(ImVec2(exit_x, bar_y));
        const char* exit_label = is_english ? "Exit Game" : "Oyundan Çık";
        if (GlassOutlineButton("##lobby_exit_game", exit_label, ImVec2(exit_w, btn_h),
                               IM_COL32(239, 68, 68, 85), kColCoral, IM_COL32(252, 165, 165, 255),
                               m_fonts.regular, 7.0f)) {
            m_ctrl.set_exit_confirm_open(true);
        }

        // Brief toast showing active background name
        if (GetTickCount64() < m_bg_toast_until_tick && !m_bg_toast_text.empty()) {
            PushOptionalFont(m_fonts.regular);
            ImVec2 tsz = ImGui::CalcTextSize(m_bg_toast_text.c_str());
            const float tx0 = bg_x + bg_w - tsz.x - 24.0f;
            const float ty0 = bar_y - 38.0f;
            draw->AddRectFilled(ImVec2(tx0, ty0), ImVec2(tx0 + tsz.x + 24.0f, ty0 + 28.0f),
                                IM_COL32(14, 18, 25, 235), 6.0f);
            draw->AddRect(ImVec2(tx0, ty0), ImVec2(tx0 + tsz.x + 24.0f, ty0 + 28.0f),
                          kColBorderAmber, 6.0f, 0, 1.0f);
            draw->AddText(ImVec2(tx0 + 12.0f, ty0 + 6.0f), kColAmberLight, m_bg_toast_text.c_str());
            PopOptionalFont(m_fonts.regular);
        }
    }

    if (m_ctrl.is_exit_confirm_open()) {
        render_exit_confirm_modal(w, h, is_english);
    }
}

// ============================================================================
// Screen 2 — Fullscreen "Bir Sunucu Seç" (Server Selection)
// ============================================================================

void LobbyUiRuntime::render_server_select_screen(NetworkClient& net, float w, float h, bool is_english) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw_background_canvas(draw, w, h, true);

    bool back_clicked = false;
    draw_brand_header(draw, 44.0f, 32.0f, true, is_english, back_clicked);
    if (back_clicked) {
        m_ctrl.back_to_welcome(false);
        return;
    }

    // Collect visible server indices (hides local server when offline unless TRMP_DEV_MODE=1;
    // automatically shows local server whenever 127.0.0.1:24699 or 127.0.0.1:7777 replies!)
    const auto& servers = m_ctrl.servers();
    std::vector<size_t> raw_visible;
    raw_visible.reserve(servers.size());
    size_t active_connected_idx = static_cast<size_t>(-1);
    for (size_t i = 0; i < servers.size(); ++i) {
        if (net.is_connected() && !servers[i].host.empty() &&
            servers[i].host == net.get_host() && servers[i].port == net.get_port()) {
            active_connected_idx = i;
        }
        if (m_ctrl.is_server_visible(i)) {
            raw_visible.push_back(i);
        }
    }

    // Online-first ordering: live ONLINE cards ALWAYS float to the very top!
    const std::vector<size_t> visible_indices =
        BuildSortedServerOrder(servers, raw_visible, active_connected_idx);

    const LobbyBannerKind b_kind = m_ctrl.banner_kind();
    const bool has_banner = (b_kind != LobbyBannerKind::None && !m_ctrl.banner_text().empty());

    // Centered stack geometry (~104-112px illustrated horizontal server cards)
    const float list_w = (std::min)(920.0f, w * 0.78f);
    const float list_x = (w - list_w) * 0.5f;
    const float card_h = (visible_indices.size() >= 4) ? 104.0f : 112.0f;
    const float card_gap = 12.0f;
    const float header_h = 76.0f;
    const float banner_h = has_banner ? 60.0f : 0.0f;
    const float custom_row_h = 70.0f;
    const float cards_total_h = visible_indices.size() * card_h +
                                (visible_indices.size() > 1 ? (visible_indices.size() - 1) * card_gap : 0.0f);
    const float total_h = header_h + banner_h + cards_total_h + custom_row_h;
    float cur_y = (std::max)(88.0f, (h - total_h) * 0.44f);

    // Header title + subtitle + compact top-right "Yenile" / "Refresh" button
    const float header_top_y = cur_y;
    PushOptionalFont(m_fonts.hero ? m_fonts.hero : m_fonts.heading);
    const char* title = is_english ? "Select a server" : "Bir sunucu seç";
    draw->AddText(ImVec2(list_x, cur_y), kColTextPrimary, title);
    cur_y += ImGui::GetTextLineHeight() + 4.0f;
    PopOptionalFont(m_fonts.hero ? m_fonts.hero : m_fonts.heading);

    PushOptionalFont(m_fonts.regular);
    const char* subtitle = is_english
        ? "Pick where you want to drive this session or connect to a custom IP:Port below."
        : "Bu oturumda nerede sürmek istediğini seç veya aşağıdan özel IP:Port ile bağlan.";
    draw->AddText(ImVec2(list_x, cur_y), kColTextSecondary, subtitle);
    PopOptionalFont(m_fonts.regular);

    // Sleek compact "Yenile" / "Refresh" button in top-right header
    {
        const uint64_t now_tick = GetTickCount64();
        const bool recently_refreshed = (m_last_refresh_click_tick != 0) &&
                                        (now_tick - m_last_refresh_click_tick < 650ULL);
        const char* refresh_lbl = recently_refreshed
            ? (is_english ? "Scanning..." : "Taranıyor...")
            : (is_english ? "Refresh" : "Yenile");
        const float refresh_w = recently_refreshed ? 122.0f : 104.0f;
        const float refresh_h = 34.0f;
        ImGui::SetCursorScreenPos(ImVec2(list_x + list_w - refresh_w, header_top_y + 10.0f));
        if (GlassOutlineButton("##lobby_refresh_servers", refresh_lbl, ImVec2(refresh_w, refresh_h),
                               recently_refreshed ? kColAmber : IM_COL32(245, 158, 11, 120),
                               kColAmber,
                               recently_refreshed ? kColAmberLight : kColTextPrimary,
                               m_fonts.bold, 7.0f)) {
            m_last_refresh_click_tick = now_tick;
            ForceRefreshNow();
        }
    }

    cur_y += 32.0f;

    // Top Status / Ban / Error Banner (Non-blocking, never locks other server cards!)
    if (has_banner) {
        const float bh = 50.0f;
        const ImVec2 b0(list_x, cur_y);
        const ImVec2 b1(list_x + list_w, cur_y + bh);

        if (b_kind == LobbyBannerKind::Progress) {
            draw->AddRectFilled(b0, b1, IM_COL32(28, 24, 16, 236), 9.0f);
            draw->AddRect(b0, b1, kColBorderAmber, 9.0f, 0, 1.4f);
            draw->AddRectFilled(b0, ImVec2(b0.x + 4.0f, b1.y), kColAmber, 9.0f);

            const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 7.0f);
            draw->AddCircleFilled(ImVec2(b0.x + 22.0f, (b0.y + b1.y) * 0.5f),
                                  5.0f, IM_COL32(251, 191, 36, static_cast<int>(150 + 105 * pulse)), 16);

            PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
            std::string target_lbl = m_ctrl.banner_text() + "  (" +
                                     m_ctrl.pending_host() + ":" + std::to_string(m_ctrl.pending_port()) + ")";
            draw->AddText(ImVec2(b0.x + 38.0f, b0.y + 15.0f), kColAmberLight, target_lbl.c_str());
            PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);

            ImGui::SetCursorScreenPos(ImVec2(b1.x - 94.0f, b0.y + 10.0f));
            if (GlassOutlineButton("##lobby_cancel_connect", is_english ? "Cancel" : "İptal",
                                   ImVec2(80.0f, 30.0f), kColBorderSubtle, kColCoral,
                                   kColTextSecondary, m_fonts.regular, 6.0f)) {
                m_ctrl.cancel_connect_flow();
            }
        } else if (b_kind == LobbyBannerKind::Banned) {
            draw->AddRectFilled(b0, b1, IM_COL32(42, 16, 18, 240), 9.0f);
            draw->AddRect(b0, b1, IM_COL32(239, 68, 68, 210), 9.0f, 0, 1.5f);
            draw->AddRectFilled(b0, ImVec2(b0.x + 5.0f, b1.y), kColCoral, 9.0f);

            PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
            const char* ban_hdr = is_english
                ? "BANNED FROM THIS SERVER — Select any other server below to continue:"
                : "BU SUNUCUDAN YASAKLANDINIZ — Diğer sunuculardan birini seçerek hemen oyuna girebilirsiniz:";
            draw->AddText(ImVec2(b0.x + 18.0f, b0.y + 7.0f), IM_COL32(254, 202, 202, 255), ban_hdr);
            PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);

            PushOptionalFont(m_fonts.regular);
            draw->AddText(ImVec2(b0.x + 18.0f, b0.y + 26.0f), kColTextPrimary, m_ctrl.banner_text().c_str());
            PopOptionalFont(m_fonts.regular);
        } else {
            draw->AddRectFilled(b0, b1, IM_COL32(36, 18, 18, 236), 9.0f);
            draw->AddRect(b0, b1, IM_COL32(239, 68, 68, 180), 9.0f, 0, 1.3f);
            draw->AddRectFilled(b0, ImVec2(b0.x + 4.0f, b1.y), kColCoral, 9.0f);

            PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
            draw->AddText(ImVec2(b0.x + 18.0f, b0.y + 15.0f), IM_COL32(254, 202, 202, 255),
                          m_ctrl.banner_text().c_str());
            PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
        }

        cur_y += bh + 12.0f;
    }

    // Render each illustrated horizontal server card (online cards first!)
    for (size_t vi = 0; vi < visible_indices.size(); ++vi) {
        const size_t i = visible_indices[vi];
        const auto& srv = servers[i];
        const bool is_selected = (i == m_ctrl.selected_server_index());
        const bool can_click = m_ctrl.can_select_server(i);
        const bool is_live_connected =
            net.is_connected() && !srv.host.empty() && srv.host == net.get_host() && srv.port == net.get_port();
        const bool show_online = srv.online || is_live_connected;

        const ImVec2 c0(list_x, cur_y);
        const ImVec2 c1(list_x + list_w, cur_y + card_h);

        ImGui::SetCursorScreenPos(c0);
        char btn_id[48];
        snprintf(btn_id, sizeof(btn_id), "##lobby_srv_card_%zu", i);
        const bool clicked = ImGui::InvisibleButton(btn_id, ImVec2(list_w, card_h));
        const bool hovered = can_click && ImGui::IsItemHovered();

        // Subtle warm outer glow on hover for online cards
        if (hovered) {
            draw->AddRectFilled(ImVec2(c0.x - 2.0f, c0.y - 2.0f), ImVec2(c1.x + 2.0f, c1.y + 2.0f),
                                IM_COL32(245, 158, 11, 34), 12.0f);
        }

        // Base dark carbon rounded card surface
        draw->AddRectFilled(c0, c1, IM_COL32(14, 17, 23, 245), 10.0f);

        // Distinct illustrated horizontal truck/highway banner strip with aspect-preserving UV crop
        float band_center_v = 0.56f;
        const LoadedBackgroundTexture* card_tex = pick_card_texture(srv, vi, band_center_v);

        if (card_tex && card_tex->srv && card_tex->width > 0 && card_tex->height > 0) {
            const float card_ar = list_w / (card_h > 1.0f ? card_h : 1.0f);
            const float tex_ar = static_cast<float>(card_tex->width) / static_cast<float>(card_tex->height);
            ImVec2 uv0(0.0f, 0.0f);
            ImVec2 uv1(1.0f, 1.0f);
            if (card_ar > tex_ar) {
                const float visible_h = (std::min)(1.0f, tex_ar / card_ar);
                const float clamped_center = (std::clamp)(band_center_v, visible_h * 0.5f, 1.0f - visible_h * 0.5f);
                uv0.y = clamped_center - visible_h * 0.5f;
                uv1.y = clamped_center + visible_h * 0.5f;
            } else {
                const float visible_w = (std::min)(1.0f, card_ar / tex_ar);
                uv0.x = (1.0f - visible_w) * 0.5f;
                uv1.x = 1.0f - uv0.x;
            }
            const ImU32 img_tint = can_click
                ? (hovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(236, 240, 248, 224))
                : IM_COL32(140, 148, 160, 120);
            draw->AddImageRounded(reinterpret_cast<ImTextureID>(card_tex->srv), c0, c1, uv0, uv1, img_tint, 10.0f);
        } else {
            // Graceful procedural amber highway ribbon fallback when no disk textures are present
            draw->PushClipRect(c0, c1, true);
            const ImU32 strip_l = can_click ? IM_COL32(18, 22, 32, 245) : IM_COL32(14, 17, 23, 235);
            const ImU32 strip_c = can_click ? IM_COL32(46, 32, 20, 235) : IM_COL32(22, 24, 30, 230);
            const ImU32 strip_r = can_click ? IM_COL32(22, 26, 36, 245) : IM_COL32(16, 18, 24, 235);
            const float mid_x = c0.x + list_w * 0.52f;
            draw->AddRectFilledMultiColor(c0, ImVec2(mid_x, c1.y), strip_l, strip_c, strip_c, strip_l);
            draw->AddRectFilledMultiColor(ImVec2(mid_x, c0.y), c1, strip_c, strip_r, strip_r, strip_c);
            if (can_click) {
                draw->AddLine(ImVec2(c0.x + list_w * 0.36f, c1.y),
                              ImVec2(c0.x + list_w * 0.68f, c0.y),
                              IM_COL32(245, 158, 11, hovered ? 75 : 44), 3.0f);
                draw->AddLine(ImVec2(c0.x + list_w * 0.42f, c1.y),
                              ImVec2(c0.x + list_w * 0.74f, c0.y),
                              IM_COL32(234, 88, 12, hovered ? 52 : 28), 2.0f);
            }
            draw->PopClipRect();
        }

        // Smooth left-to-right dark carbon gradient scrim:
        // rgba(11,13,17,0.92) left -> rgba(11,13,17,0.52) center -> rgba(11,13,17,0.88) right
        // (lifts subtly in center on hover so the illustrated truck photo shines through!)
        draw->PushClipRect(c0, c1, true);
        const float mid_x = c0.x + list_w * 0.52f;
        const int a_left   = can_click ? (hovered ? 222 : 235) : 238;
        const int a_center = can_click ? (hovered ? 108 : 133) : 198;
        const int a_right  = can_click ? (hovered ? 210 : 224) : 235;
        const ImU32 scrim_l = IM_COL32(11, 13, 17, a_left);
        const ImU32 scrim_c = IM_COL32(11, 13, 17, a_center);
        const ImU32 scrim_r = IM_COL32(11, 13, 17, a_right);
        draw->AddRectFilledMultiColor(c0, ImVec2(mid_x, c1.y), scrim_l, scrim_c, scrim_c, scrim_l);
        draw->AddRectFilledMultiColor(ImVec2(mid_x, c0.y), c1, scrim_c, scrim_r, scrim_r, scrim_c);

        // Left accent bar (coral if banned in session, emerald/amber on live online cards)
        if (srv.banned_in_session) {
            draw->AddRectFilled(c0, ImVec2(c0.x + 4.0f, c1.y), kColCoral);
        } else if (can_click && (is_selected || hovered || show_online)) {
            draw->AddRectFilled(c0, ImVec2(c0.x + 4.0f, c1.y),
                                (hovered || is_selected) ? kColAmber : IM_COL32(245, 158, 11, 175));
        }
        draw->PopClipRect();

        // Crisp card border (#F59E0B on hover, warm amber accent on online/selected, muted on offline)
        const ImU32 border = srv.banned_in_session ? IM_COL32(239, 68, 68, 175)
                           : !can_click            ? IM_COL32(255, 255, 255, 18)
                           : hovered               ? kColAmber
                           : is_selected           ? IM_COL32(245, 158, 11, 175)
                           : show_online           ? IM_COL32(245, 158, 11, 110)
                                                   : kColBorderSubtle;
        draw->AddRect(c0, c1, border, 10.0f, 0, hovered ? 2.0f : (show_online ? 1.25f : 1.0f));

        // Left column: Title + AI badge + local port pill + selected/banned badge + description
        const float lx = c0.x + 26.0f;
        const float title_y = c0.y + 20.0f;
        PushOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);
        const ImU32 name_col = can_click ? kColTextPrimary : kColTextMuted;
        draw->AddText(ImVec2(lx + 1.0f, title_y + 1.0f), IM_COL32(0, 0, 0, 150), srv.display_name.c_str());
        draw->AddText(ImVec2(lx, title_y), name_col, srv.display_name.c_str());
        ImVec2 name_sz = ImGui::CalcTextSize(srv.display_name.c_str());
        PopOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);

        float badge_x = lx + name_sz.x + 12.0f;
        const float badge_y = title_y + 4.0f;

        // Keep the badge row clear of the big driver counter on the right side of the card.
        const float rx_right = c1.x - 26.0f;
        const float badge_limit = rx_right - 130.0f;

        // Prominent "ÇEVRİMİÇİ" / "ONLINE" badge with a pulsing emerald status dot
        // on live cards so the responsive servers are instantly recognizable.
        if (show_online) {
            const char* on_lbl = is_english ? "ONLINE" : "ÇEVRİMİÇİ";
            PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
            const ImVec2 on_sz = ImGui::CalcTextSize(on_lbl);
            const float dot_r = 3.5f;
            const float pad = 8.0f;
            const float bw = (dot_r * 2.0f + 5.0f) + on_sz.x + (pad * 2.0f);
            const float bh = on_sz.y + 5.0f;
            if (badge_x + bw <= badge_limit) {
                draw->AddRectFilled(ImVec2(badge_x, badge_y), ImVec2(badge_x + bw, badge_y + bh),
                                    IM_COL32(16, 185, 129, 52), 5.0f);
                draw->AddRect(ImVec2(badge_x, badge_y), ImVec2(badge_x + bw, badge_y + bh),
                              IM_COL32(16, 185, 129, 190), 5.0f, 0, 1.0f);
                const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 4.0f);
                const ImVec2 dot_c(badge_x + pad + dot_r, badge_y + bh * 0.5f);
                draw->AddCircleFilled(dot_c, dot_r + 2.5f, IM_COL32(16, 185, 129, 45), 16);
                draw->AddCircleFilled(dot_c, dot_r, IM_COL32(52, 211, 153, static_cast<int>(195 + 60 * pulse)), 16);
                draw->AddText(ImVec2(badge_x + pad + dot_r * 2.0f + 5.0f, badge_y + 2.5f),
                              IM_COL32(110, 231, 183, 255), on_lbl);
                badge_x += bw + 9.0f;
            }
            PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
        }

        // AI Açık / AI Kapalı badge on queryable servers
        if (srv.queryable) {
            const char* ai_lbl = FormatAiTrafficBadge(srv.ai_traffic, is_english);
            PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
            ImVec2 ai_sz = ImGui::CalcTextSize(ai_lbl);
            const ImU32 ai_bg = srv.ai_traffic ? IM_COL32(16, 185, 129, 44) : IM_COL32(148, 163, 184, 30);
            const ImU32 ai_bd = srv.ai_traffic ? IM_COL32(16, 185, 129, 155) : IM_COL32(148, 163, 184, 105);
            const ImU32 ai_fg = srv.ai_traffic ? kColEmerald : kColTextSecondary;
            if (badge_x + ai_sz.x + 14.0f <= badge_limit) {
                draw->AddRectFilled(ImVec2(badge_x, badge_y),
                                    ImVec2(badge_x + ai_sz.x + 14.0f, badge_y + ai_sz.y + 4.0f), ai_bg, 5.0f);
                draw->AddRect(ImVec2(badge_x, badge_y),
                              ImVec2(badge_x + ai_sz.x + 14.0f, badge_y + ai_sz.y + 4.0f), ai_bd, 5.0f, 0, 1.0f);
                draw->AddText(ImVec2(badge_x + 7.0f, badge_y + 2.0f), ai_fg, ai_lbl);
                badge_x += ai_sz.x + 22.0f;
            }
            PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
        }

        // Exact responding host:port pill on auto-detected Local Server card (24699 or 7777)
        if (srv.is_local_auto && show_online) {
            char ep_buf[48];
            snprintf(ep_buf, sizeof(ep_buf), "%s:%u", srv.host.c_str(), static_cast<unsigned>(srv.port));
            PushOptionalFont(m_fonts.regular);
            ImVec2 ep_sz = ImGui::CalcTextSize(ep_buf);
            if (badge_x + ep_sz.x + 14.0f <= badge_limit) {
                draw->AddRectFilled(ImVec2(badge_x, badge_y),
                                    ImVec2(badge_x + ep_sz.x + 14.0f, badge_y + ep_sz.y + 4.0f),
                                    IM_COL32(16, 185, 129, 32), 5.0f);
                draw->AddRect(ImVec2(badge_x, badge_y),
                              ImVec2(badge_x + ep_sz.x + 14.0f, badge_y + ep_sz.y + 4.0f),
                              IM_COL32(16, 185, 129, 125), 5.0f, 0, 1.0f);
                draw->AddText(ImVec2(badge_x + 7.0f, badge_y + 2.0f), IM_COL32(110, 231, 183, 255), ep_buf);
                badge_x += ep_sz.x + 22.0f;
            }
            PopOptionalFont(m_fonts.regular);
        }

        if (srv.banned_in_session) {
            const char* ban_tag = is_english ? "BANNED" : "YASAKLI";
            PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
            ImVec2 bt_sz = ImGui::CalcTextSize(ban_tag);
            draw->AddRectFilled(ImVec2(badge_x, badge_y),
                                ImVec2(badge_x + bt_sz.x + 14.0f, badge_y + bt_sz.y + 4.0f),
                                IM_COL32(239, 68, 68, 45), 5.0f);
            draw->AddRect(ImVec2(badge_x, badge_y),
                          ImVec2(badge_x + bt_sz.x + 14.0f, badge_y + bt_sz.y + 4.0f),
                          kColCoral, 5.0f, 0, 1.0f);
            draw->AddText(ImVec2(badge_x + 7.0f, badge_y + 2.0f), IM_COL32(254, 202, 202, 255), ban_tag);
            badge_x += bt_sz.x + 22.0f;
            PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
        } else if (is_selected && can_click) {
            const char* sel_tag = is_english ? "SELECTED" : "SEÇİLİ";
            PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
            ImVec2 st_sz = ImGui::CalcTextSize(sel_tag);
            draw->AddRectFilled(ImVec2(badge_x, badge_y),
                                ImVec2(badge_x + st_sz.x + 14.0f, badge_y + st_sz.y + 4.0f),
                                IM_COL32(245, 158, 11, 46), 5.0f);
            draw->AddRect(ImVec2(badge_x, badge_y),
                          ImVec2(badge_x + st_sz.x + 14.0f, badge_y + st_sz.y + 4.0f),
                          kColBorderAmber, 5.0f, 0, 1.0f);
            draw->AddText(ImVec2(badge_x + 7.0f, badge_y + 2.0f), kColAmberLight, sel_tag);
            PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
        }

        PushOptionalFont(m_fonts.regular);
        const char* desc = (srv.banned_in_session && !srv.ban_notice.empty())
            ? srv.ban_notice.c_str()
            : (is_english ? srv.desc_en.c_str() : srv.desc_tr.c_str());
        const ImU32 desc_col = srv.banned_in_session
            ? IM_COL32(252, 165, 165, 255)
            : (can_click ? kColTextSecondary : kColTextMuted);
        draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                      ImVec2(lx, c0.y + 58.0f),
                      desc_col, desc, nullptr, list_w * 0.62f);
        PopOptionalFont(m_fonts.regular);

        // Right column: LARGE, high-contrast driver counter ("X / 128 sürücü çevrimiçi")
        // with its emerald -> amber -> coral capacity bar right underneath.
        // Live cards get the hero number in bright amber; offline/secondary cards stay muted grey.
        const bool card_live = show_online;
        DrawDriverCounterBlock(draw, m_fonts,
                               srv.players_online,
                               srv.max_players,
                               srv.ping_ms,
                               card_live,
                               is_english,
                               rx_right,
                               c0.y);

        // Handle click ONLY for clickable online cards via SharedMem v3 Ticket Broker
        if (clicked && can_click) {
            m_ctrl.begin_connect_server(i, false, GetTickCount64(), is_english);
        }

        cur_y += card_h + card_gap;
    }

    // Custom Server (IP:Port) Row below the cards
    {
        const float row_h = 56.0f;
        const ImVec2 r0(list_x, cur_y + 2.0f);
        const ImVec2 r1(list_x + list_w, cur_y + 2.0f + row_h);
        draw->AddRectFilled(r0, r1, kColCardSurface, 10.0f);
        draw->AddRect(r0, r1, kColBorderSubtle, 10.0f, 0, 1.0f);

        PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
        const char* custom_lbl = is_english
            ? "Custom Server (IP / Domain : Port)"
            : "Özel Sunucu (IP / Alan Adı : Port)";
        draw->AddText(ImVec2(r0.x + 22.0f, r0.y + 18.0f), kColAmberLight, custom_lbl);
        ImVec2 lbl_sz = ImGui::CalcTextSize(custom_lbl);
        PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);

        const float btn_w = 134.0f;
        const float input_x = r0.x + 38.0f + lbl_sz.x;
        const float input_w = (std::max)(180.0f, (r1.x - 22.0f - btn_w - 14.0f) - input_x);

        ImGui::SetCursorScreenPos(ImVec2(input_x, r0.y + 11.0f));
        ImGui::PushItemWidth(input_w);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 8.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.055f, 0.071f, 0.098f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.961f, 0.620f, 0.043f, 0.45f));
        PushOptionalFont(m_fonts.regular);
        if (m_focus_custom_input || m_ctrl.consume_custom_input_focus_request()) {
            ImGui::SetKeyboardFocusHere();
            m_focus_custom_input = false;
        }
        const char* hint_txt = is_english
            ? "127.0.0.1:24699, 127.0.0.1:7777 or 127.0.0.1"
            : "127.0.0.1:24699, 127.0.0.1:7777 veya 127.0.0.1";
        bool enter_pressed = ImGui::InputTextWithHint(
            "##lobby_custom_ip_port", hint_txt, m_custom_addr_buf, sizeof(m_custom_addr_buf),
            ImGuiInputTextFlags_EnterReturnsTrue);
        PopOptionalFont(m_fonts.regular);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(2);
        ImGui::PopItemWidth();

        ImGui::SetCursorScreenPos(ImVec2(r1.x - 20.0f - btn_w, r0.y + 10.0f));
        const char* conn_lbl = is_english ? "Connect" : "Bağlan";
        bool btn_pressed = GradientActionButton(
            "##lobby_custom_connect_btn", conn_lbl, ImVec2(btn_w, 36.0f),
            kColAmber, kColOrange,
            IM_COL32(251, 191, 36, 255), IM_COL32(245, 118, 22, 255),
            IM_COL32(15, 18, 24, 255), m_fonts.bold, 7.0f);

        if (enter_pressed || btn_pressed) {
            if (IsBlankHostPort(m_custom_addr_buf)) {
                // Empty box: focus input cleanly without showing a red error banner
                m_focus_custom_input = true;
            } else if (m_ctrl.begin_connect_custom(m_custom_addr_buf, false, GetTickCount64(), is_english)) {
                const std::string normalized =
                    m_ctrl.pending_host() + ":" + std::to_string(m_ctrl.pending_port());
                std::strncpy(m_custom_addr_buf, normalized.c_str(), sizeof(m_custom_addr_buf) - 1);
                m_custom_addr_buf[sizeof(m_custom_addr_buf) - 1] = '\0';
            }
        }
    }

    // Bottom footer hints
    PushOptionalFont(m_fonts.regular);
    const std::string footer_left = is_english
        ? (std::string("TruckRoadMP  ·  Multiplayer  ·  ") + kLobbyVersionString)
        : (std::string("TruckRoadMP  ·  Çok Oyunculu  ·  ") + kLobbyVersionString);
    draw->AddText(ImVec2(44.0f, h - 38.0f), kColTextMuted, footer_left.c_str());
    const char* hint = is_english
        ? "ESC: Back to Welcome  ·  F9: Reopen Lobby in Menu"
        : "ESC: Geri Dön  ·  F9: Menüde Lobiyi Yeniden Aç";
    ImVec2 hsz = ImGui::CalcTextSize(hint);
    draw->AddText(ImVec2(w - 44.0f - hsz.x, h - 38.0f), kColTextMuted, hint);
    PopOptionalFont(m_fonts.regular);
}

// ============================================================================
// Exit Confirmation Modal
// ============================================================================

void LobbyUiRuntime::render_exit_confirm_modal(float w, float h, bool is_english) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(w, h), IM_COL32(6, 8, 12, 185));

    const float mw = 400.0f;
    const float mh = 176.0f;
    const float mx = (w - mw) * 0.5f;
    const float my = (h - mh) * 0.5f;
    const ImVec2 m0(mx, my);
    const ImVec2 m1(mx + mw, my + mh);

    draw->AddRectFilled(m0, m1, kColGlassPanel, 12.0f);
    draw->AddRect(m0, m1, kColBorderAmber, 12.0f, 0, 1.2f);

    PushOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);
    draw->AddText(ImVec2(mx + 24.0f, my + 22.0f), kColTextPrimary,
                  is_english ? "Exit Euro Truck Simulator 2?" : "Oyundan çıkılsın mı?");
    PopOptionalFont(m_fonts.heading ? m_fonts.heading : m_fonts.bold);

    PushOptionalFont(m_fonts.regular);
    draw->AddText(ImVec2(mx + 24.0f, my + 60.0f), kColTextSecondary,
                  is_english ? "Your multiplayer session will close cleanly."
                             : "Çok oyunculu oturumunuz güvenli şekilde kapatılacak.");
    PopOptionalFont(m_fonts.regular);

    const float btn_y = my + mh - 56.0f;
    const float btn_w = (mw - 60.0f) * 0.5f;

    ImGui::SetCursorScreenPos(ImVec2(mx + 24.0f, btn_y));
    if (GlassOutlineButton("##lobby_exit_cancel", is_english ? "Cancel" : "İptal",
                           ImVec2(btn_w, 36.0f), kColBorderSubtle, kColBorderAmber,
                           kColTextPrimary, m_fonts.bold, 7.0f)) {
        m_ctrl.set_exit_confirm_open(false);
    }

    ImGui::SetCursorScreenPos(ImVec2(mx + 36.0f + btn_w, btn_y));
    if (GradientActionButton("##lobby_exit_confirm", is_english ? "Yes, Exit" : "Evet, Çık",
                             ImVec2(btn_w, 36.0f),
                             kColCoral, IM_COL32(185, 28, 28, 255),
                             IM_COL32(248, 113, 113, 255), kColCoral,
                             kColTextPrimary, m_fonts.bold, 7.0f)) {
        m_ctrl.set_exit_confirm_open(false);
        HWND hwnd = DirectXHook::get_game_hwnd();
        if (hwnd) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
    }
}

// ============================================================================
// Compact Main-Menu Reopen Pill (when !in_game && LobbyState::Dismissed)
// ============================================================================

void LobbyUiRuntime::render_reopen_pill(bool is_english) {
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    if (!draw) return;

    const char* label = is_english
        ? "Lobby / Change Server  [F9]"
        : "Lobi / Sunucu Değiştir  [F9]";

    PushOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
    ImVec2 tsz = ImGui::CalcTextSize(label);
    const float x0 = 15.0f;
    const float y0 = 54.0f;
    const float pad_x = 14.0f;
    const float pad_y = 7.0f;
    const ImVec2 p0(x0, y0);
    const ImVec2 p1(x0 + tsz.x + pad_x * 2.0f + 16.0f, y0 + tsz.y + pad_y * 2.0f);

    m_reopen_pill_min = p0;
    m_reopen_pill_max = p1;
    m_reopen_pill_visible = true;

    // Check cursor hover cleanly without stealing ETS 2 mouse
    POINT pt{};
    bool hovered = false;
    HWND hwnd = DirectXHook::get_game_hwnd();
    if (GetCursorPos(&pt) && hwnd) {
        ScreenToClient(hwnd, &pt);
        hovered = hit_test_reopen_pill(static_cast<float>(pt.x), static_cast<float>(pt.y));
    }

    draw->AddRectFilled(p0, p1, hovered ? IM_COL32(26, 32, 44, 238) : IM_COL32(14, 18, 25, 220), 7.0f);
    draw->AddRect(p0, p1, hovered ? kColAmber : IM_COL32(245, 158, 11, 130), 7.0f, 0, hovered ? 1.5f : 1.0f);
    draw->AddCircleFilled(ImVec2(p0.x + 12.0f, (p0.y + p1.y) * 0.5f), 4.0f, kColAmber, 12);
    draw->AddText(ImVec2(p0.x + 22.0f, p0.y + pad_y), hovered ? kColAmberLight : kColTextPrimary, label);
    PopOptionalFont(m_fonts.bold ? m_fonts.bold : m_fonts.regular);
}

// ============================================================================
// Top-Level Render Dispatch
// ============================================================================

void LobbyUiRuntime::render(NetworkClient& net, const VehicleTelemetryData& telemetry, bool is_english) {
    m_active_net = &net;

    // 1. CRITICAL: Auto-dismiss the instant player enters driving!
    m_ctrl.sync_game_state(telemetry.in_game);

    // 2. Non-blocking per-frame poll of SharedMem v3 ticket broker & NetClient handshake
    if (m_ctrl.connect_flow_state() == ConnectFlowState::Handshaking) {
        const HandshakeStatus hs = net.get_handshake_status();
        if (hs == HandshakeStatus::Connected) {
            m_ctrl.report_handshake_outcome(BrokerHandshakeOutcome::Accepted);
        } else if (hs == HandshakeStatus::RejectedBanned) {
            m_ctrl.report_handshake_outcome(BrokerHandshakeOutcome::RejectedBanned, net.get_handshake_detail());
        } else if (hs == HandshakeStatus::RejectedAuth) {
            m_ctrl.report_handshake_outcome(BrokerHandshakeOutcome::RejectedAuth, net.get_handshake_detail());
        } else if (hs == HandshakeStatus::Unreachable) {
            m_ctrl.report_handshake_outcome(BrokerHandshakeOutcome::Unreachable, net.get_handshake_detail());
        }
    }
    m_ctrl.tick_connect_flow(GetTickCount64(), is_english);

    const bool open = m_ctrl.is_open(telemetry.in_game);
    const bool was_active = m_poll_active.exchange(open);
    if (open && !was_active) {
        trigger_immediate_poll();
    }

    if (open) {
        drain_poll_results(net);
    }

    if (!open) {
        if (!telemetry.in_game) {
            render_reopen_pill(is_english);
        } else {
            m_reopen_pill_visible = false;
        }
        return;
    }

    m_reopen_pill_visible = false;

    ImGuiIO& io = ImGui::GetIO();
    const float w = (io.DisplaySize.x > 100.0f) ? io.DisplaySize.x : 1920.0f;
    const float h = (io.DisplaySize.y > 100.0f) ? io.DisplaySize.y : 1080.0f;

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.043f, 0.051f, 0.067f, 1.0f));

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoScrollbar |
                             ImGuiWindowFlags_NoScrollWithMouse |
                             ImGuiWindowFlags_NoBringToFrontOnFocus;

    if (ImGui::Begin("##TruckRoadFullscreenLobby", nullptr, flags)) {
        if (m_ctrl.state() == LobbyState::ServerSelect) {
            render_server_select_screen(net, w, h, is_english);
        } else {
            render_welcome_screen(net, w, h, is_english);
        }
    }
    ImGui::End();

    ImGui::PopStyleColor(1);
    ImGui::PopStyleVar(3);
}

} // namespace lobby
} // namespace TruckRoad
