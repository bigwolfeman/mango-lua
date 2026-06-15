//! iced `daemon`-pattern app. One process, N layer-shell surfaces, one
//! message pump. Requests stream in over a shared mpsc from the socket
//! accept loop; responses stream back via per-connection mpsc senders we
//! keep keyed by `ConnId`.

use std::collections::{BTreeMap, HashMap};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::Duration;

use iced::window;
use iced::{Element, Subscription, Task};
use iced_layershell::build_pattern::daemon;
use iced_layershell::reexport::{
    Anchor, KeyboardInteractivity, Layer, NewLayerShellSettings, OutputOption,
};
use iced_layershell::settings::{LayerShellSettings, Settings, StartMode};
use iced_layershell::to_layer_message;
use serde_json::{json, Value};
use tokio::sync::mpsc;

use crate::ipc::{codes, ErrorInfo, Request, Response, ResponseBody};
use crate::widgets::{
    self,
    common::Palette,
    form::{FormParams, FormState},
    hud::{HudHideParams, HudShowParams, HudState},
    menu::{MenuParams, MenuState},
    toast::{ToastParams, ToastState},
};

pub type ConnId = u64;

/// Packaged request as it enters the iced runtime.
#[derive(Debug)]
pub struct IncomingRequest {
    pub conn_id: ConnId,
    pub writer: mpsc::Sender<Response>,
    pub request: Request,
}

pub enum WidgetKind {
    Menu(MenuState),
    Toast(ToastState),
    Hud(HudState),
    Form(FormState),
}

pub struct App {
    palette: Palette,
    windows: BTreeMap<window::Id, WidgetKind>,
    pending: HashMap<window::Id, (ConnId, u64)>,
    writers: HashMap<ConnId, mpsc::Sender<Response>>,
    hud_index: HashMap<String, window::Id>,
    toast_count: u32,
}

/// Messages the app reacts to. The `to_layer_message(multi)` attribute
/// extends this enum with layer-shell control variants such as
/// `NewLayerShell { settings, id }`, `RemoveWindow(id)`, etc.
#[to_layer_message(multi)]
#[derive(Clone, Debug)]
pub enum Message {
    // Transport into the iced runtime. Wrapped in Arc because iced `Message`
    // requires Clone + Debug and IncomingRequest holds an mpsc::Sender.
    Request(Arc<IncomingRequest>),
    MenuFilter(window::Id, String),
    MenuConfirm(window::Id),
    MenuCancel(window::Id),
    FormText(window::Id, usize, String),
    FormBool(window::Id, usize, bool),
    FormChoice(window::Id, usize, String),
    FormSubmit(window::Id),
    FormCancel(window::Id),
    ToastExpire(window::Id),
    KeyEscape(window::Id),
    KeyArrowUp(window::Id),
    KeyArrowDown(window::Id),
    KeyTab(window::Id, bool /* shift */),
    Noop,
}

impl App {
    pub fn new() -> (Self, Task<Message>) {
        (
            Self {
                palette: Palette::DARK,
                windows: BTreeMap::new(),
                pending: HashMap::new(),
                writers: HashMap::new(),
                hud_index: HashMap::new(),
                toast_count: 0,
            },
            Task::none(),
        )
    }

