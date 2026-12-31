//! The database app of Vcol in a window of its own. The pages are those of `vcol app`, built by Angular and packed into this program; the
//! service is the C library, in this program too. There is no server, no port and no browser.
#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

mod brought;
mod service;

use brought::{bring, Brought, Dropped};
use serde::Serialize;
use service::{Open, Service};
use std::path::PathBuf;
use std::sync::atomic::{AtomicU8, Ordering};
use std::sync::Mutex;
use std::time::Duration;
use tauri::ipc::{Channel, InvokeBody, InvokeResponseBody, Request, Response};
use tauri::{AppHandle, DragDropEvent, Manager, State, WebviewUrl, WebviewWindow, WebviewWindowBuilder, WindowEvent};
use tauri_plugin_dialog::DialogExt;
use tauri_plugin_notification::NotificationExt;

#[derive(Serialize, Clone)]
#[serde(tag = "is", rename_all = "lowercase")]
enum News {
    Over { on: bool },
    Brought { what: Brought },
    Closing,
}

/// What the page is told besides the answers of the service.
#[derive(Default)]
struct Page {
    news: Mutex<Option<Channel<News>>>,
    /// Files and folders from the start, until a page has heard of them.
    first: Mutex<Vec<PathBuf>>,
    closing: AtomicU8,
}
const ASKED: u8 = 1;
const HEARD: u8 = 2;

impl Page {
    fn tell(&self, n: News) -> bool {
        self.news.lock().ok().and_then(|c| c.as_ref().map(|c| c.send(n).is_ok())).unwrap_or(false)
    }
}

#[derive(Serialize)]
struct Began {
    locked: bool,
    brought: Brought,
}

/// A page begins, also when it is loaded once more. locked: the password of the users comes first, and then this again.
#[tauri::command]
async fn begin(app: AppHandle, service: State<'_, Service>, dropped: State<'_, Dropped>, page: State<'_, Page>, said: Channel<InvokeResponseBody>, news: Channel<News>) -> Result<Began, String> {
    if let Open::Locked(_) = service.open(None)? {
        return Ok(Began { locked: true, brought: Brought::default() });
    }
    if service.folders().is_empty() {
        // so that a new file has a place
        if let Ok(own) = app.path().document_dir().or_else(|_| app.path().home_dir()) {
            let _ = service.folder(&own);
        }
    }
    let first = page.first.lock().map(|mut f| std::mem::take(&mut *f)).unwrap_or_default();
    let brought = bring(&service, &dropped, first, false);
    if let Ok(mut n) = page.news.lock() {
        *n = Some(news);
    }
    service.page(said)?;
    Ok(Began { locked: false, brought })
}

#[tauri::command]
async fn unlock(service: State<'_, Service>, password: String) -> Result<(), String> {
    let done = service.open(Some(&password));
    password.into_bytes().fill(0);
    match done? {
        Open::Ready => Ok(()),
        Open::Locked(why) => Err(why),
    }
}

/// Runs in the order of the calls and returns at once: the service has a thread of its own.
#[tauri::command]
fn ask(service: State<'_, Service>, request: Request<'_>) -> Result<(), String> {
    match request.body() {
        InvokeBody::Raw(b) => service.ask(b),
        InvokeBody::Json(_) => Err("bytes are expected".into()),
    }
}

#[tauri::command]
async fn choose_files(window: WebviewWindow, service: State<'_, Service>, dropped: State<'_, Dropped>) -> Result<Brought, String> {
    let (tx, rx) = std::sync::mpsc::channel();
    window.dialog().file().set_parent(&window).set_title("Open").add_filter("Vcol", &["vcol", "vcolx", "qvcol"]).pick_files(move |f| drop(tx.send(f)));
    let chosen = tauri::async_runtime::spawn_blocking(move || rx.recv()).await.ok().and_then(Result::ok).flatten().unwrap_or_default();
    Ok(bring(&service, &dropped, chosen.into_iter().filter_map(|f| f.into_path().ok()), false))
}

#[tauri::command]
async fn choose_folder(window: WebviewWindow, service: State<'_, Service>, dropped: State<'_, Dropped>) -> Result<Brought, String> {
    let (tx, rx) = std::sync::mpsc::channel();
    window.dialog().file().set_parent(&window).set_title("Choose a folder").pick_folder(move |f| drop(tx.send(f)));
    let chosen = tauri::async_runtime::spawn_blocking(move || rx.recv()).await.ok().and_then(Result::ok).flatten();
    Ok(bring(&service, &dropped, chosen.into_iter().filter_map(|f| f.into_path().ok()), false))
}

#[tauri::command]
async fn piece(dropped: State<'_, Dropped>, no: usize, from: u64, to: u64) -> Result<Response, String> {
    dropped.piece(no, from, to).map(Response::new)
}

#[tauri::command]
fn notify(window: WebviewWindow, title: String, body: String) -> Result<(), String> {
    let _ = window.request_user_attention(Some(tauri::UserAttentionType::Informational));
    window.notification().builder().title(title).body(body).show().map_err(|e| e.to_string())
}

/// The page asks the person before the window closes.
#[tauri::command]
fn heard(page: State<'_, Page>) {
    page.closing.store(HEARD, Ordering::Relaxed);
}

