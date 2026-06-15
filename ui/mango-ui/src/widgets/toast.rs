use std::time::Duration;

use iced::widget::{container, text, Row};
use iced::{Element, Length};
use serde::Deserialize;

use crate::app::Message;
use crate::widgets::common::{position_anchors, Palette, ToastLevel};

#[derive(Clone, Debug, Deserialize)]
pub struct ToastParams {
    pub text: String,
    #[serde(default = "info_level")]
    pub level: String,
    #[serde(default = "default_ttl")]
    pub ttl_ms: u64,
    #[serde(default)]
    pub monitor: Option<String>,
    #[serde(default = "default_pos")]
    pub position: String,
}

fn info_level() -> String { "info".to_string() }
fn default_ttl() -> u64 { 2000 }
fn default_pos() -> String { "top_right".to_string() }

pub struct ToastState {
    pub text: String,
    pub level: ToastLevel,
    pub ttl: Duration,
    pub position: String,
}

impl ToastState {
    pub fn new(p: ToastParams) -> Self {
        Self {
            text: p.text,
            level: ToastLevel::parse(&p.level),
            ttl: Duration::from_millis(p.ttl_ms.max(50)),
            position: p.position,
        }
    }

    pub fn view(&self, p: &Palette) -> Element<'_, Message> {
        let pal = *p;
        let accent = self.level.color(&pal);
        let body: Element<'_, Message> = Row::new()
            .spacing(8)
            .push(
                container(text(""))
                    .width(Length::Fixed(3.0))
                    .height(Length::Fill)
                    .style(move |_| container::Style {
                        background: Some(accent.into()),
                        ..Default::default()
                    }),
            )
            .push(text(self.text.clone()).size(14).color(pal.fg))
            .into();

        container(body)
            .padding([10, 14])
            .style(move |_| container::Style {
                background: Some(pal.bg.into()),
                border: iced::Border {
                    color: pal.border,
                    width: 1.0,
                    radius: 6.0.into(),
                },
                ..Default::default()
            })
            .into()
    }
}

/// Naive stacking: every toast gets a vertical offset of index * 56px plus a
/// 16px edge gutter. Revisit in 4c if we want prettier animation/cascade.
pub fn settings(
    monitor: Option<&str>,
    position: &str,
    stack_index: u32,
) -> crate::app::PartialLayerSettings {
    use iced_layershell::reexport::{KeyboardInteractivity, Layer};

    let anchor = position_anchors(position);
    let vertical = 16 + (stack_index as i32) * 56;
    let (top, bottom) = match position {
        s if s.starts_with("bottom") => (0, vertical),
        _ => (vertical, 0),
    };
    let (left, right) = match position {
        s if s.ends_with("_left") => (16, 0),
        s if s.ends_with("_right") => (0, 16),
        _ => (0, 0),
    };

    crate::app::PartialLayerSettings {
        anchor,
        layer: Layer::Overlay,
        exclusive_zone: 0,
        size: Some((360, 48)),
        margin: (top, right, bottom, left),
        keyboard_interactivity: KeyboardInteractivity::None,
        monitor: monitor.map(|s| s.to_string()),
    }
}