    pub fn view(&self, id: window::Id) -> Element<'_, Message> {
        match self.windows.get(&id) {
            Some(WidgetKind::Menu(m)) => m.view(id, &self.palette),
            Some(WidgetKind::Toast(t)) => t.view(&self.palette),
            Some(WidgetKind::Hud(h)) => h.view(&self.palette),
            Some(WidgetKind::Form(f)) => f.view(id, &self.palette),
            None => iced::widget::text("").into(),
        }
    }

    pub fn update(&mut self, msg: Message) -> Task<Message> {
        match msg {
            Message::Request(req) => self.handle_request(req),
            Message::MenuFilter(id, s) => {
                if let Some(WidgetKind::Menu(m)) = self.windows.get_mut(&id) {
                    m.filter = s;
                    m.recompute_filter();
                }
                Task::none()
            }
            Message::MenuConfirm(id) => {
                let picked = match self.windows.get(&id) {
                    Some(WidgetKind::Menu(m)) => m.confirm_id(),
                    _ => None,
                };
                let result = picked
                    .map(|sid| Ok(json!({"selected_id": sid})))
                    .unwrap_or_else(|| Err(ErrorInfo::cancelled()));
                self.finish(id, result)
            }
            Message::MenuCancel(id) => self.finish(id, Err(ErrorInfo::cancelled())),
            Message::FormText(id, i, s) => {
                if let Some(WidgetKind::Form(f)) = self.windows.get_mut(&id) {
                    f.set_text(i, s);
                }
                Task::none()
            }
            Message::FormBool(id, i, b) => {
                if let Some(WidgetKind::Form(f)) = self.windows.get_mut(&id) {
                    f.set_bool(i, b);
                }
                Task::none()
            }
            Message::FormChoice(id, i, c) => {
                if let Some(WidgetKind::Form(f)) = self.windows.get_mut(&id) {
                    f.set_choice(i, c);
                }
                Task::none()
            }
            Message::FormSubmit(id) => {
                let outcome = match self.windows.get(&id) {
                    Some(WidgetKind::Form(f)) => f.submit(),
                    _ => Err((codes::CANCELLED, "cancelled".into())),
                };
                let result = match outcome {
                    Ok(values) => Ok(json!({"values": values})),
                    Err((code, message)) => Err(ErrorInfo { code, message }),
                };
                self.finish(id, result)
            }
            Message::FormCancel(id) => self.finish(id, Err(ErrorInfo::cancelled())),
            Message::ToastExpire(id) => {
                if self.windows.remove(&id).is_some() {
                    self.toast_count = self.toast_count.saturating_sub(1);
                }
                self.pending.remove(&id);
                close_window(id)
            }
            Message::KeyEscape(id) => match self.windows.get(&id) {
                Some(WidgetKind::Menu(_)) => self.finish(id, Err(ErrorInfo::cancelled())),
                Some(WidgetKind::Form(_)) => self.finish(id, Err(ErrorInfo::cancelled())),
                _ => Task::none(),
            },
            Message::KeyArrowUp(id) => {
                if let Some(WidgetKind::Menu(m)) = self.windows.get_mut(&id) {
                    m.cycle(-1);
                }
                Task::none()
            }
            Message::KeyArrowDown(id) => {
                if let Some(WidgetKind::Menu(m)) = self.windows.get_mut(&id) {
                    m.cycle(1);
                }
                Task::none()
            }
            Message::KeyTab(id, shift) => {
                if let Some(WidgetKind::Form(f)) = self.windows.get_mut(&id) {
                    f.cycle_focus(if shift { -1 } else { 1 });
                }
                Task::none()
            }
            Message::Noop => Task::none(),
            // All layershell control variants injected by `to_layer_message` are
            // side-effecting and don't need in-place handling here — iced
            // intercepts them before reaching this arm. Accept them silently.
            _ => Task::none(),
        }
    }

    pub fn subscription(&self) -> Subscription<Message> {
        // Subscription is wired through `run()` below; here we just participate.
        // Returning `Subscription::none()` would disable event listening, so we
        // keep the builder-installed source alive via `run_with_id`'s stream.
        Subscription::none()
    }

    fn handle_request(&mut self, req: Arc<IncomingRequest>) -> Task<Message> {
        self.writers
            .entry(req.conn_id)
            .or_insert_with(|| req.writer.clone());
        let conn_id = req.conn_id;
        let r = req.request.clone();
        match r.kind.as_str() {
            "menu" => self.spawn_menu(conn_id, r),
            "toast" => self.spawn_toast(conn_id, r),
            "hud_show" => self.handle_hud_show(conn_id, r),
            "hud_hide" => self.handle_hud_hide(conn_id, r),
            "form" => self.spawn_form(conn_id, r),
            _ => {
                send_response(
                    &self.writers,
                    conn_id,
                    Response {
                        id: r.id,
                        body: ResponseBody::Err { error: ErrorInfo::not_implemented(&r.kind) },
                    },
                );
                Task::none()
            }
        }
    }

    fn spawn_menu(&mut self, conn_id: ConnId, req: Request) -> Task<Message> {
        let params: MenuParams = match serde_json::from_value(req.params.clone()) {
            Ok(p) => p,
            Err(e) => return self.respond_err(conn_id, req.id, ErrorInfo::invalid_params(e.to_string())),
        };
        let settings = build_layer_settings(widgets::menu::settings(params.monitor.as_deref()));
        let id = window::Id::unique();
        self.pending.insert(id, (conn_id, req.id));
        self.windows.insert(id, WidgetKind::Menu(MenuState::new(params)));
        Task::done(Message::NewLayerShell { settings, id })
    }

    fn spawn_toast(&mut self, conn_id: ConnId, req: Request) -> Task<Message> {
        let params: ToastParams = match serde_json::from_value(req.params.clone()) {
            Ok(p) => p,
            Err(e) => return self.respond_err(conn_id, req.id, ErrorInfo::invalid_params(e.to_string())),
        };
        let ttl = Duration::from_millis(params.ttl_ms.max(50));
        let settings = build_layer_settings(widgets::toast::settings(
            params.monitor.as_deref(),
            &params.position,
            self.toast_count,
        ));
        let id = window::Id::unique();
        self.toast_count += 1;
        self.windows.insert(id, WidgetKind::Toast(ToastState::new(params)));
        send_response(
            &self.writers,
            conn_id,
            Response {
                id: req.id,
                body: ResponseBody::Ok { result: json!({"shown": true}) },
            },
        );
        let expire = Task::perform(tokio::time::sleep(ttl), move |_| Message::ToastExpire(id));
        Task::done(Message::NewLayerShell { settings, id }).chain(expire)
    }

    fn handle_hud_show(&mut self, conn_id: ConnId, req: Request) -> Task<Message> {
        let params: HudShowParams = match serde_json::from_value(req.params.clone()) {
            Ok(p) => p,
            Err(e) => return self.respond_err(conn_id, req.id, ErrorInfo::invalid_params(e.to_string())),
        };
        if let Some(&existing) = self.hud_index.get(&params.id) {
            if let Some(WidgetKind::Hud(h)) = self.windows.get_mut(&existing) {
                h.update_text(params.text.clone());
            }
            send_response(
                &self.writers,
                conn_id,
                Response { id: req.id, body: ResponseBody::Ok { result: json!({"shown": true}) } },
            );
            return Task::none();
        }
        let settings = build_layer_settings(widgets::hud::settings(
            params.monitor.as_deref(),
            &params.position,
        ));
        let id = window::Id::unique();
        self.hud_index.insert(params.id.clone(), id);
        self.windows.insert(id, WidgetKind::Hud(HudState::new(params)));
        send_response(
            &self.writers,
            conn_id,
            Response { id: req.id, body: ResponseBody::Ok { result: json!({"shown": true}) } },
        );
        Task::done(Message::NewLayerShell { settings, id })
    }

    fn handle_hud_hide(&mut self, conn_id: ConnId, req: Request) -> Task<Message> {
        let params: HudHideParams = match serde_json::from_value(req.params.clone()) {
            Ok(p) => p,
            Err(e) => return self.respond_err(conn_id, req.id, ErrorInfo::invalid_params(e.to_string())),
        };
        let id = self.hud_index.remove(&params.id);
        // Spec §5.5 mandates {"hidden": true} regardless of whether the id was
        // still mapped — hiding an unknown hud is a no-op success.
        send_response(
            &self.writers,
            conn_id,
            Response { id: req.id, body: ResponseBody::Ok { result: json!({"hidden": true}) } },
        );
        if let Some(id) = id {
            self.windows.remove(&id);
            close_window(id)
        } else {
            Task::none()
        }
    }

    fn spawn_form(&mut self, conn_id: ConnId, req: Request) -> Task<Message> {
        let params: FormParams = match serde_json::from_value(req.params.clone()) {
            Ok(p) => p,
            Err(e) => return self.respond_err(conn_id, req.id, ErrorInfo::invalid_params(e.to_string())),
        };
        let settings = build_layer_settings(widgets::form::settings(params.monitor.as_deref()));
        let id = window::Id::unique();
        self.pending.insert(id, (conn_id, req.id));
        self.windows.insert(id, WidgetKind::Form(FormState::new(params)));
        Task::done(Message::NewLayerShell { settings, id })
    }

    fn respond_err(&self, conn_id: ConnId, id: u64, err: ErrorInfo) -> Task<Message> {
        send_response(
            &self.writers,
            conn_id,
            Response { id, body: ResponseBody::Err { error: err } },
        );
        Task::none()
    }

    fn finish(
        &mut self,
        id: window::Id,
        result: Result<Value, ErrorInfo>,
    ) -> Task<Message> {
        let Some((conn_id, req_id)) = self.pending.remove(&id) else {
            return close_window(id);
        };
        let body = match result {
            Ok(v) => ResponseBody::Ok { result: v },
            Err(e) => ResponseBody::Err { error: e },
        };
        send_response(&self.writers, conn_id, Response { id: req_id, body });
        self.windows.remove(&id);
        close_window(id)
    }
}

