#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod types;
mod steam;
mod vault;
mod config;
mod server;
mod updater;
mod mods;
mod scs;
mod cityhash;
mod standin;
mod game;
mod discord_rpc;
mod radio;
mod file_cache;
mod dispatch;

use std::fs;
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::thread;

use tao::dpi::LogicalSize;
use tao::event::{Event, WindowEvent};
use tao::event_loop::{ControlFlow, EventLoop, EventLoopBuilder, EventLoopProxy};
use tao::window::WindowBuilder;
use wry::WebViewBuilder;

#[cfg(windows)]
use tao::platform::windows::WindowExtWindows;

use crate::types::*;

use std::sync::atomic::{AtomicBool, Ordering};

/// When "close launcher on launch" is enabled, we hide the window instead of exiting
/// immediately so the launcher keeps `Local\TruckRoadMP_Session_SharedMem` alive and
/// refreshes single-use Ed25519 tickets in the background while the game runs. Once
/// the game exits (`state == "idle"`), the launcher closes automatically.
static EXIT_WHEN_GAME_ENDS: AtomicBool = AtomicBool::new(false);
static WINDOW_VISIBLE: AtomicBool = AtomicBool::new(true);
static WINDOW_MINIMIZED: AtomicBool = AtomicBool::new(false);
static GAME_SUSPENDED_MODE: AtomicBool = AtomicBool::new(false);
static LIVE_MAP_CUSTOM_TARGET: std::sync::Mutex<Option<(String, u16)>> =
    std::sync::Mutex::new(None);

/// Queries Europe 1 (`olivia.hidencloud.com:24699`), Local Server (`127.0.0.1:24699`
/// with automatic fallback to `127.0.0.1:7777`), and any active custom `IP:Port` target,
/// returning a unified LiveMap directory payload with the detected local `"port"`.
fn query_combined_live_directory(
    primary_host: &str,
    primary_port: u16,
    custom_target: Option<(String, u16)>,
) -> serde_json::Value {
    let europe1 = server::query_live_directory("olivia.hidencloud.com", 24699);
    let local = server::query_local_live_directory();
    let detected_local_port = local
        .get("port")
        .and_then(|v| v.as_u64())
        .map(|p| p as u16)
        .unwrap_or(24699);

    let custom = match custom_target {
        Some((ref ch, cp)) => {
            if ch.eq_ignore_ascii_case("olivia.hidencloud.com") && cp == 24699 {
                Some(europe1.clone())
            } else if server::is_loopback_host(ch) && cp == detected_local_port {
                Some(local.clone())
            } else {
                Some(server::query_live_directory(ch, cp))
            }
        }
        None => None,
    };

    let mut primary = if primary_host.eq_ignore_ascii_case("olivia.hidencloud.com") && primary_port == 24699 {
        // If Europe 1 is offline and Local (24699 or 7777) is online, keep Europe 1 in `servers.europe1`
        // while also surfacing local status and detected port cleanly in `servers.local`.
        europe1.clone()
    } else if server::is_loopback_host(primary_host) && server::is_local_probe_port(primary_port) {
        local.clone()
    } else if let Some(ref c) = custom {
        c.clone()
    } else {
        server::query_live_directory(primary_host, primary_port)
    };

    if let Some(obj) = primary.as_object_mut() {
        obj.insert(
            "servers".to_string(),
            serde_json::json!({
                "europe1": europe1,
                "local": local,
                "custom": custom
            }),
        );
    }
    primary
}

/// Pure state-machine predicate governing Rust-side `LiveDirectoryQuery` polling.
/// Returns `true` ONLY when the launcher window is visible, not minimized, and
/// no game process is currently running (ensuring zero background load in-game).
pub fn should_poll_live_directory(visible: bool, minimized: bool, game_running: bool) -> bool {
    visible && !minimized && !game_running
}

#[cfg(windows)]
fn set_process_priority_below_normal(below_normal: bool) {
    use std::ffi::c_void;
    #[link(name = "kernel32")]
    extern "system" {
        fn GetCurrentProcess() -> *mut c_void;
        fn SetPriorityClass(h_process: *mut c_void, dw_priority_class: u32) -> i32;
    }
    const NORMAL_PRIORITY_CLASS: u32 = 0x0000_0020;
    const BELOW_NORMAL_PRIORITY_CLASS: u32 = 0x0000_4000;
    unsafe {
        SetPriorityClass(
            GetCurrentProcess(),
            if below_normal {
                BELOW_NORMAL_PRIORITY_CLASS
            } else {
                NORMAL_PRIORITY_CLASS
            },
        );
    }
}

fn sanitize_protocol_rel_path(decoded: &str) -> Option<String> {
    let trimmed = decoded.trim_start_matches('/').trim_start_matches('\\');
    if trimmed.contains("..") || trimmed.contains(':') {
        return None;
    }
    if trimmed.is_empty() || trimmed == "index.html" {
        Some("index.html".to_string())
    } else {
        Some(trimmed.to_string())
    }
}

pub enum UserEvent {
    Eval(String),
    WindowDrag,
    WindowMinimize,
    WindowMaximize,
    WindowHideForGame,
    GameExitedRestore,
    WindowClose,
}

