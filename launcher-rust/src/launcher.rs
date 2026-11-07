use tao::event::{Event, WindowEvent};
use tao::event_loop::{ControlFlow, EventLoop, EventLoopBuilder, EventLoopProxy};
use tao::window::WindowBuilder;
use wry::WebViewBuilder;

enum UserEvent {
    Eval(String),
    WindowDrag,
    WindowMinimize,
    WindowMaximize,
    WindowClose,
}

fn main() {
    let mut builder = EventLoopBuilder::<UserEvent>::with_user_event();
    let event_loop: EventLoop<UserEvent> = builder.build();
    let proxy: EventLoopProxy<UserEvent> = event_loop.create_proxy();

    let window = WindowBuilder::new()
        .with_title("TruckRoadMP Launcher")
        .build(&event_loop)
        .unwrap();

    let proxy_ipc = proxy.clone();
    let _webview = WebViewBuilder::new()
        .with_ipc_handler(move |req| {
            let msg = req.body();
            if msg == "drag" {
                let _ = proxy_ipc.send_event(UserEvent::WindowDrag);
            }
        })
        .with_html("<h1>Test</h1>")
        .build(&window)
        .unwrap();

    event_loop.run(move |event, _, control_flow| {
        *control_flow = ControlFlow::Wait;
        match event {
            Event::UserEvent(UserEvent::WindowDrag) => {
                let _ = window.drag_window();
            }
            Event::UserEvent(UserEvent::WindowMinimize) => {
                window.set_minimized(true);
            }
            Event::UserEvent(UserEvent::WindowMaximize) => {
                window.set_maximized(!window.is_maximized());
            }
            Event::UserEvent(UserEvent::WindowClose) => {
                *control_flow = ControlFlow::Exit;
            }
            Event::WindowEvent { event: WindowEvent::CloseRequested, .. } => {
                *control_flow = ControlFlow::Exit;
            }
            _ => {}
        }
    });
}
