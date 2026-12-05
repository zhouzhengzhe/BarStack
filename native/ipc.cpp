#include "platform.h"
#include <sddl.h>
#include <thread>
static Str user_key() {
  HANDLE token{};
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return {};
  DWORD n{};
  GetTokenInformation(token, TokenUser, nullptr, 0, &n);
  std::vector<BYTE> b(n);
  Str id;
  LPWSTR sid = nullptr;
  if (GetTokenInformation(token, TokenUser, b.data(), n, &n) &&
      ConvertSidToStringSidW(((TOKEN_USER *)b.data())->User.Sid, &sid)) {
    id = sid;
    LocalFree(sid);
  }
  CloseHandle(token);
  DWORD session{};
  ProcessIdToSessionId(GetCurrentProcessId(), &session);
  return id + L"." + std::to_wstring(session);
}
void listen_pipe(Str pipe, HWND h) {
  std::thread([pipe, h] {
    while (IsWindow(h)) {
      HANDLE f = CreateNamedPipeW(pipe.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                  PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS,
                                  1, 0, 512, 100, nullptr);
      if (f == INVALID_HANDLE_VALUE)
        break;
      if (ConnectNamedPipe(f, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
        wchar_t msg[128]{};
        DWORD n = 0;
        if (ReadFile(f, msg, sizeof(msg) - 2, &n, nullptr) && n % 2 == 0) {
          auto s = std::make_unique<Str>(msg, n / 2);
          if (PostMessageW(h, WM_COMMANDLINE, 0, (LPARAM)s.get()))
            s.release();
        }
      }
      DisconnectNamedPipe(f);
      CloseHandle(f);
    }
  }).detach();
}
extern "C" int desktop_run(const wchar_t *arg) {
  Str cmd = arg, key = user_key();
  if (key.empty())
    return 1;
  wchar_t profile[32768]{};
  if (GetEnvironmentVariableW(L"BARSTACK_HOME", profile, 32768) > 0) {
    uint64_t hash = 14695981039346656037ull;
    for (wchar_t ch : Str(profile)) {
      hash ^= towlower(ch);
      hash *= 1099511628211ull;
    }
    key += L"." + std::to_wstring(hash);
  }
  auto pipe = L"\\\\.\\pipe\\BarStack." + key;
  HANDLE mutex = CreateMutexW(nullptr, FALSE, (L"Local\\BarStack." + key).c_str());
  if (!mutex)
    return 1;
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    for (int i = 0; i < 100; i++) {
      HANDLE f = CreateFileW(pipe.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
      if (f != INVALID_HANDLE_VALUE) {
        ULONG pid = 0;
        if (GetNamedPipeServerProcessId(f, &pid))
          AllowSetForegroundWindow(pid);
        DWORD n = 0;
        bool ok = WriteFile(f, cmd.data(), (DWORD)cmd.size() * 2, &n, nullptr) != 0;
        CloseHandle(f);
        return ok ? 0 : 1;
      }
      Sleep(25);
    }
    return 1;
  }

  TOKEN_ELEVATION elevation{};
  DWORD bytes = 0;
  if (!GetTokenInformation(GetCurrentProcessToken(), TokenElevation, &elevation, sizeof(elevation),
                           &bytes) ||
      elevation.TokenIsElevated) {
    MessageBoxW(nullptr,
                L"请以普通用户身份打开 "
                L"BarStack，以便从资源管理器拖入文件。单个应用可在分组内右键以管理员身份运行。",
                L"BarStack", MB_ICONINFORMATION);
    CloseHandle(mutex);
    return 1;
  }
  int status = run_desktop(cmd, pipe);
  CloseHandle(mutex);
  return status;
}
