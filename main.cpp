#define NOMINMAX
#include <windows.h>
#include "resource.h"

#include <algorithm>
#include <avrt.h>
#pragma comment(lib,"avrt.lib")
#include <cmath>
#include <gdiplus.h>
#include <memory>
#include <chrono>
#include <commdlg.h>
#include <commctrl.h>
#pragma comment(lib,"comctl32.lib")
#include <d3d10_1.h>
#include <d3d11_1.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi1_4.h>
#include <filesystem>
#include <iomanip>
#include <fstream>
#include <condition_variable>
#include <deque>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mutex>
#include <mfmediaengine.h>
#include <psapi.h>
#include <set>
#include <shellapi.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <string>
#include <thread>
#include <vector>

#include <windowsx.h>
#include <wrl.h>
#include <wrl/implements.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <winstring.h>
#pragma comment(lib,"runtimeobject.lib")
#include <wtsapi32.h>
using Microsoft::WRL::ComPtr;
using namespace Microsoft::WRL;
namespace fs = std::filesystem;
constexpr UINT Tray = WM_APP + 1, Media = WM_APP + 2, Visibility = WM_APP + 3,
               PosterApplied = WM_APP + 4, TestPower = WM_APP + 5,
               SourceChecked = WM_APP + 6;
constexpr UINT_PTR Draw = 1, Inspect = 2, Unload = 3, Settled = 5, UsageTick = 6, Recover = 7,
                   UpdateTick = 8, TrayRetry = 9, InstallWatch = 10, InstallStart = 11, Release = 12,
                   FadeWait = 13, FadeDone = 14;
constexpr UINT UsageItem = 98;
HWND controller;
HINSTANCE instance;
NOTIFYICONDATAW icon{sizeof(icon)};
UINT taskbarRestart;
std::vector<HWINEVENTHOOK> hooks;
HPOWERNOTIFY powerHook;
bool locked = false, screenOff = false, paused = false, covered = false,
     ready = false, freezePending = false;
