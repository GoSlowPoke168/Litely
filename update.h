// Finds newer releases on GitHub and installs them with the release's small update installer.
#include <array>
#include <bcrypt.h>
#include <winhttp.h>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "winhttp.lib")

constexpr UINT UpdateEvent = WM_APP + 7;
constexpr WPARAM UpdateChecked = 1, UpdateProgress = 2, UpdateDownloaded = 3;
const wchar_t *const repoPage = L"https://github.com/GoSlowPoke168/Litely";
// Test hook: LITELY_TEST_UPDATE_URL replaces GitHub's latest-release address, and allows plain http.
const bool updateTesting = GetEnvironmentVariableW(L"LITELY_TEST_UPDATE_URL", nullptr, 0) != 0;
using Version = std::array<unsigned, 4>;
enum UpdateStep { UpdateIdle, UpdateFound, UpdateDownloading, UpdateInstalling, UpdateFailed };
struct UpdateInfo {
  Version version{};
  std::wstring page, installer;
  std::string digest, notes;
};
struct UpdateStatus {
  UpdateStep step = UpdateIdle;
  bool enabled = true, checking = false, checked = false, checkFailed = false, upToDate = false;
  __time64_t checkedAt = 0;
  UpdateInfo found;
  std::wstring problem;
  int percent = -1;
  std::atomic<bool> cancel{false};
} updates;
struct UpdateCheck {
  HRESULT result = S_OK;
  UpdateInfo info;
};

Version ownVersion() {
  static Version version = [] {
    Version v{};
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr, exe, 32768);
    DWORD size = GetFileVersionInfoSizeW(exe, nullptr);
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO *fixed = nullptr;
    UINT length = 0;
    if (size && GetFileVersionInfoW(exe, 0, size, data.data()) &&
        VerQueryValueW(data.data(), L"\\", reinterpret_cast<void **>(&fixed), &length) && fixed)
      v = {HIWORD(fixed->dwProductVersionMS), LOWORD(fixed->dwProductVersionMS), HIWORD(fixed->dwProductVersionLS),
           LOWORD(fixed->dwProductVersionLS)};
    return v;
  }();
  return version;
}
std::wstring versionText(const Version &v) {
  auto text = std::to_wstring(v[0]) + L"." + std::to_wstring(v[1]) + L"." + std::to_wstring(v[2]);
  return v[3] ? text + L"." + std::to_wstring(v[3]) : text;
}
// A tag such as v1.2.3: up to four numbers.
bool parseVersion(const std::string &tag, Version &v) {
  v = {};
  size_t at = !tag.empty() && (tag[0] == 'v' || tag[0] == 'V') ? 1 : 0, part = 0;
  if (at == tag.size())
    return false;
  for (; at < tag.size(); at++) {
    char c = tag[at];
    if (c == '.' && part < 3)
      part++;
    else if (c >= '0' && c <= '9' && v[part] < 100000)
      v[part] = v[part] * 10 + (c - '0');
    else
      return false;
  }
  return true;
}

