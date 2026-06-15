use serde::{Deserialize, Serialize};

pub const PROTOCOL_VERSION: u32 = 1;

/// Kinds the 4b daemon answers. `hello` + `ping` stay from 4a; widgets added here.
pub const SUPPORTED_KINDS: &[&str] = &[
    "hello",
    "ping",
    "menu",
    "toast",
    "hud_show",
    "hud_hide",
    "form",
];

/// Back-compat alias so any lingering 4a reference keeps compiling. Remove when
/// all call sites are updated.
pub const SUPPORTED_KINDS_4A: &[&str] = SUPPORTED_KINDS;

pub mod codes {
    pub const CANCELLED: i32 = 1;
    pub const INVALID_PARAMS: i32 = 2;
    pub const RESOURCE_UNAVAILABLE: i32 = 3;
    pub const TIMEOUT: i32 = 4;
    pub const NOT_IMPLEMENTED: i32 = -1;
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(untagged)]
pub enum Frame {
    Request(Request),
    Response(Response),
    Event(Event),
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Request {
    pub id: u64,
    pub kind: String,
    #[serde(default)]
    pub params: serde_json::Value,
    /// Optional handshake field. Compositor sends `version` alongside hello
    /// at the top level rather than inside params (matches spec §5.7).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub version: Option<u32>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Response {
    pub id: u64,
    #[serde(flatten)]
    pub body: ResponseBody,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(untagged)]
pub enum ResponseBody {
    Ok { result: serde_json::Value },
    Err { error: ErrorInfo },
}

#[derive(Debug, Serialize, Deserialize, Clone)]
pub struct ErrorInfo {
    pub code: i32,
    pub message: String,
}

impl ErrorInfo {
    pub fn not_implemented(kind: &str) -> Self {
        Self { code: codes::NOT_IMPLEMENTED, message: format!("not implemented: {kind}") }
    }
    pub fn invalid_params(msg: impl Into<String>) -> Self {
        Self { code: codes::INVALID_PARAMS, message: msg.into() }
    }
    pub fn cancelled() -> Self {
        Self { code: codes::CANCELLED, message: "cancelled".to_string() }
    }
    pub fn resource_unavailable(msg: impl Into<String>) -> Self {
        Self { code: codes::RESOURCE_UNAVAILABLE, message: msg.into() }
    }
    pub fn timeout() -> Self {
        Self { code: codes::TIMEOUT, message: "timeout".to_string() }
    }
}

#[derive(Debug, Serialize, Deserialize)]
pub struct Event {
    pub event: String,
    #[serde(default)]
    pub data: serde_json::Value,
}

/// Protocol-layer errors (codec + framing). Distinct from in-band request errors.
#[derive(Debug, thiserror::Error)]
pub enum ProtoError {
    #[error("frame exceeds 1 MiB limit")]
    FrameTooLarge,
    #[error("io: {0}")]
    Io(#[from] std::io::Error),
    #[error("json: {0}")]
    Json(#[from] serde_json::Error),
    #[error("connection closed")]
    Closed,
}
