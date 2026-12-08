# BarStack

把应用、快捷方式和文件夹按场景固定到 Windows 11 原生任务栏。每组有独立的任务栏入口，所有入口共用一个后台进程。支持 x64 Windows 11，系统亚克力效果需要 Windows 11 22H2 或更新版本并开启透明效果。

## 开始使用

1. 将 `BarStack.exe` 放在准备长期保留的位置，普通权限双击运行。首次启动会建立“日常”和“研发”两个分组。
2. 按 Win，搜索“日常”或“研发”，右键对应的分组应用，选择“固定到任务栏”。每组只需操作一次，图标会和资源管理器等应用并排显示。双击程序或打开托盘菜单，选择 **固定分组到任务栏 → 分组名**，也可以查看该组的固定步骤。新建分组时会在资源管理器里自动选中它的快捷方式。
3. 悬停或点击任务栏分组图标。面板右上角的 **···** 可以添加应用、创建标签、选择分组外观。托盘菜单可以打开分组、重载配置、设置登录启动或退出。

| 操作 | 效果 |
| --- | --- |
| 悬停约 200 毫秒 | 在所在屏幕预览分组。鼠标可以移入面板操作，离开按钮和面板后自动收起 |
| 单击任务栏分组按钮 | 面板已展开时（包括悬停预览），点同一按钮立即收起。面板已收起时，点击会打开并保持展开，直到再点同一按钮、点击面板外或按 Esc |
| 单击应用 | 启动、还原或切换到已有窗口 |
| Ctrl + 单击或中键 | 请求应用打开新实例。单实例应用会按自身规则处理 |
| 右键应用 | 按窗口标题切换、以管理员身份启动、定位文件或移除入口 |
| 滚轮 | 标签栏切换分类，网格区域翻页 |
| 从资源管理器拖到任务栏分组并停留约 250 毫秒 | 打开面板，继续拖到所需位置并松开 |
| 把任务栏应用拖到分组按钮 | 图标重叠时直接松手。面板收起时加入第一个标签，已展开时加入当前标签。成功后面板显示该应用所在页，已有的默认入口只保留一份。想指定其他标签或位置，可继续按住，悬停切换标签后在网格内松手。保存成功后取消原来的固定 |
| 拖入应用、快捷方式、文件夹 | 在释放位置添加入口 |
| 移动图标 | 换位。停在另一应用中心约 400 毫秒再松开可合并子分组 |
| 拖到标签上停留约 300 毫秒 | 切换到该标签，松手后完成移动 |
| 把分组应用拖到任务栏的两个应用图标之间 | 可直接松手，也可拖到最后一个图标紧邻的空位。BarStack 按松手位置核对固定应用和相邻图标，确认后移除分组入口 |
| 在桌面松手或按 Esc | 取消拖动，保留原入口。要单独移除入口，可使用右键菜单 |
| Backspace / Esc | 返回上一级 / 收起面板 |

多屏时，拖放跟随 Windows 的任务栏显示设置。拖入时按 Esc 或在标签标题上松手会取消操作。正在运行的窗口仍按 Windows 设置显示。拖出时若 Windows 拒绝固定或未能核实落点，分组入口会保留。

## 配置

配置位于 `%LOCALAPPDATA%\BarStack\config.json`。修改后使用托盘菜单“重新载入配置”。配置读写采用 UTF-8，保存时使用同目录临时文件替换原文件。测试可以设置 `BARSTACK_HOME` 来隔离配置、进程和分组快捷方式。

每组包含一个或多个标签，标签内可放 `win32`、`uwp`、`folder` 和 `subgroup` 类型的项目。传统应用可设置 `target`、`args`、`working_dir`、`run_as_admin`，商店应用使用 `aumid`。

打开面板右上角的 **··· → 分组外观**，可以直接选用终端、日常、设计或影音符号，再选择底板颜色。四个预设都内嵌在 EXE 中，配置示例中的 `assets/glyphs/terminal.svg` 可直接使用。

仓库还提供「折页」「墨刻」「果冻」三套图标，每套包含日常、研发、设计、影音四枚。选好样式后，在 **分组外观 → 自定义图标** 中打开对应的 `.ico` 文件。[预览三套图标](assets/icon-packs/preview.png) · [浏览图标文件](assets/icon-packs)

分组自定义图标用于任务栏入口。面板内的应用以纯图标显示，悬停时轻轻抬起并放大。如果任务栏仍显示旧图标，按 Win 搜索分组名，确认搜索结果已显示新图标，然后将这个分组从任务栏取消固定，再固定一次。重新固定可能把按钮排到末尾，可以拖回原位。