// Just enough JSON for GitHub's release description.
struct Json {
  enum Kind { None, Text, Number, Flag, List, Object } kind = None;
  std::string text;
  std::vector<std::pair<std::string, Json>> fields;
  std::vector<Json> items;
  const Json *get(const char *key) const {
    for (auto &field : fields)
      if (field.first == key)
        return &field.second;
    return nullptr;
  }
  std::string string(const char *key) const {
    auto value = get(key);
    return value && value->kind == Text ? value->text : std::string();
  }
};
struct JsonReader {
  const char *at, *end;
  void space() {
    while (at < end && (*at == ' ' || *at == '\n' || *at == '\r' || *at == '\t'))
      ++at;
  }
  bool word(const char *text) {
    size_t n = strlen(text);
    if (size_t(end - at) < n || memcmp(at, text, n))
      return false;
    at += n;
    return true;
  }
  bool string(std::string &out) {
    if (at == end || *at != '"')
      return false;
    for (++at; at < end; ++at) {
      if (*at == '"') {
        ++at;
        return true;
      }
      if (*at != '\\') {
        out += *at;
        continue;
      }
      if (++at == end)
        return false;
      // \u escapes become UTF-8, joining surrogate pairs; the release notes may hold any text.
      if (*at == 'u') {
        auto unit = [&](const char *p, unsigned &value) {
          value = 0;
          for (int k = 0; k < 4; k++) {
            char c = p[k];
            int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (digit < 0)
              return false;
            value = value * 16 + digit;
          }
          return true;
        };
        unsigned code = 0, low = 0;
        if (end - at < 5 || !unit(at + 1, code))
          return false;
        at += 4;
        if (code >= 0xD800 && code < 0xDC00 && end - at >= 7 && at[1] == '\\' && at[2] == 'u' && unit(at + 3, low) && low >= 0xDC00 && low < 0xE000) {
          code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
          at += 6;
        }
        if (code < 0x80)
          out += char(code);
        else if (code < 0x800)
          out += char(0xC0 | code >> 6), out += char(0x80 | (code & 63));
        else if (code < 0x10000)
          out += char(0xE0 | code >> 12), out += char(0x80 | (code >> 6 & 63)), out += char(0x80 | (code & 63));
        else
          out += char(0xF0 | code >> 18), out += char(0x80 | (code >> 12 & 63)), out += char(0x80 | (code >> 6 & 63)), out += char(0x80 | (code & 63));
      } else
        out += *at == 'n' ? '\n' : *at == 't' ? '\t' : *at == 'r' ? '\r' : *at == 'b' ? '\b' : *at == 'f' ? '\f' : *at;
    }
    return false;
  }
  bool value(Json &out, int depth) {
    space();
    if (at == end || depth > 32)
      return false;
    if (*at == '"') {
      out.kind = Json::Text;
      return string(out.text);
    }
    if (*at == '{' || *at == '[') {
      bool object = *at++ == '{';
      out.kind = object ? Json::Object : Json::List;
      space();
      if (at < end && *at == (object ? '}' : ']')) {
        ++at;
        return true;
      }
      for (;;) {
        std::string key;
        if (object) {
          space();
          if (!string(key))
            return false;
          space();
          if (at == end || *at++ != ':')
            return false;
        }
        Json item;
        if (!value(item, depth + 1))
          return false;
        if (object)
          out.fields.emplace_back(std::move(key), std::move(item));
        else
          out.items.push_back(std::move(item));
        space();
        if (at == end)
          return false;
        if (*at == (object ? '}' : ']')) {
          ++at;
          return true;
        }
        if (*at++ != ',')
          return false;
      }
    }
    if (word("true") || word("false")) {
      out.kind = Json::Flag;
      return true;
    }
    if (word("null"))
      return true;
    out.kind = Json::Number;
    while (at < end && *at && (isdigit((unsigned char)*at) || strchr("+-.eE", *at)))
      out.text += *at++;
    return !out.text.empty();
  }
};

struct Sha256 {
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  Sha256() {
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0)
      BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
  }
  ~Sha256() {
    if (hash)
      BCryptDestroyHash(hash);
    if (algorithm)
      BCryptCloseAlgorithmProvider(algorithm, 0);
  }
  void add(const BYTE *data, DWORD size) {
    if (hash)
      BCryptHashData(hash, const_cast<BYTE *>(data), size, 0);
  }
  std::string hex() {
    BYTE digest[32]{};
    if (!hash || BCryptFinishHash(hash, digest, 32, 0) < 0)
      return {};
    char text[65];
    for (int i = 0; i < 32; i++)
      sprintf_s(text + 2 * i, 3, "%02x", digest[i]);
    return text;
  }
};

// GETs a URL over HTTPS, following GitHub's redirect to its file host; sink takes each block and can stop the transfer.
HRESULT httpGet(const std::wstring &url, const wchar_t *accept,
                const std::function<bool(const BYTE *, DWORD, ULONGLONG)> &sink) {
  struct Handle {
    HINTERNET h;
    ~Handle() {
      if (h)
        WinHttpCloseHandle(h);
    }
  };
  wchar_t host[256]{}, path[2048]{}, extra[2048]{};
  URL_COMPONENTS parts{sizeof parts};
  parts.lpszHostName = host;
  parts.dwHostNameLength = 256;
  parts.lpszUrlPath = path;
  parts.dwUrlPathLength = 2048;
  parts.lpszExtraInfo = extra;
  parts.dwExtraInfoLength = 2048;
  if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts))
    return HRESULT_FROM_WIN32(GetLastError());
  bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
  if (!secure && !updateTesting)
    return E_ACCESSDENIED;
  Handle session{WinHttpOpen(L"Litely", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
  if (!session.h)
    session.h = WinHttpOpen(L"Litely", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
  if (!session.h)
    return HRESULT_FROM_WIN32(GetLastError());
  WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 30000);
  Handle connection{WinHttpConnect(session.h, host, parts.nPort, 0)};
  auto target = std::wstring(path) + extra;
  Handle request{connection.h ? WinHttpOpenRequest(connection.h, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                   WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0)
                              : nullptr};
  auto headers = L"Accept: " + std::wstring(accept);
  if (!request.h || !WinHttpSendRequest(request.h, headers.c_str(), DWORD(-1), nullptr, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.h, nullptr))
    return HRESULT_FROM_WIN32(GetLastError());
  DWORD code = 0, size = sizeof code;
  WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &size, nullptr);
  if (code != 200)
    return MAKE_HRESULT(SEVERITY_ERROR, FACILITY_HTTP, code);
  ULONGLONG total = 0;
  wchar_t length[32]{};
  size = sizeof length;
  if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, length, &size, nullptr))
    total = _wcstoui64(length, nullptr, 10);
  std::vector<BYTE> block(65536);
  for (;;) {
    DWORD got = 0;
    if (!WinHttpReadData(request.h, block.data(), DWORD(block.size()), &got))
      return HRESULT_FROM_WIN32(GetLastError());
    if (!got)
      return S_OK;
    if (!sink(block.data(), got, total))
      return E_ABORT;
  }
}