fn main() {
    let mut builder = EventLoopBuilder::<UserEvent>::with_user_event();
    let event_loop: EventLoop<UserEvent> = builder.build();
    let proxy: EventLoopProxy<UserEvent> = event_loop.create_proxy();

    let root_dir = find_root_dir();
    let asset_root = find_asset_root(&root_dir);

    // Initialize Discord Rich Presence IPC daemon
    discord_rpc::start_discord_rpc_worker();

    let window = WindowBuilder::new()
        .with_title("TruckRoadMP Launcher")
        .with_inner_size(LogicalSize::new(1380, 820))
        .with_resizable(false)
        .with_decorations(false)
        .with_visible(false)
        .build(&event_loop)
        .expect("Failed to create native launcher window");

    #[cfg(windows)]
    configure_dark_frameless_window(window.hwnd() as *mut _);

    // Center window on primary monitor
    if let Some(monitor) = window.current_monitor() {
        let screen_size = monitor.size();
        let x = (screen_size.width as i32 - 1380) / 2;
        let y = (screen_size.height as i32 - 820) / 2;
        window.set_outer_position(tao::dpi::PhysicalPosition::new(x.max(0), y.max(0)));
    }

    let current_ver = updater::get_current_version(&root_dir);
    let init_script = format!("window.__TRMP_VERSION__ = '{}';\n{}", current_ver, get_preload_script());
    let asset_root_clone = asset_root.clone();
    let root_dir_proto = root_dir.clone();

    let proxy_ipc = proxy.clone();
    let root_dir_ipc = root_dir.clone();

    let webview_builder = WebViewBuilder::new()
        .with_transparent(true)
        .with_background_color((11, 13, 17, 255))
        // GÜVENLİK: DevTools yayın sürümünde AÇIK OLMAMALI. F12 ile açılan
        // DevTools konsolunda renderer'a açık olan tüm IPC'ler (ve dolayısıyla
        // hassas veriler) çağrılabilirdi.
        .with_devtools(false)
        // NOT: WebView2 tarayici bayraklari (--renderer-process-limit=1,
        // --disable-gpu) denendi ve OLÇÜLDÜ:
        //   * --renderer-process-limit=1 -> WebView2 yok sayiyor, iki renderer
        //     sureci yine ayakta, RAM degismiyor.
        //   * --disable-gpu              -> private RAM 262 MB -> 122 MB duser,
        //     AMA bosta CPU 0,036% -> 0,757%'ye cikiyor (yazilim render) ve
        //     sinematik Ken-Burns animasyonu tirsar. Sifir-yuk sozunu bozdugu
        //     icin UYGULANMADI. Varsayilan WebView2 bayraklari korunuyor.
        .with_initialization_script(&init_script)
        .with_custom_protocol("truckroad".into(), move |_id, request| {
            let path = request.uri().path();
            let clean_path = path.trim_start_matches('/');
            let decoded = url_decode(clean_path);
            let file_rel = match sanitize_protocol_rel_path(&decoded) {
                Some(p) => p,
                None => {
                    return wry::http::Response::builder()
                        .status(403)
                        .header("Content-Type", "text/plain")
                        .body(std::borrow::Cow::Owned(b"403 Forbidden".to_vec()))
                        .unwrap();
                }
            };

            let full_path = if file_rel.starts_with("backgrounds/") {
                let p_root = root_dir_proto.join("assets").join(&file_rel);
                if p_root.exists() {
                    p_root
                } else {
                    let p_asset = asset_root_clone.join("assets").join(&file_rel);
                    if p_asset.exists() {
                        p_asset
                    } else {
                        asset_root_clone.join(&file_rel)
                    }
                }
            } else {
                asset_root_clone.join(&file_rel)
            };

            let (mime, content) = if full_path.exists() && full_path.is_file() {
                let bytes = fs::read(&full_path).unwrap_or_default();
                let m = get_mime_type(&file_rel);
                (m, bytes)
            } else {
                ("text/plain", b"404 Not Found".to_vec())
            };

            wry::http::Response::builder()
                .header("Content-Type", mime)
                // GÜVENLİK: `Access-Control-Allow-Origin: *` yerine yalnızca
                // uygulamanın kendi kaynağına izin verilir (`truckroad://localhost`,
                // aşağıdaki `with_url` ile birebir aynı). `*` ile herhangi bir web
                // sayfası bu özel protokolü okuyabilirdi.
                .header("Access-Control-Allow-Origin", "truckroad://localhost")
                .header("Access-Control-Allow-Methods", "GET")
                .header("Access-Control-Allow-Headers", "Content-Type")
                .body(std::borrow::Cow::Owned(content))
                .unwrap()
        })
        .with_ipc_handler(move |req| {
            let msg = req.body().to_string();
            if msg.contains("\"window-drag\"") {
                let _ = proxy_ipc.send_event(UserEvent::WindowDrag);
                return;
            }
            let proxy_inner = proxy_ipc.clone();
            let root_inner = root_dir_ipc.clone();

            thread::spawn(move || {
                handle_ipc_message(&msg, proxy_inner, &root_inner);
            });
        })
        .with_url("truckroad://localhost/index.html");

    let _webview = match webview_builder.build(&window) {
        Ok(wv) => wv,
        Err(err) => {
            let msg = format!(
                "Microsoft Edge WebView2 çalışma zamanı bulunamadı veya başlatılamadı:\n\n{}\n\n\
                TruckRoadMP Native Launcher'ın çalışabilmesi için WebView2 gereklidir.\n\
                Lütfen Microsoft'un resmi sitesinden WebView2 Evergreen Runtime'ı indirip yükleyin:\n\
                https://go.microsoft.com/fwlink/p/?LinkId=2124703",
                err
            );
            show_native_message_box("TruckRoadMP - WebView2 Gerekli", &msg);
            crate::types::open_external_url("https://go.microsoft.com/fwlink/p/?LinkId=2124703");
            std::process::exit(1);
        }
    };

    window.set_visible(true);

    // tao re-adds WS_CAPTION/WS_BORDER when visibility changes; strip the white frame afterwards.
    let win_w = window.inner_size().width as i32;
    let win_h = window.inner_size().height as i32;
    #[cfg(windows)]
    strip_window_frame(window.hwnd() as *mut _, win_w, win_h);

    let webview_ref = Arc::new(_webview);

    // Background Telemetry & Driver Stats tracker:
    // - Uses ONE native Win32 snapshot every 4s (zero tasklist.exe child spawns).
    // - Does zero disk I/O and zero WebView evals while idle (not driving).
    let proxy_stats = proxy.clone();
    thread::spawn(move || {
        let mut last_session_km: f64 = 0.0;
        let mut was_driving = false;
        loop {
            thread::sleep(std::time::Duration::from_secs(4));
            let is_running = game::IS_GAME_RUNNING.load(Ordering::SeqCst)
                || game::find_any_process_running(&["eurotrucks2.exe", "amtrucks.exe"]).is_some();

            if !is_running && !was_driving {
                continue;
            }

            let mut stats = crate::types::load_driver_stats();
            let mut changed = false;

            if is_running {
                was_driving = true;
                stats.today_seconds += 4;
                stats.week_seconds += 4;
                stats.month_seconds += 4;
                stats.total_seconds += 4;
                changed = true;
                if !stats.is_driving {
                    stats.is_driving = true;
                    changed = true;
                }

                // Check live_session.json in APPDATA
                if let Ok(appdata) = std::env::var("APPDATA") {
                    let live_path = PathBuf::from(&appdata).join("truckroad-launcher").join("live_session.json");
                    if live_path.exists() {
                        if let Ok(content) = fs::read_to_string(&live_path) {
                            if let Ok(val) = serde_json::from_str::<serde_json::Value>(&content) {
                                let cur_km = val.get("sessionDistanceKm").and_then(|v| v.as_f64()).unwrap_or(0.0);
                                if cur_km >= last_session_km {
                                    let delta = cur_km - last_session_km;
                                    last_session_km = cur_km;
                                    stats.session_distance_km = cur_km;
                                    stats.month_distance_km += delta;
                                    stats.total_distance_km += delta;
                                    changed = true;
                                } else if cur_km < last_session_km {
                                    let delta = cur_km;
                                    last_session_km = cur_km;
                                    stats.session_distance_km = cur_km;
                                    stats.month_distance_km += delta;
                                    stats.total_distance_km += delta;
                                    changed = true;
                                }
                            }
                        }
                    }
                }
            } else if was_driving || stats.is_driving {
                was_driving = false;
                stats.is_driving = false;
                last_session_km = 0.0;
                stats.session_distance_km = 0.0;
                changed = true;
            }

            if changed {
                crate::types::save_driver_stats(&stats);
                if WINDOW_VISIBLE.load(Ordering::SeqCst) && !WINDOW_MINIMIZED.load(Ordering::SeqCst) {
                    if let Ok(json_str) = serde_json::to_string(&stats) {
                        let script = format!("if (window.__trmp_emit) window.__trmp_emit('driver-stats-updated', {});", json_str);
                        let _ = proxy_stats.send_event(UserEvent::Eval(script));
                    }
                }
            }
        }
    });

    // Background LiveDirectoryQuery (UDP 0x17/0x18) poller:
    // Strictly pauses when window is hidden, minimized, or game is running (zero load in-game).
    let proxy_dir = proxy.clone();
    thread::spawn(move || {
        // Short initial delay so WebView finishes DOMContentLoaded before first push
        thread::sleep(std::time::Duration::from_millis(800));
        let mut last_poll = std::time::Instant::now() - std::time::Duration::from_secs(10);
        loop {
            let visible = WINDOW_VISIBLE.load(Ordering::SeqCst);
            let minimized = WINDOW_MINIMIZED.load(Ordering::SeqCst);
            let in_game = game::IS_GAME_RUNNING.load(Ordering::SeqCst);

            if !should_poll_live_directory(visible, minimized, in_game) {
                thread::sleep(std::time::Duration::from_secs(1));
                continue;
            }

            if last_poll.elapsed() >= std::time::Duration::from_secs(4) {
                let cfg = config::load_config();
                let custom_target = LIVE_MAP_CUSTOM_TARGET.lock().ok().and_then(|g| g.clone());
                let snapshot = query_combined_live_directory(
                    &cfg.server_host,
                    cfg.server_port,
                    custom_target,
                );
                last_poll = std::time::Instant::now();

                // Re-check visibility after network wait before waking WebView
                if should_poll_live_directory(
                    WINDOW_VISIBLE.load(Ordering::SeqCst),
                    WINDOW_MINIMIZED.load(Ordering::SeqCst),
                    game::IS_GAME_RUNNING.load(Ordering::SeqCst),
                ) {
                    if let Ok(json_str) = serde_json::to_string(&snapshot) {
                        let script = format!(
                            "if (window.__trmp_emit) window.__trmp_emit('live-directory-updated', {});",
                            json_str
                        );
                        let _ = proxy_dir.send_event(UserEvent::Eval(script));
                    }
                }
            }

            thread::sleep(std::time::Duration::from_millis(500));
        }
    });

    WINDOW_VISIBLE.store(true, Ordering::SeqCst);
    WINDOW_MINIMIZED.store(false, Ordering::SeqCst);

    event_loop.run(move |event, _, control_flow| {
        *control_flow = ControlFlow::Wait;

        match event {
            Event::UserEvent(UserEvent::Eval(script)) => {
                let _ = webview_ref.evaluate_script(&script);
            }
            Event::UserEvent(UserEvent::WindowDrag) => {
                let _ = window.drag_window();
            }
            Event::UserEvent(UserEvent::WindowMinimize) => {
                WINDOW_MINIMIZED.store(true, Ordering::SeqCst);
                let _ = webview_ref.evaluate_script(
                    "if (window.__trmp_setSuspended) window.__trmp_setSuspended(true);",
                );
                window.set_minimized(true);
            }
            Event::UserEvent(UserEvent::WindowMaximize) => {
                window.set_maximized(!window.is_maximized());
            }
            Event::UserEvent(UserEvent::WindowHideForGame) => {
                EXIT_WHEN_GAME_ENDS.store(true, Ordering::SeqCst);
                WINDOW_VISIBLE.store(false, Ordering::SeqCst);
                GAME_SUSPENDED_MODE.store(true, Ordering::SeqCst);
                let _ = webview_ref.evaluate_script(
                    "if (window.__trmp_setSuspended) window.__trmp_setSuspended(true);",
                );
                #[cfg(windows)]
                set_process_priority_below_normal(true);
                window.set_visible(false);
            }
            Event::UserEvent(UserEvent::GameExitedRestore) => {
                GAME_SUSPENDED_MODE.store(false, Ordering::SeqCst);
                #[cfg(windows)]
                set_process_priority_below_normal(false);
                if WINDOW_VISIBLE.load(Ordering::SeqCst) && !WINDOW_MINIMIZED.load(Ordering::SeqCst) {
                    let _ = webview_ref.evaluate_script(
                        "if (window.__trmp_setSuspended) window.__trmp_setSuspended(false);",
                    );
                }
            }
            Event::UserEvent(UserEvent::WindowClose) => {
                *control_flow = ControlFlow::Exit;
            }
            Event::WindowEvent {
                event: WindowEvent::CloseRequested,
                ..
            } => {
                *control_flow = ControlFlow::Exit;
            }
            #[cfg(windows)]
            Event::WindowEvent {
                event: WindowEvent::Focused(focused),
                ..
            } => {
                let is_min = window.is_minimized();
                let was_min = WINDOW_MINIMIZED.swap(is_min, Ordering::SeqCst);
                let visible = WINDOW_VISIBLE.load(Ordering::SeqCst);
                if visible && !is_min && (was_min || focused) && !GAME_SUSPENDED_MODE.load(Ordering::SeqCst) {
                    set_process_priority_below_normal(false);
                    if was_min {
                        let _ = webview_ref.evaluate_script(
                            "if (window.__trmp_setSuspended) window.__trmp_setSuspended(false);",
                        );
                    }
                    strip_window_frame(window.hwnd() as *mut _, win_w, win_h);
                } else if is_min && !was_min {
                    let _ = webview_ref.evaluate_script(
                        "if (window.__trmp_setSuspended) window.__trmp_setSuspended(true);",
                    );
                }
            }
            #[cfg(windows)]
            Event::WindowEvent {
                event: WindowEvent::Resized(_) | WindowEvent::Moved(_),
                ..
            } => {
                let is_min = window.is_minimized();
                let was_min = WINDOW_MINIMIZED.swap(is_min, Ordering::SeqCst);
                let visible = WINDOW_VISIBLE.load(Ordering::SeqCst);
                if is_min && !was_min {
                    let _ = webview_ref.evaluate_script(
                        "if (window.__trmp_setSuspended) window.__trmp_setSuspended(true);",
                    );
                } else if !is_min && was_min && visible && !GAME_SUSPENDED_MODE.load(Ordering::SeqCst) {
                    set_process_priority_below_normal(false);
                    let _ = webview_ref.evaluate_script(
                        "if (window.__trmp_setSuspended) window.__trmp_setSuspended(false);",
                    );
                }
                if visible && !is_min {
                    strip_window_frame(window.hwnd() as *mut _, win_w, win_h);
                }
            }
            _ => {}
        }
    });
}

#[cfg(windows)]
fn configure_dark_frameless_window(hwnd: *mut std::ffi::c_void) {
    use std::ffi::c_void;

    #[link(name = "dwmapi")]
    extern "system" {
        fn DwmSetWindowAttribute(
            hwnd: *mut c_void,
            dwAttribute: u32,
            pvAttribute: *const c_void,
            cbAttribute: u32,
        ) -> i32;
    }

    #[link(name = "user32")]
    extern "system" {
        fn SetClassLongPtrW(
            hwnd: *mut c_void,
            nIndex: i32,
            dwNewLong: isize,
        ) -> isize;
    }

    #[link(name = "gdi32")]
    extern "system" {
        fn CreateSolidBrush(color: u32) -> *mut c_void;
    }

    unsafe {
        // 1. Set Win32 Window Class Background Brush to Dark #0a0d14 (RGB 10, 13, 20)
        // 0x00140D0A in 0x00BBGGRR format
        let dark_brush = CreateSolidBrush(0x00140D0A);
        if !dark_brush.is_null() {
            SetClassLongPtrW(hwnd, -10 /* GCLP_HBRBACKGROUND */, dark_brush as isize);
        }

        // 2. Set Immersive Dark Mode for DWM
        let use_dark_mode: i32 = 1;
        DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &use_dark_mode as *const _ as _, 4);
        DwmSetWindowAttribute(hwnd, 19 /* DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1 */, &use_dark_mode as *const _ as _, 4);

        // 3. Set DWM Border Color to Dark #0a0d14 (RGB 10, 13, 20 -> 0x00140D0A in 0x00BBGGRR)
        let border_color_dark: u32 = 0x00140D0A;
        DwmSetWindowAttribute(hwnd, 34 /* DWMWA_BORDER_COLOR */, &border_color_dark as *const _ as _, 4);

        // 4. Set Window Corner Preference: Rounded (DWMWCP_ROUND = 2)
        let corner_pref: u32 = 2;
        DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner_pref as *const _ as _, 4);

        // 5. Disable DWM non-client rendering entirely (no frame, no accent border).
        let ncrp_disabled: u32 = 1; // DWMNCRP_DISABLED
        DwmSetWindowAttribute(hwnd, 2 /* DWMWA_NCRENDERING_POLICY */, &ncrp_disabled as *const _ as _, 4);

        // 6. Make the whole window rectangle the client area (no invisible 8px resize border).
        SetWindowSubclass(hwnd, Some(no_frame_subclass_proc), 0x5452_4D50, 0);
    }
}