fn send_response(
    writers: &HashMap<ConnId, mpsc::Sender<Response>>,
    conn_id: ConnId,
    resp: Response,
) {
    if let Some(tx) = writers.get(&conn_id) {
        if let Err(e) = tx.try_send(resp) {
            eprintln!("mango-ui: dropping response for conn {conn_id}: {e}");
        }
    }
}

fn close_window(id: window::Id) -> Task<Message> {
    Task::done(Message::RemoveWindow(id))
}

fn build_layer_settings(partial: PartialLayerSettings) -> NewLayerShellSettings {
    NewLayerShellSettings {
        size: partial.size,
        layer: partial.layer,
        anchor: partial.anchor,
        exclusive_zone: Some(partial.exclusive_zone),
        margin: Some(partial.margin),
        keyboard_interactivity: partial.keyboard_interactivity,
        output_option: match partial.monitor {
            Some(name) => OutputOption::OutputName(name),
            None => OutputOption::LastOutput,
        },
        events_transparent: false,
        namespace: Some("mango-ui".to_string()),
    }
}

/// What widget modules return — decoupled from iced_layershell's
/// `NewLayerShellSettings` struct field layout so we can move fast without
/// coupling every widget to the exact upstream type.
pub struct PartialLayerSettings {
    pub size: Option<(u32, u32)>,
    pub layer: Layer,
    pub anchor: Anchor,
    pub exclusive_zone: i32,
    pub margin: (i32, i32, i32, i32),
    pub keyboard_interactivity: KeyboardInteractivity,
    pub monitor: Option<String>,
}

