#![windows_subsystem = "windows"]
mod glyphs;
mod model;
mod placement;
use model::*;
use std::{cell::RefCell, path::PathBuf};
struct State {
    config: Config,
    cursor: Cursor,
    dir: PathBuf,
}
thread_local! {
    static STATE:RefCell<Option<State>>=const{RefCell::new(None)};
    static RESULT:RefCell<Vec<u16>>=const{RefCell::new(Vec::new())};
}
fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(Some(0)).collect()
}
unsafe fn string(p: *const u16) -> String {
    if p.is_null() {
        return String::new();
    }
    let mut len = 0;
    while *p.add(len) != 0 {
        len += 1
    }
    String::from_utf16_lossy(std::slice::from_raw_parts(p, len))
}
fn result(s: String) -> *const u16 {
    RESULT.with(|r| {
        let mut buf = r.borrow_mut();
        *buf = wide(&s);
        buf.as_ptr()
    })
}
#[no_mangle]
extern "C" fn bs_load() -> *const u16 {
    let init = || -> Result<State, String> {
        let dir = std::env::var_os("BARSTACK_HOME")
            .map(PathBuf::from)
            .or_else(|| std::env::var_os("LOCALAPPDATA").map(|p| PathBuf::from(p).join("BarStack")))
            .ok_or("找不到配置目录")?;
        std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
        let path = dir.join("config.json");
        let config = if path.try_exists().map_err(|e| e.to_string())? {
            Config::load(&path)?
        } else {
            let c = Config::initial();
            c.save(&path).map_err(|e| e.to_string())?;
            c
        };
        Ok(State {
            dir,
            config,
            cursor: Cursor::default(),
        })
    };
    result(match init() {
        Ok(s) => {
            STATE.with(|r| *r.borrow_mut() = Some(s));
            String::new()
        }
        Err(e) => e,
    })
}
#[no_mangle]
unsafe extern "C" fn bs_get(key: *const u16, index: i32, child: i32) -> *const u16 {
    let key = string(key);
    let i = index as usize;
    result(STATE.with(|r| {
        let state = r.borrow();
        let Some(s) = state.as_ref() else {
            return String::new();
        };
        let c = &s.config;
        let cur = &s.cursor;
        let g = &c.groups[cur.group];
        let items = cur.items(c);
        let item = items.get(i).and_then(|item| {
            if child >= 0 {
                item.items.get(child as usize)
            } else {
                Some(item)
            }
        });
        match key.as_str() {
            "dir" => s.dir.to_string_lossy().into(),
            "groups" => c.groups.len().to_string(),
            "group-id" => c.groups.get(i).map(|g| g.id.clone()).unwrap_or_default(),
            "group-name" => c.groups.get(i).map(|g| g.name.clone()).unwrap_or_default(),
            "group" => cur.group.to_string(),
            "tab" => cur.tab.to_string(),
            "tabs" => g.tabs.len().to_string(),
            "tab-id" => g.tabs.get(i).map(|t| t.id.clone()).unwrap_or_default(),
            "tab-name" => g.tabs.get(i).map(|t| t.name.clone()).unwrap_or_default(),
            "count" => items.len().to_string(),
            "item-receipt" => cur.item_receipt(c, i).unwrap_or_default(),
            "parent" => {
                let mut path = cur.clone();
                path.path
                    .pop()
                    .and_then(|i| path.items(c).get(i))
                    .map(|x| x.name.clone())
                    .unwrap_or_default()
            }
            "mode" => g.icon.mode.clone(),
            "tint" => g.icon.tint.clone(),
            "presets" => glyphs::PRESETS.len().to_string(),
            "preset-label" => glyphs::PRESETS.get(i).map_or("", |p| p.label).into(),
            "preset-path" => glyphs::PRESETS.get(i).map_or("", |p| p.path).into(),
            "glyph" => {
                if g.icon.glyph_path.is_empty() && g.icon.mode == "container_glyph" {
                    s.dir.join(glyphs::PRESETS[0].path).to_string_lossy().into()
                } else if g.icon.glyph_path.is_empty() {
                    String::new()
                } else {
                    s.dir.join(&g.icon.glyph_path).to_string_lossy().into()
                }
            }
            "version" => g.icon.cache_version.to_string(),
            "preview" => g.tabs[0]
                .items
                .get(i)
                .and_then(|item| {
                    if child < 0 {
                        Some(item)
                    } else {
                        item.items.get(child as usize)
                    }
                })
                .map(Item::launch_target)
                .unwrap_or_default(),
            "rows" => c.settings.grid_rows.clamp(3, 4).to_string(),
            "shift" => u8::from(c.settings.drag_out_require_shift).to_string(),
            "guard" => u8::from(c.settings.fullscreen_guard_per_monitor).to_string(),
            "open" => c.settings.hover_open_delay_ms.to_string(),
            "close" => c.settings.hover_close_delay_ms.to_string(),
            "gap" => c.settings.hover_bridge_gap_px.to_string(),
            "opacity" => {
                ((c.settings.backdrop_tint_opacity.clamp(0., 1.) * 255.) as u8).to_string()
            }
            _ => item
                .map(|x| match key.as_str() {
                    "name" => x.name.clone(),
                    "target" => x.launch_target(),
                    "kind" => x.kind.clone(),
                    "args" => x.args.clone(),
                    "cwd" => x.working_dir.clone(),
                    "admin" => u8::from(x.run_as_admin).to_string(),
                    _ => String::new(),
                })
                .unwrap_or_default(),
        }
    }))
}
#[no_mangle]
unsafe extern "C" fn bs_edit(op: *const u16, a: i32, b: i32, value: *const u16) -> *const u16 {
    let op = string(op);
    let value = string(value);
    result(STATE.with(|r| {
        let mut state = r.borrow_mut();
        let s = state.as_mut().unwrap();
        if matches!(op.as_str(), "group" | "tab" | "enter" | "back") {
            return s
                .cursor
                .edit(&mut s.config, &op, a as usize, b as usize, &value)
                .err()
                .unwrap_or_default();
        }
        let mut c = s.config.clone();
        let mut cur = s.cursor.clone();
        if let Err(e) = cur.edit(&mut c, &op, a as usize, b as usize, &value) {
            return e;
        }
        let g = &mut c.groups[cur.group];
        if g.icon.mode == "auto_2x2"
            && op != "new-group"
            && g.tabs[0]
                .items
                .iter()
                .take(4)
                .map(Item::preview_targets)
                .ne(s.config.groups[cur.group].tabs[0]
                    .items
                    .iter()
                    .take(4)
                    .map(Item::preview_targets))
        {
            g.icon.cache_version = g.icon.cache_version.wrapping_add(1)
        }
        if let Err(e) = c.save(&s.dir.join("config.json")) {
            return e.to_string();
        }
        s.config = c;
        s.cursor = cur;
        String::new()
    }))
}
#[no_mangle]
unsafe extern "C" fn bs_supported_item(path: *const u16) -> bool {
    Item::from_path(&PathBuf::from(string(path))).is_ok()
}
#[no_mangle]
unsafe extern "C" fn bs_svg(path: *const u16, pixels: *mut u8) -> bool {
    use resvg::{tiny_skia, usvg};
    let path = PathBuf::from(string(path));
    let data;
    let input = match std::fs::read(&path) {
        Ok(bytes) => {
            data = bytes;
            data.as_slice()
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
            let Some(svg) = STATE.with(|s| glyphs::embedded(&s.borrow().as_ref()?.dir, &path))
            else {
                return false;
            };
            svg
        }
        Err(_) => return false,
    };
    let Ok(tree) = usvg::Tree::from_data(input, &usvg::Options::default()) else {
        return false;
    };
    let Some(mut target) = tiny_skia::Pixmap::new(256, 256) else {
        return false;
    };
    let size = tree.size();
    let factor = (256. / size.width()).min(256. / size.height());
    let transform = tiny_skia::Transform::from_row(
        factor,
        0.,
        0.,
        factor,
        (256. - size.width() * factor) / 2.,
        (256. - size.height() * factor) / 2.,
    );
    resvg::render(&tree, transform, &mut target.as_mut());
    let out = std::slice::from_raw_parts_mut(pixels, 256 * 256 * 4);
    for (dst, src) in out
        .as_chunks_mut::<4>()
        .0
        .iter_mut()
        .zip(target.data().as_chunks::<4>().0)
    {
        dst.copy_from_slice(&[src[2], src[1], src[0], src[3]])
    }
    true
}
extern "C" {
    fn desktop_run(cmd: *const u16) -> i32;
    fn bs_shell_exists(path: *const u16) -> bool;
    fn bs_app_name(id: *const u16) -> *const u16;
}
fn taskbar_app_name(id: &str) -> String {
    unsafe { string(bs_app_name(wide(id).as_ptr())) }
}
fn shell_app_exists(id: &str) -> bool {
    unsafe { bs_shell_exists(wide(&format!("shell:AppsFolder\\{id}")).as_ptr()) }
}
fn main() {
    let mut args = std::env::args().skip(1);
    let cmd = match args.next().as_deref() {
        Some("--toggle") => args.next().unwrap_or_default(),
        Some("--daemon") => "".into(),
        None => ":manage".into(),
        _ => std::process::exit(2),
    };
    std::process::exit(unsafe { desktop_run(wide(&cmd).as_ptr()) });
}