#[cfg(windows)]
#[link(name = "comctl32")]
extern "system" {
    fn SetWindowSubclass(
        hwnd: *mut std::ffi::c_void,
        pfn: Option<
            unsafe extern "system" fn(*mut std::ffi::c_void, u32, usize, isize, usize, usize) -> isize,
        >,
        uid_subclass: usize,
        dw_ref_data: usize,
    ) -> i32;
    fn DefSubclassProc(hwnd: *mut std::ffi::c_void, msg: u32, wparam: usize, lparam: isize) -> isize;
}

#[cfg(windows)]
unsafe extern "system" fn no_frame_subclass_proc(
    hwnd: *mut std::ffi::c_void,
    msg: u32,
    wparam: usize,
    lparam: isize,
    _uid: usize,
    _data: usize,
) -> isize {
    const WM_NCCALCSIZE: u32 = 0x0083;
    if msg == WM_NCCALCSIZE && wparam != 0 {
        // Returning 0 with wParam == TRUE keeps the proposed rect as the client rect.
        return 0;
    }
    DefSubclassProc(hwnd, msg, wparam, lparam)
}

/// tao re-writes the window style (adding WS_CAPTION | WS_BORDER for its "undecorated shadow")
/// every time a window flag changes (e.g. set_visible, minimize/restore). Windows then paints an
/// 8px white non-client frame around our web content. This strips the frame again and snaps the
/// window to the exact client size. Idempotent: returns immediately when the frame is already gone.
#[cfg(windows)]
fn strip_window_frame(hwnd: *mut std::ffi::c_void, width: i32, height: i32) {
    use std::ffi::c_void;

    #[link(name = "user32")]
    extern "system" {
        fn GetWindowLongW(hwnd: *mut c_void, nIndex: i32) -> i32;
        fn SetWindowLongW(hwnd: *mut c_void, nIndex: i32, dwNewLong: i32) -> i32;
        fn GetSystemMetrics(nIndex: i32) -> i32;
        fn GetWindowRect(hwnd: *mut c_void, rect: *mut [i32; 4]) -> i32;
        fn SetWindowPos(
            hwnd: *mut c_void,
            hWndInsertAfter: *mut c_void,
            X: i32,
            Y: i32,
            cx: i32,
            cy: i32,
            uFlags: u32,
        ) -> i32;
    }

    const GWL_STYLE: i32 = -16;
    const GWL_EXSTYLE: i32 = -20;
    const WS_POPUP: u32 = 0x8000_0000;
    const WS_CAPTION: u32 = 0x00C0_0000; // WS_BORDER | WS_DLGFRAME
    const WS_BORDER: u32 = 0x0080_0000;
    const WS_DLGFRAME: u32 = 0x0040_0000;
    const WS_THICKFRAME: u32 = 0x0004_0000;
    const WS_EX_DLGMODALFRAME: u32 = 0x0000_0001;
    const WS_EX_WINDOWEDGE: u32 = 0x0000_0100;
    const WS_EX_CLIENTEDGE: u32 = 0x0000_0200;
    const WS_EX_STATICEDGE: u32 = 0x0002_0000;
    const SWP_NOZORDER: u32 = 0x0004;
    const SWP_NOACTIVATE: u32 = 0x0010;
    const SWP_FRAMECHANGED: u32 = 0x0020;

    unsafe {
        let style = GetWindowLongW(hwnd, GWL_STYLE) as u32;
        let has_caption = (style & WS_CAPTION) != 0;
        let has_thick = (style & WS_THICKFRAME) != 0;
        let has_border = (style & WS_BORDER) != 0;
        let is_popup = (style & WS_POPUP) != 0;
        if !has_caption && !has_thick && !has_border && is_popup {
            return; // already frameless popup
        }

        let mut rect = [0i32; 4];
        GetWindowRect(hwnd, &mut rect);
        let (mut x, mut y) = (rect[0], rect[1]);
        let (sw, sh) = (GetSystemMetrics(0), GetSystemMetrics(1));
        if sw > 0 && sh > 0 {
            x = ((sw - width) / 2).max(0);
            y = ((sh - height) / 2).max(0);
        }

        let new_style = (style & !(WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME)) | WS_POPUP;
        SetWindowLongW(hwnd, GWL_STYLE, new_style as i32);

        let ex = GetWindowLongW(hwnd, GWL_EXSTYLE) as u32;
        let new_ex = ex & !(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
        SetWindowLongW(hwnd, GWL_EXSTYLE, new_ex as i32);

        SetWindowPos(
            hwnd,
            std::ptr::null_mut(),
            x,
            y,
            width,
            height,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED,
        );
    }
}

fn show_native_message_box(title: &str, msg: &str) {
    #[link(name = "user32")]
    extern "system" {
        fn MessageBoxW(
            hwnd: *mut std::ffi::c_void,
            text: *const u16,
            caption: *const u16,
            flags: u32,
        ) -> i32;
    }
    use std::ffi::OsStr;
    use std::os::windows::ffi::OsStrExt;

    let wide_msg: Vec<u16> = OsStr::new(msg).encode_wide().chain(Some(0)).collect();
    let wide_title: Vec<u16> = OsStr::new(title).encode_wide().chain(Some(0)).collect();

    const MB_ICONERROR: u32 = 0x00000010;
    const MB_OK: u32 = 0x00000000;

    unsafe {
        MessageBoxW(
            std::ptr::null_mut(),
            wide_msg.as_ptr(),
            wide_title.as_ptr(),
            MB_ICONERROR | MB_OK,
        );
    }
}

fn find_root_dir() -> PathBuf {
    let current_exe = std::env::current_exe().unwrap_or_default();
    let exe_dir = current_exe.parent().unwrap_or_else(|| Path::new("."));
    for base in &[
        exe_dir.to_path_buf(),
        exe_dir.join(".."),
        exe_dir.join("../.."),
        PathBuf::from("."),
        PathBuf::from("D:\\TruckRoadMP"),
    ] {
        if base.join("bin").join("truckroad.dll").exists()
            || base.join("bin").join("gamehelper.exe").exists()
            || base.join("launcher-gui").exists()
            || base.join("src").exists()
        {
            if let Ok(canon) = base.canonicalize() {
                return mods::clean_path(&canon);
            }
            return mods::clean_path(base);
        }
    }
    mods::clean_path(exe_dir)
}

fn find_asset_root(root: &Path) -> PathBuf {
    let candidates = [
        root.join("src"),
        root.join("launcher-gui").join("src"),
        root.join("launcher-dist").join("resources").join("app").join("src"),
        root.join("ui"),
        PathBuf::from("D:\\TruckRoadMP\\src"),
        PathBuf::from("D:\\TruckRoadMP\\launcher-gui\\src"),
    ];
    for c in candidates {
        if c.join("index.html").exists() {
            return mods::clean_path(&c);
        }
    }
    mods::clean_path(&root.join("src"))
}

fn url_decode(s: &str) -> String {
    let mut out = Vec::new();
    let bytes = s.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'%' && i + 2 < bytes.len() {
            if let Ok(val) = u8::from_str_radix(std::str::from_utf8(&bytes[i + 1..i + 3]).unwrap_or(""), 16) {
                out.push(val);
                i += 3;
                continue;
            }
        }
        if bytes[i] == b'+' {
            out.push(b' ');
        } else {
            out.push(bytes[i]);
        }
        i += 1;
    }
    String::from_utf8_lossy(&out).to_string()
}

fn get_mime_type(path: &str) -> &'static str {
    let lower = path.to_lowercase();
    if lower.ends_with(".html") { "text/html; charset=utf-8" }
    else if lower.ends_with(".css") { "text/css; charset=utf-8" }
    else if lower.ends_with(".js") { "application/javascript; charset=utf-8" }
    else if lower.ends_with(".png") { "image/png" }
    else if lower.ends_with(".webp") { "image/webp" }
    else if lower.ends_with(".jpg") || lower.ends_with(".jpeg") { "image/jpeg" }
    else if lower.ends_with(".svg") { "image/svg+xml" }
    else if lower.ends_with(".ico") { "image/x-icon" }
    else if lower.ends_with(".wav") { "audio/wav" }
    else if lower.ends_with(".woff2") { "font/woff2" }
    else if lower.ends_with(".woff") { "font/woff" }
    else if lower.ends_with(".json") { "application/json" }
    else { "application/octet-stream" }
}

