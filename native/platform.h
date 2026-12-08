#pragma once
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <algorithm>
#include <memory>
using Microsoft::WRL::ComPtr;
using Str = std::wstring;
extern "C" const wchar_t *bs_load(), *bs_get(const wchar_t *, int, int),
    *bs_edit(const wchar_t *, int, int, const wchar_t *);
inline Str get(const wchar_t *k, int i = 0, int child = -1) { return bs_get(k, i, child); }
inline int num(const wchar_t *k) { return _wtoi(get(k).c_str()); }
bool edit(const wchar_t *op, int a = 0, int b = 0, const Str &value = {});
struct Box {
  float x, y, w, h;
  bool hit(float a, float b) const { return a >= x && b >= y && a < x + w && b < y + h; }
};
struct Cell {
  int index;
  Box box;
};
struct WindowInfo {
  HWND hwnd;
  Str title;
};
constexpr float gridTop = 43, tileHeight = 66, tileGap = 2;
struct State {
  HWND hwnd{};
  RECT anchor{}, work{};
  float scale = 1;
  int page = 0, hover = -1, press = -1, over = -1, tabStart = 0, dragTab = -1;
  bool dragging = false, outside = false, merge = false, dark = true, animations = true;
  ULONGLONG hoverChanged = 0;
  float motionX = 0, motionY = 5, motionScale = .98f;
  ULONGLONG closingAt = 0, openingAt = 0;
  POINT down{}, last{}, slideStart{}, slideEnd{};
  ULONGLONG overSince = 0, tabSince = 0, leaveSince = 0, shownAt = 0;
  std::vector<Cell> cells, tabs;
  int dragOriginTab = -1;
  Str dragName, dragTarget;
  bool taskbarDrop = false;
  std::vector<Str> dragChildren;
  std::vector<std::vector<WindowInfo>> windows;
  HWND previous{};
  Box back{}, more{}, pageLabel{};
  float width = 302, height = 256;
};
extern State ui;
extern "C" RECT bs_place(RECT anchor, RECT work, int width, int height, int gap);
Str executable();
bool make_link(int group, bool force = false);
void reveal(const Str &path);
Str shortcut(int group);
Str shortcut_directory();
Str taskbar_source(const Str &id, Str &pin);
int existing_taskbar_item(const Str &launcher, const Str &id);
bool unpin_app(const Str &pin, const Str &id, bool &stillPinned);
Str taskbar_export(int index);
bool pinned_launcher(const Str &id, const Str &path);
Str pin_identity(const Str &path);
enum class DragEnd { Cancel, Panel, Pinned, Unavailable };
DragEnd drag_to_taskbar(const Str &path, POINT &release, Str &error);
bool export_release_point(POINT &point);
HWND taskbar_at(POINT p);
Str group_icon(int group);
Str pick_file(bool icon);
Str ask_name(HWND owner, const wchar_t *title);
Str pick_tint(HWND owner, const Str &current);
std::vector<std::vector<WindowInfo>> scan_windows();
bool activate(int index, int mode, HWND selected = nullptr);
bool fullscreen(HMONITOR mon);
void watch(HWND hwnd);
void refresh_taskbars();
void suppress_button_hover(RECT button);
bool button_hover_suppressed(POINT p);
struct Hit {
  Str id;
  RECT rect;
  POINT point;
  Str appId;
};
bool start_taskbar_input();
void stop_taskbar_input();
constexpr UINT WM_HIT = WM_APP + 2, WM_COMMANDLINE = WM_APP + 3, WM_WINDOWS = WM_APP + 4;
void render();
void set_hovered_item(int index);
void reset_hover();
void reset_renderer();
void release_idle_graphics();
void resize_renderer();
void refresh_group_icon(int group);
void layout();
HBITMAP shell_image(const Str &target, int size);
HICON resource_icon(const Str &target, int size, bool &desktop);
Str icon_backup_path(const Str &target);
void refresh_due_icons(ULONGLONG now);
bool write_icon(const Str &path);
bool valid_icon_file(const Str &path);
bool add_files(const std::vector<Str> &files, POINT screen);
void drag_position(POINT screen, bool external);
HRESULT register_drop(HWND hwnd);
void refresh();
void hide();

int run_desktop(const Str &cmd, const Str &pipe);
void listen_pipe(Str pipe, HWND window);
bool group_button_bounds(POINT p, const Str &group, RECT &bounds);
Str group_appid(const Str &id);
constexpr UINT WM_PREPARE = WM_APP + 5;
constexpr UINT WM_TASKBAR_DROP = WM_APP + 6, WM_TASKBAR_CANCEL = WM_APP + 7;
