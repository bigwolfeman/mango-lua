use iced::widget::{container, text};
use iced::Element;
use serde::Deserialize;

use crate::app::Message;
use crate::widgets::common::{position_anchors, Palette};

#[derive(Clone, Debug, Deserialize)]
pub struct HudShowParams {
    pub id: String,
    pub text: String,
    #[serde(default)]
    pub monitor: Option<String>,
    #[serde(default = "default_pos")]
    pub position: String,
}

#[derive(Clone, Debug, Deserialize)]
pub struct HudHideParams {
    pub id: String,
}

fn default_pos() -> String { "top_center".to_string() }

pub struct HudState {
    pub id: String,
    pub text: String,
    pub position: String,
}

impl HudState {
    pub fn new(p: HudShowParams) -> Self {
        Self {
            id: p.id,
            text: p.text,
            position: p.position,
        }
    }

    pub fn update_text(&mut self, new_text: String) {
        self.text = new_text;
    }

    pub fn view(&self, p: &Palette) -> Element<'_, Message> {
        let pal = *p;
        let body = text(self.text.clone()).size(14).color(pal.fg);
        container(body)
            .padding([6, 12])
            .style(move |_| container::Style {
                background: Some(pal.bg.into()),
                border: iced::Border {
                    color: pal.border,
                    width: 1.0,
                    radius: 4.0.into(),
                },
                ..Default::default()
            })
            .into()
    }
}

pub fn settings(
    monitor: Option<&str>,
    position: &str,
) -> crate::app::PartialLayerSettings {
    use iced_layershell::reexport::{KeyboardInteractivity, Layer};

    crate::app::PartialLayerSettings {
        anchor: position_anchors(position),
        layer: Layer::Overlay,
        exclusive_zone: 0,
        size: Some((220, 36)),
        margin: (8, 8, 8, 8),
        keyboard_interactivity: KeyboardInteractivity::None,
        monitor: monitor.map(|s| s.to_string()),
    }
}
