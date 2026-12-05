#include "platform.h"
#include <commdlg.h>
Str pick_tint(HWND owner, const Str &hex) {
  static COLORREF history[16]{};
  unsigned rgb = hex.size() == 7 ? wcstoul(hex.c_str() + 1, nullptr, 16) : 0x4579ba;
  CHOOSECOLORW dialog{sizeof(dialog)};
  dialog.hwndOwner = owner;
  dialog.lpCustColors = history;
  dialog.rgbResult = RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
  dialog.Flags = CC_FULLOPEN | CC_RGBINIT;
  if (!ChooseColorW(&dialog))
    return {};
  wchar_t value[8]{};
  swprintf_s(value, L"#%02X%02X%02X", GetRValue(dialog.rgbResult), GetGValue(dialog.rgbResult),
             GetBValue(dialog.rgbResult));
  return value;
}
static LRESULT CALLBACK name_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_COMMAND && (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL)) {
    SetWindowLongPtrW(h, GWLP_USERDATA, LOWORD(w));
    ShowWindow(h, SW_HIDE);
    return 0;
  }
  if (m == WM_CLOSE) {
    ShowWindow(h, SW_HIDE);
    return 0;
  }
  return DefWindowProcW(h, m, w, l);
}
Str ask_name(HWND owner, const wchar_t *title) {
  static const wchar_t *cls = L"BarStack.Name";
  WNDCLASSW wc{};
  wc.lpfnWndProc = name_proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
  wc.lpszClassName = cls;
  RegisterClassW(&wc);
  POINT p;
  GetCursorPos(&p);
  MONITORINFO mi{sizeof(mi)};
  GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
  auto r = mi.rcWork;
  HWND h =
      CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, cls, title,
                      WS_CAPTION | WS_SYSMENU | WS_POPUP, (r.left + r.right - 320) / 2,
                      (r.top + r.bottom - 138) / 2, 320, 138, owner, nullptr, wc.hInstance, nullptr);
  HWND field = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 16, 14, 280, 26, h,
                               nullptr, wc.hInstance, nullptr);
  SendMessageW(field, EM_SETLIMITTEXT, 48, 0);
  HWND ok = CreateWindowW(L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 216,
                          56, 80, 26, h, (HMENU)IDOK, wc.hInstance, nullptr);
  for (HWND ctl : {field, ok})
    SendMessageW(ctl, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
  ShowWindow(h, SW_SHOW);
  SetForegroundWindow(h);
  SetFocus(field);
  MSG msg{};
  while (IsWindowVisible(h) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (msg.message == WM_KEYDOWN && (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE)) {
      SendMessageW(h, WM_COMMAND, msg.wParam == VK_RETURN ? IDOK : IDCANCEL, 0);
      continue;
    }
    if (!IsDialogMessageW(h, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  wchar_t buf[100]{};
  if (GetWindowLongPtrW(h, GWLP_USERDATA) == IDOK)
    GetWindowTextW(field, buf, 100);
  DestroyWindow(h);
  return buf;
}
