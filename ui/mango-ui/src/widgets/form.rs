use iced::widget::{button, checkbox, column, container, pick_list, row, text, text_input, Column};
use iced::{Element, Length};
use serde::Deserialize;
use serde_json::{json, Value};

use crate::app::Message;
use crate::widgets::common::Palette;

#[derive(Clone, Debug, Deserialize)]
pub struct FormField {
    pub name: String,
    pub label: String,
    pub kind: String,
    #[serde(default)]
    pub choices: Vec<String>,
    #[serde(default)]
    pub default: Option<Value>,
    #[serde(default)]
    pub required: bool,
}

#[derive(Clone, Debug, Deserialize)]
pub struct FormParams {
    #[serde(default)]
    pub title: Option<String>,
    pub fields: Vec<FormField>,
    #[serde(default = "default_submit")]
    pub submit_label: String,
    #[serde(default)]
    pub monitor: Option<String>,
}

fn default_submit() -> String { "Submit".to_string() }

#[derive(Clone, Debug)]
pub enum FieldValue {
    Text(String),
    Bool(bool),
    Choice(Option<String>),
}

pub struct FormState {
    pub title: Option<String>,
    pub fields: Vec<FormField>,
    pub values: Vec<FieldValue>,
    pub submit_label: String,
    pub focus: usize,
}

impl FormState {
    pub fn new(p: FormParams) -> Self {
        let values = p
            .fields
            .iter()
            .map(|f| match f.kind.as_str() {
                "bool" => FieldValue::Bool(
                    f.default.as_ref().and_then(|v| v.as_bool()).unwrap_or(false),
                ),
                "choice" => FieldValue::Choice(
                    f.default.as_ref().and_then(|v| v.as_str().map(String::from)),
                ),
                _ => FieldValue::Text(
                    f.default
                        .as_ref()
                        .map(|v| match v {
                            Value::String(s) => s.clone(),
                            other => other.to_string(),
                        })
                        .unwrap_or_default(),
                ),
            })
            .collect();
        Self {
            title: p.title,
            fields: p.fields,
            values,
            submit_label: p.submit_label,
            focus: 0,
        }
    }

    pub fn set_text(&mut self, i: usize, s: String) {
        if let Some(FieldValue::Text(t)) = self.values.get_mut(i) { *t = s; }
    }
    pub fn set_bool(&mut self, i: usize, b: bool) {
        if let Some(FieldValue::Bool(v)) = self.values.get_mut(i) { *v = b; }
    }
    pub fn set_choice(&mut self, i: usize, c: String) {
        if let Some(FieldValue::Choice(v)) = self.values.get_mut(i) { *v = Some(c); }
    }
    pub fn cycle_focus(&mut self, delta: isize) {
        if self.fields.is_empty() { return; }
        let n = self.fields.len() as isize;
        self.focus = ((self.focus as isize + delta).rem_euclid(n)) as usize;
    }

    /// Validate + serialize. On success, `Ok(Value)` is the values map. On
    /// failure, `Err((code, message))` per spec §F.
    pub fn submit(&self) -> Result<Value, (i32, String)> {
        let mut map = serde_json::Map::new();
        for (i, f) in self.fields.iter().enumerate() {
            let v = &self.values[i];
            let out = match (f.kind.as_str(), v) {
                ("text", FieldValue::Text(s)) => {
                    if f.required && s.is_empty() {
                        return Err((2, format!("field '{}' is required", f.name)));
                    }
                    Value::String(s.clone())
                }
                ("number", FieldValue::Text(s)) => {
                    if s.is_empty() && !f.required { Value::Null }
                    else {
                        match s.parse::<f64>() {
                            Ok(n) => json!(n),
                            Err(_) => return Err((2,
                                format!("field '{}' must be a number", f.name))),
                        }
                    }
                }
                ("bool", FieldValue::Bool(b)) => Value::Bool(*b),
                ("choice", FieldValue::Choice(c)) => match c {
                    Some(s) => Value::String(s.clone()),
                    None if f.required => return Err((2,
                        format!("field '{}' is required", f.name))),
                    None => Value::Null,
                },
                _ => Value::Null,
            };
            map.insert(f.name.clone(), out);
        }
        Ok(Value::Object(map))
    }

    pub fn view(&self, window_id: iced::window::Id, p: &Palette) -> Element<'_, Message> {
        let pal = *p;
        let mut col: Column<'_, Message> = Column::new().spacing(10).padding(16);
        if let Some(t) = &self.title {
            col = col.push(text(t.clone()).size(18).color(pal.accent));
        }
        for (i, f) in self.fields.iter().enumerate() {
            let label = text(f.label.clone()).size(14).color(pal.fg);
            let ctrl: Element<'_, Message> = match (f.kind.as_str(), &self.values[i]) {
                ("bool", FieldValue::Bool(b)) => {
                    checkbox(*b)
                        .on_toggle(move |v| Message::FormBool(window_id, i, v))
                        .into()
                }
                ("choice", FieldValue::Choice(sel)) => pick_list(
                    f.choices.clone(),
                    sel.clone(),
                    move |c| Message::FormChoice(window_id, i, c),
                )
                .into(),
                (_, FieldValue::Text(s)) => text_input("", s)
                    .on_input(move |v| Message::FormText(window_id, i, v))
                    .on_submit(Message::FormSubmit(window_id))
                    .padding(6)
                    .size(14)
                    .into(),
                _ => text("").into(),
            };
            col = col.push(row![label, ctrl].spacing(8).width(Length::Fill));
        }
        let submit_btn = button(text(self.submit_label.clone()).size(14).color(pal.accent))
            .padding([6, 12])
            .on_press(Message::FormSubmit(window_id))
            .style(move |_, _| button::Style {
                background: None,
                text_color: pal.accent,
                border: iced::Border { color: pal.accent, width: 1.0, radius: 4.0.into() },
                ..Default::default()
            });
        let cancel_btn = button(text("Cancel").size(14).color(pal.fg))
            .padding([6, 12])
            .on_press(Message::FormCancel(window_id))
            .style(move |_, _| button::Style {
                background: None,
                text_color: pal.fg,
                border: iced::Border { color: pal.border, width: 1.0, radius: 4.0.into() },
                ..Default::default()
            });
        col = col.push(
            row![cancel_btn, submit_btn]
                .spacing(8)
                .width(Length::Fill),
        );
        container(col)
            .style(move |_| container::Style {
                background: Some(pal.bg.into()),
                border: iced::Border { color: pal.border, width: 1.0, radius: 8.0.into() },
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
        size: Some((520, 360)),
        margin: (0, 0, 0, 0),
        keyboard_interactivity: KeyboardInteractivity::Exclusive,
        monitor: monitor.map(|s| s.to_string()),
    }
}
