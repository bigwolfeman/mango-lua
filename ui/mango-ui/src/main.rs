//! mango-ui — companion UI daemon for mango-lua (Phase 4b).
//!
//! Bridges a unix-socket NDJSON accept loop (tokio) into an iced daemon-mode
//! GUI process hosting menu/toast/hud/form layer-shell surfaces. The socket
//! accept loop runs on a dedicated tokio runtime thread; iced owns the main
//! thread because Wayland + iced_layershell both demand it.

mod app;
mod ipc;
mod widgets;

use std::os::unix::fs::PermissionsExt;
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::sync::atomic::{AtomicU64, Ordering};

use anyhow::{anyhow, Context, Result};
use serde_json::json;
use tokio::net::{UnixListener, UnixStream};
use tokio::sync::mpsc;

use app::{ConnId, IncomingRequest};
use ipc::{
    ErrorInfo, Event, Frame, FrameReader, FrameWriter, Request, Response, ResponseBody,
    PROTOCOL_VERSION, SUPPORTED_KINDS,
};

const SOCKET_NAME: &str = "mango-ui.sock";
const REQUEST_CHANNEL_DEPTH: usize = 128;
const RESPONSE_CHANNEL_DEPTH: usize = 32;

fn socket_path() -> Result<PathBuf> {
    let runtime_dir = std::env::var_os("XDG_RUNTIME_DIR")
        .ok_or_else(|| anyhow!("XDG_RUNTIME_DIR unset — refusing to start outside a session"))?;
    Ok(PathBuf::from(runtime_dir).join(SOCKET_NAME))
}

async fn reclaim_stale_socket(path: &Path) -> Result<()> {
    if !path.exists() {
        return Ok(());
    }
    match UnixStream::connect(path).await {
        Ok(_) => Err(anyhow!(
            "another mango-ui is already listening at {}",
            path.display()
        )),
        Err(_) => {
            std::fs::remove_file(path)
                .with_context(|| format!("unlink stale socket {}", path.display()))?;
            Ok(())
        }
    }
}

fn set_socket_perms(path: &Path) -> Result<()> {
    let perms = std::fs::Permissions::from_mode(0o700);
    std::fs::set_permissions(path, perms)
        .with_context(|| format!("chmod 0700 {}", path.display()))?;
    Ok(())
}

fn main() -> ExitCode {
    // Tokio runtime must be separate from iced's winit-driven event loop.
    // The daemon spawns the accept loop on a Tokio runtime in a background
    // thread, then runs iced on the main thread.
    let runtime = match tokio::runtime::Builder::new_multi_thread()
        .enable_all()
        .build()
    {
        Ok(r) => r,
        Err(e) => {
            eprintln!("mango-ui: tokio init failed: {e}");
            return ExitCode::from(1);
        }
    };

    let (req_tx, req_rx) = mpsc::channel::<IncomingRequest>(REQUEST_CHANNEL_DEPTH);

    let bootstrap = runtime.block_on(async { bootstrap(req_tx).await });
    let socket_path = match bootstrap {
        Ok(p) => p,
        Err(e) => {
            eprintln!("mango-ui: fatal: {e:#}");
            return ExitCode::from(1);
        }
    };

    // Keep the runtime alive for the accept loop; iced owns the main thread.
    let _guard = runtime.enter();

    let result = app::run(req_rx);

    let _ = std::fs::remove_file(&socket_path);

    match result {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("mango-ui: iced exited with error: {e:?}");
            ExitCode::from(1)
        }
    }
}

async fn bootstrap(req_tx: mpsc::Sender<IncomingRequest>) -> Result<PathBuf> {
    let path = socket_path()?;
    reclaim_stale_socket(&path).await?;
    let listener = UnixListener::bind(&path)
        .with_context(|| format!("bind {}", path.display()))?;
    set_socket_perms(&path)?;
    eprintln!("mango-ui: listening on {}", path.display());

    tokio::spawn(accept_loop(listener, req_tx));
    Ok(path)
}

async fn accept_loop(listener: UnixListener, req_tx: mpsc::Sender<IncomingRequest>) {
    static CONN_COUNTER: AtomicU64 = AtomicU64::new(1);
    loop {
        match listener.accept().await {
            Ok((stream, _)) => {
                let conn_id = CONN_COUNTER.fetch_add(1, Ordering::Relaxed);
                let req_tx = req_tx.clone();
                tokio::spawn(async move {
                    if let Err(e) = handle_connection(conn_id, stream, req_tx).await {
                        eprintln!("mango-ui: connection {conn_id} error: {e:#}");
                    }
                });
            }
            Err(e) => {
                eprintln!("mango-ui: accept error: {e}");
                return;
            }
        }
    }
}

async fn handle_connection(
    conn_id: ConnId,
    stream: UnixStream,
    req_tx: mpsc::Sender<IncomingRequest>,
) -> Result<()> {
    let (read, write) = stream.into_split();
    let mut reader = FrameReader::new(read);
    let mut writer = FrameWriter::new(write);

    // Drive the handshake before accepting other requests — matches spec §5.7.
    let first = reader
        .next_frame()
        .await
        .context("read hello")?
        .ok_or_else(|| anyhow!("peer closed before hello"))?;

    match first {
        Frame::Request(req) if req.kind == "hello" => {
            let reported = req.version.unwrap_or(PROTOCOL_VERSION);
            if reported != PROTOCOL_VERSION {
                let body = ResponseBody::Err {
                    error: ErrorInfo {
                        code: 2,
                        message: format!(
                            "unsupported protocol version {reported}; daemon speaks {PROTOCOL_VERSION}"
                        ),
                    },
                };
                writer.write_frame(&Response { id: req.id, body }).await?;
                return Ok(());
            }
            let body = ResponseBody::Ok {
                result: json!({
                    "version": PROTOCOL_VERSION,
                    "supported": SUPPORTED_KINDS,
                }),
            };
            writer.write_frame(&Response { id: req.id, body }).await?;

            let ready = Event {
                event: "ready".to_string(),
                data: json!({
                    "version": PROTOCOL_VERSION,
                    "pid": std::process::id(),
                }),
            };
            writer.write_frame(&ready).await?;
        }
        _ => {
            return Err(anyhow!("first frame was not a hello request"));
        }
    }

    // Spawn a response-writer task dedicated to this connection. Keeps
    // frame ordering and avoids tangling writer.write_frame inside the
    // per-frame read loop.
    let (resp_tx, mut resp_rx) = mpsc::channel::<Response>(RESPONSE_CHANNEL_DEPTH);
    let writer_task = tokio::spawn(async move {
        while let Some(resp) = resp_rx.recv().await {
            if let Err(e) = writer.write_frame(&resp).await {
                eprintln!("mango-ui: write error on conn, dropping: {e}");
                break;
            }
        }
    });

    loop {
        match reader.next_frame().await {
            Ok(None) => break,
            Ok(Some(Frame::Request(request))) => {
                let inc = IncomingRequest {
                    conn_id,
                    writer: resp_tx.clone(),
                    request,
                };
                if req_tx.send(inc).await.is_err() {
                    eprintln!("mango-ui: iced side dropped request channel; exiting conn");
                    break;
                }
            }
            Ok(Some(_)) => {
                eprintln!("mango-ui: ignoring non-request frame from compositor");
            }
            Err(e) => {
                eprintln!("mango-ui: read error, dropping connection: {e}");
                break;
            }
        }
    }

    drop(resp_tx);
    let _ = writer_task.await;
    Ok(())
}