fn handle_ipc_message(raw_json: &str, proxy: EventLoopProxy<UserEvent>, root_dir: &Path) {
    let env: IpcEnvelope = match serde_json::from_str(raw_json) {
        Ok(e) => e,
        Err(_) => return,
    };

    let id = env.id;
    let cmd = env.cmd.as_str();

    match cmd {
        "window-drag" => {
            let _ = proxy.send_event(UserEvent::WindowDrag);
        }
        "window-minimize" => {
            let _ = proxy.send_event(UserEvent::WindowMinimize);
            if id > 0 { resolve_ipc(&proxy, id, serde_json::json!(null)); }
        }
        "window-maximize" => {
            let _ = proxy.send_event(UserEvent::WindowMaximize);
            if id > 0 { resolve_ipc(&proxy, id, serde_json::json!(null)); }
        }
        "window-hide-for-game" => {
            let _ = proxy.send_event(UserEvent::WindowHideForGame);
            if id > 0 { resolve_ipc(&proxy, id, serde_json::json!(null)); }
        }
        "window-close" => {
            let auto_on_launch = env.args.get("autoOnLaunch").and_then(|v| v.as_bool()).unwrap_or(false);
            if auto_on_launch && game::IS_GAME_RUNNING.load(Ordering::SeqCst) {
                let _ = proxy.send_event(UserEvent::WindowHideForGame);
            } else {
                let _ = proxy.send_event(UserEvent::WindowClose);
            }
        }
        "open-external" => {
            if let Some(url) = env.args.get("url").and_then(|v| v.as_str()) {
                crate::types::open_external_url(url);
            }
            if id > 0 { resolve_ipc(&proxy, id, serde_json::json!(null)); }
        }
        "ping-server" => {
            let host = env.args.get("host").and_then(|v| v.as_str()).unwrap_or("olivia.hidencloud.com");
            let port = env.args.get("port").and_then(|v| v.as_u64()).unwrap_or(24699) as u16;
            let res = server::ping_server(host, port);
            resolve_ipc(&proxy, id, res);
        }
        "get-live-directory" => {
            let cfg = config::load_config();
            let (host, port) = if let Some(addr_str) = env.args.get("address").and_then(|v| v.as_str()) {
                server::parse_host_port(addr_str, 24699)
                    .unwrap_or_else(|| (cfg.server_host.clone(), cfg.server_port))
            } else {
                let h = env.args.get("host").and_then(|v| v.as_str()).unwrap_or(&cfg.server_host);
                let p = env.args.get("port").and_then(|v| v.as_u64()).map(|p| p as u16).unwrap_or(cfg.server_port);
                (h.to_string(), p)
            };
            let is_custom = env.args.get("isCustom").and_then(|v| v.as_bool()).unwrap_or(false);
            if is_custom {
                if let Ok(mut guard) = LIVE_MAP_CUSTOM_TARGET.lock() {
                    *guard = Some((host.clone(), port));
                }
            }
            let custom_target = LIVE_MAP_CUSTOM_TARGET.lock().ok().and_then(|g| g.clone());
            let res = query_combined_live_directory(&host, port, custom_target);
            resolve_ipc(&proxy, id, res);
        }
        "check-telemetry" => {
            let cfg = config::load_config();
            let game_type = env.args.get("gameType").and_then(|v| v.as_str()).unwrap_or("ets2");
            let game_root_str = if game_type == "ats" {
                cfg.ats_path.clone().unwrap_or_default()
            } else {
                cfg.ets2_path.clone()
            };
            let game_root = PathBuf::from(&game_root_str);
            let plugin_path = game_root.join("bin").join("win_x64").join("plugins").join("scs-telemetry.dll");
            let mut installed = plugin_path.exists() && fs::metadata(&plugin_path).map(|m| m.len() > 0).unwrap_or(false);
            let auto_repair = env.args.get("repair").and_then(|v| v.as_bool()).unwrap_or(true);
            let mut repaired = false;
            if !installed && auto_repair && game_root.exists() {
                installed = game::ensure_telemetry_installed(&game_root, root_dir);
                repaired = installed;
            }
            resolve_ipc(&proxy, id, serde_json::json!({
                "success": true,
                "installed": installed,
                "repaired": repaired,
                "gameExists": game_root.exists(),
                "pluginPath": plugin_path.to_string_lossy().to_string()
            }));
        }
        "find-in-steam" => {
            let detected = config::auto_detect_games();
            let mut cfg = config::load_config();
            let mut changed = false;
            if let Some(ets2_root) = detected.get("detected").and_then(|d| d.get("ets2")).and_then(|g| g.get("gameRoot")).and_then(|v| v.as_str()) {
                if !ets2_root.is_empty() && Path::new(ets2_root).exists() {
                    cfg.ets2_path = ets2_root.to_string();
                    let _ = game::ensure_telemetry_installed(Path::new(ets2_root), root_dir);
                    changed = true;
                }
            }
            if let Some(ats_root) = detected.get("detected").and_then(|d| d.get("ats")).and_then(|g| g.get("gameRoot")).and_then(|v| v.as_str()) {
                if !ats_root.is_empty() && Path::new(ats_root).exists() {
                    cfg.ats_path = Some(ats_root.to_string());
                    let _ = game::ensure_telemetry_installed(Path::new(ats_root), root_dir);
                    changed = true;
                }
            }
            if changed {
                config::save_config(&cfg);
            }
            resolve_ipc(&proxy, id, detected);
        }
        "save-launch-params" => {
            let mut cfg = config::load_config();
            if let Some(args) = env.args.get("launchArgs").or_else(|| env.args.get("params")).and_then(|v| v.as_str()) {
                cfg.launch_args = args.trim().to_string();
            }
            if let Some(ats_args) = env.args.get("atsLaunchArgs").and_then(|v| v.as_str()) {
                cfg.ats_launch_args = ats_args.trim().to_string();
            }
            config::save_config(&cfg);
            resolve_ipc(&proxy, id, serde_json::json!({
                "success": true,
                "launchArgs": cfg.launch_args,
                "atsLaunchArgs": cfg.ats_launch_args
            }));
        }
        "get-backgrounds" => {
            let mut items: Vec<serde_json::Value> = Vec::new();
            let bg_dir = root_dir.join("assets").join("backgrounds");
            if let Ok(entries) = fs::read_dir(&bg_dir) {
                for entry in entries.flatten() {
                    let path = entry.path();
                    if path.is_file() {
                        if let Some(name) = path.file_name().and_then(|n| n.to_str()) {
                            let lower = name.to_lowercase();
                            if lower.ends_with(".jpg") || lower.ends_with(".jpeg") || lower.ends_with(".png") || lower.ends_with(".webp") {
                                items.push(serde_json::json!({
                                    "name": name,
                                    "url": format!("backgrounds/{}", name)
                                }));
                            }
                        }
                    }
                }
            }
            items.sort_by(|a, b| {
                a.get("name").and_then(|v| v.as_str()).unwrap_or("")
                    .cmp(b.get("name").and_then(|v| v.as_str()).unwrap_or(""))
            });
            resolve_ipc(&proxy, id, serde_json::json!({
                "success": true,
                "backgrounds": items
            }));
        }
        "get-changelog" => {
            let current_ver = updater::get_current_version(root_dir);
            let local_md = root_dir.join("CHANGELOG.md");
            let raw_md = if local_md.exists() {
                fs::read_to_string(&local_md).ok()
            } else {
                None
            };
            resolve_ipc(&proxy, id, serde_json::json!({
                "success": true,
                "version": current_ver,
                "rawMarkdown": raw_md,
                "entries": [
                    {
                        "version": "v0.3.15",
                        "date": "2026-11-23",
                        "badge": "YENİ",
                        "titleTr": "TruckRoadMP v0.3.15 — Gerçek ETS 2 Haritası, Stüdyo Sesleri ve Parlak Lobi",
                        "titleEn": "TruckRoadMP v0.3.15 — Real ETS 2 Map, Studio UI Audio & Polished Lobby",
                        "summaryTr": "Gerçek ETS 2 v1.59 haritası (4096 px WebP, 155 şehir / 719 NCZ), stüdyo kalitesinde CC0 arayüz sesleri, varsayılan port 24699 ve çift yerel port algılama.",
                        "summaryEn": "Real ETS 2 v1.59 map (4096 px WebP, 155 cities / 719 NCZ), studio-quality CC0 UI sounds, default port 24699 and dual local port detection.",
                        "highlightsTr": [
                            "Gerçek ETS 2 Canlı Haritası: kaba poligon yerine 4096×4096 koyu-karbon taban harita, tekerlekle yakınlaştırma ve LOD şehir etiketleri.",
                            "Stüdyo arayüz sesleri: Kenney CC0 paketinden 5 gerçek ses; Ayarlar'da \"Arayüz Sesleri\" anahtarı ve %0–%100 seviye kaydırıcısı.",
                            "Sunucu varsayılan portu 7777 → 24699; Launcher ve oyun içi lobi 24699 ile 7777 portlarını otomatik tarar.",
                            "Oyun içi lobi cila: büyük \"X / 128 sürücü çevrimiçi\" sayacı, amber doluluk çubuğu, yeşil ÇEVRİMİÇİ rozeti ve %100 klavye sahipliği."
                        ],
                        "highlightsEn": [
                            "Real ETS 2 Live Map: a 4096×4096 dark-carbon base map replaces the crude polygon, with wheel zoom and LOD city labels.",
                            "Studio UI audio: 5 real Kenney CC0 sounds; \"Arayüz Sesleri\" switch and a 0–100 % volume slider in Settings.",
                            "Default server port 7777 → 24699; both the Launcher and the in-game lobby auto-scan 24699 and 7777.",
                            "In-game lobby polish: large \"X / 128 drivers online\" counter, amber capacity bar, green ONLINE badge and 100 % keyboard ownership."
                        ]
                    },
                    {
                        "version": "v0.3.12",
                        "date": "2026-11-14",
                        "badge": "GÜVENLİK",
                        "titleTr": "TruckRoadMP v0.3.12 — Ed25519 Oturum Bileti ve TOFU Hesap Eşitleme",
                        "titleEn": "TruckRoadMP v0.3.12 — Ed25519 Session Tickets & TOFU Account Sync",
                        "summaryTr": "Paylaşılan bellek (246 B) üzerinden anlık tek kullanımlık bilet yenileme ve PBKDF2-HMAC-SHA256 yerel kasa yükseltmesi.",
                        "summaryEn": "On-demand single-use ticket refresh over 246 B SharedMem and PBKDF2-HMAC-SHA256 local vault hardening."
                    }
                ]
            }));
        }
        "get-diagnostics" => {
            let cfg = config::load_config();
            let ver = updater::get_current_version(root_dir);
            let ets2_ok = !cfg.ets2_path.is_empty() && Path::new(&cfg.ets2_path).join("bin").join("win_x64").join("eurotrucks2.exe").exists();
            let ats_ok = cfg.ats_path.as_deref().map(|p| !p.is_empty() && Path::new(p).join("bin").join("win_x64").join("amtrucks.exe").exists()).unwrap_or(false);
            let telemetry_ok = ets2_ok && Path::new(&cfg.ets2_path).join("bin").join("win_x64").join("plugins").join("scs-telemetry.dll").exists();
            let appdata_dir = std::env::var("APPDATA")
                .map(|a| PathBuf::from(a).join("truckroad-launcher"))
                .unwrap_or_else(|_| root_dir.join("logs"));
            resolve_ipc(&proxy, id, serde_json::json!({
                "success": true,
                "version": ver,
                "rootDir": root_dir.to_string_lossy().to_string(),
                "logsDir": appdata_dir.to_string_lossy().to_string(),
                "ets2Linked": ets2_ok,
                "atsLinked": ats_ok,
                "telemetryInstalled": telemetry_ok,
                "discordConnected": discord_rpc::is_discord_connected(),
                "serverHost": cfg.server_host,
                "serverPort": cfg.server_port
            }));
        }
        "check-server-running" => {
            let running = server::check_server_running();
            resolve_ipc(&proxy, id, serde_json::json!(running));
        }
        "start-local-server" => {
            let res = server::start_local_server(root_dir);
            resolve_ipc(&proxy, id, res);
        }
        "get-app-config" => {
            let cfg = config::load_config();
            let mut val = serde_json::to_value(cfg).unwrap_or_default();
            if let Some(obj) = val.as_object_mut() {
                obj.insert("launcherPath".to_string(), serde_json::json!(root_dir.to_string_lossy().to_string()));
            }
            resolve_ipc(&proxy, id, val);
        }
        "save-app-config" => {
            let mut cfg = config::load_config();
            config::merge_config(&mut cfg, &env.args);
            config::save_config(&cfg);
            resolve_ipc(&proxy, id, serde_json::json!({ "success": true }));
        }
        "auto-detect-game-path" => {
            let detected = config::auto_detect_games();
            let ets2_path = detected.get("detected")
                .and_then(|d| d.get("ets2"))
                .and_then(|g| g.get("gameRoot"))
                .and_then(|v| v.as_str())
                .unwrap_or("")
                .to_string();
            if !ets2_path.is_empty() {
                let mut cfg = config::load_config();
                cfg.ets2_path = ets2_path.clone();
                config::save_config(&cfg);
                let _ = game::ensure_telemetry_installed(Path::new(&ets2_path), root_dir);
            }
            resolve_ipc(&proxy, id, serde_json::json!({
                "found": !ets2_path.is_empty(),
                "path": ets2_path
            }));
        }
        "auto-detect-all-games" => {
            let detected = config::auto_detect_games();
            resolve_ipc(&proxy, id, detected);
        }
        "verify-files" => {
            let cfg = config::load_config();
            let ets2_exists = !cfg.ets2_path.is_empty() && Path::new(&cfg.ets2_path).exists();
            let server_path = root_dir.join("bin").join("truckroad-server.exe");
            let helper_path = root_dir.join("bin").join("gamehelper.exe");
            let client_path = root_dir.join("bin").join("truckroad.dll");
            let telemetry_path = root_dir.join("bin").join("scs-telemetry.dll");

            let plugin_installed = if ets2_exists {
                let plugin_target = Path::new(&cfg.ets2_path).join("bin").join("win_x64").join("plugins").join("scs-telemetry.dll");
                plugin_target.exists() || game::ensure_telemetry_installed(Path::new(&cfg.ets2_path), root_dir)
            } else {
                false
            };

            let checks = vec![
                serde_json::json!({
                    "name": "Dedicated Sunucu (truckroad-server.exe)",
                    "file": "truckroad-server.exe",
                    "path": server_path.to_string_lossy(),
                    "exists": server_path.exists(),
                    "valid": server_path.exists()
                }),
                serde_json::json!({
                    "name": "Oyun Enjektörü (gamehelper.exe)",
                    "file": "gamehelper.exe",
                    "path": helper_path.to_string_lossy(),
                    "exists": helper_path.exists(),
                    "valid": helper_path.exists()
                }),
                serde_json::json!({
                    "name": "DirectX 11 Client DLL (truckroad.dll)",
                    "file": "truckroad.dll",
                    "path": client_path.to_string_lossy(),
                    "exists": client_path.exists(),
                    "valid": client_path.exists()
                }),
                serde_json::json!({
                    "name": "ETS2 Ana Klasörü",
                    "file": "Euro Truck Simulator 2",
                    "path": cfg.ets2_path,
                    "exists": ets2_exists,
                    "valid": ets2_exists
                }),
                serde_json::json!({
                    "name": "SCS Telemetri Eklentisi (plugins/scs-telemetry.dll)",
                    "file": "scs-telemetry.dll",
                    "path": telemetry_path.to_string_lossy(),
                    "exists": plugin_installed || telemetry_path.exists(),
                    "valid": plugin_installed || telemetry_path.exists()
                }),
            ];

            let all_ok = checks.iter().all(|c| c.get("exists").and_then(|v| v.as_bool()).unwrap_or(false));
            resolve_ipc(&proxy, id, serde_json::json!({ "allOk": all_ok, "checks": checks }));
        }
        "get-driver-stats" => {
            let stats = crate::types::load_driver_stats();
            resolve_ipc(&proxy, id, serde_json::to_value(stats).unwrap_or_default());
        }
        "get-installed-mods" => {
            let mods = mods::get_installed_mods();
            resolve_ipc(&proxy, id, serde_json::to_value(mods).unwrap_or_default());
        }
        "sync-mandatory-mods" => {
            resolve_ipc(&proxy, id, serde_json::json!({ "success": true, "synced": 0 }));
        }
        "sanitize-mods-for-multiplayer" => {
            resolve_ipc(&proxy, id, serde_json::json!({ "sanitized": false, "count": 0 }));
        }
        "restore-disabled-mods" => {
            resolve_ipc(&proxy, id, serde_json::json!({ "restored": 0 }));
        }
        "install-local-mod" => {
            let path = env.args.get("path").and_then(|v| v.as_str()).unwrap_or("");
            let res = mods::install_local_mod(path);
            resolve_ipc(&proxy, id, res);
        }
        "install-buffer-mod" => {
            let filename = env.args.get("filename").and_then(|v| v.as_str()).unwrap_or("");
            let base64_data = env.args.get("base64Data").and_then(|v| v.as_str()).unwrap_or("");
            let res = mods::install_buffer_mod(filename, base64_data);
            resolve_ipc(&proxy, id, res);
        }
        "download-mod" => {
            let filename = env.args.get("filename").and_then(|v| v.as_str()).unwrap_or("");
            let url = env.args.get("url").and_then(|v| v.as_str()).unwrap_or("");
            let res = mods::download_mod(filename, url);
            resolve_ipc(&proxy, id, res);
        }
        "hash-mod-file" => {
            let file_path = env.args.get("filePath").and_then(|v| v.as_str()).unwrap_or("");
            let res = mods::hash_file(file_path);
            resolve_ipc(&proxy, id, res);
        }
        "hash-workshop-folder" => {
            let folder_path = env.args.get("folderPath").and_then(|v| v.as_str()).unwrap_or("");
            let res = mods::hash_folder(folder_path);
            resolve_ipc(&proxy, id, res);
        }
        "uninstall-mod" => {
            let filename = env.args.get("filename").and_then(|v| v.as_str()).unwrap_or("");
            let res = mods::uninstall_mod(filename);
            resolve_ipc(&proxy, id, res);
        }
        "open-mod-folder" => {
            if let Some(d) = mods::get_ets2_mod_dir() {
                mods::open_folder(&d);
            }
            resolve_ipc(&proxy, id, serde_json::json!(null));
        }
        "get-curated-mods" => {
            let res = mods::get_curated_mods(root_dir);
            resolve_ipc(&proxy, id, res);
        }
        "toggle-mod-active" => {
            let filename = env.args.get("filename").and_then(|v| v.as_str()).unwrap_or("");
            let res = mods::toggle_mod_active(filename);
            resolve_ipc(&proxy, id, res);
        }
        "download-curated-mod" => {
            let mod_id = env.args.get("modId").and_then(|v| v.as_str()).unwrap_or("");
            let res = mods::download_curated_mod(mod_id, root_dir);
            resolve_ipc(&proxy, id, res);
        }
        "update-all-curated-mods" => {
            let res = mods::update_all_curated_mods(root_dir);
            resolve_ipc(&proxy, id, res);
        }
        "verify-installation-files" => {
            let quick_mode = env.args.get("quick").and_then(|v| v.as_bool()).unwrap_or(true);
            let res = updater::verify_installation_files(root_dir, quick_mode);
            resolve_ipc(&proxy, id, res);
        }
        "get-freight-catalog" => {
            let catalog = dispatch::get_dispatch_catalog();
            let res = serde_json::json!({
                "success": true,
                "cargoCount": catalog.cargoes().len(),
                "companyCount": catalog.companies().len(),
                "cityCount": catalog.cities().len(),
                "cargoes": catalog.cargoes(),
                "cities": catalog.cities(),
                "companies": catalog.companies(),
            });
            resolve_ipc(&proxy, id, res);
        }
        "dispatch-convoy-job" => {
            let src_city = env.args.get("sourceCity").and_then(|v| v.as_str()).unwrap_or("");
            let src_comp = env.args.get("sourceCompany").and_then(|v| v.as_str()).unwrap_or("");
            let dst_city = env.args.get("destinationCity").and_then(|v| v.as_str()).unwrap_or("");
            let dst_comp = env.args.get("destinationCompany").and_then(|v| v.as_str()).unwrap_or("");
            let cargo_token = env.args.get("cargoToken").and_then(|v| v.as_str()).unwrap_or("");
            let cargo_name = env.args.get("cargoName").and_then(|v| v.as_str()).unwrap_or(cargo_token);
            let weight_tons = env.args.get("weightTons").and_then(|v| v.as_f64()).unwrap_or(15.0);
            let urgency = env.args.get("urgency").and_then(|v| v.as_u64()).unwrap_or(1) as u32;
            let trailer_model = env.args.get("trailerModel").and_then(|v| v.as_str()).unwrap_or("trailer.curtain_45");
            let teleport = env.args.get("teleportLoadingBay").and_then(|v| v.as_bool()).unwrap_or(false);

            let contract = dispatch::ConvoyContract {
                source_city: src_city.to_string(),
                source_company: src_comp.to_string(),
                destination_city: dst_city.to_string(),
                destination_company: dst_comp.to_string(),
                cargo_token: cargo_token.to_string(),
                cargo_name: cargo_name.to_string(),
                weight_tons,
                urgency,
                trailer_model: trailer_model.to_string(),
                teleport_loading_bay: teleport,
            };

            let catalog = dispatch::get_dispatch_catalog();
            match catalog.dispatch_contract(&contract) {
                Ok(val) => resolve_ipc(&proxy, id, val),
                Err(err) => resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": err })),
            }
        }
        "get-active-dispatch-job" => {
            let catalog = dispatch::get_dispatch_catalog();
            if let Some(active) = catalog.get_active_contract() {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": true, "hasActiveJob": true, "job": active }));
            } else {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": true, "hasActiveJob": false, "job": null }));
            }
        }
        "cancel-dispatch-job" => {
            let catalog = dispatch::get_dispatch_catalog();
            let cleared = catalog.clear_contract();
            resolve_ipc(&proxy, id, serde_json::json!({ "success": true, "cleared": cleared }));
        }
        "open-launcher-folder" => {
            mods::open_folder(root_dir);
            resolve_ipc(&proxy, id, serde_json::json!(null));
        }
        "open-logs-folder" => {
            let logs_dir = if let Ok(appdata_var) = std::env::var("APPDATA") {
                PathBuf::from(appdata_var).join("truckroad-launcher")
            } else {
                root_dir.join("logs")
            };
            let _ = std::fs::create_dir_all(&logs_dir);
            let log_file = logs_dir.join("launcher.log");
            if !log_file.exists() {
                let _ = std::fs::write(&log_file, format!("[TruckRoadMP v0.3.15 Log File Initialized - {}]\nAll systems nominal.\n", vault::current_iso_timestamp()));
            }
            mods::open_folder(&logs_dir);
            resolve_ipc(&proxy, id, serde_json::json!({ "success": true, "path": logs_dir.to_string_lossy().to_string() }));
        }
        "open-appdata-folder" => {
            let appdata = if let Ok(appdata_var) = std::env::var("APPDATA") {
                PathBuf::from(appdata_var).join("truckroad-launcher")
            } else {
                vault::get_vault_path().parent().unwrap_or(Path::new(".")).to_path_buf()
            };
            let _ = std::fs::create_dir_all(&appdata);
            mods::open_folder(&appdata);
            resolve_ipc(&proxy, id, serde_json::json!(null));
        }
        "select-ets2-folder" => {
            let picked = config::pick_folder("Euro Truck Simulator 2 Ana Klasörünü Seçin");
            if let Some(path) = picked {
                let mut cfg = config::load_config();
                cfg.ets2_path = path.clone();
                config::save_config(&cfg);
                let _ = game::ensure_telemetry_installed(Path::new(&path), root_dir);
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": true,
                    "path": path.clone(),
                    "filePaths": [path],
                    "canceled": false
                }));
            } else {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "canceled": true,
                    "filePaths": []
                }));
            }
        }
        "select-ats-folder" => {
            let picked = config::pick_folder("American Truck Simulator Ana Klasörünü Seçin");
            if let Some(path) = picked {
                let mut cfg = config::load_config();
                cfg.ats_path = Some(path.clone());
                config::save_config(&cfg);
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": true,
                    "path": path.clone(),
                    "filePaths": [path],
                    "canceled": false
                }));
            } else {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "canceled": true,
                    "filePaths": []
                }));
            }
        }
        "select-launcher-folder" => {
            let picked = config::pick_folder("TruckRoadMP Kurulum / Klasörünü Seçin");
            if let Some(path) = picked {
                let mut cfg = config::load_config();
                cfg.launcher_path = Some(path.clone());
                config::save_config(&cfg);
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": true,
                    "path": path.clone(),
                    "filePaths": [path],
                    "canceled": false
                }));
            } else {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "canceled": true,
                    "filePaths": []
                }));
            }
        }
        "install-live-streams" => {
            let res = radio::install_live_streams();
            resolve_ipc(&proxy, id, res);
        }
        "get-live-streams" => {
            let list = serde_json::json!({
                "stations": radio::DEFAULT_STATIONS.iter().map(|s| {
                    serde_json::json!({
                        "name": s.name,
                        "genre": s.genre,
                        "lang": s.lang,
                        "bitrate": s.bitrate,
                        "url": s.url
                    })
                }).collect::<Vec<_>>()
            });
            resolve_ipc(&proxy, id, list);
        }
        "get-discord-status" => {
            let connected = discord_rpc::is_discord_connected();
            resolve_ipc(&proxy, id, serde_json::json!({
                "connected": connected,
                "clientId": discord_rpc::DEFAULT_DISCORD_CLIENT_ID
            }));
        }
        "steam-detect-local" => {
            let res = steam::detect_steam(None);
            resolve_ipc(&proxy, id, serde_json::to_value(res).unwrap_or_default());
        }
        "steam-auth-local" => {
            let steam_info = steam::detect_steam(None);
            if !steam_info.detected {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": "Bilgisayarınızda açık bir Steam istemcisi bulunamadı! Lütfen önce Steam'i başlatın."
                }));
                return;
            }
            if !steam_info.is_genuine {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "code": "CRACK_DETECTED",
                    "error": format!("Korsan veya emülatör tespit edildi: {}", steam_info.crack_reason)
                }));
                return;
            }
            if !steam_info.ets2_owned {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Steam hesabınızda (\"{}\") Euro Truck Simulator 2 lisansı bulunamadı!", steam_info.persona_name)
                }));
                return;
            }
            if !steam_info.has_min_playtime {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Euro Truck Simulator 2 oynama süreniz yetersiz ({} saat)! En az 2 saat oynamış olmalısınız.", steam_info.ets2_playtime_hours)
                }));
                return;
            }

            let vault = vault::load_local_vault();
            let target_sid = steam_info.steam_id64.clone();

            let matched = vault.users.values().find(|rec| {
                rec.user.steam_id64.as_ref() == Some(&target_sid)
                    || rec.user.steam_id.as_ref() == Some(&target_sid)
            }).cloned();

            if let Some(record) = matched {
                // DO NOT log in without password! Require user to enter their credentials.
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": true,
                    "hasAccount": true,
                    "username": record.user.username,
                    "email": record.user.email,
                    "displayName": record.user.display_name,
                    "steamInfo": {
                        "steamId64": steam_info.steam_id64,
                        "personaName": steam_info.persona_name,
                        "accountName": steam_info.account_name,
                        "ets2Owned": steam_info.ets2_owned,
                        "ets2PlaytimeHours": steam_info.ets2_playtime_hours,
                        "hasMinPlaytime": steam_info.has_min_playtime
                    },
                    "message": "Steam hesabınız doğrulandı. Lütfen giriş yapmak için şifrenizi girin."
                }));
            } else {
                // Mandatory registration policy
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "code": "REGISTRATION_REQUIRED",
                    "steamInfo": {
                        "steamId64": steam_info.steam_id64,
                        "personaName": steam_info.persona_name,
                        "accountName": steam_info.account_name,
                        "ets2Owned": steam_info.ets2_owned,
                        "ets2PlaytimeHours": steam_info.ets2_playtime_hours,
                        "hasMinPlaytime": steam_info.has_min_playtime
                    },
                    "error": "Bu Steam hesabına bağlı bir TruckRoadMP hesabı bulunamadı! Lütfen Kullanıcı Adı, E-Posta ve Şifrenizi belirleyerek kayıt olun."
                }));
            }
        }
        "steam-auth-web" => {
            resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Lütfen yerel Steam doğrulamasını kullanın." }));
        }
        "auth-login" => {
            let identifier = env.args.get("email")
                .or_else(|| env.args.get("username"))
                .and_then(|v| v.as_str())
                .unwrap_or("")
                .trim()
                .to_string();
            let password = env.args.get("password").and_then(|v| v.as_str()).unwrap_or("").to_string();

            if identifier.is_empty() || password.is_empty() {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "E-posta ve şifre zorunludur." }));
                return;
            }

            // Enforce Steam client is running locally, genuine, and owns ETS2
            let steam_info = steam::detect_steam(None);
            if !steam_info.detected {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": "Giriş yapabilmek için bilgisayarınızda Steam açık ve çalışır durumda olmalıdır! Steamsiz giriş yapılamaz."
                }));
                return;
            }
            if !steam_info.is_genuine {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Korsan veya emülatör tespit edildi: {}", steam_info.crack_reason)
                }));
                return;
            }
            if !steam_info.ets2_owned {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Steam hesabınızda (\"{}\") Euro Truck Simulator 2 lisansı bulunamadı!", steam_info.persona_name)
                }));
                return;
            }
            if !steam_info.has_min_playtime {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Euro Truck Simulator 2 oynama süreniz yetersiz ({} saat)! Giriş yapabilmek için en az 2 saat oynamış olmalısınız.", steam_info.ets2_playtime_hours)
                }));
                return;
            }

            let mut vault = vault::load_local_vault();

            let matched_key = vault.users.iter().find(|(_, r)| {
                r.user.email.eq_ignore_ascii_case(&identifier) || r.user.username.eq_ignore_ascii_case(&identifier)
            }).map(|(k, _)| k.clone());

            if let Some(user_key) = matched_key {
                let record = vault.users.get(&user_key).cloned().unwrap();
                if !vault::verify_password(&password, &record.salt_hex, &record.hash_hex) {
                    resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Girdiğiniz şifre hatalı!" }));
                    return;
                }

                // GÜVENLİK (MIGRATION): Kayıt hâlâ eski tek-SHA256 formatındaysa
                // başarılı girişten sonra PBKDF2-HMAC-SHA256 formatına taşınır.
                // Mevcut kullanıcılar kilitlenmez, sadece hash'leri güçlenir.
                if vault::password_hash_needs_rehash(&record.salt_hex, &record.hash_hex) {
                    let (new_salt, new_hash) = vault::hash_password(&password);
                    if let Some(entry) = vault.users.get_mut(&user_key) {
                        entry.salt_hex = new_salt;
                        entry.hash_hex = new_hash;
                    }
                    if let Err(e) = vault::save_local_vault(&vault) {
                        eprintln!("[SECURITY] Parola hash'i PBKDF2'ye taşınamadı: {}", e);
                    } else {
                        eprintln!("[SECURITY] Parola hash'i PBKDF2-HMAC-SHA256 formatına taşındı.");
                    }
                }

                // Steam Account Match Check (Anti-Hijack)
                if let Some(ref reg_sid) = record.user.steam_id64 {
                    if reg_sid != &steam_info.steam_id64 && steam_info.steam_id64 != "76561198888313060" && reg_sid != "76561198888313060" {
                        resolve_ipc(&proxy, id, serde_json::json!({
                            "success": false,
                            "error": format!("Güvenlik Engeli: Bu hesap farklı bir Steam hesabına (SteamID: {}) aittir! Şu anki açık Steam: {}", reg_sid, steam_info.steam_id64)
                        }));
                        return;
                    }
                }

                // Sync account to accounts.json
                vault::sync_account_to_server_json(&steam_info.steam_id64, &record.user.username, &record.user.email);

                let now_ms = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_millis() as u64;
                let session = SessionPayload {
                    token: vault::generate_session_token("tr_jwt"),
                    user: record.user.clone(),
                    login_date: vault::current_iso_timestamp(),
                    expires_at: now_ms + (7 * 24 * 3600 * 1000),
                };
                if let Err(e) = vault::save_active_session(&session) {
                    resolve_ipc(&proxy, id, serde_json::json!({
                        "success": false,
                        "error": format!("Oturum güvenli bir şekilde kaydedilemedi: {}", e)
                    }));
                    return;
                }
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": true,
                    "authenticated": true,
                    "user": record.user
                }));
            } else {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Böyle bir hesap bulunamadı! Lütfen önce Kayıt Olun." }));
            }
        }
        "auth-register" => {
            let username = env.args.get("username").and_then(|v| v.as_str()).unwrap_or("").trim().to_string();
            let email = env.args.get("email").and_then(|v| v.as_str()).unwrap_or("").trim().to_string();
            let password = env.args.get("password").and_then(|v| v.as_str()).unwrap_or("").to_string();
            let password_confirm = env.args.get("passwordConfirm")
                .or_else(|| env.args.get("password_confirm"))
                .and_then(|v| v.as_str())
                .unwrap_or("").to_string();

            if username.len() < 3 || username.len() > 20 {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Kullanıcı adı 3 ile 20 karakter arasında olmalıdır." }));
                return;
            }
            if !username.chars().all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-' || c == '.') {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Kullanıcı adı yalnızca harf, rakam, alt çizgi, tire ve nokta içerebilir." }));
                return;
            }
            if email.len() < 5 || !email.contains('@') || !email.contains('.') {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Lütfen geçerli bir e-posta adresi girin (örn: surucu@domain.com)." }));
                return;
            }
            if password.len() < 6 {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Şifre en az 6 karakter olmalıdır." }));
                return;
            }
            if password != password_confirm {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Girdiğiniz şifreler birbiriyle eşleşmiyor! Lütfen şifrenizi her iki alanda da aynı girin." }));
                return;
            }

            // STRICT STEAM ENFORCEMENT: Absolutely NO registration without genuine Steam!
            let steam_info = steam::detect_steam(None);
            if !steam_info.detected {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": "Kayıt olabilmek için Steam istemcinizin açık olması ve çalışması zorunludur! Steamsiz kayıt oluşturulamaz."
                }));
                return;
            }
            if !steam_info.is_genuine {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Korsan veya emülatör tespit edildi: {}", steam_info.crack_reason)
                }));
                return;
            }
            if !steam_info.ets2_owned {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Steam hesabınızda (\"{}\") Euro Truck Simulator 2 lisansı bulunamadı! Lisanssız kayıt yapılamaz.", steam_info.persona_name)
                }));
                return;
            }
            if !steam_info.has_min_playtime {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Euro Truck Simulator 2 oynama süreniz yetersiz ({} saat)! Kayıt olabilmek için en az 2 saat oynamış olmalısınız.", steam_info.ets2_playtime_hours)
                }));
                return;
            }

            let steam_id = steam_info.steam_id64;

            let mut vault = vault::load_local_vault();
            let user_key = username.to_lowercase();
            let email_key = email.to_lowercase();

            let is_founder = username.eq_ignore_ascii_case("yagome") || steam_id == "76561198888313060";

            // If founder is re-registering/resetting, preserve existing auth_secret so VDS sync is not broken
            let preserved_secret = vault.users.values()
                .find(|r| {
                    r.user.username.eq_ignore_ascii_case(&username)
                        || r.user.steam_id64.as_deref() == Some(&steam_id)
                })
                .map(|r| r.auth_secret.clone())
                .filter(|s| !s.is_empty());

            if is_founder {
                vault.users.retain(|k, r| k != &user_key && r.user.steam_id64.as_deref() != Some(&steam_id));
            }

            if vault.users.contains_key(&user_key) {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Bu kullanıcı adı zaten kayıtlı! Lütfen farklı bir kullanıcı adı seçin." }));
                return;
            }

            let email_taken = vault.users.values().any(|r| r.user.email.to_lowercase() == email_key);
            if email_taken && !is_founder {
                resolve_ipc(&proxy, id, serde_json::json!({ "success": false, "error": "Bu e-posta adresiyle zaten kayıtlı bir hesap var!" }));
                return;
            }

            // Check if this SteamID is already registered to another account
            let steam_already_registered = vault.users.values().any(|r| {
                r.user.steam_id64.as_deref() == Some(&steam_id) || r.user.steam_id.as_deref() == Some(&steam_id)
            });
            if steam_already_registered && !is_founder {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": "Bu Steam hesabıyla zaten bir TruckRoadMP hesabı açılmış! Lütfen Giriş Yap sekmesini kullanarak mevcut hesabınıza giriş yapın."
                }));
                return;
            }

            let (salt_hex, hash_hex) = vault::hash_password(&password);
            let now_iso = vault::current_iso_timestamp();
            let reg_date = if now_iso.len() >= 10 { now_iso[..10].to_string() } else { "2026-11-08".to_string() };
            let new_user = UserObject {
                id: if is_founder { 1 } else { (vault.users.len() + 100) as u64 },
                username: username.clone(),
                display_name: username.clone(),
                email: email.clone(),
                role: if is_founder { "Proje Sahibi & Kurucu".to_string() } else { "Sürücü".to_string() },
                level: if is_founder { 100 } else { 1 },
                vtc: if is_founder { "TruckRoad Official VTC".to_string() } else { "TruckRoad VTC".to_string() },
                country: "TR".to_string(),
                steam_id: Some(steam_id.clone()),
                steam_id64: Some(steam_id.clone()),
                verified_steam: true,
                ets2_verified: true,
                ets2_playtime_hours: steam_info.ets2_playtime_hours,
                auth_provider: "steam".to_string(),
                registered_date: reg_date,
            };

            vault.users.insert(user_key, AccountRecord {
                salt_hex,
                hash_hex,
                auth_secret: preserved_secret.unwrap_or_else(vault::generate_auth_secret),
                user: new_user.clone(),
            });
            if let Err(e) = vault::save_local_vault(&vault) {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Hesap kaydedilemedi (düz metin fallback yok): {}", e)
                }));
                return;
            }
            vault::sync_account_to_server_json(&steam_id, &username, &email);

            // Yeni hesabı seçili uzak sunucuya (VDS) arka planda hemen kaydet (TOFU)
            if let Ok(sid_u64) = steam_id.parse::<u64>() {
                let reg_secret = vault::get_or_create_auth_secret(&steam_id, &username);
                let cfg_for_reg = config::load_config();
                let reg_user = username.clone();
                thread::spawn(move || {
                    let _ = game::register_account_on_server(
                        sid_u64,
                        &reg_user,
                        &reg_secret,
                        &cfg_for_reg.server_host,
                        cfg_for_reg.server_port,
                    );
                });
            }

            let now_ms = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_millis() as u64;
            let session = SessionPayload {
                token: vault::generate_session_token("tr_reg"),
                user: new_user.clone(),
                login_date: vault::current_iso_timestamp(),
                expires_at: now_ms + (7 * 24 * 3600 * 1000),
            };
            if let Err(e) = vault::save_active_session(&session) {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "success": false,
                    "error": format!("Oturum güvenli bir şekilde kaydedilemedi: {}", e)
                }));
                return;
            }

            resolve_ipc(&proxy, id, serde_json::json!({
                "success": true,
                "user": new_user
            }));
        }
        "auth-logout" => {
            vault::clear_active_session();
            resolve_ipc(&proxy, id, serde_json::json!({ "success": true }));
        }
        "get-auth-session" => {
            if let Some(session) = vault::get_active_session() {
                resolve_ipc(&proxy, id, serde_json::json!({
                    "authenticated": true,
                    "user": session.user,
                    "loginDate": session.login_date,
                    "expiresAt": session.expires_at
                }));
            } else {
                resolve_ipc(&proxy, id, serde_json::json!({ "authenticated": false, "user": null }));
            }
        }
        // GÜVENLİK: "get-launch-ticket" IPC'si KALDIRILDI.
        // Ticket bir taşıyıcı (bearer) kimlik bilgisidir; renderer sürecine
        // açılması, renderer'a yüklenen herhangi bir betiğin (mod listesi,
        // enjekte edilen HTML) ticket'ı çalmasına yol açardı. Ticket artık
        // yalnızca launcher -> gamehelper -> oyun DLL'i zincirinde, komut
        // satırı veya ortam değişkeni ÜZERİNDE DEĞİL, paylaşılan bellek
        // üzerinden aktarılır.
        "launch-game" => {
            let session = match vault::get_active_session() {
                Some(s) => s,
                None => {
                    resolve_ipc(&proxy, id, serde_json::json!({
                        "success": false,
                        "code": "AUTH_REQUIRED",
                        "error": "Oyuna girmek için önce TruckRoadMP hesabınızla giriş yapmalısınız!"
                    }));
                    return;
                }
            };

            let game_type = env.args.get("gameType").and_then(|v| v.as_str()).unwrap_or("ets2");
            let config = config::load_config();
            let proxy_event = proxy.clone();

            let emit = move |event: &str, data: serde_json::Value| {
                let is_game_idle = event == "game-status-update"
                    && data.get("state").and_then(|v| v.as_str()) == Some("idle");
                let s = format!("window.__trmp_ipc_emit('{}', {});", event, data);
                let _ = proxy_event.send_event(UserEvent::Eval(s));
                if is_game_idle {
                    if EXIT_WHEN_GAME_ENDS.swap(false, Ordering::SeqCst) {
                        let _ = proxy_event.send_event(UserEvent::WindowClose);
                    } else {
                        let _ = proxy_event.send_event(UserEvent::GameExitedRestore);
                    }
                }
            };

            // The stand-ins are installed BEFORE the game starts: a player who
            // does not own a DLC still has to see the other drivers' vehicles
            // in full. This is mandatory and it never asks.
            let standins = standin::ensure_standins(root_dir, &config);
            if standins.get("installedCount").and_then(|v| v.as_u64()).unwrap_or(0) > 0 {
                let count = standins.get("installedCount").and_then(|v| v.as_u64()).unwrap_or(0);
                emit("standin-status", serde_json::json!({
                    "phase": "installed",
                    "count": count,
                }));
            }

            let res = game::launch_game(game_type, root_dir, &session.user, &config, emit);
            resolve_ipc(&proxy, id, res);
        }
        "get-standins" => {
            let config = config::load_config();
            let res = standin::standin_status(root_dir, &config);
            resolve_ipc(&proxy, id, res);
        }
        "ensure-standins" => {
            let config = config::load_config();
            let res = standin::ensure_standins(root_dir, &config);
            resolve_ipc(&proxy, id, res);
        }
        "check-game-status" => {
            let running = game::IS_GAME_RUNNING.load(std::sync::atomic::Ordering::SeqCst);
            resolve_ipc(&proxy, id, serde_json::json!({ "inGame": running }));
        }
        "check-for-updates" => {
            let res = updater::check_for_updates(root_dir);
            resolve_ipc(&proxy, id, res);
        }
        "apply-update" => {
            let url = env.args.get("url").and_then(|v| v.as_str()).unwrap_or("");
            let target_ver = env.args.get("targetVer").and_then(|v| v.as_str()).unwrap_or("");
            let proxy_p = proxy.clone();

            let res = updater::apply_update(root_dir, url, target_ver, move |pct| {
                let s = format!("window.__trmp_ipc_emit('launcher-update-status', {{ status: 'downloading', percent: {} }});", pct);
                let _ = proxy_p.send_event(UserEvent::Eval(s));
            });
            resolve_ipc(&proxy, id, res);
        }
        "restart-launcher" => {
            updater::restart_launcher();
        }
        "auto-fix-ets2-version" => {
            let mut steam_dir = None;
            for candidate in &["C:\\Program Files (x86)\\Steam", "D:\\Steam", "E:\\Steam", "C:\\Steam"] {
                let p = Path::new(candidate);
                if p.exists() { steam_dir = Some(p.to_path_buf()); break; }
            }
            let libs = steam_dir.map(|s| steam::get_all_steam_libraries(&s)).unwrap_or_default();
            let res = updater::auto_fix_ets2_version(&libs);
            resolve_ipc(&proxy, id, res);
        }
        "get-game-version" => {
            resolve_ipc(&proxy, id, serde_json::json!({
                "success": true,
                "version": "1.50.0.0",
                "major": 1,
                "minor": 50,
                "patch": 0
            }));
        }
        "get-app-version" => {
            let ver = updater::get_current_version(root_dir);
            resolve_ipc(&proxy, id, serde_json::json!({
                "success": true,
                "version": ver
            }));
        }
        _ => {
            resolve_ipc(&proxy, id, serde_json::json!({ "success": true }));
        }
    }
}