#[tauri::command]
fn quit(window: WebviewWindow) {
    end(&window);
}

/// What has begun to change a file is finished first; the window has gone meanwhile.
fn end(window: &WebviewWindow) {
    place::keep(window);
    let _ = window.hide();
    let app = window.app_handle().clone();
    std::thread::spawn(move || {
        app.state::<Service>().close();
        app.exit(0);
    });
}

fn on_window(window: &WebviewWindow, e: &WindowEvent) {
    let page = window.state::<Page>();
    match e {
        WindowEvent::CloseRequested { api, .. } => {
            api.prevent_close();
            page.closing.store(ASKED, Ordering::Relaxed);
            if !page.tell(News::Closing) {
                return end(window);
            }
            // a page that does not answer any more cannot keep the window open
            let window = window.clone();
            std::thread::spawn(move || {
                std::thread::sleep(Duration::from_secs(3));
                if window.state::<Page>().closing.load(Ordering::Relaxed) == ASKED {
                    end(&window);
                }
            });
        }
        WindowEvent::DragDrop(d) => match d {
            DragDropEvent::Enter { .. } => drop(page.tell(News::Over { on: true })),
            DragDropEvent::Leave => drop(page.tell(News::Over { on: false })),
            DragDropEvent::Drop { paths, .. } => {
                page.tell(News::Over { on: false });
                let (window, paths) = (window.clone(), paths.clone());
                // a folder may have many files
                std::thread::spawn(move || {
                    let what = bring(&window.state::<Service>(), &window.state::<Dropped>(), paths, true);
                    window.state::<Page>().tell(News::Brought { what });
                });
            }
            _ => {}
        },
        _ => {}
    }
}

/// The size of the window, for the next start.
mod place {
    use tauri::{LogicalSize, Manager, WebviewWindow};
    const FIRST: (f64, f64) = (1280.0, 820.0);

    fn file(app: &tauri::AppHandle) -> Option<std::path::PathBuf> {
        app.path().app_config_dir().ok().map(|d| d.join("window"))
    }

    pub fn last(app: &tauri::AppHandle) -> (f64, f64, bool) {
        let t = file(app).and_then(|p| std::fs::read_to_string(p).ok()).unwrap_or_default();
        let n: Vec<f64> = t.split_whitespace().filter_map(|x| x.parse().ok()).collect();
        match n[..] {
            [w, h, most] if (400.0..=20000.0).contains(&w) && (300.0..=20000.0).contains(&h) => (w, h, most != 0.0),
            _ => (FIRST.0, FIRST.1, false),
        }
    }

    pub fn keep(window: &WebviewWindow) {
        let (Some(p), Ok(scale), Ok(size)) = (file(window.app_handle()), window.scale_factor(), window.inner_size()) else { return };
        let most = window.is_maximized().unwrap_or(false);
        let mut s: LogicalSize<f64> = size.to_logical(scale);
        if most {
            // the size that it has when it is made smaller again
            let was = last(window.app_handle());
            s = LogicalSize::new(was.0, was.1);
        }
        if let Some(d) = p.parent() {
            let _ = std::fs::create_dir_all(d);
        }
        let _ = std::fs::write(p, format!("{} {} {}\n", s.width.round(), s.height.round(), u8::from(most)));
    }
}

fn main() {
    let first = std::env::args_os().skip(1).filter(|a| !a.to_string_lossy().starts_with('-')).map(PathBuf::from).collect();
    let app = tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_notification::init())
        .manage(Service::default())
        .manage(Dropped::default())
        .manage(Page { first: Mutex::new(first), ..Page::default() })
        .invoke_handler(tauri::generate_handler![begin, unlock, ask, choose_files, choose_folder, piece, notify, heard, quit])
        .setup(|app| {
            let (w, h, most) = place::last(app.handle());
            let window = WebviewWindowBuilder::new(app, "main", WebviewUrl::App("index.html".into()))
                .title("Vcol")
                .inner_size(w, h)
                .min_inner_size(400.0, 300.0)
                .maximized(most)
                .center()
                .on_document_title_changed(|w, t| drop(w.set_title(&t)))
                // the window shows the packed pages and nothing else
                .on_navigation(|url| url.scheme() == "tauri" || matches!(url.host_str(), Some("tauri.localhost")) || (cfg!(debug_assertions) && url.host_str() == Some("localhost")))
                .build()?;
            let own = window.clone();
            window.on_window_event(move |e| on_window(&own, e));
            Ok(())
        })
        .build(tauri::generate_context!())
        .expect("Vcol could not open its window");
    app.run(|_app, _e| {
        // macOS says it this way when a file is opened with Vcol
        #[cfg(target_os = "macos")]
        if let tauri::RunEvent::Opened { urls } = _e {
            let paths: Vec<PathBuf> = urls.iter().filter_map(|u| u.to_file_path().ok()).collect();
            let page = _app.state::<Page>();
            if page.news.lock().map_or(true, |n| n.is_none()) {
                if let Ok(mut f) = page.first.lock() {
                    f.extend(paths);
                }
            } else {
                let what = bring(&_app.state::<Service>(), &_app.state::<Dropped>(), paths, false);
                page.tell(News::Brought { what });
            }
        }
    });
}
