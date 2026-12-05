use std::path::Path;

pub struct Glyph {
    pub label: &'static str,
    pub path: &'static str,
    svg: &'static [u8],
}

macro_rules! glyph {
    ($name:literal, $label:literal) => {
        Glyph {
            label: $label,
            path: concat!("assets/glyphs/", $name, ".svg"),
            svg: include_bytes!(concat!("../assets/glyphs/", $name, ".svg")),
        }
    };
}

pub const PRESETS: &[Glyph] = &[
    glyph!("terminal", "终端"),
    glyph!("daily", "日常"),
    glyph!("design", "设计"),
    glyph!("media", "影音"),
];

pub fn embedded(home: &Path, path: &Path) -> Option<&'static [u8]> {
    PRESETS
        .iter()
        .find(|g| home.join(g.path) == path)
        .map(|g| g.svg)
}