constexpr UINT SmoothResume = 4, MaximumSavings = 5;
bool maximumSavings = false, batteryRule = false, batteryOverride = false;
// Share of a screen windows must cover before it stops counting as visible; 100 means every pixel.
int coverPercent = 100;
int clampCoverPercent(int raw) { return std::clamp((raw + 5) / 10 * 10, 10, 100); }
// Energy Saver from Windows 11 24H2's own setting: 1 on, 0 off, -1 not reported (older Windows).
// Turned on while plugged in, it reports standard savings, and the older battery saver flag stays off.
int energySaver = -1;
HPOWERNOTIFY acHook, saverHook, energyHook;
void updateBattery();
// Hands idle pages back to Windows; they reload on demand.
void trimMemory() { SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); }
void updateBatteryCopy();
void updatePlayFile();
extern int testPower;
void finishBatteryCopy();
void stopBatteryCopy(bool cancelled);
extern bool batteryFps;
extern HANDLE batteryCopyProcess;
bool posterPending = false, presented = false, parked = false, pauseFading = false;
// stillStale: a covered, parked player's frame isn't Windows' still yet. closeAfterStill: close once that still is applied.
bool stillStale = false, closeAfterStill = false;
bool mediaStarted = false, applyingPause = false, resumeAfterPause = false;
std::thread pauseWorker;
bool inspectQueued = false, probe = false, layoutDirty = true;
unsigned generation = 0, frames = 0, recoveries = 0;
ULONGLONG firstFrameAt = 0;
// Set while a lost GPU device waits for the Recover timer, so window events don't spend the retries at once.
bool recovering = false;
double position = 0;
fs::path source, folder, snapshot;
std::wofstream report;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;
ComPtr<IMFDXGIDeviceManager> manager;
ComPtr<IMFMediaEngine> engine;
ComPtr<IDXGISwapChain1> chain;
ComPtr<IDCompositionDevice> compositor;
UINT width = 0, height = 0, cadence = 16;
double frameRate = 60;
struct Display {
  RECT rect, work;
  HWND window{};
  bool visible = true, playing = true;
  ComPtr<IDCompositionTarget> target;
  ComPtr<IDCompositionVisual> visual;
};
std::vector<Display> displays;
void check(HRESULT h) {
  if (FAILED(h))
    throw h;
}
void status(const wchar_t *msg) {
  if (!wcscmp(icon.szTip, msg))
    return;
  SetWindowText(controller, msg);
  wcscpy_s(icon.szTip, msg);
  Shell_NotifyIconW(NIM_MODIFY, &icon);
}
void saveState() {
  if (probe)
    return;
  auto file = (folder / L"settings.ini").wstring();
  WritePrivateProfileStringW(L"wallpaper", L"file", source.c_str(),
                             file.c_str());
  WritePrivateProfileStringW(L"wallpaper", L"paused", paused ? L"1" : L"0",
                             file.c_str());
  WritePrivateProfileStringW(L"wallpaper", L"time",
                             std::to_wstring(position).c_str(), file.c_str());
}
HANDLE ticks;
ComPtr<IDXGIAdapter3> probeAdapter;
double cpuSeconds() {
  FILETIME a, b, k, u;
  GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
  ULARGE_INTEGER x{}, y{};
  x.LowPart = k.dwLowDateTime;
  x.HighPart = k.dwHighDateTime;
  y.LowPart = u.dwLowDateTime;
  y.HighPart = u.dwHighDateTime;
  return (x.QuadPart + y.QuadPart) / 1e7;
}
void memory(const wchar_t *label) {
  if (probeAdapter) {
    for (auto segment : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL,
                         DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL}) {
      DXGI_QUERY_VIDEO_MEMORY_INFO info{};
      if (SUCCEEDED(probeAdapter->QueryVideoMemoryInfo(0, segment, &info)))
        report << label
               << (segment == DXGI_MEMORY_SEGMENT_GROUP_LOCAL ? L" local"
                                                              : L" nonlocal")
               << L" GPU allocation MiB " << info.CurrentUsage / 1048576.0
               << std::endl;
    }
  }
  PROCESS_MEMORY_COUNTERS_EX m{};
  m.cb = sizeof(m);
  if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&m,
                           sizeof(m)))
    report << label << L" working set MiB " << m.WorkingSetSize / 1048576.0
           << L" private commit MiB " << m.PrivateUsage / 1048576.0
           << std::endl;
}
using Clock = std::chrono::steady_clock;
HANDLE surfaceHandle;
fs::path leanFailedFor, directFailedFor;
std::vector<fs::path> directRejected;
std::wstring playbackPath;
bool sourceGone = false, sourceChecking = false, sourcePending = false;
// A missing file fails every pipeline, so nothing opens until it is back, and the failures it caused are forgotten.
// Once missing, only recheckSource looks again.
bool sourceMissing() {
  if (!sourceGone) {
    std::error_code ignored;
    sourceGone = !source.empty() && !fs::exists(source, ignored);
  }
  if (sourceGone) {
    leanFailedFor.clear();
    directFailedFor.clear();
    directRejected.clear();
    status(L"Litely - video not found");
  }
  return sourceGone;
}
// Off the UI thread: an unreachable network share takes about 20 seconds to answer.
void recheckSource() {
  if (sourceChecking)
    return;
  sourceChecking = true;
  std::thread([path = source, window = controller] {
    std::error_code ignored;
    PostMessage(window, SourceChecked, fs::exists(path, ignored), 0);
  }).detach();
}
void tellMissing(HWND owner, const fs::path &video) {
  auto text = L"Litely can't find this video:\n" + video.wstring() +
              L"\n\nIt may have been moved, renamed or deleted, or be on a drive that isn't connected. "
              L"If it moved, add it again with Add video.";
  MessageBox(owner, text.c_str(), L"Litely", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
}
#include "direct_player.h"
#include "lean_player.h"
void closePlayer() {
  if (ticks)
    CancelWaitableTimer(ticks);
  KillTimer(controller, Draw);
  KillTimer(controller, Unload);
  KillTimer(controller, Release);
  KillTimer(controller, FadeWait);
  KillTimer(controller, FadeDone);
  pauseFading = false;
  ++generation;
  if (engine) {
    // position tracks the frame submitted to the compositor.
    engine->Shutdown();
  }
  leanClose();
  ready = presented = parked = closeAfterStill = false;
  engine.Reset();
  for (auto &d : displays) {
    d.visual.Reset();
    d.target.Reset();
    if (d.window)
      DestroyWindow(d.window);
    d.window = nullptr;
  }
  chain.Reset();
  if (surfaceHandle)
    CloseHandle(surfaceHandle);
  surfaceHandle = nullptr;
  compositor.Reset();
  manager.Reset();
  context.Reset();
  device.Reset();
}
class Events final
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IMFMediaEngineNotify> {
public:
  unsigned id = generation;
  HRESULT STDMETHODCALLTYPE EventNotify(DWORD e, DWORD_PTR a, DWORD) override {
    if (e == MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE)
      SetEvent(reinterpret_cast<HANDLE>(a));
    if (e == MF_MEDIA_ENGINE_EVENT_LOADEDDATA ||
        e == MF_MEDIA_ENGINE_EVENT_ERROR)
      PostMessage(controller, Media, id, e);
    return S_OK;
  }
};
fs::path playFile();
fs::path playingFile;
bool swapPending = false, swapKept = false;
double swapAt = 0;
bool playerOpen() { return engine || leanActive; }
HRESULT playerPlay() {
  if (!leanActive)
    return engine->Play();
  leanPlay();
  return S_OK;
}
HRESULT playerPause() {
  if (!leanActive)
    return engine->Pause();
  leanPause();
  return S_OK;
}
bool playerPaused() { return leanActive ? leanPaused() : engine->IsPaused() != FALSE; }
double playerTime() { return leanActive ? position : engine->GetCurrentTime(); }
double playerDuration() { return leanActive ? leanDuration : engine->GetDuration(); }
void playerSeek(double seconds) {
  if (leanActive)
    leanRestart(playingFile, seconds);
  else
    check(engine->SetCurrentTime(seconds));
}
void createDevice() {
  UINT flags =
      D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
  // Test hook: LITELY_TEST_ADAPTER picks the GPU whose name contains this text.
  ComPtr<IDXGIAdapter1> chosen;
  wchar_t want[64]{};
  if (GetEnvironmentVariableW(L"LITELY_TEST_ADAPTER", want, 64)) {
    ComPtr<IDXGIFactory1> factory;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    for (UINT i = 0; factory->EnumAdapters1(i, &chosen) == S_OK; i++, chosen.Reset()) {
      DXGI_ADAPTER_DESC1 about;
      if (SUCCEEDED(chosen->GetDesc1(&about)) && wcsstr(about.Description, want))
        break;
    }
  }
  check(D3D11CreateDevice(chosen.Get(), chosen ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                          nullptr, 0, D3D11_SDK_VERSION, &device, nullptr,
                          &context));
  ComPtr<ID3D10Multithread> multi;
  check(context.As(&multi));
  multi->SetMultithreadProtected(TRUE);
}
// Media Foundation is only needed by the lean decode thread and the Media Engine.
void ensureManager() {
  if (manager)
    return;
  if (!mediaStarted) {
    check(MFStartup(MF_VERSION));
    mediaStarted = true;
  }
  UINT token;
  check(MFCreateDXGIDeviceManager(&token, &manager));
  check(manager->ResetDevice(device.Get(), token));
}
void openPlayer() {
  if (playerOpen() || source.empty() || sourcePending || sourceMissing())
    return;
  createDevice();
  playingFile = playFile();
  wchar_t forced[16]{};
  GetEnvironmentVariableW(L"LITELY_PIPELINE", forced, 16);
  if (wcscmp(forced, L"legacy") && leanFailedFor != source) {
    leanOpen(playingFile, position);
    return;
  }
  ensureManager();
  ComPtr<IMFAttributes> attr;
  check(MFCreateAttributes(&attr, 4));
  auto events = Make<Events>();
  check(attr->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, events.Get()));
  check(attr->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, manager.Get()));
  check(attr->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT,
                        DXGI_FORMAT_B8G8R8A8_UNORM));
  ComPtr<IMFMediaEngineClassFactory> factory;
  check(CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr,
                         CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
  check(factory->CreateInstance(0, attr.Get(), &engine));
  check(engine->SetMuted(TRUE));
  check(engine->SetLoop(TRUE));
  DWORD chars = 32768;
  wchar_t url[32768];
  check(UrlCreateFromPathW(playingFile.c_str(), url, &chars, 0));
  BSTR b = SysAllocString(url);
  HRESULT result = engine->SetSource(b);
  SysFreeString(b);
  check(result);
  check(engine->Load());
}
BOOL CALLBACK collectMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM) {
  MONITORINFO info{sizeof(info)};
  if (GetMonitorInfo(monitor, &info)) {
    Display d{};
    d.rect = info.rcMonitor;
    d.work = info.rcWork;
    displays.push_back(d);
  }
  return TRUE;
}
HWND iconLayer;
BOOL CALLBACK findWorker(HWND w, LPARAM out) {
  if (FindWindowEx(w, nullptr, L"SHELLDLL_DefView", nullptr)) {
    HWND next = FindWindowEx(nullptr, w, L"WorkerW", nullptr);
    if (next) {
      *reinterpret_cast<HWND *>(out) = next;
      return FALSE;
    }
  }
  return TRUE;
}
HWND desktop() {
  HWND prog = FindWindow(L"Progman", nullptr);
  if (!prog)
    throw E_HANDLE;
  HWND worker = nullptr;
  for (int attempt = 0; attempt < 2; ++attempt) {
    iconLayer = FindWindowEx(prog, nullptr, L"SHELLDLL_DefView", nullptr);
    if (iconLayer &&
        (GetWindowLongPtr(prog, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) &&
        FindWindowEx(prog, nullptr, L"WorkerW", nullptr))
      return prog;
    iconLayer = nullptr;
    EnumWindows(findWorker, reinterpret_cast<LPARAM>(&worker));
    if (worker || attempt)
      break;
    DWORD_PTR result;
    SendMessageTimeout(prog, 0x052C, 0xD, 1, SMTO_ABORTIFHUNG, 1000, &result);
  }
  if (!worker)
    throw E_HANDLE;
  return worker;
}
void createOutput(UINT videoWidth, UINT videoHeight, bool nv12) {
  width = videoWidth;
  height = videoHeight;
  if (!width || !height)
    throw E_FAIL;
  UINT maxW = 0, maxH = 0;
  for (auto &d : displays) {
    maxW = std::max(maxW, UINT(d.rect.right - d.rect.left));
    maxH = std::max(maxH, UINT(d.rect.bottom - d.rect.top));
  }
  double scale = nv12 ? 1 :
      std::min(1.0, std::max(double(maxW) / width, double(maxH) / height));
  width = std::max(1u, UINT(std::ceil(width * scale)));
  height = std::max(1u, UINT(std::ceil(height * scale)));
  ComPtr<IDXGIDevice> dx;
  check(device.As(&dx));
  ComPtr<IDXGIAdapter> adapter;
  check(dx->GetAdapter(&adapter));
  if (probe)
    adapter.As(&probeAdapter);
  ComPtr<IDXGIFactory2> f;
  check(adapter->GetParent(IID_PPV_ARGS(&f)));
  DXGI_SWAP_CHAIN_DESC1 desc{};
  desc.Width = width;
  desc.Height = height;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.BufferCount = 2;
  desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
  desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
  desc.Scaling = DXGI_SCALING_STRETCH;
  check(DCompositionCreateDevice(dx.Get(), IID_PPV_ARGS(&compositor)));
  ComPtr<IUnknown> content;
  if (nv12) {
    desc.Format = DXGI_FORMAT_NV12;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_YUV_VIDEO | DXGI_SWAP_CHAIN_FLAG_FULLSCREEN_VIDEO;
    ComPtr<IDXGIFactoryMedia> media;
    check(f.As(&media));
    check(DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &surfaceHandle));
    check(media->CreateSwapChainForCompositionSurfaceHandle(device.Get(), surfaceHandle, &desc, nullptr, &chain));
    ComPtr<IDXGISwapChain3> color;
    check(chain.As(&color));
    check(color->SetColorSpace1(leanColorSpace));
    check(compositor->CreateSurfaceFromHandle(surfaceHandle, &content));
  } else {
    check(f->CreateSwapChainForComposition(device.Get(), &desc, nullptr, &chain));
    content = chain;
  }
  // Probe only: a 1:1 topmost window whose screen pixels can be compared with the still.
  bool topmost = probe && GetEnvironmentVariableW(L"LITELY_PROBE_TOPMOST", nullptr, 0);
  HWND parent = topmost ? nullptr : desktop();
  for (auto &d : displays) {
    int w = d.rect.right - d.rect.left, h = d.rect.bottom - d.rect.top;
    POINT p{d.rect.left, d.rect.top};
    if (parent)
      ScreenToClient(parent, &p);
    DWORD ex = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP;
    if (topmost) {
      w = width;
      h = height;
      p = {40, 40};
      ex |= WS_EX_TOPMOST;
    }
    if (parent && iconLayer)
      ex |= WS_EX_LAYERED;
    d.window = CreateWindowEx(ex, L"LitelySurface", L"Litely",
                              parent ? WS_CHILD : WS_POPUP, p.x, p.y, w, h,
                              parent, nullptr, instance, nullptr);
    if (!d.window) {
      DWORD error = GetLastError();
      if (probe)
        report << L"CreateWindow error " << error << L" parent " << parent
               << L" icon layer " << iconLayer << std::endl;
      throw HRESULT_FROM_WIN32(error);
    }
    if (ex & WS_EX_LAYERED)
      SetLayeredWindowAttributes(d.window, 0, 255, LWA_ALPHA);
    check(compositor->CreateTargetForHwnd(d.window, TRUE, &d.target));
    check(compositor->CreateVisual(&d.visual));
    D2D_MATRIX_3X2_F m{};
    float k = std::max(float(w) / width, float(h) / height);
    m._11 = m._22 = k;
    m._31 = (w - width * k) / 2;
    m._32 = (h - height * k) / 2;
    check(d.visual->SetTransform(m));
    check(d.visual->SetContent(content.Get()));
    check(d.target->SetRoot(d.visual.Get()));
    if (!topmost)
      SetWindowPos(d.window, iconLayer ? iconLayer : HWND_BOTTOM, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  check(compositor->Commit());
}
void setupOutput() {
  DWORD nativeW, nativeH;
  check(engine->GetNativeVideoSize(&nativeW, &nativeH));
  createOutput(nativeW, nativeH, false);
  // Use source cadence where available. Poll only while the wallpaper is
  // visible.
  cadence = 16;
  frameRate = 60;
  ComPtr<IMFMediaEngineEx> ex;
  if (SUCCEEDED(engine.As(&ex))) {
    DWORD count = 0;
    ex->GetNumberOfStreams(&count);
    for (DWORD i = 0; i < count; i++) {
      PROPVARIANT v{};
      if (SUCCEEDED(ex->GetStreamAttribute(i, MF_MT_FRAME_RATE, &v)) &&
          v.vt == VT_UI8 && v.uhVal.HighPart && v.uhVal.LowPart) {
        frameRate = double(v.uhVal.HighPart) / v.uhVal.LowPart;
        cadence = std::clamp(UINT(1000.0 * v.uhVal.LowPart / v.uhVal.HighPart),
                             1u, 1000u);
        PropVariantClear(&v);
        break;
      }
      PropVariantClear(&v);
    }
  }
}
fs::path posterPath(const fs::path &video) {
  auto name = fs::weakly_canonical(video).wstring();
  CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
  unsigned long long hash = 14695981039346656037ull;
  for (wchar_t c : name) {
    hash ^= c;
    hash *= 1099511628211ull;
  }
  return folder / (L"wallpaper-" + std::to_wstring(hash) + L".bmp");
}
// Explorer records history after SetWallpaper returns, so the main loop
// watches this key and keeps Litely's stills out of Recent images.
HKEY historyKey;
HANDLE historyChanged;
void forgetPosterHistory() {
  HKEY key = historyKey;
  if (!key)
    return;
  // Re-arm first so Explorer writes that land during this pass trigger another.
  RegNotifyChangeKeyValue(key, FALSE, REG_NOTIFY_CHANGE_LAST_SET,
                          historyChanged, TRUE);
  auto prefix = folder.wstring() + L"\\";
  std::vector<std::wstring> kept;
  int slots = 0;
  bool dropped = false;
  for (int i = 0; i < 16; i++) {
    wchar_t value[MAX_PATH * 4]{};
    DWORD size = sizeof value - sizeof(wchar_t), type = 0;
    auto name = L"BackgroundHistoryPath" + std::to_wstring(i);
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type, (BYTE *)value, &size) ||
        (type != REG_SZ && type != REG_EXPAND_SZ))
      continue;
    slots = i + 1;
    if (!_wcsnicmp(value, prefix.c_str(), prefix.size()))
      dropped = true;
    else
      kept.push_back(value);
  }
  for (int i = 0; dropped && i < slots; i++) {
    auto name = L"BackgroundHistoryPath" + std::to_wstring(i);
    if (i < (int)kept.size())
      RegSetValueExW(key, name.c_str(), 0, REG_SZ, (const BYTE *)kept[i].c_str(),
                     DWORD((kept[i].size() + 1) * sizeof(wchar_t)));
    else
      RegDeleteValueW(key, name.c_str());
  }
}
extern "C" NTSTATUS NTAPI RtlGetVersion(PRTL_OSVERSIONINFOW version);
#pragma comment(lib, "ntdll.lib")
// Windows 11 keeps a wallpaper per virtual desktop, and switching between two different ones stalls Explorer for seconds.
// Uses the shell's private desktop manager, whose layout changes between builds: only from 24H2, and only if QueryService succeeds.
void wallpaperOnAllDesktops(const fs::path &path) {
  RTL_OSVERSIONINFOW version{sizeof version};
  if (RtlGetVersion(&version) != 0 || version.dwBuildNumber < 26100)
    return;
  GUID shellId, serviceId, managerId;
  CLSIDFromString(L"{C2F03A33-21F5-47FA-B4BB-156362A2F239}", &shellId);
  CLSIDFromString(L"{C5E0CDCA-7B6E-41B2-9FC4-D93975CC467B}", &serviceId);
  CLSIDFromString(L"{53F5CA0B-158F-4124-900C-057158060B27}", &managerId);
  ComPtr<IServiceProvider> shell;
  ComPtr<IUnknown> desktops;
  if (FAILED(CoCreateInstance(shellId, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&shell))) ||
      FAILED(shell->QueryService(serviceId, managerId,
                                 reinterpret_cast<void **>(desktops.GetAddressOf()))))
    return;
  auto text = path.wstring();
  HSTRING_HEADER header;
  HSTRING value;
  if (FAILED(WindowsCreateStringReference(text.c_str(), UINT32(text.size()), &header, &value)))
    return;
  // UpdateWallpaperPathForAllDesktops, the 16th method after IUnknown's three.
  using Update = HRESULT(STDMETHODCALLTYPE *)(IUnknown *, HSTRING);
  reinterpret_cast<Update>((*reinterpret_cast<void ***>(desktops.Get()))[18])(desktops.Get(), value);
}
bool litelyStill(const std::wstring &path) {
  auto prefix = folder.wstring() + L"\\";
  return !_wcsnicmp(path.c_str(), prefix.c_str(), prefix.size());
}
// Keeps the wallpaper Litely is about to replace, so uninstalling can put it back.
void rememberWallpaper(IDesktopWallpaper *wallpaper) {
  UINT count = 0;
  if (FAILED(wallpaper->GetMonitorDevicePathCount(&count)) || !count)
    return;
  std::vector<std::pair<std::wstring, std::wstring>> shown;
  for (UINT i = 0; i < count; i++) {
    PWSTR id = nullptr, path = nullptr;
    bool read = SUCCEEDED(wallpaper->GetMonitorDevicePathAt(i, &id)) &&
                SUCCEEDED(wallpaper->GetWallpaper(id, &path)) && id && path;
    if (read)
      shown.emplace_back(id, path);
    CoTaskMemFree(id);
    CoTaskMemFree(path);
    if (!read || litelyStill(shown.back().second))
      return;
  }
  DESKTOP_WALLPAPER_POSITION style = DWPOS_FILL;
  wallpaper->GetPosition(&style);
  auto file = (folder / L"settings.ini").wstring();
  WritePrivateProfileStringW(L"restore", nullptr, nullptr, file.c_str());
  WritePrivateProfileStringW(L"restore", L"position", std::to_wstring(style).c_str(), file.c_str());
  WritePrivateProfileStringW(L"restore", L"count", std::to_wstring(shown.size()).c_str(), file.c_str());
  for (size_t i = 0; i < shown.size(); i++) {
    auto n = std::to_wstring(i);
    WritePrivateProfileStringW(L"restore", (L"monitor" + n).c_str(), shown[i].first.c_str(), file.c_str());
    WritePrivateProfileStringW(L"restore", (L"path" + n).c_str(), shown[i].second.c_str(), file.c_str());
  }
}
// --restore-wallpaper, run by the uninstaller: puts back the wallpaper Litely replaced, unless the user has picked another since.
// Without a saved one, the newest image in Windows' wallpaper history (which Litely keeps its stills out of) stands in.
int restoreWallpaper() {
  ComPtr<IDesktopWallpaper> wallpaper;
  if (FAILED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&wallpaper))))
    return 1;
  UINT count = 0;
  bool showing = false;
  wallpaper->GetMonitorDevicePathCount(&count);
  for (UINT i = 0; i < count; i++) {
    PWSTR id = nullptr, path = nullptr;
    if (SUCCEEDED(wallpaper->GetMonitorDevicePathAt(i, &id)) &&
        SUCCEEDED(wallpaper->GetWallpaper(id, &path)) && path && litelyStill(path))
      showing = true;
    CoTaskMemFree(id);
    CoTaskMemFree(path);
  }
  if (!showing)
    return 0;
  auto file = (folder / L"settings.ini").wstring();
  auto read = [&](const std::wstring &key) {
    std::wstring value(32768, L'\0');
    value.resize(GetPrivateProfileStringW(L"restore", key.c_str(), L"", value.data(), 32768, file.c_str()));
    return value;
  };
  auto usable = [](const std::wstring &path) {
    std::error_code ignored;
    return path.empty() || fs::exists(path, ignored);
  };
  std::vector<std::pair<std::wstring, std::wstring>> saved;
  int savedCount = GetPrivateProfileIntW(L"restore", L"count", 0, file.c_str());
  for (int i = 0; i < savedCount; i++)
    saved.emplace_back(read(L"monitor" + std::to_wstring(i)), read(L"path" + std::to_wstring(i)));
  bool alike = !saved.empty() && std::all_of(saved.begin(), saved.end(),
                                             [&](auto &s) { return !_wcsicmp(s.second.c_str(), saved[0].second.c_str()); });
  std::wstring everywhere;
  bool restored = false;
  if (alike && usable(saved[0].second)) {
    restored = SUCCEEDED(wallpaper->SetWallpaper(nullptr, saved[0].second.c_str()));
    everywhere = saved[0].second;
  } else if (!alike)
    for (auto &s : saved)
      if (usable(s.second) && SUCCEEDED(wallpaper->SetWallpaper(s.first.c_str(), s.second.c_str())))
        restored = true;
  if (!restored && historyKey)
    for (int i = 0; i < 16 && !restored; i++) {
      wchar_t value[MAX_PATH * 4]{};
      DWORD size = sizeof value - sizeof(wchar_t), type = 0;
      auto name = L"BackgroundHistoryPath" + std::to_wstring(i);
      if (!RegQueryValueExW(historyKey, name.c_str(), nullptr, &type, (BYTE *)value, &size) &&
          type == REG_SZ && *value && !litelyStill(value) && usable(value) &&
          SUCCEEDED(wallpaper->SetWallpaper(nullptr, value))) {
        restored = true;
        everywhere = value;
      }
    }
  if (!restored)
    return 0;
  wallpaper->SetPosition(DESKTOP_WALLPAPER_POSITION(
      GetPrivateProfileIntW(L"restore", L"position", DWPOS_FILL, file.c_str())));
  if (!everywhere.empty())
    wallpaperOnAllDesktops(everywhere);
  return 0;
}
void applyPoster(bool changed, const fs::path &path) {
  if (probe || GetEnvironmentVariableW(
                   L"LITELY_TEST_SKIP_PERSONALIZATION", nullptr, 0))
    return;
  // COM can't call Explorer while a sender waits on us (RPC_E_CANTCALLOUT_ININPUTSYNCCALL).
  if (InSendMessage())
    ReplyMessage(0);
  ComPtr<IDesktopWallpaper> wallpaper;
  check(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL,
                         IID_PPV_ARGS(&wallpaper)));
  PWSTR current = nullptr;
  HRESULT hr = wallpaper->GetWallpaper(nullptr, &current);
  bool same = hr == S_OK && current && !_wcsicmp(current, path.c_str());
  CoTaskMemFree(current);
  if (!same)
    rememberWallpaper(wallpaper.Get());
  if (changed || !same)
    check(wallpaper->SetWallpaper(nullptr, path.c_str()));
  DESKTOP_WALLPAPER_POSITION style;
  if (SUCCEEDED(wallpaper->GetPosition(&style)) && style != DWPOS_FILL)
    check(wallpaper->SetPosition(DWPOS_FILL));
  wallpaperOnAllDesktops(path);
}
void preparePoster(bool applyCached) {
  snapshot = posterPath(source);
  posterPending = !fs::exists(snapshot) ||
                  fs::last_write_time(snapshot) < fs::last_write_time(source);
  if (!posterPending && applyCached)
    applyPoster(false, snapshot);
}
void capture(ID3D11Texture2D *frame);
void trimDevice();
bool checkFrontBuffer = false;
Clock::time_point probeResume;
double millisecondsSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start)
      .count();
}
ULONGLONG seekStarted = 0;
bool drawEngine(LONGLONG &pts, ComPtr<ID3D11Texture2D> &texture) {
  if (engine->OnVideoStreamTick(&pts) != S_OK)
    return false;
  // A successful tick can still belong to the beginning of the clip while the
  // seek is pending.
  if (!presented && position > 0 && pts / 1e7 + 0.0001 < position) {
    const bool wrapped =
        position + 2 * cadence / 1000.0 >= engine->GetDuration() &&
        GetTickCount64() - seekStarted > 200 && !engine->IsSeeking() &&
        engine->GetCurrentTime() < 0.5;
    if (!wrapped)
      return false;
  }
  check(chain->GetBuffer(0, IID_PPV_ARGS(&texture)));
  RECT dest{0, 0, LONG(width), LONG(height)};
  MFARGB black{};
  check(engine->TransferVideoFrame(texture.Get(), nullptr, &dest, &black));
  return true;
}
void draw() {
  LONGLONG pts;
  ComPtr<ID3D11Texture2D> texture;
  if (leanActive) {
    bool acquired = leanAcquire(&pts);
    // A direct frame gets its next deadline after leanAdvance().
    if (!directActive || !acquired)
      leanSchedule();
    if (!acquired)
      return;
    if (posterPending || checkFrontBuffer) {
      try {
        texture = leanStill();
      } catch (HRESULT) {
        leanFailedFor = source;
        closePlayer();
        openPlayer();
        return;
      }
    }
  } else if (!drawEngine(pts, texture))
    return;
  if (posterPending) {
    capture(texture.Get());
    if (probe) {
      auto first = snapshot;
      CopyFileW(snapshot.c_str(), first.replace_extension(L".first.bmp").c_str(), FALSE);
    }
    applyPoster(true, snapshot);
    posterPending = false;
  }
  if (checkFrontBuffer)
    capture(texture.Get());
  if (leanActive && texture) {
    texture.Reset();
    leanDropStill();
  }
  check(chain->Present(0, 0));
  if (directActive) {
    leanAdvance();
    leanSchedule();
  }
  if (!presented && probe)
    report << L"resume offset (ms): " << (pts / 1e7 - position) * 1000
           << std::endl;
  position = pts / 1e7;
  if (swapPending) {
    swapPending = false;
    wchar_t log[MAX_PATH];
    if (GetEnvironmentVariableW(L"LITELY_TEST_LOG", log, MAX_PATH)) {
      std::wofstream out(log, std::ios::app);
      out << L"swap " << playingFile.filename().wstring() << L" at " << std::fixed << swapAt << L" first "
          << position << (swapKept ? L" kept" : L" reopened") << std::endl;
    }
  }
  if (!presented) {
    presented = true;
    // Catching up to the saved position decodes up to 2 s of frames, whose buffers the driver would hold for seconds.
    trimDevice();
    firstFrameAt = GetTickCount64();
    for (auto &d : displays)
      if (d.visible)
        ShowWindow(d.window, SW_SHOWNOACTIVATE);
  }
  if (probe && probeResume.time_since_epoch().count()) {
    report << L"resume to first frame ms " << millisecondsSince(probeResume)
           << std::endl;
    probeResume = {};
  }
  ++frames;
}
void capture(ID3D11Texture2D *frame) {
  // Read the full-resolution still in strips instead of staging another full BGRA frame.
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = width;
  desc.Height = std::min(height, 256u);
  desc.MipLevels = desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.SampleDesc.Count = 1;
  ComPtr<ID3D11Texture2D> staging;
  desc.Usage = D3D11_USAGE_STAGING;
  desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  check(device->CreateTexture2D(&desc, nullptr, &staging));
  BITMAPINFOHEADER ih{};
  ih.biSize = sizeof(ih);
  ih.biWidth = width;
  ih.biHeight = -LONG(height);
  ih.biPlanes = 1;
  ih.biBitCount = 32;
  BITMAPFILEHEADER header{};
  header.bfType = 0x4d42;
  header.bfOffBits = sizeof(header) + sizeof(ih);
  header.bfSize = header.bfOffBits + width * height * 4;
  auto tmp = snapshot;
  tmp += L".tmp";
  std::ofstream out(tmp, std::ios::binary);
  out.write((char *)&header, sizeof(header));
  out.write((char *)&ih, sizeof(ih));
  HRESULT hr = S_OK;
  for (UINT y = 0; y < height && out; y += desc.Height) {
    const UINT rows = std::min(desc.Height, height - y);
    D3D11_BOX box{0, y, 0, width, y + rows, 1};
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, frame, 0, &box);
    D3D11_MAPPED_SUBRESOURCE map{};
    hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map);
    if (FAILED(hr))
      break;
    if (map.RowPitch == width * 4)
      out.write((char *)map.pData, rows * map.RowPitch);
    else
      for (UINT i = 0; i < rows; ++i)
        out.write((char *)map.pData + i * map.RowPitch, width * 4);
    context->Unmap(staging.Get(), 0);
  }
  out.close();
  if (FAILED(hr) || !out) {
    DeleteFileW(tmp.c_str());
    throw FAILED(hr) ? hr : HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
  }
  // Explorer and thumbnailers briefly hold the current still open.
  for (int attempt = 0;; attempt++) {
    if (MoveFileEx(tmp.c_str(), snapshot.c_str(), MOVEFILE_REPLACE_EXISTING))
      return;
    DWORD error = GetLastError();
    if (attempt == 20 || (error != ERROR_SHARING_VIOLATION &&
                          error != ERROR_ACCESS_DENIED &&
                          error != ERROR_LOCK_VIOLATION)) {
      DeleteFileW(tmp.c_str());
      throw HRESULT_FROM_WIN32(error);
    }
    Sleep(25);
  }
}
extern HWND libraryWindow;
// Drivers keep freed allocations, like the pause still's, for reuse; a parked player hands them back.
void trimDevice() {
  context->ClearState();
  context->Flush();
  ComPtr<IDXGIDevice3> dx;
  if (SUCCEEDED(device.As(&dx)))
    dx->Trim();
}
// Smooth resume keeps a covered wallpaper's player this long. Test hook: LITELY_TEST_RELEASE_SECONDS.
UINT releaseDelay() {
  wchar_t text[16]{};
  return GetEnvironmentVariableW(L"LITELY_TEST_RELEASE_SECONDS", text, 16) ? UINT(_wtoi(text)) * 1000 : 5 * 60 * 1000;
}
void parkPlayer() {
  // A manual pause is usually long, so only covers keep the player; the probe measures that parked resume.
  bool release = closeAfterStill;
  closeAfterStill = false;
  if (release || maximumSavings || batteryOverride || locked || screenOff || (paused && !probe))
    closePlayer();
  else if ((parked = ready)) {
    trimDevice();
    if (covered)
      SetTimer(controller, Release, releaseDelay(), nullptr);
  }
  // The Library would fault its pages straight back in; closing it trims anyway.
  if (!libraryWindow)
    trimMemory();
}
// Windows shows its own re-encoded copy of a new still a few hundred ms after SetWallpaper; until then the previous still shows.
FILETIME posterAskedAt{};
ULONGLONG fadeWaitStart = 0, explorerReadyAt = 0;
// Tests that leave Windows' wallpaper alone have no Explorer copy to wait for.
const bool skipPersonalization = GetEnvironmentVariableW(L"LITELY_TEST_SKIP_PERSONALIZATION", nullptr, 0) != 0;
bool explorerHasStill() {
  wchar_t path[MAX_PATH];
  WIN32_FILE_ATTRIBUTE_DATA data;
  if (!ExpandEnvironmentStringsW(L"%APPDATA%\\Microsoft\\Windows\\Themes\\TranscodedWallpaper", path, MAX_PATH) ||
      !GetFileAttributesExW(path, GetFileExInfoStandard, &data))
    return true;
  return CompareFileTime(&data.ftLastWriteTime, &posterAskedAt) >= 0;
}
void setFade(bool out) {
  for (auto &d : displays) {
    if (!d.visual)
      continue;
    if (!out) {
      d.visual->SetEffect(nullptr);
      continue;
    }
    ComPtr<IDCompositionEffectGroup> group;
    ComPtr<IDCompositionAnimation> curve;
    check(compositor->CreateEffectGroup(&group));
    check(compositor->CreateAnimation(&curve));
    // Eases out over 1 s, softening the switch to Explorer's slightly softer JPEG copy.
    check(curve->AddCubic(0, 1.f, -2.f, 1.f, 0));
    check(curve->End(1.0, 0.f));
    check(group->SetOpacity(curve.Get()));
    check(d.visual->SetEffect(group.Get()));
  }
  check(compositor->Commit());
}
void stopFade() {
  KillTimer(controller, FadeWait);
  KillTimer(controller, FadeDone);
  if (pauseFading && compositor)
    setFade(false);
  pauseFading = false;
}
void finishPause() {
  parkPlayer();
  saveState();
  status(L"Litely - paused");
}
void visibility();
void finishCovered() {
  parkPlayer();
  saveState();
  visibility();
}
bool desktopShowing() {
  return !locked && !screenOff && std::any_of(displays.begin(), displays.end(), [](const Display &d) { return d.visible; });
}
void startClock();
void freeze(bool manual = true) {
  if (applyingPause)return;
  KillTimer(controller, Unload);
  if (manual && !playerOpen() &&
      ((covered && !posterPending && fs::exists(snapshot)) || sourcePending || sourceMissing())) {
    paused = true;
    finishPause();
    return;
  }
  if (!presented || (leanActive && !leanHasFrame())) {
    freezePending = true;
    if (!ready)
      openPlayer();
    else {
      check(playerPlay());
      startClock();
    }
    return;
  }
  check(playerPause());
  CancelWaitableTimer(ticks);
  ComPtr<ID3D11Texture2D> lastFrame;
  if (leanActive)
    lastFrame = leanStill();
  else
    check(chain->GetBuffer(1, IID_PPV_ARGS(&lastFrame)));
  capture(lastFrame.Get());
  lastFrame.Reset();
  leanDropStill();
  posterPending = freezePending = stillStale = false;
  paused = manual;
  if (probe) {
    finishPause();
    return;
  }
  if (manual)
    status(L"Litely - paused");
  applyingPause = true;
  GetSystemTimeAsFileTime(&posterAskedAt);
  pauseWorker = std::thread([path = snapshot, window = controller] {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(result)) {
      try {
        applyPoster(true, path);
      } catch (HRESULT error) {
        result = error;
      } catch (...) {
        result = E_FAIL;
      }
      CoUninitialize();
    }
    PostMessage(window, PosterApplied, static_cast<WPARAM>(result), 0);
  });
}
// Closing a covered, parked player: Windows' still is set to its frame first, so the desktop matches when it shows.
// Returns true when that is under way; the player then closes once the still is applied.
bool closeWithStill() {
  if (!stillStale || !parked || applyingPause || probe || (leanActive && !leanHasFrame()))
    return false;
  closeAfterStill = true;
  freeze(false);
  return true;
}
BOOL CALLBACK subtractWindow(HWND w, LPARAM arg) {
  if (!IsWindowVisible(w) || IsIconic(w) || w == controller)
    return TRUE;
  DWORD pid;
  GetWindowThreadProcessId(w, &pid);
  if (pid == GetCurrentProcessId())
    return TRUE;
  wchar_t cls[128];
  GetClassName(w, cls, 128);
  if ((!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW")) &&
      FindWindowEx(w, nullptr, L"SHELLDLL_DefView", nullptr))
    return FALSE;
  if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") ||
      !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd"))
    return TRUE;
  DWORD cloak = 0;
  DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloak, sizeof cloak);
  if (cloak)
    return TRUE;
  auto style = GetWindowLongPtr(w, GWL_EXSTYLE);
  if (style & WS_EX_TRANSPARENT)
    return TRUE;
  // Always-on-top tool windows are overlays, like the screenshot tool's dimmed screen; pausing for them stalls the capture.
  if ((style & (WS_EX_TOPMOST | WS_EX_TOOLWINDOW)) == (WS_EX_TOPMOST | WS_EX_TOOLWINDOW))
    return TRUE;
  if (style & WS_EX_LAYERED) {
    BYTE alpha{};
    DWORD flags{};
    if (!GetLayeredWindowAttributes(w, nullptr, &alpha, &flags) ||
        flags != LWA_ALPHA || alpha != 255)
      return TRUE;
  }
  RECT r;
  if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r,
                                   sizeof r)) &&
      !GetWindowRect(w, &r))
    return TRUE;
  HRGN cut = CreateRectRgn(0, 0, 0, 0);
  if (!cut)
    return TRUE;
  if (GetWindowRgn(w, cut) == ERROR)
    SetRectRgn(cut, r.left, r.top, r.right, r.bottom);
  else {
    RECT wr;
    GetWindowRect(w, &wr);
    OffsetRgn(cut, wr.left, wr.top);
  }
  bool remaining = false;
  for (HRGN region : *reinterpret_cast<std::vector<HRGN> *>(arg))
    if (region && CombineRgn(region, region, cut, RGN_DIFF) != NULLREGION)
      remaining = true;
  DeleteObject(cut);
  return remaining;
}

