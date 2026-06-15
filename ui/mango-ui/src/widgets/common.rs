use iced::Color;

/// Built-in palette — toast/hud level coloring and menu accents.
/// TODO 4c.palette: load from config if plugins start asking for theming.
#[derive(Clone, Copy, Debug)]
pub struct Palette {
    pub bg: Color,
    pub fg: Color,
    pub accent: Color,
    pub warn: Color,
    pub err: Color,
    pub border: Color,
}

impl Palette {
    pub const DARK: Self = Self {
        bg: Color::from_rgba(0.09, 0.10, 0.12, 0.95),
        fg: Color::from_rgb(0.92, 0.92, 0.92),
        accent: Color::from_rgb(0.44, 0.70, 1.00),
        warn: Color::from_rgb(1.00, 0.80, 0.30),
        err: Color::from_rgb(1.00, 0.40, 0.40),
        border: Color::from_rgba(1.00, 1.00, 1.00, 0.12),
    };
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ToastLevel {
    Info,
    Warn,
    Err,
}

impl ToastLevel {
    pub fn parse(s: &str) -> Self {
        match s {
            "warn" => Self::Warn,
            "err" | "error" => Self::Err,
            _ => Self::Info,
        }
    }

    pub fn color(self, p: &Palette) -> Color {
        match self {
            Self::Info => p.accent,
            Self::Warn => p.warn,
            Self::Err => p.err,
        }
    }
}

/// Convert a spec position string to a layer-shell anchor set. `"top_right"`,
/// `"top_center"`, etc. Unknown strings fall back to top-right.
pub fn position_anchors(pos: &str) -> iced_layershell::reexport::Anchor {
    use iced_layershell::reexport::Anchor;
    match pos {
        "top_left" => Anchor::Top | Anchor::Left,
        "top_center" | "top" => Anchor::Top,
        "top_right" => Anchor::Top | Anchor::Right,
        "bottom_left" => Anchor::Bottom | Anchor::Left,
        "bottom_center" | "bottom" => Anchor::Bottom,
        "bottom_right" => Anchor::Bottom | Anchor::Right,
        "center" => Anchor::empty(),
        _ => Anchor::Top | Anchor::Right,
    }
}