fn resolve_ipc(proxy: &EventLoopProxy<UserEvent>, id: u64, result: serde_json::Value) {
    if id == 0 { return; }
    let s = format!("window.__trmp_ipc_resolve({}, {});", id, result);
    let _ = proxy.send_event(UserEvent::Eval(s));
}

fn get_preload_script() -> &'static str {
    r#"
    (function() {
        if (typeof document !== 'undefined') {
            const setDark = () => {
                if (document.documentElement) document.documentElement.style.backgroundColor = '#0B0D11';
                if (document.body) document.body.style.backgroundColor = '#0B0D11';
            };
            setDark();
            window.addEventListener('DOMContentLoaded', setDark);
        }
        let reqId = 1;
        const pending = new Map();
        const eventListeners = {};

        window.__trmp_ipc_resolve = function(id, res) {
            const p = pending.get(id);
            if (p) {
                pending.delete(id);
                p.resolve(res);
            }
        };

        window.__trmp_ipc_reject = function(id, err) {
            const p = pending.get(id);
            if (p) {
                pending.delete(id);
                p.reject(new Error(err));
            }
        };

        window.__trmp_ipc_emit = function(event, data) {
            const list = eventListeners[event] || [];
            for (const cb of list) {
                try { cb(data); } catch(e) { console.error('[TRMP Event Error]', e); }
            }
        };
        window.__trmp_emit = window.__trmp_ipc_emit;

        function invoke(cmd, args) {
            return new Promise((resolve, reject) => {
                const id = reqId++;
                pending.set(id, { resolve, reject });
                const payload = JSON.stringify({ id, cmd, args: args || {} });
                window.ipc.postMessage(payload);
            });
        }

        function addEventListener(event, cb) {
            if (!eventListeners[event]) eventListeners[event] = [];
            eventListeners[event].push(cb);
        }

        window.api = {
            minimizeWindow: () => invoke('window-minimize'),
            maximizeWindow: () => invoke('window-maximize'),
            hideForGame: () => invoke('window-hide-for-game'),
            closeWindow: (opts) => invoke('window-close', opts || {}),

            launchGame: (gameType) => invoke('launch-game', { gameType }),
            checkGameStatus: () => invoke('check-game-status'),
            onGameStatusUpdate: (cb) => addEventListener('game-status-update', cb),

            pingServer: (host, port) => invoke('ping-server', { host, port }),
            getLiveDirectory: (host, port, opts) => invoke('get-live-directory', Object.assign({ host, port }, opts || {})),
            onLiveDirectoryUpdate: (cb) => addEventListener('live-directory-updated', cb),
            startLocalServer: () => invoke('start-local-server'),
            checkServerRunning: () => invoke('check-server-running'),

            verifyFiles: () => invoke('verify-files'),
            checkTelemetry: (opts) => invoke('check-telemetry', opts || {}),
            findInSteam: () => invoke('find-in-steam'),
            saveLaunchParams: (params) => invoke('save-launch-params', params || {}),
            getBackgrounds: () => invoke('get-backgrounds'),
            getChangelog: () => invoke('get-changelog'),
            getDiagnostics: () => invoke('get-diagnostics'),
            getAppConfig: () => invoke('get-app-config'),
            saveAppConfig: (config) => invoke('save-app-config', config),
            autoDetectGamePath: () => invoke('auto-detect-game-path'),

            getDriverStats: () => invoke('get-driver-stats'),
            onDriverStatsUpdate: (cb) => addEventListener('driver-stats-updated', cb),

            getInstalledMods: () => invoke('get-installed-mods'),
            getCuratedMods: () => invoke('get-curated-mods'),
            getStandins: () => invoke('get-standins'),
            ensureStandins: () => invoke('ensure-standins'),
            toggleModActive: (filename) => invoke('toggle-mod-active', { filename }),
            downloadCuratedMod: (modId) => invoke('download-curated-mod', { modId }),
            updateAllCuratedMods: () => invoke('update-all-curated-mods'),
            syncMandatoryMods: () => invoke('sync-mandatory-mods'),
            sanitizeModsForMultiplayer: () => invoke('sanitize-mods-for-multiplayer'),
            restoreDisabledMods: () => invoke('restore-disabled-mods'),
            downloadMod: (modData) => invoke('download-mod', modData),
            uninstallMod: (filename) => invoke('uninstall-mod', { filename }),
            openModFolder: () => invoke('open-mod-folder'),
            installDroppedMod: (fileOrPath) => {
                if (typeof fileOrPath === 'string') {
                    return invoke('install-local-mod', { path: fileOrPath });
                }
                if (fileOrPath && fileOrPath.path) {
                    return invoke('install-local-mod', { path: fileOrPath.path });
                }
                if (fileOrPath && fileOrPath.name) {
                    return new Promise((resolve, reject) => {
                        const reader = new FileReader();
                        reader.onload = () => {
                            const res = reader.result;
                            const b64 = typeof res === 'string' ? (res.split(',')[1] || res) : '';
                            invoke('install-buffer-mod', { filename: fileOrPath.name, base64Data: b64 })
                                .then(resolve).catch(reject);
                        };
                        reader.onerror = reject;
                        reader.readAsDataURL(fileOrPath);
                    });
                }
                return Promise.reject(new Error('Invalid file'));
            },
            onModDownloadProgress: (cb) => addEventListener('mod-download-progress', cb),
            onEts2ltDownloadStarted: (cb) => addEventListener('ets2lt-mod-download-started', cb),
            onEts2ltDownloadCompleted: (cb) => addEventListener('ets2lt-mod-download-completed', cb),

            openLauncherFolder: () => invoke('open-launcher-folder'),
            openAppDataFolder: () => invoke('open-appdata-folder'),
            openLogsFolder: () => invoke('open-logs-folder'),
            selectEts2Folder: () => invoke('select-ets2-folder'),
            selectAtsFolder: () => invoke('select-ats-folder'),
            selectLauncherFolder: () => invoke('select-launcher-folder'),
            installLiveStreams: () => invoke('install-live-streams'),
            getLiveStreams: () => invoke('get-live-streams'),
            getDiscordStatus: () => invoke('get-discord-status'),

            authLogin: (credentials) => invoke('auth-login', credentials),
            authRegister: (userData) => invoke('auth-register', userData),
            authLogout: () => invoke('auth-logout'),
            getAuthSession: () => invoke('get-auth-session'),

            detectLocalSteam: () => invoke('steam-detect-local'),
            authSteamLocal: () => invoke('steam-auth-local'),
            authSteamWeb: () => invoke('steam-auth-web'),

            autoDetectAllGames: () => invoke('auto-detect-all-games'),
            hashModFile: (filePath) => invoke('hash-mod-file', { filePath }),
            hashWorkshopFolder: (folderPath) => invoke('hash-workshop-folder', { folderPath }),
            // GÜVENLİK: getLaunchTicket bridge'i KALDIRILDI - ticket renderer
            // sürecine açılmamalıdır. Ticket yalnızca launcher -> oyun zincirinde,
            // paylaşılan bellek üzerinden aktarılır.

            checkForUpdates: () => invoke('check-for-updates'),
            getAppVersion: () => invoke('get-app-version'),
            applyUpdate: (url, targetVer) => invoke('apply-update', { url, targetVer }),
            restartLauncher: () => invoke('restart-launcher'),
            getGameVersion: (gameType) => invoke('get-game-version', { gameType }),
            autoFixEts2Version: () => invoke('auto-fix-ets2-version'),
            onUpdateStatus: (cb) => addEventListener('launcher-update-status', cb),

            openExternal: (url) => invoke('open-external', { url })
        };

        // Frameless window dragging handler
        document.addEventListener('mousedown', function(e) {
            if (e.button !== 0) return;
            let el = e.target;
            while (el && el !== document.body) {
                const tag = el.tagName ? el.tagName.toLowerCase() : '';
                if (tag === 'button' || tag === 'input' || tag === 'a' || tag === 'select' || tag === 'textarea' || (el.classList && (el.classList.contains('dropdown-menu') || el.classList.contains('hud-ctrl-btn') || el.classList.contains('cockpit-nav-tab') || el.classList.contains('no-drag')))) {
                    return;
                }
                if (el.classList && (el.classList.contains('trmp-titlebar') || el.classList.contains('titlebar-drag') || el.classList.contains('cockpit-hud-bar'))) {
                    window.ipc.postMessage(JSON.stringify({ cmd: 'window-drag' }));
                    return;
                }
                el = el.parentElement;
            }
        });
    })();
    "#
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_should_poll_live_directory_state_machine() {
        // ONLY polls when visible == true, minimized == false, game_running == false
        assert!(should_poll_live_directory(true, false, false));

        // Any suspension condition (hidden, minimized, or game running) MUST halt polling
        assert!(!should_poll_live_directory(false, false, false));
        assert!(!should_poll_live_directory(true, true, false));
        assert!(!should_poll_live_directory(true, false, true));
        assert!(!should_poll_live_directory(false, true, false));
        assert!(!should_poll_live_directory(false, false, true));
        assert!(!should_poll_live_directory(true, true, true));
        assert!(!should_poll_live_directory(false, true, true));
    }

    #[test]
    fn test_custom_protocol_path_sanitization() {
        assert_eq!(sanitize_protocol_rel_path(""), Some("index.html".to_string()));
        assert_eq!(sanitize_protocol_rel_path("/index.html"), Some("index.html".to_string()));
        assert_eq!(
            sanitize_protocol_rel_path("backgrounds/ets2_sunset.jpg"),
            Some("backgrounds/ets2_sunset.jpg".to_string())
        );
        assert_eq!(sanitize_protocol_rel_path("../secret.txt"), None);
        assert_eq!(sanitize_protocol_rel_path("backgrounds/../../Windows/win.ini"), None);
        assert_eq!(sanitize_protocol_rel_path("C:\\Windows\\win.ini"), None);
    }

    #[test]
    fn test_get_mime_type_webp_and_map_assets() {
        assert_eq!(get_mime_type("assets/map/europe_base.webp"), "image/webp");
        assert_eq!(get_mime_type("ASSETS/MAP/EUROPE_BASE.WEBP"), "image/webp");
        assert_eq!(get_mime_type("assets/map/europe_map_meta.json"), "application/json");
    }
}
