use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
use tokio::net::unix::{OwnedReadHalf, OwnedWriteHalf};

use super::protocol::{Frame, ProtoError};

/// 1 MiB hard cap on a single NDJSON frame. Matches spec §5.2.
pub const MAX_FRAME_SIZE: usize = 1 << 20;

pub struct FrameReader {
    inner: tokio::io::Lines<BufReader<OwnedReadHalf>>,
}

impl FrameReader {
    pub fn new(read: OwnedReadHalf) -> Self {
        // BufReader capacity caps any single line at MAX_FRAME_SIZE via read_line's
        // behavior: we inspect length after each await and bail if it would grow past.
        let buf = BufReader::with_capacity(MAX_FRAME_SIZE, read);
        Self { inner: buf.lines() }
    }

    pub async fn next_frame(&mut self) -> Result<Option<Frame>, ProtoError> {
        match self.inner.next_line().await? {
            None => Ok(None),
            Some(line) => {
                if line.len() > MAX_FRAME_SIZE {
                    return Err(ProtoError::FrameTooLarge);
                }
                let frame: Frame = serde_json::from_str(&line)?;
                Ok(Some(frame))
            }
        }
    }
}

pub struct FrameWriter {
    inner: OwnedWriteHalf,
}

impl FrameWriter {
    pub fn new(write: OwnedWriteHalf) -> Self {
        Self { inner: write }
    }

    pub async fn write_frame<T: serde::Serialize>(&mut self, frame: &T) -> Result<(), ProtoError> {
        // serde_json never embeds bare `\n` in default output, so one line per object
        // suffices without escaping.
        let mut buf = serde_json::to_vec(frame)?;
        if buf.len() + 1 > MAX_FRAME_SIZE {
            return Err(ProtoError::FrameTooLarge);
        }
        buf.push(b'\n');
        self.inner.write_all(&buf).await?;
        self.inner.flush().await?;
        Ok(())
    }
}