HRESULT readRelease(const std::string &body, UpdateInfo &info) {
  Json root;
  JsonReader reader{body.data(), body.data() + body.size()};
  if (!reader.value(root, 0) || root.kind != Json::Object)
    return E_INVALIDARG;
  auto tag = root.string("tag_name");
  if (!parseVersion(tag, info.version))
    return E_INVALIDARG;
  info.page = repoPage + std::wstring(L"/releases/tag/") + std::wstring(tag.begin(), tag.end());
  info.notes = root.string("body");
  auto assets = root.get("assets");
  for (size_t i = 0; assets && i < assets->items.size(); i++) {
    auto &asset = assets->items[i];
    if (asset.string("name") != "Litely-Update.exe")
      continue;
    auto url = asset.string("browser_download_url"), digest = asset.string("digest");
    info.installer = std::wstring(url.begin(), url.end());
    if (digest.size() == 71 && !digest.compare(0, 7, "sha256:"))
      info.digest = digest.substr(7);
  }
  return S_OK;
}

// An installed copy has Inno Setup's uninstaller beside it; a portable one can only be replaced by hand.
bool installedCopy() {
  wchar_t exe[32768];
  GetModuleFileNameW(nullptr, exe, 32768);
  return fs::exists(fs::path(exe).parent_path() / L"unins000.exe");
}
bool canInstall() { return installedCopy() && !updates.found.installer.empty() && updates.found.digest.size() == 64; }
fs::path updateFolder() {
  wchar_t temp[MAX_PATH + 1];
  return fs::path(GetTempPathW(MAX_PATH + 1, temp) ? temp : L".") / L"Litely-update";
}

void checkForUpdate() {
  if (updates.checking)
    return;
  updates.checking = true;
  std::thread([window = controller] {
    auto check = new UpdateCheck;
    wchar_t address[1024];
    std::wstring api = GetEnvironmentVariableW(L"LITELY_TEST_UPDATE_URL", address, 1024)
                           ? address
                           : L"https://api.github.com/repos/GoSlowPoke168/Litely/releases/latest";
    std::string body;
    check->result = httpGet(api, L"application/vnd.github+json", [&](const BYTE *data, DWORD size, ULONGLONG) {
      body.append(reinterpret_cast<const char *>(data), size);
      return body.size() < (4u << 20);
    });
    if (SUCCEEDED(check->result))
      check->result = readRelease(body, check->info);
    if (!PostMessage(window, UpdateEvent, UpdateChecked, reinterpret_cast<LPARAM>(check)))
      delete check;
  }).detach();
}

void downloadUpdate() {
  updates.step = UpdateDownloading;
  updates.percent = -1;
  updates.cancel = false;
  std::thread([window = controller, url = updates.found.installer, digest = updates.found.digest,
               target = updateFolder() / L"Litely-Update.exe"] {
    std::error_code ignored;
    fs::create_directories(target.parent_path(), ignored);
    HRESULT result = E_FAIL;
    {
      std::ofstream out(target, std::ios::binary | std::ios::trunc);
      Sha256 hash;
      ULONGLONG got = 0;
      int shown = -1;
      if (out)
        result = httpGet(url, L"application/octet-stream", [&](const BYTE *data, DWORD size, ULONGLONG total) {
          if (updates.cancel)
            return false;
          out.write(reinterpret_cast<const char *>(data), size);
          hash.add(data, size);
          got += size;
          int percent = total ? int(std::min<ULONGLONG>(100, got * 100 / total)) : -1;
          if (percent != shown)
            PostMessage(window, UpdateEvent, UpdateProgress, shown = percent);
          return out && got < (512ull << 20);
        });
      out.close();
      // The transfer also stops for a failed write or an oversized file, which are failures, not a cancel.
      if (result == E_ABORT && !updates.cancel)
        result = got >= (512ull << 20) ? HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE) : HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
      if (SUCCEEDED(result) && !out)
        result = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
      if (SUCCEEDED(result) && hash.hex() != digest)
        result = NTE_BAD_SIGNATURE;
    }
    if (FAILED(result))
      DeleteFileW(target.c_str());
    PostMessage(window, UpdateEvent, UpdateDownloaded, result);
  }).detach();
}