pub type SharedRx = Arc<Mutex<Option<mpsc::Receiver<IncomingRequest>>>>;

// iced 0.14's Subscription::run takes a fn pointer (no captures). Stash the
// receiver in a process-global OnceLock so the fn-pointer stream builder can
// find it without closing over anything. Exactly one installer, exactly one
// consumer — we `take()` the inner Option on first entry.
static SHARED_RX: OnceLock<SharedRx> = OnceLock::new();

fn requests_stream() -> impl futures_util::Stream<Item = Message> {
    use futures::channel::mpsc as fmpsc;
    use futures_util::SinkExt;
    iced::stream::channel(32, |mut out: fmpsc::Sender<Message>| async move {
        // Resolve receiver without holding the MutexGuard across any await —
        // the lock scope ends before `.await` is ever reached.
        let maybe_rx: Option<mpsc::Receiver<IncomingRequest>> = SHARED_RX
            .get()
            .and_then(|shared| shared.lock().ok().and_then(|mut g| g.take()));
        let Some(mut rx) = maybe_rx else {
            std::future::pending::<()>().await;
            return;
        };
        while let Some(req) = rx.recv().await {
            if out.send(Message::Request(Arc::new(req))).await.is_err() {
                break;
            }
        }
    })
}

pub fn run(requests_rx: mpsc::Receiver<IncomingRequest>) -> Result<(), iced_layershell::Error> {
    let shared: SharedRx = Arc::new(Mutex::new(Some(requests_rx)));
    // Installer: called exactly once per process. A second mango-ui in the
    // same process would be a bug — panic loud if it happens.
    SHARED_RX
        .set(shared)
        .map_err(|_| ())
        .expect("mango-ui::app::run called twice in one process");

    daemon(App::new, "mango-ui", App::update, App::view)
        .subscription(|_app: &App| {
            let requests = Subscription::run(requests_stream);
            let keys = iced::event::listen_with(|event, _status, window_id| {
                use iced::keyboard;
                if let iced::Event::Keyboard(keyboard::Event::KeyPressed {
                    key, modifiers, ..
                }) = event
                {
                    match key.as_ref() {
                        keyboard::Key::Named(keyboard::key::Named::Escape) => {
                            Some(Message::KeyEscape(window_id))
                        }
                        keyboard::Key::Named(keyboard::key::Named::ArrowUp) => {
                            Some(Message::KeyArrowUp(window_id))
                        }
                        keyboard::Key::Named(keyboard::key::Named::ArrowDown) => {
                            Some(Message::KeyArrowDown(window_id))
                        }
                        keyboard::Key::Named(keyboard::key::Named::Tab) => {
                            Some(Message::KeyTab(window_id, modifiers.shift()))
                        }
                        _ => None,
                    }
                } else {
                    None
                }
            });
            Subscription::batch(vec![requests, keys])
        })
        .settings(Settings {
            layer_settings: LayerShellSettings {
                start_mode: StartMode::Background,
                ..Default::default()
            },
            ..Default::default()
        })
        .run()
}
