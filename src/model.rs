use serde::{Deserialize, Serialize};
use std::{
    fs, io,
    path::{Path, PathBuf},
};

#[derive(Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct Settings {
    pub hover_open_delay_ms: u32,
    pub hover_close_delay_ms: u32,
    pub hover_bridge_gap_px: u32,
    pub grid_columns: usize,
    pub grid_rows: usize,
    pub drag_out_require_shift: bool,
    pub fullscreen_guard_per_monitor: bool,
    pub backdrop_tint_opacity: f32,
}
impl Default for Settings {
    fn default() -> Self {
        Self {
            hover_open_delay_ms: 200,
            hover_close_delay_ms: 250,
            hover_bridge_gap_px: 8,
            grid_columns: 3,
            grid_rows: 3,
            drag_out_require_shift: false,
            fullscreen_guard_per_monitor: true,
            backdrop_tint_opacity: 0.15,
        }
    }
}
#[derive(Clone, Serialize, Deserialize, Default)]
#[serde(default)]
pub struct Icon {
    pub mode: String,
    pub tint: String,
    pub glyph_path: String,
    pub cache_version: u32,
}
#[derive(Clone, Serialize, Deserialize, Default)]
#[serde(default)]
pub struct Item {
    #[serde(rename = "type")]
    pub kind: String,
    pub name: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub id: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub target: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub aumid: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub args: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub working_dir: String,
    pub run_as_admin: bool,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub items: Vec<Item>,
}
impl Item {
    pub fn from_path(path: &Path) -> Result<Self, String> {
        let folder = path.is_dir();
        let ext = path
            .extension()
            .unwrap_or_default()
            .to_string_lossy()
            .to_lowercase();
        if !folder && (!path.is_file() || !matches!(ext.as_str(), "exe" | "lnk")) {
            return Err("请选择应用程序、快捷方式或文件夹".into());
        }
        Ok(Self {
            kind: if folder { "folder" } else { "win32" }.into(),
            name: if folder {
                path.file_name()
            } else {
                path.file_stem()
            }
            .unwrap_or_default()
            .to_string_lossy()
            .into(),
            target: path.to_string_lossy().into(),
            ..Self::default()
        })
    }
    pub fn preview_targets(&self) -> Vec<String> {
        std::iter::once(self.launch_target())
            .chain(self.items.iter().take(4).map(Item::launch_target))
            .collect()
    }
    pub fn launch_target(&self) -> String {
        if self.kind == "uwp" {
            format!("shell:AppsFolder\\{}", self.aumid)
        } else {
            self.target.clone()
        }
    }
}
#[derive(Clone, Serialize, Deserialize)]
pub struct Tab {
    pub id: String,
    pub name: String,
    pub items: Vec<Item>,
}
#[derive(Clone, Serialize, Deserialize)]
pub struct Group {
    pub id: String,
    pub name: String,
    pub icon: Icon,
    pub tabs: Vec<Tab>,
}
fn tab(name: &str) -> Tab {
    Tab {
        id: uid(),
        name: name.into(),
        items: vec![],
    }
}
pub fn uid() -> String {
    use std::sync::atomic::{AtomicU64, Ordering};
    static NEXT: AtomicU64 = AtomicU64::new(0);
    format!(
        "g{:x}{:x}",
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos(),
        NEXT.fetch_add(1, Ordering::Relaxed)
    )
}
pub fn valid_name(name: &str) -> bool {
    let stem = name
        .split('.')
        .next()
        .unwrap_or("")
        .trim_end()
        .to_uppercase();
    !name.trim().is_empty()
        && name.encode_utf16().count() <= 48
        && !name.ends_with([' ', '.'])
        && !name
            .chars()
            .any(|c| c.is_control() || "\\/:*?\"<>|".contains(c))
        && !matches!(
            stem.as_str(),
            "CON" | "AUX" | "NUL" | "PRN" | "CONIN$" | "CONOUT$"
        )
        && !["COM", "LPT"].iter().any(|prefix| {
            stem.strip_prefix(prefix)
                .is_some_and(|n| n.len() == 1 && n.as_bytes()[0].is_ascii_digit())
        })
}
impl Group {
    pub fn new(name: &str) -> Self {
        Self {
            id: uid(),
            name: name.into(),
            icon: Icon {
                mode: "auto_2x2".into(),
                tint: "#4579BA".into(),
                cache_version: 1,
                ..Icon::default()
            },
            tabs: vec![tab("常用")],
        }
    }
}
#[derive(Clone, Serialize, Deserialize)]
pub struct Config {
    pub version: u32,
    #[serde(default)]
    pub settings: Settings,
    pub groups: Vec<Group>,
}
impl Config {
    pub fn initial() -> Self {
        let mut daily = Group::new("日常");
        daily.id = "daily".into();
        let root = PathBuf::from(std::env::var_os("SystemRoot").unwrap_or("C:\\Windows".into()));
        for (name, file) in [
            ("记事本", "System32\\notepad.exe"),
            ("资源管理器", "explorer.exe"),
            ("计算器", "System32\\calc.exe"),
        ] {
            if let Ok(mut item) = Item::from_path(&root.join(file)) {
                item.name = name.into();
                let app = match name {
                    "计算器" => "Microsoft.WindowsCalculator_8wekyb3d8bbwe!App",
                    "记事本" => "Microsoft.WindowsNotepad_8wekyb3d8bbwe!App",
                    _ => "",
                };
                if !app.is_empty() && crate::shell_app_exists(app) {
                    item.kind = "uwp".into();
                    item.aumid = app.into();
                    item.target.clear();
                }
                daily.tabs[0].items.push(item)
            }
        }
        for (name, app) in [
            ("截图工具", "Microsoft.ScreenSketch_8wekyb3d8bbwe!App"),
            ("画图", "Microsoft.Paint_8wekyb3d8bbwe!App"),
            ("照片", "Microsoft.Windows.Photos_8wekyb3d8bbwe!App"),
        ] {
            if crate::shell_app_exists(app) {
                daily.tabs[0].items.push(Item {
                    kind: "uwp".into(),
                    name: name.into(),
                    aumid: app.into(),
                    ..Item::default()
                });
            }
        }
        let mut dev = Group::new("研发");
        dev.id = "dev".into();
        dev.icon.mode = "container_glyph".into();
        dev.tabs[0].name = "编码".into();
        dev.tabs.push(tab("调试"));
        dev.tabs[0].items.push(Item {
            kind: "win32".into(),
            target: root.join("System32\\cmd.exe").to_string_lossy().into(),
            name: "命令提示符".into(),
            ..Item::default()
        });
        Self {
            version: 1,
            settings: Settings::default(),
            groups: vec![daily, dev],
        }
    }
    fn validate(&self) -> Result<(), String> {
        if self.version != 1 || self.groups.is_empty() {
            return Err("配置版本或分组列表无效".into());
        }
        let mut ids = std::collections::HashSet::new();
        let mut names = std::collections::HashSet::new();
        for g in &self.groups {
            if !valid_name(&g.name)
                || !names.insert(g.name.to_lowercase())
                || g.tabs.is_empty()
                || g.id.is_empty()
                || g.id.len() > 80
                || !g
                    .id
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
                || !ids.insert(g.id.to_ascii_lowercase())
            {
                return Err("分组名称、标识或标签列表无效".into());
            }
        }
        Ok(())
    }
    pub fn load(path: &Path) -> Result<Self, String> {
        let cfg: Self = serde_json::from_slice(&fs::read(path).map_err(|e| e.to_string())?)
            .map_err(|e| e.to_string())?;
        cfg.validate()?;
        Ok(cfg)
    }
    pub fn save(&self, path: &Path) -> io::Result<()> {
        let tmp = path.with_extension(format!("{}.tmp", std::process::id()));
        let mut file = fs::File::create(&tmp)?;
        serde_json::to_writer_pretty(&mut file, self)?;
        file.sync_all()?;
        drop(file);
        fs::rename(tmp, path)
    }
}
#[derive(Default, Clone)]
pub struct Cursor {
    pub group: usize,
    pub tab: usize,
    pub path: Vec<usize>,
}
impl Cursor {
    pub fn item_receipt(&self, config: &Config, index: usize) -> Option<String> {
        let group = &config.groups[self.group];
        let tab = &group.tabs[self.tab];
        serde_json::to_string(&(
            &group.id,
            &tab.id,
            &self.path,
            self.items(config).get(index)?,
        ))
        .ok()
    }
    pub fn items<'a>(&self, c: &'a Config) -> &'a Vec<Item> {
        let mut v = &c.groups[self.group].tabs[self.tab].items;
        for i in &self.path {
            v = &v[*i].items
        }
        v
    }
    fn items_mut<'a>(&self, c: &'a mut Config) -> &'a mut Vec<Item> {
        let mut v = &mut c.groups[self.group].tabs[self.tab].items;
        for i in &self.path {
            v = &mut v[*i].items
        }
        v
    }
    pub fn edit(
        &mut self,
        c: &mut Config,
        op: &str,
        a: usize,
        b: usize,
        value: &str,
    ) -> Result<(), String> {
        match op {
            "group" => {
                if a >= c.groups.len() {
                    return Err("分组不存在".into());
                }
                *self = Self {
                    group: a,
                    ..Self::default()
                };
            }
            "tab" => {
                if a >= c.groups[self.group].tabs.len() {
                    return Err("标签不存在".into());
                }
                self.tab = a;
                self.path.clear();
            }
            "enter" => {
                if self.items(c).get(a).is_some_and(|i| i.kind == "subgroup") {
                    self.path.push(a)
                }
            }
            "back" => {
                self.path.pop();
            }
            "new-group" => {
                if !valid_name(value)
                    || c.groups
                        .iter()
                        .any(|g| g.name.to_lowercase() == value.to_lowercase())
                {
                    return Err("请输入唯一的分组名称".into());
                }
                c.groups.push(Group::new(value));
                *self = Self {
                    group: c.groups.len() - 1,
                    ..Self::default()
                };
            }
            "new-tab" => {
                if value.trim().is_empty() {
                    return Err("请输入标签名称".into());
                }
                let tabs = &mut c.groups[self.group].tabs;
                tabs.push(tab(value));
                self.tab = tabs.len() - 1;
                self.path.clear();
            }
            "tint" => {
                let hex = value.strip_prefix('#').ok_or("主题色格式无效")?;
                if hex.len() != 6 || !hex.bytes().all(|v| v.is_ascii_hexdigit()) {
                    return Err("主题色格式无效".into());
                }
                let icon = &mut c.groups[self.group].icon;
                icon.tint = value.to_owned();
                icon.cache_version = icon.cache_version.wrapping_add(1);
            }
            "appearance" => {
                let i = &mut c.groups[self.group].icon;
                i.mode = ["auto_2x2", "container_glyph", "custom_raw"]
                    .get(a)
                    .ok_or("图标模式无效")?
                    .to_string();
                i.glyph_path = value.into();
                i.cache_version = i.cache_version.wrapping_add(1);
            }
            "add" | "add-taskbar" => {
                let path = Path::new(value);
                let item = if op == "add-taskbar" && !path.is_absolute() {
                    let name = crate::taskbar_app_name(value);
                    if name.is_empty() {
                        return Err("Windows 未提供此任务栏应用的启动入口。".into());
                    }
                    Item {
                        kind: "uwp".into(),
                        name,
                        aumid: value.into(),
                        ..Item::default()
                    }
                } else {
                    Item::from_path(path)?
                };
                let list = self.items_mut(c);
                if op == "add-taskbar"
                    && list.iter().any(|i| {
                        i.launch_target()
                            .eq_ignore_ascii_case(&item.launch_target())
                            && i.args == item.args
                            && i.working_dir == item.working_dir
                            && i.run_as_admin == item.run_as_admin
                    })
                {
                    return Ok(());
                }
                list.insert(a.min(list.len()), item);
            }
            "remove" | "remove-exported" | "move" | "merge" | "transfer" => {
                if op == "remove-exported" && self.item_receipt(c, a).as_deref() != Some(value) {
                    return Err("分组项目已变更，请检查已固定的任务栏入口。".into());
                }
                let list = self.items_mut(c);
                if a >= list.len() {
                    return Err("项目已变更".into());
                }
                if op == "merge"
                    && (a == b
                        || b >= list.len()
                        || list[a].kind == "subgroup"
                        || list[b].kind == "subgroup")
                {
                    return Err("无法合并此项目".into());
                }
                let item = list.remove(a);
                match op {
                    "move" => list.insert(b.min(list.len()), item),
                    "merge" => {
                        let dest = b - usize::from(a < b);
                        let other = list.remove(dest);
                        let name = other.name.clone();
                        list.insert(
                            dest,
                            Item {
                                kind: "subgroup".into(),
                                id: uid(),
                                name,
                                items: vec![other, item],
                                ..Item::default()
                            },
                        );
                    }
                    "transfer" => {
                        let tabs = &mut c.groups[self.group].tabs;
                        let dest = &mut tabs.get_mut(b).ok_or("标签不存在")?.items;
                        let position = value.parse::<usize>().unwrap_or(dest.len()).min(dest.len());
                        dest.insert(position, item);
                        self.path.clear();
                        self.tab = b;
                    }
                    _ => {}
                }
            }
            _ => return Err("未知操作".into()),
        }
        Ok(())
    }
}

#[cfg(test)]
#[path = "model_tests.rs"]
mod tests;