分组面板优先读取桌面应用或快捷方式指定的图标资源，并在配置目录的 `IconCache` 中保留最近一次成功读取的图像。应用更新或磁盘暂时不可用时，面板可以继续显示这份副本。若原图和副本都不可用，面板先显示应用名称的首字符，在面板展开期间每 5 秒重试。商店应用和文件夹仍可使用 Windows 提供的图标。

| 字段 | 默认值及用途 |
| --- | --- |
| `settings.grid_rows` | 3，可改为 4，每行三列 |
| `settings.drag_out_require_shift` | false，改为 true 后需按住 Shift 才能将应用拖到任务栏 |
| `settings.fullscreen_guard_per_monitor` | true，按显示器屏蔽全屏悬停 |
| `settings.hover_open_delay_ms` / `hover_close_delay_ms` | 200 / 250，悬停打开与移出收起的等待时间 |
| `settings.hover_bridge_gap_px` | 8，按钮与面板之间可通行的视觉间隙 |
| `settings.backdrop_tint_opacity` | 0.15，面板底色叠加强度，可取 0 到 1 |
| `groups[].icon.mode` | `auto_2x2`、`container_glyph` 或 `custom_raw` |
| `groups[].icon.tint` / `glyph_path` | 底板色如 `#4579BA`，以及符号或自定义图像路径。相对路径以配置目录为准 |

## 构建与验证

需要 Rust stable（x86_64-pc-windows-msvc）、Visual Studio C++ 构建工具与 Windows 11 SDK。生成的程序直接调用 Windows 图形和外壳组件，C/C++ 运行库静态链接。

```powershell
cargo build --release --locked
cargo test --release --locked
cargo clippy --release --locked -- -D warnings
python tests/desktop.py target/release/BarStack.exe
python tests/windows.py target/release/BarStack.exe
python tests/icons.py target/release/BarStack.exe
python tests/paging.py target/release/BarStack.exe
python tests/performance.py target/release/BarStack.exe
```

桌面测试在已登录的 Windows 会话中运行。请依次运行并暂时让出鼠标和焦点。它们验证快捷方式身份、ICO 帧和像素、进程通信、网格合并、分页及 Shift 拖出保护。双屏不同缩放和游戏独占全屏仍需对应硬件实测。

窗口测试会启动两个专用窗口，验证启动、最小化还原、前台切换、Ctrl 新实例和多窗口轮换。使用 Visual Studio 的 x64 开发者命令行还可以运行跨进程 OLE 拖放测试。

```cmd
cl /nologo /EHsc /utf-8 /Fo:target\drop_probe.obj /Fe:target\drop_probe.exe tests\drop_probe.cpp user32.lib ole32.lib shell32.lib uuid.lib
python tests\desktop.py target\release\BarStack.exe target\drop_probe.exe
cl /nologo /c /std:c++17 /EHsc /utf-8 /Fo:target\monitor_impl.obj native\monitor.cpp
cl /nologo /std:c++17 /EHsc /utf-8 /Fo:target\monitor_test.obj /Fe:target\monitor_test.exe tests\monitor.cpp target\monitor_impl.obj user32.lib shell32.lib dwmapi.lib d3d11.lib
target\monitor_test.exe
```

性能脚本记录首次和连续打开的耗时，以及收起后 4 秒、24 秒的总工作集、私有工作集和私有提交量。需要验证 DXGI 独占全屏时，运行 `target\monitor_test.exe --exclusive`。该测试会短暂占用主屏，再恢复窗口模式。

## 工程结构

Rust 模型管理配置、持久化和分组操作。C++ 通过 Windows SDK 调用 Win32、COM、Direct2D、DirectComposition、DirectWrite 和 WIC，链接到同一个可执行文件。SVG 由 resvg 光栅化。

| 路径 | 职责 |
| --- | --- |
| `src/model.rs` | 分组、标签、子组、拖拽编辑和配置校验 |
| `src/main.rs` | 进程入口、模型与原生界面的数据交换 |
| `native/ipc.cpp` | 当前用户和会话的单实例、命名管道 |
| `native/host.cpp`、`native/dialog.cpp` | 窗口、托盘菜单、输入和显示器定位 |
| `native/taskbar.cpp`、`native/monitor.cpp` | 任务栏按钮定位、悬停探测、按显示器检测全屏 |
| `native/shell.cpp`、`native/drop.cpp` | 快捷方式、窗口识别与切换、OLE 拖放 |
| `native/render.cpp` | 面板绘制、图标缓存、多尺寸图标生成 |
