use super::*;

fn config() -> Config {
    let mut g = Group::new("研发");
    g.tabs[0].items = ["A", "B", "C"]
        .into_iter()
        .map(|name| Item {
            kind: "win32".into(),
            name: name.into(),
            ..Default::default()
        })
        .collect();
    g.tabs.push(tab("设计"));
    Config {
        version: 1,
        settings: Settings::default(),
        groups: vec![g],
    }
}
#[test]
fn reorder_merge_and_transfer() {
    let mut cfg = config();
    let mut cursor = Cursor::default();
    cursor.edit(&mut cfg, "move", 0, 2, "").unwrap();
    assert_eq!(cursor.items(&cfg)[2].name, "A");
    cursor.edit(&mut cfg, "merge", 2, 0, "").unwrap();
    cursor.edit(&mut cfg, "enter", 0, 0, "").unwrap();
    assert_eq!(cursor.items(&cfg)[1].name, "A");
    cursor.edit(&mut cfg, "transfer", 1, 1, "").unwrap();
    assert_eq!(cursor.items(&cfg)[0].name, "A");
    cursor.edit(&mut cfg, "tab", 0, 0, "").unwrap();
    assert_eq!(cursor.items(&cfg)[0].items.len(), 1);
}
#[test]
fn names_cannot_escape_group_directory() {
    for name in [
        "..",
        "..\\other",
        "NUL",
        "COM1.txt",
        "a:b",
        "AUX",
        "研发.",
        "",
        "foo/bar",
    ] {
        assert!(!valid_name(name), "{name}");
    }
    assert!(valid_name("研发 & 设计"));
    let mut c = config();
    c.groups[0].id = "../bad".into();
    assert!(c.validate().is_err());
}
#[test]
fn load_roundtrip_and_reject_bad_config() {
    let dir = std::env::temp_dir().join(uid());
    fs::create_dir(&dir).unwrap();
    let path = dir.join("config.json");
    let mut c = config();
    c.save(&path).unwrap();
    c.groups[0].name = "办公".into();
    c.save(&path).unwrap();
    assert_eq!(Config::load(&path).unwrap().groups[0].name, "办公");
    fs::write(&path, b"{oops").unwrap();
    assert!(Config::load(&path).is_err());
    assert_eq!(fs::read(&path).unwrap(), b"{oops");
    fs::remove_file(path).unwrap();
    fs::remove_dir(dir).unwrap();
}
#[test]
fn remove_never_touches_target() {
    let dir = std::env::temp_dir().join(uid());
    fs::create_dir(&dir).unwrap();
    let mut c = config();
    let mut cursor = Cursor::default();
    cursor
        .edit(&mut c, "add", 0, 0, dir.to_str().unwrap())
        .unwrap();
    assert_eq!(cursor.items(&c)[0].kind, "folder");
    cursor.edit(&mut c, "remove", 0, 0, "").unwrap();
    assert!(dir.is_dir());
    fs::remove_dir(dir).unwrap();
}

#[test]
fn taskbar_drop_inserts_once_per_tab() {
    let exe = std::env::current_exe().unwrap();
    let target = exe.to_str().unwrap();
    let mut cfg = config();
    let mut cursor = Cursor::default();
    cursor.edit(&mut cfg, "add-taskbar", 1, 0, target).unwrap();
    cursor.edit(&mut cfg, "add-taskbar", 3, 0, target).unwrap();
    assert_eq!(cursor.items(&cfg).len(), 4);
    assert_eq!(cursor.items(&cfg)[1].target, target);
    cursor.edit(&mut cfg, "tab", 1, 0, "").unwrap();
    cursor.edit(&mut cfg, "add-taskbar", 0, 0, target).unwrap();
    assert_eq!(cursor.items(&cfg)[0].target, target);
}

#[test]
fn export_removes_only_the_original_entry_in_the_original_tab() {
    let mut cfg = config();
    let mut cursor = Cursor::default();
    let receipt = cursor.item_receipt(&cfg, 0).unwrap();
    cfg.groups[0].tabs[1].items = cfg.groups[0].tabs[0].items.clone();
    cursor.edit(&mut cfg, "tab", 1, 0, "").unwrap();
    assert!(cursor
        .edit(&mut cfg, "remove-exported", 0, 0, &receipt)
        .is_err());
    cursor.edit(&mut cfg, "tab", 0, 0, "").unwrap();
    cfg.groups[0].tabs[0].items[0].args = "--other-profile".into();
    assert!(cursor
        .edit(&mut cfg, "remove-exported", 0, 0, &receipt)
        .is_err());
    assert_eq!(cursor.items(&cfg).len(), 3);
    let receipt = cursor.item_receipt(&cfg, 0).unwrap();
    cursor
        .edit(&mut cfg, "remove-exported", 0, 0, &receipt)
        .unwrap();
    assert!(cursor
        .edit(&mut cfg, "remove-exported", 0, 0, &receipt)
        .is_err());
    assert_eq!(cursor.items(&cfg)[0].name, "B");
}
