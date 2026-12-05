fn main() {
    let manifest = std::fs::canonicalize("assets/app.manifest").unwrap();
    println!("cargo:rustc-link-arg=/MANIFEST:EMBED");
    println!("cargo:rustc-link-arg=/MANIFESTINPUT:{}", manifest.display());
    println!("cargo:rerun-if-changed=assets/app.manifest");
    println!("cargo:rerun-if-changed=native");
    cc::Build::new()
        .cpp(true)
        .std("c++17")
        .flag("/utf-8")
        .flag("/EHsc")
        .define("UNICODE", None)
        .define("_UNICODE", None)
        .files([
            "native/shell.cpp",
            "native/host.cpp",
            "native/render.cpp",
            "native/ipc.cpp",
            "native/dialog.cpp",
            "native/drop.cpp",
            "native/monitor.cpp",
            "native/taskbar.cpp",
        ])
        .compile("desktop");
    for lib in [
        "user32",
        "gdi32",
        "ole32",
        "oleaut32",
        "shell32",
        "shlwapi",
        "propsys",
        "dwmapi",
        "d2d1",
        "dwrite",
        "dcomp",
        "d3d11",
        "dxgi",
        "windowscodecs",
        "advapi32",
        "comdlg32",
        "uuid",
        "comctl32",
        "uxtheme",
    ] {
        println!("cargo:rustc-link-lib={lib}");
    }
}
