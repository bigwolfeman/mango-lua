use iced::widget::{column, container, scrollable, text, text_input, Column};
use iced::{Element, Length};
use nucleo_matcher::{pattern::{CaseMatching, Normalization, Pattern}, Matcher};
use serde::Deserialize;

use crate::app::Message;
use crate::widgets::common::Palette;

#[derive(Clone, Debug, Deserialize)]
pub struct MenuItem {
    pub id: String,
    pub label: String,
    #[serde(default)]
    pub icon: Option<String>,
}

#[derive(Clone, Debug, Deserialize)]
pub struct MenuParams {
    #[serde(default)]
    pub title: Option<String>,
    pub items: Vec<MenuItem>,
    #[serde(default)]
    pub filter: Option<String>,
    #[serde(default = "yes")]
    pub cancellable: bool,
    #[serde(default)]
    pub monitor: Option<String>,
}

fn yes() -> bool { true }

pub struct MenuState {
    pub title: Option<String>,
    pub items: Vec<MenuItem>,
    pub filter: String,
    pub selected: usize,
    pub cancellable: bool,
    pub filtered: Vec<usize>,
}

impl MenuState {
    pub fn new(params: MenuParams) -> Self {
        let mut s = Self {
            title: params.title,
            items: params.items,
            filter: params.filter.unwrap_or_default(),
            selected: 0,
            cancellable: params.cancellable,
            filtered: Vec::new(),
        };
        s.recompute_filter();
        s
    }

    pub fn recompute_filter(&mut self) {
        if self.filter.is_empty() {
            self.filtered = (0..self.items.len()).collect();
        } else {
            let mut matcher = Matcher::new(nucleo_matcher::Config::DEFAULT);
            let pat = Pattern::parse(
                &self.filter,
                CaseMatching::Ignore,
                Normalization::Smart,
            );
            let haystacks: Vec<(usize, String)> = self
                .items
                .iter()
                .enumerate()
                .map(|(i, it)| (i, it.label.clone()))
                .collect();
            let mut scored: Vec<(usize, u32)> = haystacks
                .iter()
                .filter_map(|(i, h)| {
                    pat.atoms
                        .iter()
                        .try_fold(0u32, |acc, atom| {
                            atom.score(
                                nucleo_matcher::Utf32Str::Ascii(h.as_bytes()),
                                &mut matcher,
                            )
                            .map(|s| acc + s as u32)
                        })
                        .map(|s| (*i, s))
                })
                .collect();
            scored.sort_by(|a, b| b.1.cmp(&a.1));
            self.filtered = scored.into_iter().map(|(i, _)| i).collect();
        }
        if self.selected >= self.filtered.len() {
            self.selected = self.filtered.len().saturating_sub(1);
        }
    }

    pub fn cycle(&mut self, delta: isize) {
        if self.filtered.is_empty() { return; }
        let n = self.filtered.len() as isize;
        let cur = self.selected as isize;
        self.selected = ((cur + delta).rem_euclid(n)) as usize;
    }

    pub fn confirm_id(&self) -> Option<String> {
        self.filtered
            .get(self.selected)
            .and_then(|i| self.items.get(*i))
            .map(|it| it.id.clone())
    }

    pub fn view(&self, window_id: iced::window::Id, p: &Palette) -> Element<'_, Message> {
        let pal = *p;
        let mut list: Column<'_, Message> = Column::new().spacing(2);
        for (slot, item_idx) in self.filtered.iter().enumerate() {
            let it = &self.items[*item_idx];
            let selected = slot == self.selected;
            let prefix = if selected { "> " } else { "  " };
            // TODO 4b.1: icon rendering
            let label = format!("{}{}", prefix, it.label);
            let row = container(text(label).size(16))
                .padding([4, 8])
                .width(Length::Fill);
            let row = if selected {
                row.style(move |_| container::Style {
                    background: Some(pal.accent.into()),
                    text_color: Some(pal.bg),
                    ..Default::default()
                })
            } else {
                row.style(move |_| container::Style {
                    text_color: Some(pal.fg),
                    ..Default::default()
                })
            };
            list = list.push(row);
        }

        let input: Element<'_, Message> = text_input("filter…", &self.filter)
            .on_input(move |s| Message::MenuFilter(window_id, s))
            .on_submit(Message::MenuConfirm(window_id))
            .padding(8)
            .size(16)
            .into();

        let mut col = Column::new().spacing(8).padding(12);
        if let Some(t) = &self.title {
            col = col.push(text(t.clone()).size(18).color(pal.accent));
        }
        col = col.push(input);
        col = col.push(scrollable(list).height(Length::Fill));

        container(col)
            .style(move |_| container::Style {
                background: Some(pal.bg.into()),
                border: iced::Border {
                    color: pal.border,
                    width: 1.0,
                    radius: 8.0.into(),
                },
                ..Default::default()
            })
            .into()
    }
}

pub fn settings(monitor: Option<&str>) -> crate::app::PartialLayerSettings {
    use iced_layershell::reexport::{Anchor, KeyboardInteractivity, Layer};
    crate::app::PartialLayerSettings {
        anchor: Anchor::empty(),
        layer: Layer::Overlay,
        exclusive_zone: 0,
        size: Some((600, 400)),
        margin: (0, 0, 0, 0),
        keyboard_interactivity: KeyboardInteractivity::Exclusive,
        monitor: monitor.map(|s| s.to_string()),
    }
}