void startClock() {
  if (leanActive) {
    leanSchedule();
    return;
  }
  LARGE_INTEGER due;
  due.QuadPart = -10000;
  if (!SetWaitableTimer(ticks, &due, cadence, nullptr, nullptr, FALSE))
    throw E_FAIL;
}
void resumePlayer() {
  check(playerPlay());
  startClock();
  parked = false;
}
bool testVisible = GetEnvironmentVariableW(L"LITELY_TEST_VISIBLE", nullptr, 0) != 0;
double uncoveredShare(HRGN region, const RECT &area, const RECT &box, int type) {
  auto pixels = [](const RECT &r) { return double(r.right - r.left) * (r.bottom - r.top); };
  double whole = pixels(area);
  if (whole <= 0)
    return 1;
  if (type == SIMPLEREGION)
    return pixels(box) / whole;
  DWORD size = GetRegionData(region, 0, nullptr);
  std::vector<BYTE> data(size);
  if (!size || !GetRegionData(region, size, reinterpret_cast<RGNDATA *>(data.data())))
    return 1;
  auto &header = *reinterpret_cast<RGNDATA *>(data.data());
  auto rects = reinterpret_cast<const RECT *>(header.Buffer);
  double open = 0;
  for (DWORD i = 0; i < header.rdh.nCount; i++)
    open += pixels(rects[i]);
  return open / whole;
}
void visibility() {
  if (probe)
    return;
  if (applyingPause)
    return;
  if (layoutDirty) {
    if (closeWithStill())
      return;
    closePlayer();
    displays.clear();
    EnumDisplayMonitors(nullptr, nullptr, collectMonitor, 0);
    layoutDirty = false;
  }
  if (parked && (locked || screenOff)) {
    if (closeWithStill())
      return;
    closePlayer();
  }
  if (batteryOverride && !posterPending) {
    if (parked) {
      if (closeWithStill())
        return;
      closePlayer();
    }
    status(L"Litely - paused for Energy Saver");
    return;
  }
  if (paused || source.empty() || recovering)
    return;
  if (!playerOpen() && (sourcePending || sourceMissing())) {
    recheckSource();
    SetTimer(controller, Recover, 5000, nullptr);
    return;
  }
  bool any = false;
  // Query each top-level window once, keeping a separate uncovered region per monitor.
  std::vector<HRGN> regions;
  regions.reserve(displays.size());
  for (auto &d : displays)
    regions.push_back(CreateRectRgnIndirect(&d.work));
  if (!locked && !screenOff && !testVisible)
    EnumWindows(subtractWindow, reinterpret_cast<LPARAM>(&regions));
  size_t index = 0;
  for (auto &d : displays) {
    HRGN region = regions[index++];
    RECT box{};
    bool wasVisible = d.visible;
    int type = region && !locked && !screenOff ? GetRgnBox(region, &box) : ERROR;
    d.visible = !locked && !screenOff && type != NULLREGION;
    d.playing = d.visible && (coverPercent == 100 || !region ||
                              uncoveredShare(region, d.work, box, type) > (100 - coverPercent) / 100.0);
    if (region)
      DeleteObject(region);
    any |= d.playing;
    if (d.window && presented && wasVisible != d.visible &&
        (displays.size() > 1 || d.visible))
      ShowWindow(d.window, d.visible ? SW_SHOWNOACTIVATE : SW_HIDE);
  }
  if (!any) {
    if (posterPending && !playerOpen())
      openPlayer();
    if (!covered) {
      covered = true;
      if (playerOpen() && !posterPending && !parked) {
        playerPause();
        CancelWaitableTimer(ticks);
        SetTimer(controller, Unload, 2000, nullptr);
      }
    }
    status(L"Litely - desktop covered");
    return;
  }
  KillTimer(controller, Unload);
  KillTimer(controller, Release);
  if (pauseFading) {
    parked = ready;
    stopFade();
    closeAfterStill = false;
  }
  bool resume = covered || parked;
  covered = false;
  if (!playerOpen())
    openPlayer();
  else if (resume && ready)
    resumePlayer();
  status(playingFile != source ? L"Litely - playing (30 fps on battery)" : L"Litely - playing");
}
void setCoverPercent(int percent) {
  percent = clampCoverPercent(percent);
  if (percent == coverPercent)
    return;
  coverPercent = percent;
  WritePrivateProfileStringW(L"wallpaper", L"coverPercent", std::to_wstring(percent).c_str(),
                             (folder / L"settings.ini").c_str());
  visibility();
}
void CALLBACK windowEvent(HWINEVENTHOOK, DWORD event, HWND w, LONG object,
                          LONG child, DWORD, DWORD) {
  if (object != OBJID_WINDOW || child != CHILDID_SELF || !w ||
      (event != EVENT_OBJECT_DESTROY && GetAncestor(w, GA_ROOT) != w) ||
      paused || inspectQueued)
    return;
  inspectQueued = true;
  PostMessage(controller, Visibility, 0, 0);
}
void updateHooks() {
  for (auto h : hooks)
    UnhookWinEvent(h);
  hooks.clear();
  if (paused)
    return;
  for (auto e :
       {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MINIMIZEEND, EVENT_OBJECT_SHOW,
        EVENT_OBJECT_HIDE, EVENT_OBJECT_DESTROY, EVENT_OBJECT_LOCATIONCHANGE,
        EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED}) {
    auto hook =
        SetWinEventHook(e, e, nullptr, windowEvent, 0, 0,
                        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (hook)
      hooks.push_back(hook);
  }
}
void toggle() {
  if (batteryOverride)
    return;
  if (applyingPause) {
    if (!paused) {
      paused = true;
      resumeAfterPause = false;
    } else
      resumeAfterPause = !resumeAfterPause;
    return;
  }
  if (source.empty())
    return;
  if (freezePending) {
    freezePending = false;
    visibility();
    return;
  }
  if (paused) {
    // Resumed mid-fade: the player is still open, so it resumes like a parked one.
    if (pauseFading)
      parked = ready;
    stopFade();
    sourceGone = false;
    if (sourceMissing()) {
      tellMissing(controller, source);
      return;
    }
    paused = covered = false;
    recoveries = 0;
    if (!ready)
      preparePoster(true);
    if (hooks.empty())
      updateHooks();
    saveState();
    // Rebuilding a released player blocks for a few hundred ms; a low-priority timer lets the Library repaint first.
    if (playerOpen())
      visibility();
    else
      SetTimer(controller, Inspect, USER_TIMER_MINIMUM, nullptr);
  } else
    freeze();
}
void activateSource(const fs::path &path) {
  closePlayer();
  leanFailedFor.clear();
  directFailedFor.clear();
  directRejected.clear();
  source = path;
  recoveries = 0;
  sourceGone = sourcePending = false;
  preparePoster(true);
  position = 0;
  paused = covered = freezePending = false;
  updateHooks();
  saveState();
  updateBatteryCopy();
  visibility();
}
fs::path importVideo(HWND owner, const wchar_t *initialDir);
// The sample wallpapers the installer adds, where choosing a video starts; empty without them.
fs::path samplesFolder() {
  wchar_t exe[32768];
  GetModuleFileName(nullptr, exe, 32768);
  auto samples = fs::path(exe).parent_path() / L"wallpapers";
  return fs::is_directory(samples) ? samples : fs::path();
}
void selectFile() {
  auto samples = samplesFolder();
  auto path = importVideo(controller, samples.empty() ? nullptr : samples.c_str());
  if (path.empty())
    return;
  if (!paused && !source.empty() && posterPath(path) == posterPath(source)) {
    preparePoster(true);
    visibility();
    return;
  }
  activateSource(path);
}
// Runs only in an isolated helper. Opening a decoder here cannot replace the live wallpaper.
bool smallerPlaybackCopy(const fs::path &original, const fs::path &copy = {}) {
  try {
    createDevice();
    if (!directOpen(original, 0))
      return false;
    const auto w = directWidth, h = directHeight;
    const auto rate = directRate;
    const auto color = directColorSpace;
    const auto sampleCount = direct->samples.size();
    D3D11_TEXTURE2D_DESC before{}, after{};
    direct->surfaces->GetDesc(&before);
    // The lowest-memory encoder targets two surfaces and rounds rates to thousandths.
    bool eligible = before.ArraySize > 2 && !(w % 2 || h % 2) &&
                    UINT64(direct->timescale) * 1000 % direct->delta == 0;
    directClose();
    if (!eligible || copy.empty())
      return eligible;
    if (!directOpen(copy, 0))
      return false;
    direct->surfaces->GetDesc(&after);
    bool smaller = w == directWidth && h == directHeight && rate == directRate &&
                   color == directColorSpace && sampleCount == direct->samples.size() &&
                   UINT64(after.Width) * after.Height * after.ArraySize <
                       UINT64(before.Width) * before.Height * before.ArraySize;
    directClose();
    return smaller;
  } catch (...) {
    directClose();
    return false;
  }
}
#include "transcode.h"
#include "update.h"
#include "library_ui.h"
#include "color_picker.h"
bool menuOpen = false, menuDismissed = false;
DWORD menuDismissTime = 0;
// The tray menu's usage line, refreshed every second while the menu is open.
std::wstring trayUsage[3];
HMENU trayMenu;
ULONGLONG trayUsageAt = 0;
double trayUsageCPU = 0;
void refreshTrayUsage() {
  double cpu, ram, gpu;
  // With the Library open, the Library's estimate leaves its own window out.
  bool estimate = libraryWindow != nullptr;
  if (estimate)
    cpu = withoutCPU, ram = withoutRAM, gpu = withoutGPU;
  else
    closedUsage(cpu, ram, gpu);
  ULONGLONG now = GetTickCount64();
  double used = cpuSeconds();
  if (!estimate && trayUsageAt && now > trayUsageAt) {
    SYSTEM_INFO sys;
    GetSystemInfo(&sys);
    cpu = 100000. * (used - trayUsageCPU) / (now - trayUsageAt) / sys.dwNumberOfProcessors;
  }
  trayUsageAt = now;
  trayUsageCPU = used;
  wchar_t text[32];
  if (cpu >= 0)
    swprintf_s(text, L"%.1f%%", cpu);
  else
    wcscpy_s(text, L"—");
  trayUsage[0] = text;
  swprintf_s(text, estimate ? L"≈ %.0f MiB" : L"%.0f MiB", ram);
  trayUsage[1] = text;
  if (gpu >= 0)
    swprintf_s(text, L"%.0f MiB", gpu);
  else
    wcscpy_s(text, L"Unavailable");
  trayUsage[2] = text;
}
// The tray menu's scaling, taken from the window that owns it.
UINT menuDpi = 96;
HFONT menuFont(bool heading = false) {
  static HFONT font, bold;
  static UINT fontDpi;
  UINT dpi = menuDpi;
  if (!font || fontDpi != dpi) {
    NONCLIENTMETRICS metrics{sizeof metrics};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, dpi);
    if (font)
      DeleteObject(font), DeleteObject(bold);
    font = CreateFontIndirect(&metrics.lfMenuFont);
    metrics.lfMenuFont.lfWeight = FW_SEMIBOLD;
    wcscpy_s(metrics.lfMenuFont.lfFaceName, weightedFace(metrics.lfMenuFont.lfFaceName, FW_SEMIBOLD).c_str());
    bold = CreateFontIndirect(&metrics.lfMenuFont);
    fontDpi = dpi;
  }
  return heading ? bold : font;
}
const wchar_t *const usageLabels[3] = {L"CPU", L"RAM", L"Video memory"};
// Where menu text starts: past the check-mark column, as Windows places its own items.
int menuTextLeft(UINT dpi) { return GetSystemMetricsForDpi(SM_CXMENUCHECK, dpi) + MulDiv(8, dpi, 288); }
// Measures the usage block: label column width and line height, in device pixels.
void usageMetrics(HDC dc, int &labelWidth, int &valueWidth, int &line) {
  auto old = SelectObject(dc, menuFont());
  SIZE size{};
  GetTextExtentPoint32W(dc, usageLabels[2], (int)wcslen(usageLabels[2]), &size);
  labelWidth = size.cx;
  line = size.cy;
  // Sized for the widest reading, so the menu never needs to grow.
  GetTextExtentPoint32W(dc, L"Unavailable", 11, &size);
  valueWidth = size.cx;
  SelectObject(dc, old);
}
// Owns each tray menu. Windows sizes a menu by its owner's scaling, and a window made where the menu opens
// has that screen's current scaling, which the long-lived hidden tray window misses after a change.
LRESULT CALLBACK menuHostProc(HWND w, UINT msg, WPARAM a, LPARAM b) {
  if (msg == WM_MEASUREITEM || msg == WM_DRAWITEM)
    return SendMessage(controller, msg, a, b);
  return DefWindowProc(w, msg, a, b);
}
void menu(const POINT *anchor) {
  if (menuOpen)
    return;
  menuOpen = true;
  HMENU m = CreatePopupMenu();
  trayUsageAt = 0;
  refreshTrayUsage();
  // Drawn by Litely: Windows greys disabled items too faintly to read.
  AppendMenu(m, MF_OWNERDRAW | MF_DISABLED, UsageItem, nullptr);
  trayMenu = m;
  AppendMenu(m, MF_SEPARATOR, 0, nullptr);
  SetTimer(controller, UsageTick, 1000, nullptr);
  // Every item is drawn by Litely, at the menu's own scaling; Windows keeps an old font for its own items.
  auto item = [](HMENU into, UINT flags, UINT_PTR id, const wchar_t *label) {
    AppendMenuW(into, flags | MF_OWNERDRAW, id, label);
  };
  if (updates.step != UpdateIdle) {
    static std::wstring updateLabel;
    auto version = versionText(updates.found.version);
    bool busy = updates.step == UpdateDownloading || updates.step == UpdateInstalling;
    updateLabel = updates.step == UpdateDownloading
                      ? (updates.percent >= 0 ? L"Updating…  " + std::to_wstring(updates.percent) + L"%" : L"Updating…")
                  : updates.step == UpdateInstalling ? L"Installing update…"
                  : updates.step == UpdateFailed     ? L"Try updating again"
                  : canInstall()                     ? L"Update to Litely " + version
                                                     : L"Download Litely " + version + L"...";
    item(m, busy ? MF_GRAYED : MF_CHECKED, 12, updateLabel.c_str());
    AppendMenu(m, MF_SEPARATOR, 0, nullptr);
  }
  item(m, 0, 10, L"Open Litely");
  SetMenuDefaultItem(m, 10, FALSE);
  item(m, applyingPause ? MF_GRAYED : 0, 1, L"Choose video...");
  item(m, source.empty() || batteryOverride ? MF_GRAYED : 0, 2, paused ? L"Resume" : L"Pause on this frame");
  AppendMenu(m, MF_SEPARATOR, 0, nullptr);
  HMENU modes = CreatePopupMenu();
  item(modes, 0, SmoothResume, L"Smooth resume");
  item(modes, 0, MaximumSavings, L"Maximum savings");
  CheckMenuRadioItem(modes, SmoothResume, MaximumSavings,
                     maximumSavings ? MaximumSavings : SmoothResume,
                     MF_BYCOMMAND);
  item(m, MF_POPUP, reinterpret_cast<UINT_PTR>(modes), L"Performance");
  item(m, 0, 11, L"Settings...");
  item(m, 0, 3, L"Exit Litely");
  POINT p;
  if(anchor)p=*anchor;else GetCursorPos(&p);
  static ATOM hostClass = [] {
    WNDCLASS c{};
    c.lpfnWndProc = menuHostProc;
    c.hInstance = instance;
    c.lpszClassName = L"LitelyMenuHost";
    return RegisterClass(&c);
  }();
  HWND host = hostClass ? CreateWindowEx(WS_EX_TOOLWINDOW, L"LitelyMenuHost", L"", WS_POPUP, p.x, p.y, 1, 1,
                                         nullptr, nullptr, instance, nullptr)
                        : nullptr;
  HWND owner = host ? host : controller;
  menuDpi = GetDpiForWindow(owner);
  SetForegroundWindow(owner);
  // The native popup runs its own message loop until dismissal.
  SetTimer(controller, Draw, USER_TIMER_MINIMUM, nullptr);
  int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTBUTTON | (anchor ? TPM_BOTTOMALIGN : 0), p.x, p.y, 0,
                          owner, nullptr);
  if (host)
    DestroyWindow(host);
  KillTimer(controller, Draw);
  KillTimer(controller, UsageTick);
  menuDismissTime = GetTickCount();
  menuDismissed = true;
  menuOpen = false;
  DestroyMenu(m);
  PostMessage(controller, WM_NULL, 0, 0);
  if (id == 10 || id == 11)
    openLibrary(id == 11);
  else if (id == 1)
    selectFile();
  else if (id == 2)
    toggle();
  else if (id == 3)
    DestroyWindow(controller);
  else if (id == SmoothResume || id == MaximumSavings)
    SendMessage(controller, WM_COMMAND, id, 0);
  else if (id == 12)
    updatePrimary();
}
void failed(HRESULT h, bool retry = true) {
  freezePending = false;
  CancelWaitableTimer(ticks);
  // A driver update or GPU reset takes the device away; a new one usually works a moment later.
  // While a driver installs, making the new device can fail too, so failures before its first frame are retried.
  // A minute of playback makes a new loss a fresh incident; a GPU that resets right after each restart gives up after 5.
  if (presented && GetTickCount64() - firstFrameAt > 60000)
    recoveries = 0;
  bool lost = h == DXGI_ERROR_DEVICE_REMOVED || h == DXGI_ERROR_DEVICE_RESET ||
              (device && FAILED(device->GetDeviceRemovedReason())) || (recoveries && !presented);
  if (retry && !probe && sourceMissing()) {
    closePlayer();
    return;
  }
  if (retry && lost && !probe && recoveries < 5) {
    ++recoveries;
    recovering = true;
    closePlayer();
    SetTimer(controller, Recover, 2000, nullptr);
    status(L"Litely - restarting playback");
    return;
  }
  paused = true;
  closePlayer();
  wchar_t msg[256];
  swprintf_s(msg,
             L"Playback stopped (0x%08X).",
             unsigned(h));
  if (probe) {
    report << msg << std::endl;
    PostQuitMessage(1);
  } else {
    status(L"Litely - playback stopped");
    MessageBox(controller, msg, L"Litely", MB_OK | MB_ICONERROR);
  }
}
void playbackTick() {
  if (!ready || paused || (covered && !freezePending && !posterPending))
    return;
  bool preparing = posterPending;
  auto prev = frames;
  draw();
  if (batteryOverride && ready && presented && !applyingPause) freeze(false);
  else if (freezePending && frames != prev)
    freeze();
  else if (preparing && !posterPending && covered) {
    check(playerPause());
    CancelWaitableTimer(ticks);
    SetTimer(controller, Unload, 2000, nullptr);
  }
}
LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM a, LPARAM b) {
  try {
    if (taskbarRestart && msg == taskbarRestart) {
      Shell_NotifyIcon(NIM_ADD, &icon);
      layoutDirty = true;
      visibility();
      return 0;
    }
    switch (msg) {
    case WM_COMMAND:
      if (a == 10 || a == 11) {
        openLibrary(a == 11);
        return 0;
      }
      if (a == 2) {
        toggle();
        return 0;
      }
      if (a == SmoothResume || a == MaximumSavings) {
        bool selected = a == MaximumSavings;
        if (maximumSavings != selected) {
          if (!WritePrivateProfileStringW(L"wallpaper", L"maximumSavings",
                                          selected ? L"1" : L"0",
                                          (folder / L"settings.ini").c_str()))
            throw HRESULT_FROM_WIN32(GetLastError());
          maximumSavings = selected;
          if (parked && maximumSavings && !applyingPause && !closeWithStill())
            closePlayer();
        }
        return 0;
      }
      break;
    case SourceChecked:
      sourceChecking = false;
      if (a && (sourceGone || sourcePending)) {
        sourceGone = sourcePending = false;
        preparePoster(!paused);
        updateBatteryCopy();
        visibility();
      } else if (sourcePending) {
        sourcePending = false;
        sourceGone = true;
        visibility();
      }
      return 0;
    case UpdateEvent:
      updateMessage(a, b);
      return 0;
    case PosterApplied:
      pauseWorker.join();
      applyingPause = false;
      if (paused && presented && playerOpen() && !probe) {
        // The video fades out once Windows shows the same still underneath.
        saveState();
        status(L"Litely - paused");
        pauseFading = true;
        fadeWaitStart = GetTickCount64();
        explorerReadyAt = 0;
        SetTimer(w, FadeWait, 30, nullptr);
      } else if (paused)
        finishPause();
      else if ((closeAfterStill || maximumSavings || batteryOverride || locked || screenOff) &&
               presented && desktopShowing()) {
        // Part of the desktop still shows, so the player fades onto the new still like a manual pause.
        pauseFading = true;
        fadeWaitStart = GetTickCount64();
        explorerReadyAt = 0;
        SetTimer(w, FadeWait, 30, nullptr);
        // Window changes during the apply were skipped; an uncovered desktop stops the fade at once.
        visibility();
      } else
        finishCovered();
      check(static_cast<HRESULT>(a));
      if (resumeAfterPause) {
        resumeAfterPause = false;
        toggle();
      }
      return 0;
    case Tray: {
      DWORD time = static_cast<DWORD>(GetMessageTime());
      if (menuOpen ||
          (menuDismissed && static_cast<LONG>(time - menuDismissTime) <= 0))
        return 0;
      menuDismissed = false;
      if (b == WM_RBUTTONUP || b == WM_LBUTTONUP)
        menu();
      return 0;
    }
    case Visibility:
      if (!SetTimer(w, Inspect, 80, nullptr))
        inspectQueued = false;
      return 0;
    case WM_DISPLAYCHANGE:
      layoutDirty = true;
      SetTimer(w, Inspect, 100, nullptr);
      return 0;
    case WM_SETTINGCHANGE:
      if (a == SPI_SETWORKAREA)
        layoutDirty = true;
      SetTimer(w, Inspect, 100, nullptr);
      return 0;
    case WM_WTSSESSION_CHANGE:
      if (a == WTS_SESSION_LOCK || a == WTS_SESSION_UNLOCK) {
        locked = a == WTS_SESSION_LOCK;
        visibility();
      }
      return 0;
    case TestPower:
      if (testPower < 0)
        return 0;
      testPower = a != 0;
      [[fallthrough]];
    case WM_POWERBROADCAST:
      if (a == PBT_POWERSETTINGCHANGE) {
        auto setting = reinterpret_cast<POWERBROADCAST_SETTING *>(b);
        if (setting->PowerSetting == GUID_ENERGY_SAVER_STATUS && setting->DataLength >= sizeof(DWORD))
          energySaver = *reinterpret_cast<DWORD *>(setting->Data) != ENERGY_SAVER_OFF;
      }
      updateBattery();
      updateBatteryCopy();
      updatePlayFile();
      if (msg == TestPower)
        return 0;
      if (a == PBT_POWERSETTINGCHANGE) {
        auto p = reinterpret_cast<POWERBROADCAST_SETTING *>(b);
        if (p->PowerSetting == GUID_CONSOLE_DISPLAY_STATE &&
            p->DataLength == 4) {
          screenOff = *(DWORD *)p->Data == 0;
          visibility();
        }
      }
      return TRUE;
    case Media:
      if (a != generation || !playerOpen())
        return 0;
      if (b == DirectFailed) {
        directFailedFor = playingFile;
        if (probe)
          report << L"direct decoder failed; falling back" << std::endl;
        closePlayer();
        if (!paused && !applyingPause)
          openPlayer();
        return 0;
      }
      if (b == LeanFailed) {
        if (!ready)
          leanFailedFor = source;
        closePlayer();
        if (!paused && !applyingPause)
          openPlayer();
        return 0;
      }
      if (b == LeanReady && ready) {
        if (leanWidth != width || leanHeight != height) {
          swapKept = false;
          closePlayer();
          openPlayer();
        } else {
          ComPtr<IDXGISwapChain3> color;
          check(chain.As(&color));
          check(color->SetColorSpace1(leanColorSpace));
          if (!leanPaused())
            startClock();
        }
        return 0;
      }
      if (b == MF_MEDIA_ENGINE_EVENT_ERROR) {
        ComPtr<IMFMediaError> e;
        engine->GetError(&e);
        throw(e ? e->GetExtendedErrorCode() : E_FAIL);
      }
      if (!ready) {
        if (leanActive) {
          try {
            if (GetEnvironmentVariableW(L"LITELY_TEST_NO_NV12", nullptr, 0))
              throw E_NOTIMPL;
            createOutput(leanWidth, leanHeight, true);
          } catch (HRESULT) {
            leanFailedFor = source;
            closePlayer();
            openPlayer();
            return 0;
          }
        } else
          setupOutput();
        ready = true;
        {
          ComPtr<IDXGIDevice> dx;
          ComPtr<IDXGIAdapter> adapter;
          DXGI_ADAPTER_DESC about{};
          if (SUCCEEDED(device.As(&dx)) && SUCCEEDED(dx->GetAdapter(&adapter)))
            adapter->GetDesc(&about);
          playbackPath = (directActive ? L"Lowest-memory decoder · " : leanActive ? L"Hardware decode, direct · " : L"Compatibility mode · ") + std::wstring(about.Description);
        }
        if (position > 0 && !leanActive) {
          seekStarted = GetTickCount64();
          check(engine->SetCurrentTime(position));
        }
        check(playerPlay());
        startClock();
        if (covered && !freezePending && !posterPending) {
          playerPause();
          CancelWaitableTimer(ticks);
          SetTimer(w, Unload, 2000, nullptr);
        }
      }
      return 0;
    case WM_MEASUREITEM: {
      auto item = reinterpret_cast<MEASUREITEMSTRUCT *>(b);
      if (item->CtlType == ODT_MENU && item->itemData) {
        auto label = reinterpret_cast<const wchar_t *>(item->itemData);
        HDC dc = GetDC(controller);
        auto old = SelectObject(dc, menuFont(true));
        SIZE size{};
        GetTextExtentPoint32W(dc, label, (int)wcslen(label), &size);
        SelectObject(dc, old);
        ReleaseDC(controller, dc);
        item->itemWidth = size.cx + MulDiv(24, menuDpi, 96);
        item->itemHeight = size.cy + MulDiv(5, menuDpi, 96);
        return TRUE;
      }
      if (item->CtlType != ODT_MENU || item->itemID != UsageItem)
        break;
      HDC dc = GetDC(controller);
      int labelWidth, valueWidth, line;
      usageMetrics(dc, labelWidth, valueWidth, line);
      ReleaseDC(controller, dc);
      item->itemWidth = labelWidth + line * 2 + valueWidth;
      item->itemHeight = line * 4 + line;
      return TRUE;
    }
    case WM_DRAWITEM: {
      auto item = reinterpret_cast<DRAWITEMSTRUCT *>(b);
      if (item->CtlType == ODT_MENU && item->itemData) {
        auto label = reinterpret_cast<const wchar_t *>(item->itemData);
        bool grey = item->itemState & (ODS_GRAYED | ODS_DISABLED), hot = (item->itemState & ODS_SELECTED) && !grey;
        FillRect(item->hDC, &item->rcItem, GetSysColorBrush(hot ? COLOR_HIGHLIGHT : COLOR_MENU));
        COLORREF ink = GetSysColor(grey ? COLOR_GRAYTEXT : hot ? COLOR_HIGHLIGHTTEXT : COLOR_MENUTEXT);
        int left = item->rcItem.left + menuTextLeft(menuDpi);
        if (item->itemState & ODS_CHECKED) {
          int r = MulDiv(3, menuDpi, 96), cx = item->rcItem.left + (left - item->rcItem.left) / 2,
              cy = (item->rcItem.top + item->rcItem.bottom) / 2;
          HBRUSH dot = CreateSolidBrush(ink);
          auto oldBrush = SelectObject(item->hDC, dot);
          auto oldPen = SelectObject(item->hDC, GetStockObject(NULL_PEN));
          Ellipse(item->hDC, cx - r, cy - r, cx + r + 1, cy + r + 1);
          SelectObject(item->hDC, oldPen);
          SelectObject(item->hDC, oldBrush);
          DeleteObject(dot);
        }
        auto old = SelectObject(item->hDC, menuFont((item->itemState & ODS_DEFAULT) || item->itemID == 12));
        SetBkMode(item->hDC, TRANSPARENT);
        SetTextColor(item->hDC, ink);
        RECT text{left, item->rcItem.top, item->rcItem.right, item->rcItem.bottom};
        DrawTextW(item->hDC, label, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        SelectObject(item->hDC, old);
        return TRUE;
      }
      if (item->CtlType != ODT_MENU || item->itemID != UsageItem)
        break;
      int labelWidth, valueWidth, line;
      usageMetrics(item->hDC, labelWidth, valueWidth, line);
      RECT box = item->rcItem;
      int boxWidth = box.right - box.left, boxHeight = box.bottom - box.top;
      // Drawn off-screen and copied once, so the per-second refresh doesn't flash.
      HDC dc = CreateCompatibleDC(item->hDC);
      HBITMAP canvas = CreateCompatibleBitmap(item->hDC, boxWidth, boxHeight);
      auto oldCanvas = SelectObject(dc, canvas);
      RECT fill{0, 0, boxWidth, boxHeight};
      FillRect(dc, &fill, GetSysColorBrush(COLOR_MENU));
      auto old = SelectObject(dc, menuFont());
      SetBkMode(dc, TRANSPARENT);
      UINT dpi = menuDpi;
      int left = menuTextLeft(dpi);
      int top = line / 2;
      // Says whose usage this is: with the Library closed, Litely is only playing the wallpaper.
      RECT heading{left, top, boxWidth, top + line};
      SelectObject(dc, menuFont(true));
      SetTextColor(dc, RGB(24, 24, 24));
      DrawTextW(dc, L"Wallpaper usage", -1, &heading, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX);
      SelectObject(dc, menuFont());
      top += line;
      for (int k = 0; k < 3; k++) {
        RECT label{left, top + line * k, left + labelWidth, top + line * (k + 1)};
        SetTextColor(dc, RGB(96, 96, 96));
        DrawTextW(dc, usageLabels[k], -1, &label, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX);
        RECT value{label.right + line, label.top, label.right + line + valueWidth, label.bottom};
        SetTextColor(dc, RGB(24, 24, 24));
        DrawTextW(dc, trayUsage[k].c_str(), -1, &value, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX);
      }
      BitBlt(item->hDC, box.left, box.top, boxWidth, boxHeight, dc, 0, 0, SRCCOPY);
      SelectObject(dc, old);
      SelectObject(dc, oldCanvas);
      DeleteObject(canvas);
      DeleteDC(dc);
      return TRUE;
    }
    case WM_TIMER:
      if (a == UsageTick && menuOpen) {
        refreshTrayUsage();
        RECT block;
        if (GetMenuItemRect(nullptr, trayMenu, 0, &block))
          EnumThreadWindows(GetCurrentThreadId(), [](HWND menuWindow, LPARAM area) -> BOOL {
            wchar_t name[16];
            if (GetClassNameW(menuWindow, name, 16) && !wcscmp(name, L"#32768")) {
              RECT r = *reinterpret_cast<RECT *>(area);
              MapWindowPoints(nullptr, menuWindow, reinterpret_cast<POINT *>(&r), 2);
              InvalidateRect(menuWindow, &r, FALSE);
            }
            return TRUE;
          }, reinterpret_cast<LPARAM>(&block));
      }
      if (a == Settled) {
        KillTimer(w, Settled);
        // Startup work (first frames, the still) isn't what Litely costs while it runs.
        if (!libraryWindow) {
          closedSince = GetTickCount64();
          closedCPU = cpuSeconds();
        }
      }
      if (a == Draw && menuOpen &&
          WaitForSingleObject(ticks, 0) == WAIT_OBJECT_0)
        playbackTick();
      if (a == 4 && probe && menuOpen) {
        KillTimer(w, 4);
        EndMenu();
      }
      if (a == UpdateTick)
        updateTick();
      if (a == TrayRetry) {
        static int tries = 0;
        if (Shell_NotifyIcon(NIM_ADD, &icon) || Shell_NotifyIcon(NIM_MODIFY, &icon) || ++tries >= 150)
          KillTimer(w, TrayRetry);
      }
      if (a == Recover) {
        KillTimer(w, Recover);
        recovering = false;
        visibility();
      }
      if (a == InstallWatch)
        watchInstaller();
      if (a == InstallStart) {
        KillTimer(w, InstallStart);
        if (updates.step == UpdateDownloading && updates.cancel) {
          updates.step = UpdateFound;
          refreshUpdateUi();
        } else if (updates.step == UpdateDownloading) {
          updates.step = UpdateInstalling;
          refreshUpdateUi();
          SetTimer(w, InstallStart, 900, nullptr);
        } else if (updates.step == UpdateInstalling)
          installUpdate();
      }
      if (a == Inspect) {
        KillTimer(w, Inspect);
        inspectQueued = false;
        visibility();
      }
      if (a == FadeWait) {
        ULONGLONG now = GetTickCount64();
        if (!explorerReadyAt && (skipPersonalization || explorerHasStill() || now - fadeWaitStart > 1500))
          explorerReadyAt = now;
        // Explorer paints its copy up to about 2 s after writing it; fading sooner reveals the previous still.
        if (explorerReadyAt && (skipPersonalization || now - explorerReadyAt >= 2000)) {
          KillTimer(w, FadeWait);
          setFade(true);
          SetTimer(w, FadeDone, 1050, nullptr);
        }
      }
      if (a == FadeDone) {
        KillTimer(w, FadeDone);
        pauseFading = false;
        if (paused)
          finishPause();
        else {
          // The fade only starts for a player that is closing, even if its reason ended meanwhile.
          closeAfterStill = true;
          finishCovered();
        }
      }
      if (a == Release) {
        KillTimer(w, Release);
        if (parked && covered && !applyingPause && !closeWithStill()) {
          closePlayer();
          if (!libraryWindow)
            trimMemory();
        }
      }
      if (a == Unload) {
        KillTimer(w, Unload);
        if (covered && !freezePending && !posterPending) {
          CancelWaitableTimer(ticks);
          // A kept player shows its paused frame itself, so window switches don't make Explorer re-encode a new still.
          if (presented && !maximumSavings && !batteryOverride && !locked && !screenOff) {
            stillStale = true;
            parkPlayer();
            saveState();
          } else if (presented)
            freeze(false);
          else {
            closePlayer();
            saveState();
          }
        }
      }
      return 0;
    case WM_ENDSESSION:
      // Windows ends the process after sign-out or shutdown without sending WM_DESTROY.
      if (a)
        saveState();
      return 0;
    case WM_DESTROY:
      CancelWaitableTimer(ticks);
      closePlayer();
      saveState();
      Shell_NotifyIcon(NIM_DELETE, &icon);
      PostQuitMessage(0);
      return 0;
    }
  } catch (HRESULT h) {
    failed(h);
  } catch (...) {
    failed(E_FAIL);
  }
  return DefWindowProc(w, msg, a, b);
}
int WINAPI wWinMain(HINSTANCE app, HINSTANCE, PWSTR, int) {
  instance = app;
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  int argc;
  auto argv = CommandLineToArgvW(GetCommandLine(), &argc);
  probe = argc == 4 && !wcscmp(argv[1], L"--probe");
  // Started by Windows at sign-in or reopened after a background update: stay in the tray. Any other launch opens the Library.
  bool startup = argc == 2 && !wcscmp(argv[1], L"--startup");
  // Relaunched by an update that was started from the Library: open it again.
  bool reopenLibrary = argc == 2 && !wcscmp(argv[1], L"--library");
  bool opened = argc == 2 && !startup && !reopenLibrary;
  // --convert source destination height cap(0|1) lowest(0|1) [shared block]: imports, the battery copy and tests; exits 0 when the copy was made, else the error.
  if (argc == 3 && !wcscmp(argv[1], L"--inspect-playback"))
    return smallerPlaybackCopy(argv[2]) ? 0 : 1;
  if ((argc == 7 || argc == 8) && !wcscmp(argv[1], L"--convert")) {
    Transcode copy;
    copy.source = argv[2];
    copy.destination = argv[3];
    copy.limit = _wtoi(argv[4]);
    copy.cap = _wtoi(argv[5]) != 0;
    copy.lowest = _wtoi(argv[6]) != 0;
    if (argc == 8)
      return convertShared(copy, argv[7]);
    return transcodeStart(copy, THREAD_PRIORITY_NORMAL) ? (transcodeStop(copy, false) ? int(copy.error) : 0) : 1;
  }
  if (argc == 2 && !wcscmp(argv[1], L"--restore-wallpaper")) {
    wchar_t base[MAX_PATH];
    if (!GetEnvironmentVariable(L"LOCALAPPDATA", base, MAX_PATH) || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
      return 1;
    folder = fs::path(base) / L"Litely";
    RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Wallpapers", 0,
                  KEY_QUERY_VALUE, &historyKey);
    return restoreWallpaper();
  }
  HANDLE singleton = nullptr;
  if (!probe) {
    singleton = CreateMutex(nullptr, FALSE, L"Local\\Litely.Tray");
    if (!singleton || GetLastError() == ERROR_ALREADY_EXISTS) {
      // Opened again from Start or a shortcut while it runs: show the running copy's Library.
      HWND running = startup ? nullptr : FindWindow(L"LitelyController", nullptr);
      if (running) {
        DWORD pid = 0;
        GetWindowThreadProcessId(running, &pid);
        AllowSetForegroundWindow(pid);
        PostMessage(running, WM_COMMAND, 10, 0);
      }
      return 0;
    }
  }
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
    return 1;

  int result = 0;
  try {
    if (probe) {
      source = argv[2];
      wchar_t startMs[16]{};
      if (GetEnvironmentVariableW(L"LITELY_PROBE_START_MS", startMs, 16))
        position = _wtoi(startMs) / 1000.0;
      report.open(argv[3]);
      snapshot = fs::path(argv[3]);
      snapshot += L".bmp";
    } else {
      wchar_t base[MAX_PATH];
      if (!GetEnvironmentVariable(L"LOCALAPPDATA", base, MAX_PATH))
        throw E_FAIL;
      folder = fs::path(base) / L"Litely";
      fs::create_directories(folder);
      historyChanged = CreateEvent(nullptr, FALSE, FALSE, nullptr);
      if (historyChanged &&
          RegOpenKeyExW(HKEY_CURRENT_USER,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Wallpapers",
                        0, KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_NOTIFY,
                        &historyKey))
        historyKey = nullptr;
      forgetPosterHistory();

      auto file = (folder / L"settings.ini").wstring();
      if (!fs::exists(file)) {
        std::ofstream ini(fs::path(file), std::ios::binary);
        ini.write("\xff\xfe", 2);
      }
      wchar_t path[32768], time[64];
      GetPrivateProfileString(L"wallpaper", L"file", L"", path, 32768,
                              file.c_str());
      GetPrivateProfileString(L"wallpaper", L"time", L"0", time, 64,
                              file.c_str());
      batteryFps = GetPrivateProfileIntW(L"wallpaper", L"batteryFps", 0,
                                         file.c_str()) != 0;
      batteryRule = GetPrivateProfileIntW(L"wallpaper", L"batteryRule", 0,
                                          file.c_str()) != 0;
      maximumSavings = GetPrivateProfileIntW(L"wallpaper", L"maximumSavings", 0,
                                             file.c_str()) != 0;
      wchar_t cover[16], *end;
      GetPrivateProfileString(L"wallpaper", L"coverPercent", L"", cover, 16, file.c_str());
      long coverRaw = wcstol(cover, &end, 10);
      coverPercent = end != cover && !*end ? clampCoverPercent(int(std::clamp(coverRaw, -1000L, 1000L))) : 100;
      position = _wtof(time);
      source = opened ? fs::path(argv[1]) : fs::path(path);
      paused = !opened &&
               GetPrivateProfileInt(L"wallpaper", L"paused", 0, file.c_str());
      if (opened)
        position = 0;
      // Checked off the UI thread once the tray is up: an offline network share takes about 20 seconds to answer.
      sourcePending = !source.empty();
      std::thread(sweepLeftovers, std::vector<fs::path>{source}).detach();
    }
    LocalFree(argv);
    WNDCLASS wc{};
    wc.hInstance = app;
    wc.hIcon = LoadIcon(app, MAKEINTRESOURCE(IDI_LITELY));
    wc.lpfnWndProc = DefWindowProc;
    wc.lpszClassName = L"LitelySurface";
    RegisterClass(&wc);
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"LitelyController";
    RegisterClass(&wc);
    controller = CreateWindow(wc.lpszClassName, L"Litely", WS_POPUP, 0, 0, 0, 0,
                              nullptr, nullptr, app, nullptr);
    if (!controller)
      throw E_HANDLE;
    SetTimer(controller, Settled, 10000, nullptr);
    ticks = CreateWaitableTimerEx(nullptr, nullptr, 0x2, TIMER_ALL_ACCESS);
    // Keeps frame presentation on time while Litely is a background process.
    DWORD task = 0;
    AvSetMmThreadCharacteristicsW(L"Playback", &task);
    if (!ticks)
      ticks = CreateWaitableTimer(nullptr, FALSE, nullptr);
    if (!ticks)
      throw E_FAIL;
    if (probe) {
      posterPending = true;
      memory(L"idle");
      EnumDisplayMonitors(nullptr, nullptr, collectMonitor, 0);
      openPlayer();
    } else {
      taskbarRestart = RegisterWindowMessage(L"TaskbarCreated");
      icon.hWnd = controller;
      icon.uID = 1;
      icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
      icon.uCallbackMessage = Tray;
      icon.hIcon = static_cast<HICON>(
          LoadImage(app, MAKEINTRESOURCE(IDI_LITELY), IMAGE_ICON,
                    GetSystemMetrics(SM_CXSMICON),
                    GetSystemMetrics(SM_CYSMICON), LR_SHARED));
      if (!icon.hIcon)
        throw HRESULT_FROM_WIN32(GetLastError());
      wcscpy_s(icon.szTip, L"Litely");
      // At sign-in the taskbar may not be ready yet, so keep trying instead of giving up.
      if (!Shell_NotifyIcon(NIM_ADD, &icon))
        SetTimer(controller, TrayRetry, 2000, nullptr);
      updateHooks();
      powerHook = RegisterPowerSettingNotification(
          controller, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
      acHook = RegisterPowerSettingNotification(
          controller, &GUID_ACDC_POWER_SOURCE, DEVICE_NOTIFY_WINDOW_HANDLE);
      saverHook = RegisterPowerSettingNotification(
          controller, &GUID_POWER_SAVING_STATUS, DEVICE_NOTIFY_WINDOW_HANDLE);
      energyHook = RegisterPowerSettingNotification(
          controller, &GUID_ENERGY_SAVER_STATUS, DEVICE_NOTIFY_WINDOW_HANDLE);
      updateBattery();
      WTSRegisterSessionNotification(controller, NOTIFY_FOR_THIS_SESSION);
      startUpdates();
      if (sourcePending)
        recheckSource();
      visibility();
      if (paused)
        status(L"Litely - paused");
      if (!startup)
        openLibrary();
    }
    MSG m;
    bool running = true;
    ULONGLONG start = GetTickCount64();
    unsigned phase = 0;
    ULONGLONG sampleStart = 0;
    double initialCPU = 0;
    unsigned firstFrames = 0;
    wchar_t secondsText[16]{};
    GetEnvironmentVariableW(L"LITELY_PROBE_SECONDS", secondsText, 16);
    const ULONGLONG sampleMs = 1000ull * std::max(4, _wtoi(secondsText));
    Clock::time_point pacingStart;
    while (running) {
      HANDLE waits[3] = {ticks};
      DWORD count = 1, historyAt = 0, copyAt = 0;
      if (historyKey)
        waits[historyAt = count++] = historyChanged;
      if (batteryCopyProcess)
        waits[copyAt = count++] = batteryCopyProcess;
      DWORD wait = MsgWaitForMultipleObjectsEx(
          count, waits, probe ? 100 : INFINITE, QS_ALLINPUT,
          MWMO_INPUTAVAILABLE);
      if (wait == WAIT_FAILED)
        throw HRESULT_FROM_WIN32(GetLastError());
      if (historyAt && wait == WAIT_OBJECT_0 + historyAt)
        forgetPosterHistory();
      if (copyAt && wait == WAIT_OBJECT_0 + copyAt) {
        try {
          finishBatteryCopy();
        } catch (HRESULT h) {
          failed(h);
        } catch (...) {
          failed(E_FAIL);
        }
      }
      if (wait == WAIT_OBJECT_0) {
        try {
          playbackTick();
        } catch (HRESULT h) {
          failed(h);
        } catch (...) {
          failed(E_FAIL);
        }
      }
      while (PeekMessage(&m, nullptr, 0, 0, PM_REMOVE)) {
        if (m.message == WM_QUIT) {
          result = (int)m.wParam;
          running = false;
          break;
        }
        bool library = libraryWindow && (m.hwnd == libraryWindow || IsChild(libraryWindow, m.hwnd));
        if (library)
          QueryThreadCycleTime(GetCurrentThread(), &libraryDispatchStart);
        if (!libraryWindow || !IsDialogMessage(libraryWindow, &m)) {
          TranslateMessage(&m);
          DispatchMessage(&m);
        }
        if (library) {
          countLibraryCycles();
          libraryDispatchStart = 0;
        }
      }
      if (probe && running) {
        if (phase == 0 && frames >= 5 && !sampleStart) {
          if (!phase) {
            auto before = frames;
            SetTimer(controller, 4, 650, nullptr);
            PostMessage(controller, Tray, 0, WM_RBUTTONUP);
            PostMessage(controller, Tray, 0, WM_LBUTTONUP);
            menu();
            if (paused || frames - before < 5)
              throw E_FAIL;
            report << L"frames during open tray menu " << frames - before
                   << std::endl;
          }
          sampleStart = GetTickCount64();
          pacingStart = Clock::now();
          if (GetEnvironmentVariableW(L"LITELY_PROBE_TRIM", nullptr, 0))
            trimMemory();
          initialCPU = cpuSeconds();
          firstFrames = frames;
          report << (directActive ? L"pipeline direct" : leanActive ? L"pipeline lean" : L"pipeline legacy") << std::endl;
          DXGI_ADAPTER_DESC gpu{};
          if (probeAdapter && SUCCEEDED(probeAdapter->GetDesc(&gpu)))
            report << L"adapter " << gpu.Description << std::endl;
          leanLate = leanRebased = 0;
          leanWorstLate = 0;
        }
        if (phase == 0 && sampleStart &&
            GetTickCount64() - sampleStart >= sampleMs) {
          report << L"pacing frames " << frames - firstFrames << L" expected "
                 << std::llround(millisecondsSince(pacingStart) / 1000 * frameRate)
                 << L" late " << leanLate << L" worst " << leanWorstLate << L" ms" << std::endl;
          report << L"clock re-bases " << leanRebased << std::endl;
          report << L"sample wall seconds "
                 << (GetTickCount64() - sampleStart) / 1000.0
                 << L" process CPU seconds " << cpuSeconds() - initialCPU
                 << L" frames " << frames - firstFrames << std::endl;
          report << L"frames " << frames << L" position "
                 << playerTime() << L" output " << width << L"x"
                 << height << std::endl;
          if (posterPending || !fs::exists(snapshot))
            throw E_FAIL;
          report << L"automatic backdrop ready before manual pause"
                 << std::endl;
          memory(L"playing");
          checkFrontBuffer = true;
          auto displayed = frames;
          for (int i = 0; i < 100 && frames == displayed; i++) {
            Sleep(2);
            draw();
          }
          checkFrontBuffer = false;
          if (frames == displayed)
            throw E_FAIL;
          auto readPixels = [&]() {
            std::ifstream in(snapshot, std::ios::binary);
            return std::vector<char>(std::istreambuf_iterator<char>(in), {});
          };
          auto reference = readPixels();
          freeze();
          if (reference.empty() || reference != readPixels())
            throw E_FAIL;
          report << L"paused pixels exactly match the last submitted frame"
                 << std::endl;
          if (GetEnvironmentVariableW(L"LITELY_PROBE_TOPMOST", nullptr, 0)) {
            Sleep(400);
            POINT centre{40 + LONG(width) / 2, 40 + LONG(height) / 2};
            DWORD owner = 0;
            GetWindowThreadProcessId(WindowFromPoint(centre), &owner);
            if (owner != GetCurrentProcessId())
              throw E_ACCESSDENIED;
            HDC screen = GetDC(nullptr), memoryDC = CreateCompatibleDC(screen);
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof info.bmiHeader;
            info.bmiHeader.biWidth = width;
            info.bmiHeader.biHeight = -LONG(height);
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            void *bits = nullptr;
            HBITMAP grab = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            HGDIOBJ previous = SelectObject(memoryDC, grab);
            BitBlt(memoryDC, 0, 0, width, height, screen, 40, 40, SRCCOPY);
            GdiFlush();
            BITMAPFILEHEADER header{};
            header.bfType = 0x4d42;
            header.bfOffBits = sizeof header + sizeof info.bmiHeader;
            header.bfSize = header.bfOffBits + width * height * 4;
            auto path = snapshot;
            std::ofstream out(path.replace_extension(L".screen.bmp"), std::ios::binary);
            out.write((char *)&header, sizeof header);
            out.write((char *)&info.bmiHeader, sizeof info.bmiHeader);
            out.write((char *)bits, width * height * 4);
            SelectObject(memoryDC, previous);
            DeleteObject(grab);
            DeleteDC(memoryDC);
            ReleaseDC(nullptr, screen);
          }
          memory(L"paused");
          if (!playerOpen() || !playerPaused() || !parked ||
              !fs::exists(snapshot))
            throw E_FAIL;
          report << L"paused: renderer ready, playback clock stopped"
                 << std::endl;
          firstFrames = frames;
          phase = 1;
          sampleStart = GetTickCount64();
          initialCPU = cpuSeconds();
        }
        if (phase == 1 && GetTickCount64() - sampleStart >= 1500) {
          memory(L"settled pause");
          report << L"pause CPU seconds " << cpuSeconds() - initialCPU
                 << std::endl;
          paused = false;
          if (frames != firstFrames)
            throw E_FAIL;
          probeResume = Clock::now();
          resumePlayer();
          report << L"synchronous resume setup ms "
                 << millisecondsSince(probeResume) << std::endl;
          phase = 2;
        }
        if (phase == 2 && frames >= firstFrames + 30) {
          report << L"resumed at " << playerTime() << std::endl;
          playerSeek(std::max(0.0, playerDuration() - 0.6));
          if (leanActive)
            report << L"seek decoder " << (directActive ? L"direct" : L"lean") << std::endl;
          phase = 3;
        }
        if (phase == 3 &&
            playerTime() > playerDuration() - 0.8)
          phase = 4;
        if (phase == 4 && playerTime() < 0.5) {
          report << L"loop restarted" << std::endl;
          running = false;
        }
        if (GetTickCount64() - start > 26000 + sampleMs)
          throw HRESULT_FROM_WIN32(WAIT_TIMEOUT);
      }
    }
  } catch (HRESULT h) {
    if (probe)
      report << L"failure " << std::hex << (unsigned)h << std::endl;
    else
      failed(h, false);
    result = 1;
  } catch (...) {
    if (probe)
      report << L"unexpected failure" << std::endl;
    else
      failed(E_FAIL, false);
    result = 1;
  }
  if (libraryWindow)
    DestroyWindow(libraryWindow);
  if (batteryCopyProcess)
    stopBatteryCopy(true);
  closePlayer();
  for (auto h : hooks)
    UnhookWinEvent(h);
  if (acHook)
    UnregisterPowerSettingNotification(acHook);
  if (saverHook)
    UnregisterPowerSettingNotification(saverHook);
  if (energyHook)
    UnregisterPowerSettingNotification(energyHook);
  if (powerHook)
    UnregisterPowerSettingNotification(powerHook);
  if (controller && IsWindow(controller))
    DestroyWindow(controller);
  if (pauseWorker.joinable())
    pauseWorker.join();
  if (ticks)
    CloseHandle(ticks);
  if (historyKey)
    RegCloseKey(historyKey);
  if (historyChanged)
    CloseHandle(historyChanged);
  if (mediaStarted)
    MFShutdown();
  CoUninitialize();
  if (singleton)
    CloseHandle(singleton);
  return result;
}
