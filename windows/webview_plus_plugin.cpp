#include "webview_plus_plugin.h"

#include <flutter/method_result_functions.h>
#include <flutter/standard_method_codec.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <cstdlib>
#include <limits>
#include <map>
#include <string>
#include <vector>

using flutter::EncodableList;
using flutter::EncodableMap;
using flutter::EncodableValue;
using flutter::MethodCall;
using flutter::MethodResult;

namespace webview_plus {

namespace {

// ADD THESE THREE HELPERS:
double GetDoubleValue(const EncodableValue& value) {
  if (auto d = std::get_if<double>(&value)) return *d;
  if (auto i = std::get_if<int32_t>(&value)) return static_cast<double>(*i);
  if (auto i64 = std::get_if<int64_t>(&value)) return static_cast<double>(*i64);
  return 0.0;
}

int64_t GetLongValue(const EncodableValue& value) {
  if (auto i64 = std::get_if<int64_t>(&value)) return *i64;
  if (auto i = std::get_if<int32_t>(&value)) return static_cast<int64_t>(*i);
  if (auto d = std::get_if<double>(&value)) return static_cast<int64_t>(*d);
  return 0;
}

std::wstring Utf8ToWide(const std::string& str) {
  if (str.empty()) return std::wstring();
  int size = MultiByteToWideChar(CP_UTF8, 0, str.data(),
                                  static_cast<int>(str.size()), nullptr, 0);
  std::wstring result(size, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()),
                       result.data(), size);
  return result;
}

std::string WideToUtf8(const std::wstring& str) {
  if (str.empty()) return std::string();
  int size = WideCharToMultiByte(CP_UTF8, 0, str.data(),
                                  static_cast<int>(str.size()), nullptr, 0,
                                  nullptr, nullptr);
  std::string result(size, '\0');
  WideCharToMultiByte(CP_UTF8, 0, str.data(), static_cast<int>(str.size()),
                       result.data(), size, nullptr, nullptr);
  return result;
}

std::string WideToUtf8(const wchar_t* str) {
  if (str == nullptr) return std::string();
  return WideToUtf8(std::wstring(str));
}

const EncodableValue* FindKey(const EncodableMap& map, const char* key) {
  auto it = map.find(EncodableValue(std::string(key)));
  return it == map.end() ? nullptr : &it->second;
}

bool GetBoolOr(const EncodableMap& map, const char* key, bool def) {
  const auto* v = FindKey(map, key);
  if (!v) return def;
  if (auto b = std::get_if<bool>(v)) return *b;
  return def;
}


// --- Utilitaires `onLoadResource` -------------------------------------------
std::string Base64Encode(const std::vector<uint8_t>& in) {
  static const char* kTable =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((in.size() + 2) / 3) * 4);
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    uint32_t n = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
    out += kTable[(n >> 18) & 63]; out += kTable[(n >> 12) & 63];
    out += kTable[(n >> 6) & 63];  out += kTable[n & 63];
  }
  if (i + 1 == in.size()) {
    uint32_t n = in[i] << 16;
    out += kTable[(n >> 18) & 63]; out += kTable[(n >> 12) & 63]; out += "==";
  } else if (i + 2 == in.size()) {
    uint32_t n = (in[i] << 16) | (in[i + 1] << 8);
    out += kTable[(n >> 18) & 63]; out += kTable[(n >> 12) & 63];
    out += kTable[(n >> 6) & 63];  out += '=';
  }
  return out;
}

std::vector<uint8_t> Base64Decode(const std::string& in) {
  std::vector<uint8_t> out;
  uint32_t buf = 0;
  int bits = 0;
  for (unsigned char c : in) {
    int v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+' || c == '-') v = 62;
    else if (c == '/' || c == '_') v = 63;
    else continue;  // '=' et espaces
    buf = (buf << 6) | v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((buf >> bits) & 0xFF));
    }
  }
  return out;
}

// `file:///C:/a%20b/c.png` -> `C:\a b\c.png` (chaîne vide si pas un file://).
std::wstring FileUriToPath(const std::wstring& uri) {
  if (uri.rfind(L"file:///", 0) != 0) return L"";
  std::string utf8 = WideToUtf8(uri.substr(8));
  size_t q = utf8.find_first_of("?#");
  if (q != std::string::npos) utf8.resize(q);
  std::string decoded;
  for (size_t i = 0; i < utf8.size(); ++i) {
    if (utf8[i] == '%' && i + 2 < utf8.size() + 0 && isxdigit((unsigned char)utf8[i + 1]) &&
        isxdigit((unsigned char)utf8[i + 2])) {
      decoded += static_cast<char>(std::stoi(utf8.substr(i + 1, 2), nullptr, 16));
      i += 2;
    } else {
      decoded += utf8[i];
    }
  }
  std::wstring path = Utf8ToWide(decoded);
  for (auto& c : path) if (c == L'/') c = L'\\';
  return path;
}

const wchar_t* MimeForExtension(const std::wstring& ext) {
  if (ext == L"jpg" || ext == L"jpeg") return L"image/jpeg";
  if (ext == L"png") return L"image/png";
  if (ext == L"gif") return L"image/gif";
  if (ext == L"webp") return L"image/webp";
  if (ext == L"svg") return L"image/svg+xml";
  if (ext == L"bmp") return L"image/bmp";
  if (ext == L"ico") return L"image/x-icon";
  return L"application/octet-stream";
}

// Convertit une couleur ARGB (telle qu'envoyée par Dart, `Color.toARGB32()`)
// en littéral CSS `rgba(...)`. Renvoie une chaîne vide si `key` est absent
// de `settings` (0 est une valeur ARGB valide - transparent noir - donc on
// ne peut pas s'en servir comme sentinelle "absent").
std::wstring ArgbToCssRgbaOr(const EncodableMap& settings, const char* key) {
  const auto* color = FindKey(settings, key);
  if (!color) return L"";

  int64_t argb = 0;
  if (auto v32 = std::get_if<int32_t>(color)) {
    argb = *v32;
  } else if (auto v64 = std::get_if<int64_t>(color)) {
    argb = *v64;
  } else {
    return L"";
  }

  int a = static_cast<int>((argb >> 24) & 0xFF);
  int r = static_cast<int>((argb >> 16) & 0xFF);
  int g = static_cast<int>((argb >> 8) & 0xFF);
  int b = static_cast<int>(argb & 0xFF);
  wchar_t buf[64];
  swprintf_s(buf, L"rgba(%d,%d,%d,%.3f)", r, g, b, a / 255.0);
  return buf;
}

// Traduit `WebviewSettings.initialUserScripts` (liste de `EncodableMap`
// côté Dart, voir `UserScript.toMap()`) en deux listes de scripts
// (`atDocumentStart` / `atDocumentEnd`), converties en UTF-16 pour
// l'injection WebView2.
void ParseUserScripts(const EncodableMap& settings,
                       std::vector<std::wstring>* out_start,
                       std::vector<std::wstring>* out_end) {
  out_start->clear();
  out_end->clear();
  const auto* raw = FindKey(settings, "initialUserScripts");
  const auto* list = raw ? std::get_if<EncodableList>(raw) : nullptr;
  if (!list) return;

  for (const auto& entry_value : *list) {
    const auto* entry = std::get_if<EncodableMap>(&entry_value);
    if (!entry) continue;

    const auto* source_value = FindKey(*entry, "source");
    const auto* source_str =
        source_value ? std::get_if<std::string>(source_value) : nullptr;
    if (!source_str) continue;

    bool is_end = false;
    if (const auto* timing = FindKey(*entry, "injectionTime")) {
      if (const auto* timing_str = std::get_if<std::string>(timing)) {
        is_end = (*timing_str == "atDocumentEnd");
      }
    }

    std::wstring source = Utf8ToWide(*source_str);
    (is_end ? out_end : out_start)->push_back(source);
  }
}

double GetFlutterScrollOffsetMultiplier() {
  constexpr UINT kDefaultLinesPerScroll = 3;
  UINT lines_per_scroll = kDefaultLinesPerScroll;
  SystemParametersInfo(SPI_GETWHEELSCROLLLINES, 0, &lines_per_scroll, 0);
  if (lines_per_scroll == 0 || lines_per_scroll == WHEEL_PAGESCROLL) {
    lines_per_scroll = kDefaultLinesPerScroll;
  }
  return static_cast<double>(lines_per_scroll) * 100.0 / 3.0;
}

class JsonParser {
 public:
  explicit JsonParser(const std::wstring& s) : s_(s), i_(0), n_(s.size()) {}

  EncodableValue Parse() {
    SkipWhitespace();
    return ParseValue();
  }

 private:
  const std::wstring& s_;
  size_t i_;
  size_t n_;

  void SkipWhitespace() {
    while (i_ < n_ && (s_[i_] == L' ' || s_[i_] == L'\t' || s_[i_] == L'\n' ||
                        s_[i_] == L'\r')) {
      ++i_;
    }
  }

  wchar_t Peek() { return i_ < n_ ? s_[i_] : L'\0'; }

  EncodableValue ParseValue() {
    SkipWhitespace();
    wchar_t c = Peek();
    if (c == L'{') return ParseObject();
    if (c == L'[') return ParseArray();
    if (c == L'"') return EncodableValue(WideToUtf8(ParseString()));
    if (c == L't' || c == L'f') return ParseBool();
    if (c == L'n') {
      i_ += 4;
      return EncodableValue();
    }
    return ParseNumber();
  }

  EncodableValue ParseObject() {
    EncodableMap map;
    ++i_;
    SkipWhitespace();
    if (Peek() == L'}') {
      ++i_;
      return EncodableValue(map);
    }
    while (i_ < n_) {
      SkipWhitespace();
      std::wstring key = ParseString();
      SkipWhitespace();
      if (Peek() == L':') ++i_;
      EncodableValue value = ParseValue();
      map.insert({EncodableValue(WideToUtf8(key)), value});
      SkipWhitespace();
      if (Peek() == L',') {
        ++i_;
        continue;
      }
      if (Peek() == L'}') {
        ++i_;
        break;
      }
      break;
    }
    return EncodableValue(map);
  }

  EncodableValue ParseArray() {
    EncodableList list;
    ++i_;
    SkipWhitespace();
    if (Peek() == L']') {
      ++i_;
      return EncodableValue(list);
    }
    while (i_ < n_) {
      list.push_back(ParseValue());
      SkipWhitespace();
      if (Peek() == L',') {
        ++i_;
        continue;
      }
      if (Peek() == L']') {
        ++i_;
        break;
      }
      break;
    }
    return EncodableValue(list);
  }

  std::wstring ParseString() {
    std::wstring out;
    if (Peek() != L'"') return out;
    ++i_;
    while (i_ < n_ && s_[i_] != L'"') {
      wchar_t c = s_[i_];
      if (c == L'\\' && i_ + 1 < n_) {
        wchar_t next = s_[i_ + 1];
        switch (next) {
          case L'"':
            out += L'"';
            i_ += 2;
            break;
          case L'\\':
            out += L'\\';
            i_ += 2;
            break;
          case L'/':
            out += L'/';
            i_ += 2;
            break;
          case L'b':
            out += L'\b';
            i_ += 2;
            break;
          case L'f':
            out += L'\f';
            i_ += 2;
            break;
          case L'n':
            out += L'\n';
            i_ += 2;
            break;
          case L'r':
            out += L'\r';
            i_ += 2;
            break;
          case L't':
            out += L'\t';
            i_ += 2;
            break;
          case L'u': {
            if (i_ + 5 < n_) {
              std::wstring hex = s_.substr(i_ + 2, 4);
              wchar_t code =
                  static_cast<wchar_t>(wcstol(hex.c_str(), nullptr, 16));
              out += code;
              i_ += 6;
            } else {
              i_ += 2;
            }
            break;
          }
          default:
            out += next;
            i_ += 2;
        }
      } else {
        out += c;
        ++i_;
      }
    }
    if (i_ < n_) ++i_;
    return out;
  }

  EncodableValue ParseBool() {
    if (s_.compare(i_, 4, L"true") == 0) {
      i_ += 4;
      return EncodableValue(true);
    }
    if (s_.compare(i_, 5, L"false") == 0) {
      i_ += 5;
      return EncodableValue(false);
    }
    ++i_;
    return EncodableValue(false);
  }

  EncodableValue ParseNumber() {
    size_t start = i_;
    bool is_double = false;
    if (Peek() == L'-' || Peek() == L'+') ++i_;
    while (i_ < n_ && (iswdigit(s_[i_]) || s_[i_] == L'.' || s_[i_] == L'e' ||
                       s_[i_] == L'E' || s_[i_] == L'+' || s_[i_] == L'-')) {
      if (s_[i_] == L'.' || s_[i_] == L'e' || s_[i_] == L'E') is_double = true;
      ++i_;
    }
    std::wstring num_str = s_.substr(start, i_ - start);
    if (num_str.empty()) return EncodableValue();
    if (is_double) {
      return EncodableValue(std::stod(num_str));
    }
    try {
      return EncodableValue(static_cast<int64_t>(std::stoll(num_str)));
    } catch (...) {
      return EncodableValue(std::stod(num_str));
    }
  }
};

std::unique_ptr<WebviewPlatform> g_platform;

// Cache des environnements WebView2, un par dossier de données utilisateur
// ("" = dossier par défaut). Créer l'environnement lance le processus
// navigateur (msedgewebview2.exe) : c'est l'essentiel du temps de démarrage
// de la première Webview (~0,5 à 1 s). Il est donc (1) démarré dès
// l'enregistrement du plugin (voir `RegisterWithRegistrar`), (2) partagé
// entre toutes les instances et (3) mutualisé quand plusieurs créations
// arrivent avant la fin de la première (`waiters`).
using EnvironmentCallback = std::function<void(
    Microsoft::WRL::ComPtr<ICoreWebView2Environment3>, const std::string&)>;

struct EnvironmentSlot {
  Microsoft::WRL::ComPtr<ICoreWebView2Environment3> env;
  bool creating = false;
  std::vector<EnvironmentCallback> waiters;
};
std::map<std::wstring, EnvironmentSlot> g_environments;

void FinishEnvironment(const std::wstring& key,
                       Microsoft::WRL::ComPtr<ICoreWebView2Environment3> env,
                       const std::string& error) {
  auto& slot = g_environments[key];
  slot.env = env;
  slot.creating = false;
  auto waiters = std::move(slot.waiters);
  slot.waiters.clear();
  for (auto& waiter : waiters) {
    waiter(env, error);
  }
}

void AcquireEnvironment(const std::wstring& user_data_dir,
                        EnvironmentCallback callback) {
  auto& slot = g_environments[user_data_dir];
  if (slot.env) {
    callback(slot.env, "");
    return;
  }
  slot.waiters.push_back(std::move(callback));
  if (slot.creating) return;
  slot.creating = true;

  const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
      nullptr, user_data_dir.empty() ? nullptr : user_data_dir.c_str(), nullptr,
      Microsoft::WRL::Callback<
          ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
          [user_data_dir](HRESULT result,
                          ICoreWebView2Environment* env) -> HRESULT {
            Microsoft::WRL::ComPtr<ICoreWebView2Environment3> env3;
            if (FAILED(result) || !env ||
                FAILED(env->QueryInterface(IID_PPV_ARGS(&env3))) || !env3) {
              FinishEnvironment(user_data_dir, nullptr,
                                "WebView2 environment creation failed "
                                "(is the WebView2 Runtime installed?)");
              return S_OK;
            }
            FinishEnvironment(user_data_dir, env3, "");
            return S_OK;
          })
          .Get());
  if (FAILED(hr)) {
    FinishEnvironment(user_data_dir, nullptr,
                      "CreateCoreWebView2EnvironmentWithOptions failed");
  }
}
bool g_message_window_class_registered = false;
WNDCLASSW g_message_window_class = {};
std::map<int64_t, std::unique_ptr<WebViewPlusInstance>> g_instances;

// Profil WebView2 par défaut, capturé dès qu'une première instance obtient
// son `ICoreWebView2` (voir `init_controller` dans `InitializeWebView2`) et
// conservé au-delà de la durée de vie de cette instance. Sert de socle à
// `WebviewCacheManager` (voir `plugins.noam.me/webview_plus_info` plus bas),
// qui n'a sinon aucun moyen d'obtenir un profil sans Webview déjà créée.
Microsoft::WRL::ComPtr<ICoreWebView2Profile2> g_default_profile;
// Cookies du même profil, pour `WebviewCookieManager`.
Microsoft::WRL::ComPtr<ICoreWebView2CookieManager> g_cookie_manager;
// Lectures/écritures de cookies en attente de la première WebView2.
std::vector<std::function<void()>> g_cookie_waiters;

void CaptureCookieManager(ICoreWebView2* webview) {
  if (g_cookie_manager || !webview) return;
  Microsoft::WRL::ComPtr<ICoreWebView2_2> webview2;
  if (SUCCEEDED(webview->QueryInterface(IID_PPV_ARGS(&webview2))) && webview2) {
    webview2->get_CookieManager(g_cookie_manager.GetAddressOf());
  }
}

// Sans gestionnaire (échec de création), les demandes répondent « aucun cookie ».
void FlushCookieWaiters() {
  auto waiters = std::move(g_cookie_waiters);
  g_cookie_waiters.clear();
  for (auto& waiter : waiters) waiter();
}

// Valeur mémorisée par `WebviewPlusController.setWebContentsDebuggingEnabled`
// (voir le canal `plugins.noam.me/webview_plus_info`), appliquée à toutes
// les instances déjà créées et à celles créées par la suite.
bool g_web_contents_debugging_enabled = true;

bool EnsurePlatform() {
  if (!g_platform) {
    g_platform = std::make_unique<WebviewPlatform>();
  }
  return g_platform && g_platform->IsSupported();
}

// Fenêtre factice invisible utilisée comme hôte du
// ICoreWebView2CompositionController. Elle DOIT être un enfant (WS_CHILD)
// de la vraie fenêtre top-level Flutter, et non un message-only window
// sous HWND_MESSAGE comme auparavant : un message-only window est
// totalement détaché de la hiérarchie de fenêtres réelle. Quand WebView2
// réagit à un clic en appelant en interne SetFocus() sur cette fenêtre,
// Windows désactivait alors la précédente fenêtre active — la vraie
// fenêtre Flutter — faute de lien de parenté entre les deux. En la
// rattachant comme enfant, un SetFocus() dessus reste "à l'intérieur" de
// la fenêtre Flutter du point de vue de Windows, qui ne la désactive
// plus.
HWND CreateMessageWindow(HWND parent) {
  if (!g_message_window_class_registered) {
    g_message_window_class.lpszClassName = L"WebViewPlusMessage";
    g_message_window_class.lpfnWndProc = &DefWindowProc;
    g_message_window_class.hInstance = GetModuleHandle(nullptr);
    RegisterClassW(&g_message_window_class);
    g_message_window_class_registered = true;
  }

  return CreateWindowExW(0, g_message_window_class.lpszClassName, L"",
                         WS_CHILD, 0, 0, 0, 0, parent, nullptr,
                         g_message_window_class.hInstance, nullptr);
}


// Contrôleur WebView2 de réserve : créé à l'avance (voir la méthode `prewarm`
// du canal `webview_plus_info`) avec son processus de rendu déjà démarré.
// La première Webview l'adopte au lieu d'en créer un (gain : plusieurs
// centaines de ms au premier affichage).
struct SpareController {
  std::wstring folder;
  HWND hwnd = nullptr;
  Microsoft::WRL::ComPtr<ICoreWebView2CompositionController> composition;
  bool creating = false;
  bool ready = false;
};
SpareController g_spare;
std::wstring g_last_prewarm_folder;
HWND g_last_prewarm_top = nullptr;

void CreateSpareController(HWND top_level, const std::wstring& folder);

// Reconstitue le contrôleur de réserve peu après son adoption, pour que la
// WebView SUIVANTE (et pas seulement la première) soit elle aussi instantanée.
// Léger délai : on laisse d'abord la WebView qui vient d'adopter finir son
// initialisation (injection des scripts, première navigation).
VOID CALLBACK RefillSpareTimerProc(HWND, UINT, UINT_PTR timer_id, DWORD) {
  KillTimer(nullptr, timer_id);
  if (g_last_prewarm_top && IsWindow(g_last_prewarm_top)) {
    CreateSpareController(g_last_prewarm_top, g_last_prewarm_folder);
  }
}

void ScheduleSpareRefill() {
  if (!g_last_prewarm_top) return;
  SetTimer(nullptr, 0, 350, RefillSpareTimerProc);
}

void CreateSpareController(HWND top_level, const std::wstring& folder) {
  if (!top_level || g_spare.creating || g_spare.ready) return;
  g_spare.creating = true;
  g_spare.folder = folder;
  AcquireEnvironment(folder, [top_level](
      Microsoft::WRL::ComPtr<ICoreWebView2Environment3> env,
      const std::string&) {
    auto abort_spare = []() {
      if (g_spare.hwnd) DestroyWindow(g_spare.hwnd);
      g_spare = SpareController();
      FlushCookieWaiters();
    };
    if (!env) { abort_spare(); return; }
    g_spare.hwnd = CreateMessageWindow(top_level);
    if (!g_spare.hwnd) { abort_spare(); return; }
    env->CreateCoreWebView2CompositionController(
        g_spare.hwnd,
        Microsoft::WRL::Callback<
            ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>(
            [abort_spare](HRESULT result,
                          ICoreWebView2CompositionController* c) -> HRESULT {
              if (FAILED(result) || !c) { abort_spare(); return S_OK; }
              g_spare.composition = c;
              Microsoft::WRL::ComPtr<ICoreWebView2Controller> ctrl;
              Microsoft::WRL::ComPtr<ICoreWebView2> wv;
              if (FAILED(g_spare.composition.As(&ctrl)) || !ctrl ||
                  FAILED(ctrl->get_CoreWebView2(&wv)) || !wv) {
                abort_spare();
                return S_OK;
              }
              CaptureCookieManager(wv.Get());
              FlushCookieWaiters();
              // Un script trivial force le démarrage du processus de rendu
              // SANS navigation (donc sans entrée parasite dans l'historique).
              wv->ExecuteScript(
                  L"0",
                  Microsoft::WRL::Callback<
                      ICoreWebView2ExecuteScriptCompletedHandler>(
                      [](HRESULT, LPCWSTR) -> HRESULT {
                        if (g_spare.composition) {
                          g_spare.ready = true;
                          g_spare.creating = false;
                        }
                        return S_OK;
                      })
                      .Get());
              return S_OK;
            })
            .Get());
  });
}

// Sous-classement de la vraie fenêtre top-level Flutter afin de détecter
// ses déplacements à l'écran (WM_MOVE / WM_WINDOWPOSCHANGED) et de
// prévenir chaque instance WebView2 en conséquence (voir
// WebViewPlusInstance::NotifyWindowMoved). Sans cela, le menu contextuel
// par défaut de WebView2 (et l'IME, etc.) est mal positionné en mode
// fenêtré, WebView2 n'ayant aucun autre moyen de connaître la position
// réelle de la fenêtre.
// Message posté depuis le thread de rendu (TextureBridge) vers le thread
// plateforme pour annoncer la taille réelle de la texture.
struct TextureSizeMessage {
  int64_t view_id;
  size_t width;
  size_t height;
};

UINT TextureSizeWindowMessage() {
  static const UINT msg = RegisterWindowMessageW(L"WebViewPlusTextureSize");
  return msg;
}

LRESULT CALLBACK WebViewPlusWindowSubclassProc(HWND hwnd, UINT msg,
                                                WPARAM wparam, LPARAM lparam,
                                                UINT_PTR subclass_id,
                                                DWORD_PTR ref_data) {
  if (msg == WM_MOVE || msg == WM_WINDOWPOSCHANGED) {
    for (auto& entry : g_instances) {
      entry.second->NotifyWindowMoved();
    }
  }
  // Boucle modale de déplacement/redimensionnement de la fenêtre : on sait
  // exactement quand l'utilisateur commence et finit de tirer le bord.
  if (msg == WM_ENTERSIZEMOVE) {
    for (auto& entry : g_instances) entry.second->BeginSizeMove();
  } else if (msg == WM_EXITSIZEMOVE) {
    for (auto& entry : g_instances) entry.second->EndSizeMove();
  }
  if (msg == TextureSizeWindowMessage()) {
    std::unique_ptr<TextureSizeMessage> m(
        reinterpret_cast<TextureSizeMessage*>(lparam));
    auto it = g_instances.find(m->view_id);
    if (it != g_instances.end()) {
      it->second->NotifyTextureSize(m->width, m->height);
    }
    return 0;
  }
  if (msg == WM_NCDESTROY) {
    RemoveWindowSubclass(hwnd, &WebViewPlusWindowSubclassProc, subclass_id);
  }
  return DefSubclassProc(hwnd, msg, wparam, lparam);
}

bool g_window_subclassed = false;

// Minuteries du redimensionnement fluide. `SetTimer(nullptr, ...)` : pas de
// fenêtre associée (le `message_hwnd_` d'une instance peut changer quand elle
// adopte le contrôleur de réserve) ; `DispatchMessage` appelle cette fonction,
// y compris pendant la boucle modale de redimensionnement de la fenêtre.
void CALLBACK ResizeTimerProc(HWND, UINT, UINT_PTR timer_id, DWORD) {
  for (auto& entry : g_instances) entry.second->OnResizeTimer(timer_id);
}

// Même stratégie que Linux (`linux/rendering/texture_bridge_linux.cc`).
// Chaque `put_Bounds` à une nouvelle taille = relayout + repeint complet de la
// page par WebView2, puis une nouvelle capture. Pendant un redimensionnement
// continu, Dart envoie une taille à chaque frame : tout appliquer = saccades.
//  - La texture est affichée à sa taille native, alignée en haut à gauche et
//    rognée (`_buildWindowsTexture` côté Dart) : des bornes PLUS GRANDES que
//    le widget sont donc invisibles au-delà.
//  - En live resize, on ne rétrécit pas à chaque frame, et on agrandit d'un
//    coup avec une marge (`kGrowSlackDip`) : plus de bande vide au bord.
//  - Relayout « exact » au plus toutes les `kLiveReflowMs`, puis un dernier à
//    la fin (`kSettleMs` sans mouvement, ou WM_EXITSIZEMOVE).
constexpr ULONGLONG kLiveResizeGapMs = 250;  // 2 changements < 250 ms = live
constexpr UINT kLiveReflowMs = 100;          // ~10 relayouts/s max en live
constexpr UINT kSettleMs = 140;              // fin du live resize
constexpr double kGrowSlackDip = 160.0;      // marge d'agrandissement (px logiques)

void EnsureWindowSubclassed(HWND top_level_hwnd) {
  if (g_window_subclassed || !top_level_hwnd) return;
  SetWindowSubclass(top_level_hwnd, &WebViewPlusWindowSubclassProc,
                     /*uIdSubclass=*/1, 0);
  g_window_subclassed = true;
}

}  // namespace

// NOTE: nécessite d'ajouter au header de la classe (`webview_plus_plugin.h`) :
//   flutter::EncodableMap initial_data_;
//   flutter::EncodableMap scrollbar_theme_;
//   std::wstring scrollbar_css_script_;
//   void SetScrollbarTheme(const flutter::EncodableMap& theme);
//   void ApplyScrollbarThemeLive();
//   std::wstring BuildScrollbarStyleScript() const;
WebViewPlusInstance::WebViewPlusInstance(
    flutter::PluginRegistrarWindows* registrar, WebviewPlatform* platform,
    HWND message_hwnd, int64_t view_id, const std::string& initial_url,
    const std::string& initial_asset, const std::string& initial_file,
    const flutter::EncodableMap& initial_settings,
    const std::string& user_data_folder,
    const flutter::EncodableMap& initial_data,
    const flutter::EncodableMap& scrollbar_theme,
    const std::string& initial_css,
    std::function<void(int64_t texture_id)> on_ready,
    std::function<void(const std::string&)> on_error)
    : message_hwnd_(message_hwnd),
      view_id_(view_id),
      initial_url_(initial_url),
      initial_asset_(initial_asset),
      initial_file_(initial_file),
      initial_settings_(initial_settings),
      user_data_folder_(user_data_folder),
      initial_data_(initial_data),
      scrollbar_theme_(scrollbar_theme),
      initial_css_(Utf8ToWide(initial_css)),
      on_ready_(std::move(on_ready)),
      on_error_(std::move(on_error)),
      registrar_(registrar),
      platform_(platform) {
  std::string channel_name = "webview_plus_" + std::to_string(view_id);
  channel_ = std::make_unique<flutter::MethodChannel<EncodableValue>>(
      registrar->messenger(), channel_name,
      &flutter::StandardMethodCodec::GetInstance());

  channel_->SetMethodCallHandler(
      [this](const MethodCall<EncodableValue>& call,
             std::unique_ptr<MethodResult<EncodableValue>> result) {
        const std::string& method = call.method_name();
        const auto* args = std::get_if<EncodableMap>(call.arguments());

        if (method == "getInitialNavigationFailed") {
          if (initial_navigation_failed_.has_value()) {
            result->Success(EncodableValue(initial_navigation_failed_.value()));
          } else {
            result->Success();
          }
        } else if (method == "loadUrl" && args) {
          auto it = args->find(EncodableValue("url"));
          if (it != args->end()) {
            LoadUrl(Utf8ToWide(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "loadFlutterAsset" && args) {
          auto it = args->find(EncodableValue("assetPath"));
          if (it != args->end()) {
            LoadFlutterAsset(std::get<std::string>(it->second));
          }
          result->Success();
        } else if (method == "loadFile" && args) {
          auto it = args->find(EncodableValue("filePath"));
          if (it != args->end()) {
            LoadFile(Utf8ToWide(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "loadHtmlString" && args) {
          auto it = args->find(EncodableValue("html"));
          if (it != args->end()) {
            LoadHtmlOrData(Utf8ToWide(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "loadData" && args) {
          auto it = args->find(EncodableValue("data"));
          if (it != args->end()) {
            LoadHtmlOrData(Utf8ToWide(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "evaluateJavascript" && args) {
          auto it = args->find(EncodableValue("code"));
          if (it != args->end()) {
            auto shared_result =
                std::make_shared<std::unique_ptr<MethodResult<EncodableValue>>>(
                    std::move(result));
            EvaluateJavaScript(
                Utf8ToWide(std::get<std::string>(it->second)),
                [shared_result](std::wstring value) {
                  (*shared_result)->Success(
                      WebViewPlusInstance::ParseJsonToEncodableValue(value));
                });
            return;
          }
          result->Success();
        } else if (method == "getHtml") {
          auto shared_result =
              std::make_shared<std::unique_ptr<MethodResult<EncodableValue>>>(
                  std::move(result));
          GetHtml([shared_result](std::wstring html) {
            (*shared_result)->Success(EncodableValue(WideToUtf8(html)));
          });
          return;
        } else if (method == "injectJsData" && args) {
          auto it = args->find(EncodableValue("jsData"));
          if (it != args->end()) {
            InjectJsData(Utf8ToWide(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "injectCssData" && args) {
          auto it = args->find(EncodableValue("cssData"));
          if (it != args->end()) {
            InjectCssData(Utf8ToWide(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "injectJavascriptFileFromUrl" && args) {
          auto it = args->find(EncodableValue("url"));
          if (it != args->end()) {
            InjectScriptFromUrl(Utf8ToWide(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "injectJavascriptFileFromAsset" && args) {
          auto it = args->find(EncodableValue("assetFilePath"));
          if (it != args->end()) {
            InjectScriptFromUrl(BuildAssetUrl(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "injectCSSFileFromUrl" && args) {
          auto it = args->find(EncodableValue("url"));
          if (it != args->end()) {
            InjectCssFromUrl(Utf8ToWide(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "injectCSSFileFromAsset" && args) {
          auto it = args->find(EncodableValue("assetFilePath"));
          if (it != args->end()) {
            InjectCssFromUrl(BuildAssetUrl(std::get<std::string>(it->second)));
          }
          result->Success();
        } else if (method == "setContextMenuItems") {
          const EncodableValue* list_value = args ? FindKey(*args, "items") : nullptr;
          if (const auto* list =
                  list_value ? std::get_if<EncodableList>(list_value) : nullptr) {
            SetContextMenuItems(*list);
          }
          result->Success();
        } else if (method == "ready" || method == "requestFocus") {
          // `ready` : pas de file d'attente d'événements côté Windows.
          // `requestFocus` : le focus est géré par le FocusNode Flutter.
          result->Success();
        } else if (method == "reload") {
          if (webview_) webview_->Reload();
          result->Success();
        } else if (method == "goBack") {
          if (webview_) webview_->GoBack();
          result->Success();
        } else if (method == "goForward") {
          if (webview_) webview_->GoForward();
          result->Success();
        } else if (method == "canGoBack") {
          BOOL can_go_back = FALSE;
          if (webview_) webview_->get_CanGoBack(&can_go_back);
          result->Success(EncodableValue(static_cast<bool>(can_go_back)));
        } else if (method == "canGoForward") {
          BOOL can_go_forward = FALSE;
          if (webview_) webview_->get_CanGoForward(&can_go_forward);
          result->Success(EncodableValue(static_cast<bool>(can_go_forward)));
        } else {
          result->NotImplemented();
        }
      });
}

WebViewPlusInstance::~WebViewPlusInstance() {
  *alive_ = false;
  if (notifications_channel_) {
    notifications_channel_->SetMethodCallHandler(nullptr);
    for (const auto& entry : notifications_) {
      entry.second.notification->remove_CloseRequested(entry.second.close_token);
    }
  }
  KillResizeTimers();
  if (texture_id_ >= 0) {
    registrar_->texture_registrar()->UnregisterTexture(texture_id_);
  }
  if (controller_) {
    controller_->Close();
  }
  if (message_hwnd_) {
    DestroyWindow(message_hwnd_);
  }
}

bool WebViewPlusInstance::CreateCompositionSurface() {
  auto compositor = platform_->compositor();
  if (!compositor) {
    return false;
  }

  Microsoft::WRL::ComPtr<ABI::Windows::UI::Composition::IContainerVisual> root;
  if (FAILED(compositor->CreateContainerVisual(root.GetAddressOf()))) {
    return false;
  }

  // Conversion sûre d'une interface COM à une autre via QueryInterface
  if (FAILED(root.As(&surface_visual_))) {
    return false;
  }

  surface_visual_->put_Size({1280, 720});
  surface_visual_->put_IsVisible(true);

  Microsoft::WRL::ComPtr<ABI::Windows::UI::Composition::IVisual> webview_visual;
  if (FAILED(compositor->CreateContainerVisual(
          reinterpret_cast<ABI::Windows::UI::Composition::IContainerVisual**>(
              webview_visual.GetAddressOf())))) {
    return false;
  }

  Microsoft::WRL::ComPtr<ABI::Windows::UI::Composition::IVisual2>
      webview_visual2;
  if (SUCCEEDED(webview_visual.As(&webview_visual2)) && webview_visual2) {
    webview_visual2->put_RelativeSizeAdjustment({1.0f, 1.0f});
  }

  Microsoft::WRL::ComPtr<ABI::Windows::UI::Composition::IVisualCollection>
      children;
  if (FAILED(root->get_Children(children.GetAddressOf()))) {
    return false;
  }
  children->InsertAtTop(webview_visual.Get());

  if (!composition_controller_) {
    return false;
  }

  Microsoft::WRL::ComPtr<ABI::Windows::UI::Composition::IVisual2>
      webview_visual_target;
  if (FAILED(webview_visual.As(&webview_visual_target)) ||
      !webview_visual_target) {
    return false;
  }

  composition_controller_->put_RootVisualTarget(webview_visual_target.Get());
  controller_->put_IsVisible(visible_ ? TRUE : FALSE);
  return true;
}

void WebViewPlusInstance::RegisterTexture() {
  if (!surface_visual_ || texture_id_ >= 0) {
    return;
  }

  texture_bridge_ = std::make_unique<TextureBridgeGpu>(
      platform_->graphics_context(), surface_visual_.Get());

  flutter_texture_ = std::make_unique<flutter::TextureVariant>(
      flutter::GpuSurfaceTexture(
          kFlutterDesktopGpuSurfaceTypeDxgiSharedHandle,
          [bridge = texture_bridge_.get()](
              size_t width, size_t height) -> const FlutterDesktopGpuSurfaceDescriptor* {
            return bridge->GetSurfaceDescriptor(width, height);
          }));

  texture_id_ =
      registrar_->texture_registrar()->RegisterTexture(flutter_texture_.get());
  // Taille réelle de la texture -> Dart (via le thread plateforme).
  if (registrar_->GetView()) {
    HWND top = registrar_->GetView()->GetNativeWindow();
    const int64_t id = view_id_;
    texture_bridge_->SetOnSurfaceSizeChanged([top, id](Size size) {
      auto* m = new TextureSizeMessage{id, size.width, size.height};
      if (!PostMessageW(top, TextureSizeWindowMessage(), 0,
                        reinterpret_cast<LPARAM>(m))) {
        delete m;
      }
    });
  }
  texture_bridge_->SetOnFrameAvailable([this]() {
    registrar_->texture_registrar()->MarkTextureFrameAvailable(texture_id_);
  });
}

void WebViewPlusInstance::InitializeWebView2() {
  auto on_failure = [this](const std::string& message) {
    if (on_error_) {
      on_error_(message);
    }
  };

  auto init_controller = [this, on_failure](
                             Microsoft::WRL::ComPtr<ICoreWebView2Environment3>
                                 env) {
    if (!env) {
      on_failure("WebView2 environment unavailable");
      return;
    }

    auto on_controller =
            [this, on_failure, alive = alive_](
                HRESULT result,
                ICoreWebView2CompositionController* controller) -> HRESULT {
              if (!*alive) {
                // Instance détruite pendant la création : on referme le
                // contrôleur orphelin plutôt que de le laisser fuir.
                Microsoft::WRL::ComPtr<ICoreWebView2Controller> orphan;
                if (controller &&
                    SUCCEEDED(controller->QueryInterface(IID_PPV_ARGS(&orphan)))) {
                  orphan->Close();
                }
                return S_OK;
              }
              if (FAILED(result) || controller == nullptr) {
                on_failure("CreateCoreWebView2CompositionController failed");
                return S_OK;
              }

              composition_controller_ = controller;
              if (FAILED(composition_controller_.As(&controller_)) ||
                  !controller_ ||
                  FAILED(controller_->get_CoreWebView2(webview_.GetAddressOf()))) {
                on_failure("CoreWebView2 controller unavailable");
                return S_OK;
              }

              // Capture le profil par défaut (voir `g_default_profile`) dès
              // la première instance qui en obtient un, pour le compte de
              // `WebviewCacheManager`.
              CaptureCookieManager(webview_.Get());
              FlushCookieWaiters();
              if (!g_default_profile) {
                Microsoft::WRL::ComPtr<ICoreWebView2_13> webview13;
                if (SUCCEEDED(webview_.As(&webview13)) && webview13) {
                  Microsoft::WRL::ComPtr<ICoreWebView2Profile> profile;
                  if (SUCCEEDED(webview13->get_Profile(&profile)) && profile) {
                    profile.As(&g_default_profile);
                  }
                }
              }
              // Applique la dernière valeur connue de
              // `setWebContentsDebuggingEnabled` à cette nouvelle instance.
              SetDevToolsEnabled(g_web_contents_debugging_enabled);

              COREWEBVIEW2_COLOR transparent{0, 0, 0, 0};
              controller_->put_DefaultBackgroundColor(transparent);

              controller_->put_BoundsMode(COREWEBVIEW2_BOUNDS_MODE_USE_RAW_PIXELS);
              controller_->put_ShouldDetectMonitorScaleChanges(FALSE);
              controller_->put_RasterizationScale(1.0);

              EventRegistrationToken accel_token;
              controller_->add_AcceleratorKeyPressed(
                  Microsoft::WRL::Callback<
                      ICoreWebView2AcceleratorKeyPressedEventHandler>(
                      [this](ICoreWebView2Controller* sender,
                             ICoreWebView2AcceleratorKeyPressedEventArgs* args)
                          -> HRESULT {
                        if (!disable_printing_) return S_OK;
                        COREWEBVIEW2_KEY_EVENT_KIND kind;
                        args->get_KeyEventKind(&kind);
                        if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN &&
                            kind !=
                                COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN) {
                          return S_OK;
                        }
                        UINT32 key = 0;
                        args->get_VirtualKey(&key);
                        // Ctrl+P déclenche l'impression native de
                        // WebView2 avant même que la page ne reçoive
                        // l'événement clavier : on l'intercepte donc ici,
                        // au niveau du contrôleur, plutôt qu'en JavaScript
                        // (voir aussi la surcharge de `window.print` dans
                        // `InjectBridgeScript`, qui couvre l'appel
                        // programmatique depuis la page).
                        if (key == 'P' &&
                            (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
                          args->put_Handled(TRUE);
                        }
                        return S_OK;
                      })
                      .Get(),
                  &accel_token);
              
              EventRegistrationToken focus_token;
              controller_->add_GotFocus(
                  Microsoft::WRL::Callback<ICoreWebView2FocusChangedEventHandler>(
                      [this](ICoreWebView2Controller* sender, IUnknown* args)
                          -> HRESULT {
                        channel_->InvokeMethod("onWindowFocus", nullptr);
                        return S_OK;
                      })
                      .Get(),
                  &focus_token);

              EventRegistrationToken blur_token;
              controller_->add_LostFocus(
                  Microsoft::WRL::Callback<ICoreWebView2FocusChangedEventHandler>(
                      [this](ICoreWebView2Controller* sender, IUnknown* args)
                          -> HRESULT {
                        channel_->InvokeMethod("onWindowBlur", nullptr);
                        return S_OK;
                      })
                      .Get(),
                  &blur_token);

              // En mode composition, WebView2 n'a pas de HWND visible sur
              // lequel poser lui-même le curseur système : c'est la
              // fenêtre Flutter qui doit le faire. On écoute donc les
              // changements de curseur voulus par la page et on les
              // transmet à Dart. add_CursorChanged/get_Cursor font partie
              // de l'interface stable ICoreWebView2CompositionController,
              // pas besoin de QueryInterface vers une variante.
              EventRegistrationToken cursor_token;
              composition_controller_->add_CursorChanged(
                  Microsoft::WRL::Callback<ICoreWebView2CursorChangedEventHandler>(
                      [this](ICoreWebView2CompositionController* sender,
                             IUnknown* args) -> HRESULT {
                        HCURSOR cursor = nullptr;
                        if (sender) {
                          sender->get_Cursor(&cursor);
                        }
                        channel_->InvokeMethod(
                            "onCursorChanged",
                            std::make_unique<EncodableValue>(CursorKindFromHandle(cursor)));
                        return S_OK;
                      })
                      .Get(),
                  &cursor_token);

              if (!CreateCompositionSurface()) {
                on_failure("Composition surface creation failed");
                return S_OK;
              }

              RegisterTexture();

              ApplySettings(initial_settings_);
              SetScrollbarTheme(scrollbar_theme_);
              SetupResourceInterception();
              SetupNotifications();
              SetupNotificationPermission();
              Microsoft::WRL::ComPtr<ICoreWebView2Settings> settings;
              if (SUCCEEDED(webview_->get_Settings(&settings))) {
                settings->get_AreDefaultScriptDialogsEnabled(&script_dialogs_enabled_);
              }
              SetVisible(visible_);

              EventRegistrationToken popup_token;
              webview_->add_NewWindowRequested(
                  Microsoft::WRL::Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                      [this](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) {
                        if (!visible_) args->put_Handled(TRUE);
                        return S_OK;
                      }).Get(), &popup_token);
              Microsoft::WRL::ComPtr<ICoreWebView2_18> external_navigation;
              if (SUCCEEDED(webview_.As(&external_navigation))) {
                EventRegistrationToken external_token;
                external_navigation->add_LaunchingExternalUriScheme(
                    Microsoft::WRL::Callback<ICoreWebView2LaunchingExternalUriSchemeEventHandler>(
                        [this](ICoreWebView2*, ICoreWebView2LaunchingExternalUriSchemeEventArgs* args) {
                          if (!visible_) args->put_Cancel(TRUE);
                          return S_OK;
                        }).Get(), &external_token);
              }

              EventRegistrationToken token;
              webview_->add_WebMessageReceived(
                  Microsoft::WRL::Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                      [this](ICoreWebView2* sender,
                             ICoreWebView2WebMessageReceivedEventArgs* args)
                          -> HRESULT {
                        LPWSTR message = nullptr;
                        args->TryGetWebMessageAsString(&message);
                        std::wstring raw = message ? message : L"";
                        if (message) CoTaskMemFree(message);
                        HandleWebMessage(raw);
                        return S_OK;
                      })
                      .Get(),
                  &token);

              webview_->add_NavigationStarting(
                  Microsoft::WRL::Callback<ICoreWebView2NavigationStartingEventHandler>(
                      [this](ICoreWebView2* sender,
                             ICoreWebView2NavigationStartingEventArgs* args)
                          -> HRESULT {
                        LPWSTR uri = nullptr;
                        args->get_Uri(&uri);
                        std::string url = WideToUtf8(uri);
                        if (uri) CoTaskMemFree(uri);

                        UINT64 navigation_id = 0;
                        const bool has_navigation_id =
                            SUCCEEDED(args->get_NavigationId(&navigation_id));
                        if (capture_initial_navigation_ && has_navigation_id &&
                            !url.empty() &&
                            (url != "about:blank" || url == initial_url_)) {
                          initial_navigation_id_ = navigation_id;
                          capture_initial_navigation_ = false;
                        } else if (has_navigation_id &&
                                   initial_navigation_id_.has_value() &&
                                   initial_navigation_id_.value() != navigation_id) {
                          // Never replay a load that a newer navigation replaced.
                          initial_navigation_id_.reset();
                          initial_navigation_failed_ = false;
                        }

                        // Preserve the redirect chain of a background load
                        // started before a widget could supply a policy callback.
                        // Without a callback, never cancel: replaying through
                        // Navigate() turns a form POST (sign-in) into a GET.
                        if (!intercept_navigation_ ||
                            is_navigating_internally_ ||
                            (has_navigation_id &&
                             initial_navigation_id_ == navigation_id)) {
                          is_navigating_internally_ = false;
                          channel_->InvokeMethod(
                              "onLoadStart",
                              std::make_unique<EncodableValue>(url));
                          return S_OK;
                        }

                        args->put_Cancel(TRUE);
                        channel_->InvokeMethod(
                            "onNavigationRequest",
                            std::make_unique<EncodableValue>(url),
                            std::make_unique<
                                flutter::MethodResultFunctions<EncodableValue>>(
                                [this, url](const EncodableValue* r) {
                                  bool allow =
                                      r && std::holds_alternative<bool>(*r)
                                          ? std::get<bool>(*r)
                                          : true;
                                  if (allow && webview_) {
                                    is_navigating_internally_ = true;
                                    webview_->Navigate(Utf8ToWide(url).c_str());
                                  }
                                },
                                nullptr, nullptr));
                        return S_OK;
                      })
                      .Get(),
                  &token);

              webview_->add_NavigationCompleted(
                  Microsoft::WRL::Callback<ICoreWebView2NavigationCompletedEventHandler>(
                      [this](ICoreWebView2* sender,
                             ICoreWebView2NavigationCompletedEventArgs* args)
                          -> HRESULT {
                        BOOL success = TRUE;
                        args->get_IsSuccess(&success);
                        COREWEBVIEW2_WEB_ERROR_STATUS status =
                            COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
                        if (!success) args->get_WebErrorStatus(&status);
                        UINT64 navigation_id = 0;
                        if (initial_navigation_id_.has_value() &&
                            SUCCEEDED(args->get_NavigationId(&navigation_id)) &&
                            navigation_id == initial_navigation_id_.value()) {
                          initial_navigation_failed_ =
                              !success && status !=
                                  COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED;
                          initial_navigation_id_.reset();
                        }

                        LPWSTR uri = nullptr;
                        if (webview_) webview_->get_Source(&uri);
                        std::string url = uri ? WideToUtf8(uri) : std::string();
                        if (uri) CoTaskMemFree(uri);

                        if (success) {
                          channel_->InvokeMethod(
                              "onLoadStop",
                              std::make_unique<EncodableValue>(url));
                        } else {
                          EncodableMap error_map;
                          error_map[EncodableValue("url")] = EncodableValue(url);
                          error_map[EncodableValue("code")] =
                              EncodableValue(static_cast<int32_t>(status));
                          error_map[EncodableValue("description")] =
                              EncodableValue(std::string(
                                  "Erreur de navigation WebView2"));
                          channel_->InvokeMethod(
                              "onReceivedError",
                              std::make_unique<EncodableValue>(
                                  EncodableValue(error_map)));
                        }
                        return S_OK;
                      })
                      .Get(),
                  &token);

              webview_->add_ContentLoading(
                  Microsoft::WRL::Callback<ICoreWebView2ContentLoadingEventHandler>(
                      [this](ICoreWebView2* sender,
                             ICoreWebView2ContentLoadingEventArgs* args) {
                        BOOL is_error_page = TRUE;
                        if (FAILED(args->get_IsErrorPage(&is_error_page)) ||
                            is_error_page) return S_OK;

                        LPWSTR uri = nullptr;
                        sender->get_Source(&uri);
                        const std::string url = WideToUtf8(uri);
                        CoTaskMemFree(uri);
                        channel_->InvokeMethod(
                            "onContentLoading",
                            std::make_unique<EncodableValue>(url));
                        return S_OK;
                      }).Get(), &token);

              Microsoft::WRL::ComPtr<ICoreWebView2_2> webview2;
              if (SUCCEEDED(webview_.As(&webview2)) && webview2) {
                EventRegistrationToken dcl_token;
                webview2->add_DOMContentLoaded(
                    Microsoft::WRL::Callback<ICoreWebView2DOMContentLoadedEventHandler>(
                        [this](ICoreWebView2* sender,
                                ICoreWebView2DOMContentLoadedEventArgs* args)
                            -> HRESULT {
                          LPWSTR uri = nullptr;
                          if (webview_) webview_->get_Source(&uri);
                          std::string url = uri ? WideToUtf8(uri) : std::string();
                          if (uri) CoTaskMemFree(uri);

                          channel_->InvokeMethod(
                              "onDOMContentLoaded",
                              std::make_unique<EncodableValue>(url));
                          return S_OK;
                        })
                        .Get(),
                    &dcl_token);
              }

              Microsoft::WRL::ComPtr<ICoreWebView2_11> webview11;
              if (SUCCEEDED(webview_.As(&webview11)) && webview11) {
                EventRegistrationToken cm_token;
                webview11->add_ContextMenuRequested(
                    Microsoft::WRL::Callback<
                        ICoreWebView2ContextMenuRequestedEventHandler>(
                        [this](ICoreWebView2* sender,
                               ICoreWebView2ContextMenuRequestedEventArgs* args)
                            -> HRESULT {
                          if (disable_context_menu_) {
                            args->put_Handled(TRUE);
                            return S_OK;
                          }

                          Microsoft::WRL::ComPtr<ICoreWebView2ContextMenuTarget>
                              target;
                          args->get_ContextMenuTarget(&target);
                          if (disable_long_press_links_ && target) {
                            BOOL has_link = FALSE;
                            target->get_HasLinkUri(&has_link);
                            if (has_link) {
                              args->put_Handled(TRUE);
                              return S_OK;
                            }
                          }

                          CustomizeContextMenu(args);
                          return S_OK;
                        })
                        .Get(),
                    &cm_token);
              }

              InjectBridgeScript();

              if (!initial_asset_.empty()) {
                LoadFlutterAsset(initial_asset_);
              } else if (!initial_file_.empty()) {
                LoadFile(Utf8ToWide(initial_file_));
              } else if (!initial_url_.empty()) {
                is_navigating_internally_ = true;
                capture_initial_navigation_ = !visible_;
                const HRESULT navigation_result =
                    webview_->Navigate(Utf8ToWide(initial_url_).c_str());
                if (FAILED(navigation_result)) {
                  is_navigating_internally_ = false;
                  if (capture_initial_navigation_) {
                    capture_initial_navigation_ = false;
                    initial_navigation_failed_ = true;
                  }
                }
              } else if (!initial_data_.empty()) {
                // ⚠️ WebView2 ne propose pas d'équivalent à
                // `loadDataWithBaseURL`/`loadHTMLString(baseURL:)` : le
                // `baseUrl` de `WebviewInitialData` est ignoré ici (voir la
                // documentation Dart de `WebviewInitialData.baseUrl`).
                const auto* data = FindKey(initial_data_, "data");
                if (const auto* data_str = data ? std::get_if<std::string>(data) : nullptr) {
                  LoadHtmlOrData(Utf8ToWide(*data_str));
                }
              }

              if (on_ready_) {
                on_ready_(texture_id_);
              }
              return S_OK;
            };

    // Adopte le contrôleur de réserve s'il est prêt pour ce dossier de
    // données (voir `CreateSpareController`).
    if (g_spare.ready && g_spare.composition &&
        g_spare.folder == Utf8ToWide(user_data_folder_)) {
      if (message_hwnd_) DestroyWindow(message_hwnd_);
      message_hwnd_ = g_spare.hwnd;
      auto adopted = g_spare.composition;
      g_spare = SpareController();
      ScheduleSpareRefill();
      on_controller(S_OK, adopted.Get());
      return;
    }

    env->CreateCoreWebView2CompositionController(
        message_hwnd_,
        Microsoft::WRL::Callback<
            ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>(
            on_controller)
            .Get());
  };

  AcquireEnvironment(
      Utf8ToWide(user_data_folder_),
      [this, alive = alive_, init_controller, on_failure](
          Microsoft::WRL::ComPtr<ICoreWebView2Environment3> env,
          const std::string& error) {
        if (!*alive) return;
        if (!env) {
          on_failure(error.empty() ? "WebView2 environment unavailable"
                                   : error);
          return;
        }
        environment_ = env;
        init_controller(env);
      });
}

void WebViewPlusInstance::SetHandleNotifications(bool enabled) {
  handle_notifications_ = enabled;
  SetupNotifications();
}

void WebViewPlusInstance::SetupNotifications() {
  if (!handle_notifications_ || !webview_ || notifications_channel_) return;
  Microsoft::WRL::ComPtr<ICoreWebView2_24> webview;
  if (FAILED(webview_.As(&webview))) return;

  notifications_channel_ =
      std::make_unique<flutter::MethodChannel<EncodableValue>>(
          registrar_->messenger(),
          "webview_plus_" + std::to_string(view_id_) + "/notifications",
          &flutter::StandardMethodCodec::GetInstance());
  notifications_channel_->SetMethodCallHandler(
      [this](const MethodCall<EncodableValue>& call,
             std::unique_ptr<MethodResult<EncodableValue>> result) {
        if (call.method_name() != "finishNotification") {
          result->NotImplemented();
          return;
        }
        const auto* args = std::get_if<EncodableMap>(call.arguments());
        const auto* id = args ? FindKey(*args, "id") : nullptr;
        if (!id) {
          result->Error("invalid_notification", "Expected a notification ID.");
          return;
        }
        FinishNotification(GetLongValue(*id), GetBoolOr(*args, "clicked", false));
        result->Success();
      });

  EventRegistrationToken token;
  webview->add_NotificationReceived(
      Microsoft::WRL::Callback<ICoreWebView2NotificationReceivedEventHandler>(
          [this](ICoreWebView2*, ICoreWebView2NotificationReceivedEventArgs* args) {
            return ReceiveNotification(args);
          }).Get(), &token);
}

HRESULT WebViewPlusInstance::ReceiveNotification(
    ICoreWebView2NotificationReceivedEventArgs* args) {
  if (!handle_notifications_) return S_OK;
  Microsoft::WRL::ComPtr<ICoreWebView2Notification> notification;
  if (FAILED(args->get_Notification(&notification)) || !notification) return S_OK;

  Microsoft::WRL::ComPtr<ICoreWebView2Deferral> deferral;
  if (FAILED(args->GetDeferral(&deferral)) || !deferral) return S_OK;

  const int64_t id = ++next_notification_id_;
  ActiveNotification active;
  active.notification = notification;
  const HRESULT subscribed = notification->add_CloseRequested(
      Microsoft::WRL::Callback<ICoreWebView2NotificationCloseRequestedEventHandler>(
          [this, id](ICoreWebView2Notification*, IUnknown*) -> HRESULT {
            RemoveNotification(id);
            return S_OK;
          }).Get(), &active.close_token);
  if (FAILED(subscribed)) {
    deferral->Complete();
    return S_OK;
  }
  notifications_.emplace(id, std::move(active));

  const auto read_string = [](auto* object, auto getter) {
    LPWSTR value = nullptr;
    (object->*getter)(&value);
    auto text = WideToUtf8(value ? value : L"");
    CoTaskMemFree(value);
    return EncodableValue(std::move(text));
  };
  const auto read_bool = [&notification](auto getter) {
    BOOL value = FALSE;
    (notification.Get()->*getter)(&value);
    return EncodableValue(value != FALSE);
  };
  using Notification = ICoreWebView2Notification;
  const EncodableMap data = {
      {EncodableValue("id"), EncodableValue(id)},
      {EncodableValue("origin"), read_string(args, &ICoreWebView2NotificationReceivedEventArgs::get_SenderOrigin)},
      {EncodableValue("title"), read_string(notification.Get(), &Notification::get_Title)},
      {EncodableValue("body"), read_string(notification.Get(), &Notification::get_Body)},
      {EncodableValue("tag"), read_string(notification.Get(), &Notification::get_Tag)},
      {EncodableValue("iconUri"), read_string(notification.Get(), &Notification::get_IconUri)},
      {EncodableValue("bodyImageUri"), read_string(notification.Get(), &Notification::get_BodyImageUri)},
      {EncodableValue("isSilent"), read_bool(&Notification::get_IsSilent)},
      {EncodableValue("requiresInteraction"), read_bool(&Notification::get_RequiresInteraction)},
      {EncodableValue("shouldRenotify"), read_bool(&Notification::get_ShouldRenotify)},
  };

  Microsoft::WRL::ComPtr<ICoreWebView2NotificationReceivedEventArgs> request(args);
  const auto complete = [this, alive = alive_, id, request, deferral](bool handled) {
    if (!*alive) {
      deferral->Complete();
      return;
    }
    if (handled) handled = SUCCEEDED(request->put_Handled(TRUE));
    deferral->Complete();

    auto entry = notifications_.find(id);
    if (entry == notifications_.end()) return;
    if (!handled || FAILED(entry->second.notification->ReportShown())) {
      RemoveNotification(id);
      return;
    }
    entry->second.shown = true;
    if (entry->second.early_click.has_value()) {
      FinishNotification(id, *entry->second.early_click);
    }
  };
  notifications_channel_->InvokeMethod(
      "notificationReceived", std::make_unique<EncodableValue>(data),
      std::make_unique<flutter::MethodResultFunctions<EncodableValue>>(
          [complete](const EncodableValue* result) {
            complete(result && std::get_if<bool>(result) && std::get<bool>(*result));
          },
          [complete](const std::string&, const std::string&, const EncodableValue*) {
            complete(false);
          },
          [complete]() { complete(false); }));
  return S_OK;
}

void WebViewPlusInstance::FinishNotification(int64_t id, bool clicked) {
  auto entry = notifications_.find(id);
  if (entry == notifications_.end()) return;
  auto& active = entry->second;
  if (!active.shown) {
    if (!active.early_click.has_value()) active.early_click = clicked;
    return;
  }
  const auto notification = active.notification;
  RemoveNotification(id);
  if (clicked) {
    notification->ReportClicked();
  } else {
    notification->ReportClosed();
  }
}

void WebViewPlusInstance::RemoveNotification(int64_t id) {
  auto entry = notifications_.extract(id);
  if (entry.empty()) return;
  auto& active = entry.mapped();
  active.notification->remove_CloseRequested(active.close_token);
  notifications_channel_->InvokeMethod(
      "notificationClosed", std::make_unique<EncodableValue>(id));
}

void WebViewPlusInstance::SetupNotificationPermission() {
  permission_channel_ =
      std::make_unique<flutter::MethodChannel<EncodableValue>>(
          registrar_->messenger(),
          "webview_plus_" + std::to_string(view_id_) + "/permissions",
          &flutter::StandardMethodCodec::GetInstance());

  EventRegistrationToken token;
  webview_->add_PermissionRequested(
      Microsoft::WRL::Callback<ICoreWebView2PermissionRequestedEventHandler>(
          [this, alive = alive_](ICoreWebView2*,
              ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
            if (!*alive) return S_OK;
            if (!visible_) {
              COREWEBVIEW2_PERMISSION_STATE state;
              Microsoft::WRL::ComPtr<ICoreWebView2PermissionRequestedEventArgs3> transient;
              if (SUCCEEDED(args->get_State(&state)) &&
                  state == COREWEBVIEW2_PERMISSION_STATE_DEFAULT &&
                  SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&transient))) &&
                  SUCCEEDED(transient->put_SavesInProfile(FALSE))) {
                args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
              }
              return S_OK;
            }
            COREWEBVIEW2_PERMISSION_KIND kind;
            if (!handle_notification_permission_ ||
                FAILED(args->get_PermissionKind(&kind)) ||
                kind != COREWEBVIEW2_PERMISSION_KIND_NOTIFICATIONS) {
              return S_OK;
            }
            LPWSTR uri = nullptr;
            if (FAILED(args->get_Uri(&uri)) || !uri) return S_OK;
            const auto origin = WideToUtf8(uri);
            CoTaskMemFree(uri);

            Microsoft::WRL::ComPtr<ICoreWebView2Deferral> deferral;
            if (FAILED(args->GetDeferral(&deferral)) || !deferral) return S_OK;
            Microsoft::WRL::ComPtr<ICoreWebView2PermissionRequestedEventArgs>
                request(args);
            permission_channel_->InvokeMethod(
                "notificationPermissionRequested",
                std::make_unique<EncodableValue>(origin),
                std::make_unique<flutter::MethodResultFunctions<EncodableValue>>(
                    [alive, request, deferral](const EncodableValue* result) {
                      const auto* allow = result ? std::get_if<bool>(result) : nullptr;
                      if (*alive && allow) {
                        request->put_State(*allow
                            ? COREWEBVIEW2_PERMISSION_STATE_ALLOW
                            : COREWEBVIEW2_PERMISSION_STATE_DENY);
                      }
                      deferral->Complete();
                    },
                    [deferral](const std::string&, const std::string&,
                               const EncodableValue*) { deferral->Complete(); },
                    [deferral]() { deferral->Complete(); }));
            return S_OK;
          }).Get(), &token);
}

void WebViewPlusInstance::SetupResourceInterception() {
  if (!intercept_resources_ || !webview_ || !environment_) return;

  intercepted_exts_.clear();
  if (const auto* raw = FindKey(initial_settings_, "interceptedResourceExtensions")) {
    if (const auto* list = std::get_if<EncodableList>(raw)) {
      for (const auto& entry : *list) {
        if (const auto* ext = std::get_if<std::string>(&entry)) {
          std::wstring wide = Utf8ToWide(*ext);
          std::transform(wide.begin(), wide.end(), wide.begin(), ::towlower);
          intercepted_exts_.push_back(wide);
        }
      }
    }
  }
  if (intercepted_exts_.empty()) return;

  webview_->AddWebResourceRequestedFilter(
      L"file:///*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);

  EventRegistrationToken token;
  webview_->add_WebResourceRequested(
      Microsoft::WRL::Callback<ICoreWebView2WebResourceRequestedEventHandler>(
          [this, alive = alive_](
              ICoreWebView2*,
              ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
            if (!*alive || !channel_) return S_OK;

            // Documents (page principale, iframes) : jamais interceptés.
            COREWEBVIEW2_WEB_RESOURCE_CONTEXT context;
            args->get_ResourceContext(&context);
            if (context == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT) {
              return S_OK;
            }

            Microsoft::WRL::ComPtr<ICoreWebView2WebResourceRequest> request;
            if (FAILED(args->get_Request(&request)) || !request) return S_OK;
            LPWSTR raw_method = nullptr;
            request->get_Method(&raw_method);
            std::wstring method = raw_method ? raw_method : L"";
            if (raw_method) CoTaskMemFree(raw_method);
            if (method != L"GET") return S_OK;

            LPWSTR raw_uri = nullptr;
            request->get_Uri(&raw_uri);
            std::wstring uri = raw_uri ? raw_uri : L"";
            if (raw_uri) CoTaskMemFree(raw_uri);

            std::wstring path = FileUriToPath(uri);
            if (path.empty()) return S_OK;
            size_t dot = path.find_last_of(L'.');
            if (dot == std::wstring::npos) return S_OK;
            std::wstring ext = path.substr(dot + 1);
            std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
            if (std::find(intercepted_exts_.begin(), intercepted_exts_.end(),
                          ext) == intercepted_exts_.end()) {
              return S_OK;
            }

            // Lecture du fichier d'origine.
            std::vector<uint8_t> original;
            {
              HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                                        FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
              if (file == INVALID_HANDLE_VALUE) return S_OK;
              LARGE_INTEGER size{};
              if (GetFileSizeEx(file, &size) && size.QuadPart > 0 &&
                  size.QuadPart < (256ll << 20)) {
                original.resize(static_cast<size_t>(size.QuadPart));
                DWORD read = 0;
                if (!ReadFile(file, original.data(),
                              static_cast<DWORD>(original.size()), &read,
                              nullptr) ||
                    read != original.size()) {
                  original.clear();
                }
              }
              CloseHandle(file);
            }
            if (original.empty()) return S_OK;

            // Réponse différée : Dart décide (`null` = ressource inchangée).
            Microsoft::WRL::ComPtr<ICoreWebView2Deferral> deferral;
            if (FAILED(args->GetDeferral(&deferral)) || !deferral) return S_OK;
            Microsoft::WRL::ComPtr<ICoreWebView2WebResourceRequestedEventArgs>
                args_ref(args);

            EncodableMap payload;
            payload[EncodableValue("url")] = EncodableValue(WideToUtf8(uri));
            payload[EncodableValue("data")] = EncodableValue(Base64Encode(original));

            auto result_handler =
                std::make_unique<flutter::MethodResultFunctions<EncodableValue>>(
                    // success
                    [this, alive, deferral, args_ref, ext](
                        const EncodableValue* value) {
                      if (*alive && environment_ && value) {
                        if (const auto* encoded = std::get_if<std::string>(value)) {
                          std::vector<uint8_t> bytes = Base64Decode(*encoded);
                          if (!bytes.empty()) {
                            HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
                            Microsoft::WRL::ComPtr<IStream> stream;
                            if (mem) {
                              void* dst = GlobalLock(mem);
                              if (dst) {
                                memcpy(dst, bytes.data(), bytes.size());
                                GlobalUnlock(mem);
                              }
                              if (!dst || FAILED(CreateStreamOnHGlobal(mem, TRUE, &stream))) {
                                GlobalFree(mem);
                                stream.Reset();
                              }
                            }
                            if (stream) {
                              std::wstring headers =
                                  std::wstring(L"Content-Type: ") +
                                  MimeForExtension(ext) +
                                  L"\r\nAccess-Control-Allow-Origin: *";
                              Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> response;
                              if (SUCCEEDED(environment_->CreateWebResourceResponse(
                                      stream.Get(), 200, L"OK", headers.c_str(),
                                      &response)) && response) {
                                args_ref->put_Response(response.Get());
                              }
                            }
                          }
                        }
                      }
                      deferral->Complete();
                    },
                    // error
                    [deferral](const std::string&, const std::string&,
                               const EncodableValue*) { deferral->Complete(); },
                    // not implemented
                    [deferral]() { deferral->Complete(); });

            channel_->InvokeMethod(
                "onLoadResource",
                std::make_unique<EncodableValue>(std::move(payload)),
                std::move(result_handler));
            return S_OK;
          })
          .Get(),
      &token);
}

void WebViewPlusInstance::SetContextMenuItems(const EncodableList& items) {
  custom_menu_items_.clear();
  for (const auto& value : items) {
    const auto* entry = std::get_if<EncodableMap>(&value);
    if (!entry) continue;
    const auto* id = FindKey(*entry, "id");
    const auto* name = FindKey(*entry, "name");
    const auto* id_str = id ? std::get_if<std::string>(id) : nullptr;
    const auto* name_str = name ? std::get_if<std::string>(name) : nullptr;
    if (!id_str || !name_str) continue;

    CustomMenuItem item;
    item.id = *id_str;
    item.name = Utf8ToWide(*name_str);
    if (const auto* icon = FindKey(*entry, "icon")) {
      if (const auto* bytes = std::get_if<std::vector<uint8_t>>(icon)) {
        item.icon_png = *bytes;
      }
    }
    custom_menu_items_.push_back(std::move(item));
  }
}

void WebViewPlusInstance::CustomizeContextMenu(
    ICoreWebView2ContextMenuRequestedEventArgs* args) {
  Microsoft::WRL::ComPtr<ICoreWebView2ContextMenuItemCollection> items;
  if (FAILED(args->get_MenuItems(&items)) || !items) return;

  // 1) Retire les éléments par défaut désactivés (copy, cut, paste,
  //    selectAll : voir `DefaultContextMenuItem` côté Dart).
  if (!disabled_default_menu_items_.empty()) {
    UINT32 count = 0;
    items->get_Count(&count);
    for (UINT32 i = count; i > 0; --i) {
      Microsoft::WRL::ComPtr<ICoreWebView2ContextMenuItem> item;
      if (FAILED(items->GetValueAtIndex(i - 1, &item)) || !item) continue;
      LPWSTR raw_name = nullptr;
      if (FAILED(item->get_Name(&raw_name)) || !raw_name) continue;
      std::wstring name = raw_name;
      CoTaskMemFree(raw_name);
      std::transform(name.begin(), name.end(), name.begin(), ::towlower);
      if (std::find(disabled_default_menu_items_.begin(),
                    disabled_default_menu_items_.end(),
                    name) != disabled_default_menu_items_.end()) {
        items->RemoveValueAtIndex(i - 1);
      }
    }
  }

  if (custom_menu_items_.empty() || !environment_) return;
  Microsoft::WRL::ComPtr<ICoreWebView2Environment9> env9;
  if (FAILED(environment_.As(&env9)) || !env9) return;

  // Texte sélectionné au moment de l'ouverture du menu, renvoyé à Dart.
  std::wstring selection;
  Microsoft::WRL::ComPtr<ICoreWebView2ContextMenuTarget> target;
  if (SUCCEEDED(args->get_ContextMenuTarget(&target)) && target) {
    LPWSTR raw_selection = nullptr;
    if (SUCCEEDED(target->get_SelectionText(&raw_selection)) && raw_selection) {
      selection = raw_selection;
      CoTaskMemFree(raw_selection);
    }
  }

  // 2) Séparateur puis éléments personnalisés, en fin de menu.
  UINT32 count = 0;
  items->get_Count(&count);
  if (count > 0) {
    Microsoft::WRL::ComPtr<ICoreWebView2ContextMenuItem> separator;
    if (SUCCEEDED(env9->CreateContextMenuItem(
            L"", nullptr, COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_SEPARATOR,
            &separator)) &&
        separator) {
      items->InsertValueAtIndex(count++, separator.Get());
    }
  }

  for (const auto& custom : custom_menu_items_) {
    // Icône : flux mémoire contenant le PNG envoyé par Dart.
    Microsoft::WRL::ComPtr<IStream> icon_stream;
    if (!custom.icon_png.empty()) {
      HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, custom.icon_png.size());
      if (mem) {
        void* dst = GlobalLock(mem);
        if (dst) {
          memcpy(dst, custom.icon_png.data(), custom.icon_png.size());
          GlobalUnlock(mem);
          if (FAILED(CreateStreamOnHGlobal(mem, TRUE, &icon_stream))) {
            GlobalFree(mem);
            icon_stream.Reset();
          }
        } else {
          GlobalFree(mem);
        }
      }
    }

    Microsoft::WRL::ComPtr<ICoreWebView2ContextMenuItem> menu_item;
    if (FAILED(env9->CreateContextMenuItem(
            custom.name.c_str(), icon_stream.Get(),
            COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_COMMAND, &menu_item)) ||
        !menu_item) {
      continue;
    }

    EventRegistrationToken token;
    menu_item->add_CustomItemSelected(
        Microsoft::WRL::Callback<ICoreWebView2CustomItemSelectedEventHandler>(
            [this, alive = alive_, id = custom.id, selection](
                ICoreWebView2ContextMenuItem*, IUnknown*) -> HRESULT {
              if (!*alive || !channel_) return S_OK;
              EncodableMap payload;
              payload[EncodableValue("id")] = EncodableValue(id);
              payload[EncodableValue("text")] =
                  EncodableValue(WideToUtf8(selection));
              channel_->InvokeMethod(
                  "onContextMenuAction",
                  std::make_unique<EncodableValue>(std::move(payload)));
              return S_OK;
            })
            .Get(),
        &token);
    items->InsertValueAtIndex(count++, menu_item.Get());
  }
}

void WebViewPlusInstance::ApplySettings(const EncodableMap& settings) {
  if (!webview_) return;

  Microsoft::WRL::ComPtr<ICoreWebView2Settings> core_settings;
  webview_->get_Settings(&core_settings);
  if (!core_settings) return;

  core_settings->put_IsScriptEnabled(
      GetBoolOr(settings, "javaScriptEnabled", true) ? TRUE : FALSE);

  disable_context_menu_ = GetBoolOr(settings, "disableContextMenu", false);
  core_settings->put_AreDefaultContextMenusEnabled(
      disable_context_menu_ ? FALSE : TRUE);

  disable_long_press_links_ =
      GetBoolOr(settings, "disableLongPressContextMenuOnLinks", false);

  disabled_default_menu_items_.clear();
  if (const auto* raw = FindKey(settings, "disabledDefaultContextMenuItems")) {
    if (const auto* list = std::get_if<EncodableList>(raw)) {
      for (const auto& entry : *list) {
        if (const auto* name = std::get_if<std::string>(&entry)) {
          std::wstring wide = Utf8ToWide(*name);
          std::transform(wide.begin(), wide.end(), wide.begin(), ::towlower);
          disabled_default_menu_items_.push_back(wide);
        }
      }
    }
  }

  core_settings->put_AreDevToolsEnabled(
      GetBoolOr(settings, "isInspectable", false) ? TRUE : FALSE);

  core_settings->put_IsZoomControlEnabled(
      GetBoolOr(settings, "supportZoom", true) ? TRUE : FALSE);

  if (const auto* ua = FindKey(settings, "userAgent")) {
    if (auto ua_str = std::get_if<std::string>(ua)) {
      Microsoft::WRL::ComPtr<ICoreWebView2Settings2> settings2;
      if (SUCCEEDED(core_settings.As(&settings2)) && settings2) {
        settings2->put_UserAgent(Utf8ToWide(*ua_str).c_str());
      }
    }
  }

  if (GetBoolOr(settings, "transparentBackground", false) && controller_) {
    COREWEBVIEW2_COLOR transparent{0, 0, 0, 0};
    controller_->put_DefaultBackgroundColor(transparent);
  }

  selection_css_color_ = ArgbToCssRgbaOr(settings, "selectionHandleColor");
  selection_text_css_color_ = ArgbToCssRgbaOr(settings, "selectionHandleColor");

  disable_link_hover_preview_ =
      GetBoolOr(settings, "disableLinkHoverPreview", true);
  core_settings->put_IsStatusBarEnabled(disable_link_hover_preview_ ? FALSE
                                                                     : TRUE);

  disable_printing_ = GetBoolOr(settings, "disablePrinting", false);

  // `initialUserScripts` : voir `ParseUserScripts` (helpers ci-dessus) et
  // `InjectBridgeScript` (utilisation). `user_scripts_at_start_` /
  // `user_scripts_at_end_` doivent être déclarés côté header de la classe,
  // en `std::vector<std::wstring>`, au même titre que
  // `selection_css_color_`.
  ParseUserScripts(settings, &user_scripts_at_start_, &user_scripts_at_end_);
}

// Traduit une couleur ARGB (int32/int64) d'un `EncodableMap` en littéral CSS
// `rgba(...)`, avec une valeur de repli si absente.
namespace {
std::wstring ArgbFieldToCssRgba(const EncodableMap& map, const char* key,
                                const wchar_t* fallback) {
  const auto* v = FindKey(map, key);
  if (!v) return fallback;
  int64_t argb = 0;
  if (auto v32 = std::get_if<int32_t>(v)) {
    argb = *v32;
  } else if (auto v64 = std::get_if<int64_t>(v)) {
    argb = *v64;
  } else {
    return fallback;
  }
  int a = static_cast<int>((argb >> 24) & 0xFF);
  int r = static_cast<int>((argb >> 16) & 0xFF);
  int g = static_cast<int>((argb >> 8) & 0xFF);
  int b = static_cast<int>(argb & 0xFF);
  wchar_t buf[64];
  swprintf_s(buf, L"rgba(%d,%d,%d,%.3f)", r, g, b, a / 255.0);
  return buf;
}
}  // namespace

// Traduit `scrollbarTheme` (voir `WebviewWidget._resolveWindowsScrollbarTheme`
// côté Dart) en `scrollbar_css_script_`, un script auto-suffisant qui
// crée/met à jour une balise `<style>` dédiée. Réutilisé à la fois pour
// l'injection permanente (`InjectBridgeScript`, exécutée à chaque nouveau
// document) et pour la mise à jour à chaud (`ApplyScrollbarThemeLive`).
void WebViewPlusInstance::SetScrollbarTheme(const EncodableMap& theme) {
  scrollbar_theme_ = theme;

  std::wstring mode = L"light";
  if (const auto* m = FindKey(theme, "mode")) {
    if (auto s = std::get_if<std::string>(m)) mode = Utf8ToWide(*s);
  }

  std::wstring css;
  if (mode == L"hidden") {
    css =
        L"::-webkit-scrollbar{display:none;}"
        L"html{scrollbar-width:none;}";
  } else {
    double width = 12.0;
    if (const auto* w = FindKey(theme, "width")) width = GetDoubleValue(*w);

    std::wstring track = ArgbFieldToCssRgba(theme, "trackColor", L"#f0f0f0");
    std::wstring thumb = ArgbFieldToCssRgba(theme, "thumbColor", L"rgba(0,0,0,0.4)");
    std::wstring thumb_hover =
        ArgbFieldToCssRgba(theme, "thumbHoverColor", L"#757575");

    wchar_t width_buf[32];
    swprintf_s(width_buf, L"%.0f", width);

    css =
        L"::-webkit-scrollbar{width:" + std::wstring(width_buf) +
        L"px;height:" + std::wstring(width_buf) + L"px;}"
        L"::-webkit-scrollbar-track{background:" + track + L";}"
        L"::-webkit-scrollbar-thumb{background:" + thumb +
        L";border-radius:8px;}"
        L"::-webkit-scrollbar-thumb:hover{background:" + thumb_hover + L";}"
        L"html{scrollbar-width:auto;}";
  }

  scrollbar_css_script_ =
      L"(function(){"
      L"var el=document.getElementById('__fw_scrollbar_style');"
      L"if(!el){el=document.createElement('style');"
      L"el.id='__fw_scrollbar_style';"
      L"(document.head||document.documentElement).appendChild(el);}"
      L"el.innerHTML=" +
      (L"'" + css + L"';") + L"})();";
}

std::wstring WebViewPlusInstance::BuildScrollbarStyleScript() const {
  return scrollbar_css_script_;
}

// Applique immédiatement le thème courant sur le document déjà chargé (mise
// à jour à chaud, ex. changement de thème Flutter). L'injection "à chaque
// navigation" reste assurée par `InjectBridgeScript`
// (`AddScriptToExecuteOnDocumentCreated`, enregistrée une seule fois).
void WebViewPlusInstance::ApplyScrollbarThemeLive() {
  if (!webview_ || scrollbar_css_script_.empty()) return;
  webview_->ExecuteScript(scrollbar_css_script_.c_str(), nullptr);
}

void WebViewPlusInstance::InjectBridgeScript() {
  std::wstring css_block;
  if (!selection_css_color_.empty() || !selection_text_css_color_.empty()) {
    std::wstring background_rule = selection_css_color_.empty()
        ? L""
        : L"background:" + selection_css_color_ + L";";
    std::wstring color_rule = selection_text_css_color_.empty()
        ? L""
        : L"color:" + selection_text_css_color_ + L";";
    css_block =
        L"document.addEventListener('DOMContentLoaded', function(){"
        L"var st=document.createElement('style');"
        L"st.innerHTML='::selection{" +
        background_rule + color_rule +
        L"}';"
        L"(document.head||document.documentElement).appendChild(st);});";
  }

  std::wstring print_block;
  if (disable_printing_) {
    print_block = L"window.print=function(){};";
  }

  // `initialCss` (voir `WebviewWidget.initialCss` côté Dart) : réinjecté à
  // chaque navigation, au même titre que le CSS de sélection ci-dessus.
  std::wstring initial_css_block;
  if (!initial_css_.empty()) {
    initial_css_block =
        L"document.addEventListener('DOMContentLoaded', function(){"
        L"var ist=document.createElement('style');ist.id='__fw_initial_css';"
        L"ist.appendChild(document.createTextNode(\"" +
        EscapeJsonString(initial_css_) +
        L"\"));(document.head||document.documentElement).appendChild(ist);});";
  }

  // On englobe chaque script utilisateur dans un try-catch pour isoler les erreurs
  std::wstring start_user_scripts_block;
  for (const auto& source : user_scripts_at_start_) {
    start_user_scripts_block += L"try{(function(){" + source + L"})();}catch(e){console.error(e);}";
  }

  // Idem pour atDocumentEnd
  std::wstring end_user_scripts_block;
  for (const auto& source : user_scripts_at_end_) {
    end_user_scripts_block += L"try{(function(){" + source + L"})();}catch(e){console.error(e);}";
  }
  if (!end_user_scripts_block.empty()) {
    end_user_scripts_block =
        L"document.addEventListener('DOMContentLoaded', function(){" +
        end_user_scripts_block + L"});";
  }

  // On initialise d'abord l'API webview_plus, et SEULEMENT APRÈS on lance les scripts utilisateurs
  std::wstring script =
      L"(function(){"
      L"if(!window.webview_plus){" // Initialisation sécurisée du bridge
      L"var __fwCbId=0;var __fwCallbacks={};"
      L"window.webview_plus={"
      L"callHandler:function(handlerName){"
      L"var args=Array.prototype.slice.call(arguments,1);"
      L"var id='cb'+(__fwCbId++);"
      L"return new Promise(function(resolve,reject){"
      L"__fwCallbacks[id]={resolve:resolve,reject:reject};"
      L"window.chrome.webview.postMessage('__FW_HANDLER__:'+handlerName+':'+id+':'+JSON.stringify(args));"
      L"});},"
      L"_resolveCallback:function(id,result){var cb=__fwCallbacks[id];if(cb){cb.resolve(result);delete __fwCallbacks[id];}},"
      L"_rejectCallback:function(id,error){var cb=__fwCallbacks[id];if(cb){cb.reject(error);delete __fwCallbacks[id];}}"
      L"};"
      L"window.WebViewPlusChannel={postMessage:function(msg){window.chrome.webview.postMessage(msg);}};"
      L"}"
      + css_block + initial_css_block + print_block + scrollbar_css_script_ +
      start_user_scripts_block + // Lancés en sécurité après la création du bridge
      end_user_scripts_block +
      L"})();";

  if (webview_) {
    webview_->AddScriptToExecuteOnDocumentCreated(script.c_str(), nullptr);
  }
}

void WebViewPlusInstance::HandleWebMessage(const std::wstring& raw) {
  const std::wstring prefix = L"__FW_HANDLER__:";
  if (raw.rfind(prefix, 0) == 0) {
    std::wstring rest = raw.substr(prefix.size());
    size_t p1 = rest.find(L':');
    if (p1 == std::wstring::npos) return;
    std::wstring handler_name = rest.substr(0, p1);

    size_t p2 = rest.find(L':', p1 + 1);
    if (p2 == std::wstring::npos) return;
    std::wstring callback_id = rest.substr(p1 + 1, p2 - p1 - 1);
    std::wstring args_json = rest.substr(p2 + 1);

    EncodableMap payload;
    payload[EncodableValue(std::string("handlerName"))] =
        EncodableValue(WideToUtf8(handler_name));
    payload[EncodableValue(std::string("args"))] =
        EncodableValue(WideToUtf8(args_json));

    channel_->InvokeMethod(
        "onJavaScriptHandler",
        std::make_unique<EncodableValue>(EncodableValue(payload)),
        std::make_unique<flutter::MethodResultFunctions<EncodableValue>>(
            [this, callback_id](const EncodableValue* r) {
              std::wstring json =
                  r ? EncodableValueToJsonLiteral(*r) : L"null";
              std::wstring script =
                  L"window.webview_plus && window.webview_plus._resolveCallback('" +
                  callback_id + L"', " + json + L");";
              if (webview_) webview_->ExecuteScript(script.c_str(), nullptr);
            },
            [this, callback_id](const std::string& error_code,
                                 const std::string& error_message,
                                 const EncodableValue* error_details) {
              std::wstring json = EncodableValueToJsonLiteral(
                  EncodableValue(error_message.empty() ? error_code
                                                        : error_message));
              std::wstring script =
                  L"window.webview_plus && window.webview_plus._rejectCallback('" +
                  callback_id + L"', " + json + L");";
              if (webview_) webview_->ExecuteScript(script.c_str(), nullptr);
            },
            nullptr));
    return;
  }

  channel_->InvokeMethod("onMessageReceived",
                          std::make_unique<EncodableValue>(WideToUtf8(raw)));
}

std::wstring WebViewPlusInstance::EscapeJsonString(const std::wstring& s) {
  std::wstring out;
  out.reserve(s.size() + 8);
  for (wchar_t c : s) {
    switch (c) {
      case L'"':
        out += L"\\\"";
        break;
      case L'\\':
        out += L"\\\\";
        break;
      case L'\n':
        out += L"\\n";
        break;
      case L'\r':
        out += L"\\r";
        break;
      case L'\t':
        out += L"\\t";
        break;
      default:
        out += c;
    }
  }
  return out;
}

std::wstring WebViewPlusInstance::EncodableValueToJsonLiteral(
    const EncodableValue& value) {
  if (std::holds_alternative<std::monostate>(value)) return L"null";
  if (auto b = std::get_if<bool>(&value)) return *b ? L"true" : L"false";
  if (auto i = std::get_if<int32_t>(&value)) return std::to_wstring(*i);
  if (auto i64 = std::get_if<int64_t>(&value)) return std::to_wstring(*i64);
  if (auto d = std::get_if<double>(&value)) return std::to_wstring(*d);
  if (auto s = std::get_if<std::string>(&value)) {
    return L"\"" + EscapeJsonString(Utf8ToWide(*s)) + L"\"";
  }
  if (auto list = std::get_if<EncodableList>(&value)) {
    std::wstring out = L"[";
    for (size_t idx = 0; idx < list->size(); ++idx) {
      if (idx > 0) out += L",";
      out += EncodableValueToJsonLiteral((*list)[idx]);
    }
    out += L"]";
    return out;
  }
  if (auto map = std::get_if<EncodableMap>(&value)) {
    std::wstring out = L"{";
    bool first = true;
    for (const auto& kv : *map) {
      if (!first) out += L",";
      first = false;
      auto key = std::get_if<std::string>(&kv.first);
      out += L"\"" + EscapeJsonString(Utf8ToWide(key ? *key : std::string())) +
             L"\":";
      out += EncodableValueToJsonLiteral(kv.second);
    }
    out += L"}";
    return out;
  }
  return L"null";
}

std::wstring FormatHtml(const std::wstring& html) {
  std::wstring formatted;
  int indent_level = 0;
  bool in_tag = false;
  bool in_closing_tag = false;
  std::wstring current_token;

  auto append_indent = [&formatted](int level) {
    for (int i = 0; i < level; ++i) {
      formatted += L"  "; // 2 espaces pour l'indentation (tu peux mettre L"\t" si tu préfères)
    }
  };

  for (size_t i = 0; i < html.size(); ++i) {
    wchar_t c = html[i];

    if (c == L'<') {
      // Si on a accumulé du texte avant la balise, on l'ajoute en nettoyant les espaces inutiles
      if (!current_token.empty()) {
        // Simple trim rapide
        size_t first = current_token.find_first_not_of(L" \t\r\n ");
        if (first != std::wstring::npos) {
          size_t last = current_token.find_last_not_of(L" \t\r\n ");
          formatted += current_token.substr(first, (last - first + 1));
        }
        current_token.clear();
      }

      in_tag = true;
      if (i + 1 < html.size() && html[i + 1] == L'/') {
        in_closing_tag = true;
        indent_level = (std::max)(0, indent_level - 1);
      }
      
      if (formatted.empty() || formatted.back() != L'\n') {
        formatted += L"\n";
      }
      append_indent(indent_level);
      formatted += L"<";
    } 
    else if (c == L'>') {
      formatted += L">";
      in_tag = false;

      // Si ce n'était pas une balise auto-fermante (comme <img />, <br />) et pas une balise de fermeture
      bool is_self_closing = (i > 0 && html[i - 1] == L'/');
      if (!in_closing_tag && !is_self_closing) {
        indent_level++;
      }
      in_closing_tag = false;
      formatted += L"\n";
    } 
    else {
      if (in_tag) {
        formatted += c;
      } else {
        // On accumule le texte (les nœuds texte hors balises)
        current_token += c;
      }
    }
  }

  // Nettoyage final des sauts de ligne consécutifs vides
  std::wstring clean_result;
  bool last_was_newline = false;
  for (wchar_t c : formatted) {
    if (c == L'\n') {
      if (!last_was_newline) {
        clean_result += c;
        last_was_newline = true;
      }
    } else {
      clean_result += c;
      last_was_newline = false;
    }
  }

  return clean_result;
}

std::wstring WebViewPlusInstance::DecodeJsonStringResult(
  const std::wstring& raw) {
  if (raw.empty() || raw == L"null") return L"";
  std::wstring s = raw;
  if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
    s = s.substr(1, s.size() - 2);
  }
  std::wstring out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == L'\\' && i + 1 < s.size()) {
      wchar_t next = s[i + 1];
      switch (next) {
        case L'"':
          out += L'"';
          ++i;
          break;
        case L'\\':
          out += L'\\';
          ++i;
          break;
        case L'n':
          out += L'\n';
          ++i;
          break;
        case L'r':
          out += L'\r';
          ++i;
          break;
        case L't':
          out += L'\t';
          ++i;
          break;
        case L'u': { // <-- AJOUT DU SUPPORT UNICODE \uXXXX
          if (i + 5 < s.size()) {
            std::wstring hex = s.substr(i + 2, 4);
            wchar_t code =
                static_cast<wchar_t>(wcstol(hex.c_str(), nullptr, 16));
            out += code;
            i += 5; // Avance de 5 pour consommer 'u' + les 4 chiffres hexa
          } else {
            out += next;
            ++i;
          }
          break;
        }
        default:
          out += s[i];
      }
    } else {
      out += s[i];
    }
  }
  return out;
}

flutter::EncodableValue WebViewPlusInstance::ParseJsonToEncodableValue(
    const std::wstring& json) {
  if (json.empty()) return EncodableValue();
  JsonParser parser(json);
  return parser.Parse();
}

std::wstring WebViewPlusInstance::GetExecutableDir() {
  wchar_t path[MAX_PATH];
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring full(path);
  size_t pos = full.find_last_of(L"\\/");
  return pos == std::wstring::npos ? L"" : full.substr(0, pos);
}

std::wstring WebViewPlusInstance::BuildAssetUrl(
    const std::string& asset_path) {
  std::wstring full = GetExecutableDir() + L"\\data\\flutter_assets\\" +
                      Utf8ToWide(asset_path);
  for (auto& c : full) {
    if (c == L'\\') c = L'/';
  }
  return L"file:///" + full;
}

void WebViewPlusInstance::LoadUrl(const std::wstring& url) {
  if (webview_) {
    is_navigating_internally_ = true;
    webview_->Navigate(url.c_str());
  }
}

void WebViewPlusInstance::LoadFlutterAsset(const std::string& asset_path) {
  if (!webview_) return;
  is_navigating_internally_ = true;
  webview_->Navigate(BuildAssetUrl(asset_path).c_str());
}

void WebViewPlusInstance::LoadFile(const std::wstring& path) {
  if (!webview_) return;
  std::wstring uri = path;
  bool already_uri = uri.rfind(L"file://", 0) == 0 ||
                      uri.rfind(L"http://", 0) == 0 ||
                      uri.rfind(L"https://", 0) == 0;
  if (!already_uri) {
    std::wstring normalized = path;
    for (auto& c : normalized) {
      if (c == L'\\') c = L'/';
    }
    uri = L"file:///" + normalized;
  }
  is_navigating_internally_ = true;
  webview_->Navigate(uri.c_str());
}

void WebViewPlusInstance::LoadHtmlOrData(const std::wstring& html) {
  if (!webview_) return;
  is_navigating_internally_ = true;
  webview_->NavigateToString(html.c_str());
}

void WebViewPlusInstance::GetHtml(
  std::function<void(std::wstring)> callback) {
EvaluateJavaScript(L"document.documentElement.outerHTML",
                    [callback](std::wstring raw) {
                      // 1. On décode le JSON de WebView2 (qui gère désormais les \u003C !)
                      std::wstring decoded = DecodeJsonStringResult(raw);
                      // 2. On le formate proprement pour l'affichage
                      std::wstring pretty = FormatHtml(decoded);
                      
                      callback(pretty);
                    });
}

void WebViewPlusInstance::InjectScriptFromUrl(const std::wstring& url) {
  if (!webview_) return;
  std::wstring js =
      L"(function(){var s=document.createElement('script');s.src=\"" +
      EscapeJsonString(url) +
      L"\";(document.head||document.documentElement).appendChild(s);})();";
  webview_->ExecuteScript(js.c_str(), nullptr);
}

void WebViewPlusInstance::InjectCssFromUrl(const std::wstring& url) {
  if (!webview_) return;
  std::wstring js =
      L"(function(){var l=document.createElement('link');l.rel='stylesheet';l.href=\"" +
      EscapeJsonString(url) +
      L"\";(document.head||document.documentElement).appendChild(l);})();";
  webview_->ExecuteScript(js.c_str(), nullptr);
}

void WebViewPlusInstance::InjectJsData(const std::wstring& js_data) {
  if (!webview_) return;
  webview_->ExecuteScript(js_data.c_str(), nullptr);
}

void WebViewPlusInstance::InjectCssData(const std::wstring& css_data) {
  if (!webview_) return;
  std::wstring js =
      L"(function(){var s=document.createElement('style');s.type='text/css';"
      L"s.appendChild(document.createTextNode(\"" +
      EscapeJsonString(css_data) +
      L"\"));(document.head||document.documentElement).appendChild(s);})();";
  webview_->ExecuteScript(js.c_str(), nullptr);
}

void WebViewPlusInstance::SetDevToolsEnabled(bool enabled) {
  if (!webview_) return;
  Microsoft::WRL::ComPtr<ICoreWebView2Settings> settings;
  if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
    settings->put_AreDevToolsEnabled(enabled ? TRUE : FALSE);
  }
}

void WebViewPlusInstance::EvaluateJavaScript(
    const std::wstring& code, std::function<void(std::wstring)> callback) {
  if (!webview_) {
    callback(L"");
    return;
  }
  webview_->ExecuteScript(
      code.c_str(),
      Microsoft::WRL::Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
          [callback](HRESULT error, LPCWSTR result) -> HRESULT {
            callback(result ? result : L"");
            return S_OK;
          })
          .Get());
}

void WebViewPlusInstance::SetSize(double width, double height,
                                     double scale_factor) {
  if (!controller_ || !surface_visual_ || width <= 0 || height <= 0) {
    return;
  }
  if (scale_factor <= 0) scale_factor = 1.0;

  // Arrondi vers le haut (avec une tolérance pour les erreurs flottantes) :
  // la page couvre toujours tout le widget, jamais 1 px de vide au bord.
  const LONG target_w =
      static_cast<LONG>(std::ceil(width * scale_factor - 0.01));
  const LONG target_h =
      static_cast<LONG>(std::ceil(height * scale_factor - 0.01));
  if (target_w <= 0 || target_h <= 0) return;

  // L'échelle n'est réappliquée que si elle change (chaque appel pouvait
  // relancer une rastérisation complète).
  const float new_scale = static_cast<float>(scale_factor);
  const bool scale_changed = !scale_applied_ || new_scale != scale_factor_;
  if (scale_changed) {
    scale_factor_ = new_scale;
    controller_->put_RasterizationScale(scale_factor_);
    scale_applied_ = true;
  }

  const bool size_changed =
      target_w != target_width_ || target_h != target_height_;
  const bool first = applied_width_ == 0 || applied_height_ == 0;
  target_width_ = target_w;
  target_height_ = target_h;

  if (first || scale_changed) {
    // Premier affichage / changement d'écran (DPI) : taille exacte tout de
    // suite.
    KillResizeTimers();
    live_resize_ = false;
    ApplyBounds(target_w, target_h);
  } else if (size_changed) {
    const ULONGLONG now = GetTickCount64();
    if (!live_resize_ &&
        (in_size_move_ || now - last_size_change_ms_ < kLiveResizeGapMs)) {
      EnterLiveResize();
    }
    last_size_change_ms_ = now;

    if (!live_resize_) {
      // Changement isolé (layout Flutter, maximisation...) : appliqué tel quel.
      ApplyBounds(target_w, target_h);
    } else {
      const LONG slack =
          static_cast<LONG>(std::lround(kGrowSlackDip * scale_factor_));
      ApplyBounds(target_w > applied_width_ ? target_w + slack : applied_width_,
                  target_h > applied_height_ ? target_h + slack
                                             : applied_height_);
      EnterLiveResize();  // prolonge le live resize
    }
  }

  if (texture_bridge_) {
    texture_bridge_->Start();  // no-op s'il tourne déjà
  }
}

void WebViewPlusInstance::ApplyBounds(LONG width, LONG height) {
  if (!controller_ || !surface_visual_ || width <= 0 || height <= 0) return;
  if (width == applied_width_ && height == applied_height_) return;
  applied_width_ = width;
  applied_height_ = height;
  last_reflow_ms_ = GetTickCount64();

  // Pool de capture prêt AVANT que WebView2 ne repeigne à la nouvelle taille :
  // sinon la première frame arrive rognée dans l'ancien pool et, la capture ne
  // produisant une frame que si le contenu change, la page restait à l'ancienne
  // taille (ex. double-clic sur la barre de titre).
  if (texture_bridge_) {
    texture_bridge_->EnsurePoolCovers(static_cast<int>(width),
                                      static_cast<int>(height));
  }

  surface_visual_->put_Size(
      {static_cast<float>(width), static_cast<float>(height)});
  RECT bounds = {0, 0, width, height};
  controller_->put_Bounds(bounds);

  if (texture_bridge_) {
    texture_bridge_->NotifySurfaceSizeChanged();
  }
}

void WebViewPlusInstance::EnterLiveResize() {
  if (!live_resize_) {
    live_resize_ = true;
    tick_ref_width_ = target_width_;
    tick_ref_height_ = target_height_;
  }
  if (live_tick_timer_ == 0) {
    live_tick_timer_ =
        SetTimer(nullptr, 0, kLiveReflowMs, &ResizeTimerProc);
  }
  // Avec hWnd == nullptr, repasser l'identifiant existant réarme la minuterie.
  settle_timer_ = SetTimer(nullptr, settle_timer_, kSettleMs, &ResizeTimerProc);
}

void WebViewPlusInstance::SettleResize() {
  KillResizeTimers();
  live_resize_ = false;
  if (target_width_ > 0 && target_height_ > 0) {
    ApplyBounds(target_width_, target_height_);
  }
}

void WebViewPlusInstance::KillResizeTimers() {
  if (live_tick_timer_ != 0) {
    KillTimer(nullptr, live_tick_timer_);
    live_tick_timer_ = 0;
  }
  if (settle_timer_ != 0) {
    KillTimer(nullptr, settle_timer_);
    settle_timer_ = 0;
  }
}

void WebViewPlusInstance::OnResizeTimer(UINT_PTR timer_id) {
  if (timer_id == 0) return;
  if (timer_id == settle_timer_) {
    SettleResize();
    return;
  }
  if (timer_id != live_tick_timer_) return;
  if (!live_resize_) {
    KillResizeTimers();
    return;
  }
  // Relayout « presque exact » : marge dans le sens où le widget grandit,
  // taille exacte dans le sens où il rétrécit (le texte se réorganise).
  const bool growing_w = target_width_ > tick_ref_width_;
  const bool growing_h = target_height_ > tick_ref_height_;
  tick_ref_width_ = target_width_;
  tick_ref_height_ = target_height_;
  const LONG slack =
      static_cast<LONG>(std::lround(kGrowSlackDip * scale_factor_));
  const LONG w = growing_w ? target_width_ + slack : target_width_;
  const LONG h = growing_h ? target_height_ + slack : target_height_;
  if ((w != applied_width_ || h != applied_height_) &&
      GetTickCount64() - last_reflow_ms_ >= kLiveReflowMs) {
    ApplyBounds(w, h);
  }
}

void WebViewPlusInstance::BeginSizeMove() { in_size_move_ = true; }

void WebViewPlusInstance::EndSizeMove() {
  in_size_move_ = false;
  // Bord relâché : taille exacte immédiatement, sans attendre `kSettleMs`.
  if (live_resize_) SettleResize();
}

void WebViewPlusInstance::NotifyTextureSize(size_t width, size_t height) {
  if (!channel_) return;
  EncodableMap payload;
  payload[EncodableValue("width")] = EncodableValue(static_cast<int64_t>(width));
  payload[EncodableValue("height")] = EncodableValue(static_cast<int64_t>(height));
  channel_->InvokeMethod("onTextureSize",
                         std::make_unique<EncodableValue>(std::move(payload)));
}

void WebViewPlusInstance::SetVisible(bool visible) {
  visible_ = visible;
  if (controller_) controller_->put_IsVisible(visible ? TRUE : FALSE);
  Microsoft::WRL::ComPtr<ICoreWebView2Settings> settings;
  if (webview_ && SUCCEEDED(webview_->get_Settings(&settings))) {
    settings->put_AreDefaultScriptDialogsEnabled(
        visible ? script_dialogs_enabled_ : FALSE);
  }
  if (visible || !message_hwnd_) return;
  const HWND focused = GetFocus();
  if (focused && (focused == message_hwnd_ || IsChild(message_hwnd_, focused))) {
    SetFocus(GetParent(message_hwnd_));
  }
}

void WebViewPlusInstance::SetCursorPos(double x, double y) {
  if (!composition_controller_) return;

  POINT point;
  point.x = static_cast<LONG>(x * scale_factor_);
  point.y = static_cast<LONG>(y * scale_factor_);
  last_cursor_pos_ = point;

  composition_controller_->SendMouseInput(
      COREWEBVIEW2_MOUSE_EVENT_KIND_MOVE, virtual_keys_.state(), 0, point);
}

void WebViewPlusInstance::SetPointerButtonState(int button, bool is_down) {
  if (!composition_controller_) return;

  COREWEBVIEW2_MOUSE_EVENT_KIND kind;
  switch (button) {
    case 1:
      virtual_keys_.set_isLeftButtonDown(is_down);
      kind = is_down ? COREWEBVIEW2_MOUSE_EVENT_KIND_LEFT_BUTTON_DOWN
                     : COREWEBVIEW2_MOUSE_EVENT_KIND_LEFT_BUTTON_UP;
      break;
    case 2:
      virtual_keys_.set_isRightButtonDown(is_down);
      kind = is_down ? COREWEBVIEW2_MOUSE_EVENT_KIND_RIGHT_BUTTON_DOWN
                     : COREWEBVIEW2_MOUSE_EVENT_KIND_RIGHT_BUTTON_UP;
      break;
    case 4:
      virtual_keys_.set_isMiddleButtonDown(is_down);
      kind = is_down ? COREWEBVIEW2_MOUSE_EVENT_KIND_MIDDLE_BUTTON_DOWN
                     : COREWEBVIEW2_MOUSE_EVENT_KIND_MIDDLE_BUTTON_UP;
      break;
    default:
      return;
  }

  composition_controller_->SendMouseInput(kind, virtual_keys_.state(), 0,
                                          last_cursor_pos_);
}

void WebViewPlusInstance::SendScroll(double delta, bool horizontal) {
  auto& remainder =
      horizontal ? horizontal_scroll_remainder_ : vertical_scroll_remainder_;
  const auto native_delta =
      (delta / GetFlutterScrollOffsetMultiplier()) * WHEEL_DELTA + remainder;
  auto wheel_delta = static_cast<long>(std::round(native_delta));
  remainder = native_delta - static_cast<double>(wheel_delta);

  if (wheel_delta == 0 || !composition_controller_) {
    return;
  }

  wheel_delta = std::clamp<long>(
      wheel_delta, (std::numeric_limits<short>::min)(),
      (std::numeric_limits<short>::max)());
  auto offset = static_cast<short>(wheel_delta);

  if (horizontal) {
    composition_controller_->SendMouseInput(
        COREWEBVIEW2_MOUSE_EVENT_KIND_HORIZONTAL_WHEEL, virtual_keys_.state(),
        offset, last_cursor_pos_);
  } else {
    composition_controller_->SendMouseInput(
        COREWEBVIEW2_MOUSE_EVENT_KIND_WHEEL, virtual_keys_.state(), offset,
        last_cursor_pos_);
  }
}

void WebViewPlusInstance::SetScrollDelta(double dx, double dy) {
  if (dx != 0.0) {
    SendScroll(dx, true);
  }
  if (dy != 0.0) {
    SendScroll(dy, false);
  }
}

void WebViewPlusInstance::NotifyWindowMoved() {
  if (controller_) {
    controller_->NotifyParentWindowPositionChanged();
  }
}

// Best-effort : WebView2 ne renvoie qu'un HCURSOR brut (pas de "type"
// symbolique), donc on le compare aux curseurs système standards chargés
// une seule fois. Couvre les cas les plus courants (lien, texte, resize,
// etc.) ; tout curseur non reconnu (ex. curseur CSS personnalisé) retombe
// sur "basic".
std::string WebViewPlusInstance::CursorKindFromHandle(HCURSOR cursor) {
  static const HCURSOR kArrow = LoadCursor(nullptr, IDC_ARROW);
  static const HCURSOR kHand = LoadCursor(nullptr, IDC_HAND);
  static const HCURSOR kIBeam = LoadCursor(nullptr, IDC_IBEAM);
  static const HCURSOR kWait = LoadCursor(nullptr, IDC_WAIT);
  static const HCURSOR kCross = LoadCursor(nullptr, IDC_CROSS);
  static const HCURSOR kSizeWE = LoadCursor(nullptr, IDC_SIZEWE);
  static const HCURSOR kSizeNS = LoadCursor(nullptr, IDC_SIZENS);
  static const HCURSOR kSizeNWSE = LoadCursor(nullptr, IDC_SIZENWSE); // Diagonale haut-gauche / bas-droite (\)
  static const HCURSOR kSizeNESW = LoadCursor(nullptr, IDC_SIZENESW); // Diagonale haut-droite / bas-gauche (/)
  static const HCURSOR kSizeAll = LoadCursor(nullptr, IDC_SIZEALL);
  static const HCURSOR kNo = LoadCursor(nullptr, IDC_NO);

  if (!cursor) return "basic";
  if (cursor == kHand) return "click";
  if (cursor == kIBeam) return "text";
  if (cursor == kWait) return "wait";
  if (cursor == kCross) return "precise";
  if (cursor == kSizeWE) return "resizeLeftRight";
  if (cursor == kSizeNS) return "resizeUpDown";
  if (cursor == kSizeNWSE) return "resizeUpLeftDownRight";
  if (cursor == kSizeNESW) return "resizeUpRightDownLeft";
  if (cursor == kSizeAll) return "allScroll";
  if (cursor == kNo) return "forbidden";
  if (cursor == kArrow) return "basic";
  
  return "basic";
}

// -- WebviewCookieManager ---------------------------------------------------

namespace {

std::wstring TakeCoString(LPWSTR value) {
  std::wstring text = value ? value : L"";
  if (value) CoTaskMemFree(value);
  return text;
}

std::wstring TrimSpaces(const std::wstring& text) {
  const auto first = text.find_first_not_of(L' ');
  if (first == std::wstring::npos) return L"";
  return text.substr(first, text.find_last_not_of(L' ') - first + 1);
}

// Applique un en-tête `Set-Cookie`. Un cookie existant garde ses attributs
// (expiration, domaine...) : seule sa valeur est renouvelée.
void ApplySetCookie(ICoreWebView2CookieList* list, const std::wstring& header,
                    const std::wstring& host) {
  const std::wstring pair = header.substr(0, header.find(L';'));
  const auto equal = pair.find(L'=');
  if (equal == std::wstring::npos) return;
  const std::wstring name = TrimSpaces(pair.substr(0, equal));
  const std::wstring value = TrimSpaces(pair.substr(equal + 1));

  UINT count = 0;
  if (list) list->get_Count(&count);
  for (UINT i = 0; i < count; ++i) {
    Microsoft::WRL::ComPtr<ICoreWebView2Cookie> cookie;
    if (FAILED(list->GetValueAtIndex(i, cookie.GetAddressOf()))) continue;
    LPWSTR current = nullptr;
    cookie->get_Name(&current);
    if (TakeCoString(current) != name) continue;
    if (value.empty()) {
      g_cookie_manager->DeleteCookie(cookie.Get());
    } else {
      cookie->put_Value(value.c_str());
      g_cookie_manager->AddOrUpdateCookie(cookie.Get());
    }
    return;
  }
  if (value.empty()) return;
  Microsoft::WRL::ComPtr<ICoreWebView2Cookie> cookie;
  if (SUCCEEDED(g_cookie_manager->CreateCookie(name.c_str(), value.c_str(), host.c_str(),
                                               L"/", cookie.GetAddressOf()))) {
    cookie->put_IsSecure(TRUE);
    cookie->put_IsHttpOnly(TRUE);
    g_cookie_manager->AddOrUpdateCookie(cookie.Get());
  }
}

void HandleCookies(bool write, const EncodableValue* arguments,
                   std::shared_ptr<MethodResult<EncodableValue>> shared_result) {
  std::string url;
  std::vector<std::string> headers;
  if (const auto* args = std::get_if<EncodableMap>(arguments)) {
    if (const auto* v = FindKey(*args, "url")) {
      if (const auto* text = std::get_if<std::string>(v)) url = *text;
    }
    if (const auto* v = FindKey(*args, "cookies")) {
      if (const auto* values = std::get_if<EncodableList>(v)) {
        for (const auto& value : *values) {
          if (const auto* text = std::get_if<std::string>(&value)) headers.push_back(*text);
        }
      }
    }
  }
  if (!g_cookie_manager || url.empty()) {
    shared_result->Success();
    return;
  }

  std::string host = url.substr(url.find("://") == std::string::npos ? 0 : url.find("://") + 3);
  host = host.substr(0, host.find_first_of("/:?#"));
  const std::wstring wide_host = Utf8ToWide(host);

  const HRESULT started = g_cookie_manager->GetCookies(
      Utf8ToWide(url).c_str(),
      Microsoft::WRL::Callback<ICoreWebView2GetCookiesCompletedHandler>(
          [write, headers, wide_host, shared_result](HRESULT hr, ICoreWebView2CookieList* list) -> HRESULT {
            if (write) {
              for (const auto& header : headers) {
                ApplySetCookie(list, Utf8ToWide(header), wide_host);
              }
              shared_result->Success();
              return S_OK;
            }
            std::wstring cookies;
            UINT count = 0;
            if (SUCCEEDED(hr) && list) list->get_Count(&count);
            for (UINT i = 0; i < count; ++i) {
              Microsoft::WRL::ComPtr<ICoreWebView2Cookie> cookie;
              if (FAILED(list->GetValueAtIndex(i, cookie.GetAddressOf()))) continue;
              LPWSTR name = nullptr;
              LPWSTR value = nullptr;
              cookie->get_Name(&name);
              cookie->get_Value(&value);
              if (!cookies.empty()) cookies += L"; ";
              cookies += TakeCoString(name) + L"=" + TakeCoString(value);
            }
            shared_result->Success(EncodableValue(WideToUtf8(cookies)));
            return S_OK;
          })
          .Get());
  if (FAILED(started)) shared_result->Success();
}

}  // namespace

void WebViewPlusPluginCApi::RegisterWithRegistrar(
    flutter::PluginRegistrarWindows* registrar) {
  auto plugin = std::make_unique<WebViewPlusPluginCApi>(registrar);

  // Préchauffage : initialise la plateforme (D3D, compositeur) et démarre
  // l'environnement WebView2 par défaut dès le lancement de l'app, pour que
  // la première Webview n'ait plus à payer ce coût (~1 s) à son ouverture.
  if (EnsurePlatform()) {
    AcquireEnvironment(L"", [](Microsoft::WRL::ComPtr<ICoreWebView2Environment3>,
                               const std::string&) {});
  }

  auto global_channel = std::make_unique<flutter::MethodChannel<EncodableValue>>(
      registrar->messenger(), "plugins.noam.me/webview_plus_windows",
      &flutter::StandardMethodCodec::GetInstance());

  global_channel->SetMethodCallHandler(
      [registrar](const MethodCall<EncodableValue>& call,
                  std::unique_ptr<MethodResult<EncodableValue>> result) {
        const std::string& method = call.method_name();
        const auto* args = std::get_if<EncodableMap>(call.arguments());

        if (!args) {
          result->Error("Bad arguments", "Expected Map");
          return;
        }

        auto id_it = args->find(EncodableValue(std::string("viewId")));
        if (id_it == args->end()) {
          result->Error("Bad arguments", "Missing viewId");
          return;
        }
        int64_t view_id = GetLongValue(id_it->second);

        if (method == "create") {
          if (!EnsurePlatform()) {
            result->Error("unsupported_platform",
                          "Texture-based WebView2 is not supported on this "
                          "system.");
            return;
          }

          auto url_it = args->find(EncodableValue(std::string("initialUrl")));
          std::string initial_url =
              (url_it != args->end() &&
               std::holds_alternative<std::string>(url_it->second))
                  ? std::get<std::string>(url_it->second)
                  : "";

          auto asset_it = args->find(EncodableValue(std::string("initialAsset")));
          std::string initial_asset =
              (asset_it != args->end() &&
               std::holds_alternative<std::string>(asset_it->second))
                  ? std::get<std::string>(asset_it->second)
                  : "";

          auto file_it = args->find(EncodableValue(std::string("initialFile")));
          std::string initial_file =
              (file_it != args->end() &&
               std::holds_alternative<std::string>(file_it->second))
                  ? std::get<std::string>(file_it->second)
                  : "";
          
          auto udf_it = args->find(EncodableValue(std::string("userDataFolder")));
          std::string user_data_folder =
              (udf_it != args->end() &&
               std::holds_alternative<std::string>(udf_it->second))
                  ? std::get<std::string>(udf_it->second)
                  : "";

          EncodableMap initial_settings;
          auto settings_it =
              args->find(EncodableValue(std::string("initialSettings")));
          if (settings_it != args->end()) {
            if (auto m = std::get_if<EncodableMap>(&settings_it->second)) {
              initial_settings = *m;
            }
          }

          EncodableMap initial_data;
          auto data_it = args->find(EncodableValue(std::string("initialData")));
          if (data_it != args->end()) {
            if (auto m = std::get_if<EncodableMap>(&data_it->second)) {
              initial_data = *m;
            }
          }

          EncodableMap scrollbar_theme;
          auto scrollbar_it =
              args->find(EncodableValue(std::string("scrollbarTheme")));
          if (scrollbar_it != args->end()) {
            if (auto m = std::get_if<EncodableMap>(&scrollbar_it->second)) {
              scrollbar_theme = *m;
            }
          }

          auto css_it = args->find(EncodableValue(std::string("initialCss")));
          std::string initial_css =
              (css_it != args->end() &&
               std::holds_alternative<std::string>(css_it->second))
                  ? std::get<std::string>(css_it->second)
                  : "";

          HWND top_level_hwnd =
              registrar->GetView() ? registrar->GetView()->GetNativeWindow()
                                   : nullptr;
          if (!top_level_hwnd) {
            result->Error("creation_failed",
                          "Native top-level window unavailable");
            return;
          }
          EnsureWindowSubclassed(top_level_hwnd);

          HWND message_hwnd = CreateMessageWindow(top_level_hwnd);
          if (!message_hwnd) {
            result->Error("creation_failed", "Failed to create message window");
            return;
          }

          auto shared_result =
              std::make_shared<std::unique_ptr<MethodResult<EncodableValue>>>(
                  std::move(result));

          auto instance = std::make_unique<WebViewPlusInstance>(
              registrar, g_platform.get(), message_hwnd, view_id, initial_url,
              initial_asset, initial_file, initial_settings, user_data_folder,
              initial_data, scrollbar_theme, initial_css,
              [shared_result, view_id](int64_t texture_id) {
                EncodableMap response;
                response[EncodableValue("textureId")] =
                    EncodableValue(texture_id);
                response[EncodableValue("viewId")] = EncodableValue(view_id);
                (*shared_result)->Success(EncodableValue(response));
              },
              [shared_result](const std::string& message) {
                (*shared_result)->Error("creation_failed", message);
              });

          instance->SetInterceptResources(
              GetBoolOr(*args, "hasLoadResourceCallback", false));
          instance->SetInterceptNavigation(
              GetBoolOr(*args, "hasNavigationRequestCallback", false));
          instance->SetHandleNotifications(
              GetBoolOr(*args, "hasWindowsNotificationCallback", false));
          instance->SetHandleNotificationPermission(
              GetBoolOr(*args, "hasNotificationPermissionCallback", false));
          instance->SetVisible(!GetBoolOr(*args, "startsHidden", false));

          auto menu_it = args->find(EncodableValue(std::string("contextMenuItems")));
          if (menu_it != args->end()) {
            if (const auto* list = std::get_if<EncodableList>(&menu_it->second)) {
              instance->SetContextMenuItems(*list);
            }
          }

          // `Start()` APRÈS les réglages ci-dessus : avec un environnement
          // en cache / un contrôleur de réserve, l'initialisation peut se
          // terminer de façon synchrone.
          WebViewPlusInstance* raw_instance = instance.get();
          g_instances[view_id] = std::move(instance);
          raw_instance->Start();
        } else if (method == "setSize") {
          auto width_it = args->find(EncodableValue(std::string("width")));
          auto height_it = args->find(EncodableValue(std::string("height")));
          auto scale_it =
              args->find(EncodableValue(std::string("scaleFactor")));

          if (width_it != args->end() && height_it != args->end()) {
            double width = GetDoubleValue(width_it->second);
            double height = GetDoubleValue(height_it->second);
            double scale = scale_it != args->end() ? GetDoubleValue(scale_it->second) : 1.0;

            auto it = g_instances.find(view_id);
            if (it != g_instances.end()) {
              it->second->SetSize(width, height, scale);
            }
          }
          result->Success();
        } else if (method == "setCursorPos") {
          auto x_it = args->find(EncodableValue(std::string("x")));
          auto y_it = args->find(EncodableValue(std::string("y")));
          if (x_it != args->end() && y_it != args->end()) {
            auto it = g_instances.find(view_id);
            if (it != g_instances.end()) {
              it->second->SetCursorPos(GetDoubleValue(x_it->second), GetDoubleValue(y_it->second));
            }
          }
          result->Success();
        } else if (method == "setPointerButton") {
          auto button_it = args->find(EncodableValue(std::string("button")));
          auto is_down_it = args->find(EncodableValue(std::string("isDown")));
          if (button_it != args->end() && is_down_it != args->end()) {
            auto it = g_instances.find(view_id);
            if (it != g_instances.end()) {
              bool is_down = false;
              if (auto b = std::get_if<bool>(&is_down_it->second)) {
                is_down = *b;
              }
              it->second->SetPointerButtonState(static_cast<int>(GetLongValue(button_it->second)), is_down);
            }
          }
          result->Success();
        } else if (method == "setScrollDelta") {
          auto dx_it = args->find(EncodableValue(std::string("dx")));
          auto dy_it = args->find(EncodableValue(std::string("dy")));
          if (dx_it != args->end() && dy_it != args->end()) {
            auto it = g_instances.find(view_id);
            if (it != g_instances.end()) {
              it->second->SetScrollDelta(GetDoubleValue(dx_it->second), GetDoubleValue(dy_it->second));
            }
          }
          result->Success();
        } else if (method == "setScrollbarTheme") {
          auto theme_it =
              args->find(EncodableValue(std::string("scrollbarTheme")));
          if (theme_it != args->end()) {
            if (auto m = std::get_if<EncodableMap>(&theme_it->second)) {
              auto it = g_instances.find(view_id);
              if (it != g_instances.end()) {
                it->second->SetScrollbarTheme(*m);
                it->second->ApplyScrollbarThemeLive();
              }
            }
          }
          result->Success();
        } else if (method == "park" || method == "resume") {
          auto it = g_instances.find(view_id);
          if (it != g_instances.end()) {
            const bool attached = method == "resume";
            if (attached) {
              it->second->SetHandleNotifications(
                  GetBoolOr(*args, "hasWindowsNotificationCallback", false));
              it->second->SetHandleNotificationPermission(
                  GetBoolOr(*args, "hasNotificationPermissionCallback", false));
            }
            it->second->SetInterceptNavigation(
                attached && GetBoolOr(*args, "hasNavigationRequestCallback", false));
            it->second->SetVisible(attached);
          }
          result->Success();
        } else if (method == "dispose") {
          g_instances.erase(view_id);
          result->Success();
        } else {
          result->NotImplemented();
        }
      });

  // Canal global partagé avec les autres plateformes pour les API qui ne
  // sont pas rattachées à une instance de Webview précise (voir
  // `WebviewCacheManager` et `WebviewPlusController.setWebContentsDebuggingEnabled`
  // côté Dart).
  auto info_channel = std::make_unique<flutter::MethodChannel<EncodableValue>>(
      registrar->messenger(), "plugins.noam.me/webview_plus_info",
      &flutter::StandardMethodCodec::GetInstance());

  info_channel->SetMethodCallHandler(
      [registrar](const MethodCall<EncodableValue>& call,
         std::unique_ptr<MethodResult<EncodableValue>> result) {
        const std::string& method = call.method_name();

        auto clear_data = [](COREWEBVIEW2_BROWSING_DATA_KINDS kinds,
                              std::shared_ptr<MethodResult<EncodableValue>> shared_result) {
          if (!g_default_profile) {
            // Aucune Webview n'a encore été créée durant cette session : il
            // n'existe donc pas encore de profil WebView2 par défaut dont
            // dériver le cache à vider. Voir la note sur `clearCache` côté
            // Dart (`WebviewCacheManager`).
            shared_result->Error(
                "NO_PROFILE",
                "Aucune instance WebviewWidget n'a encore été créée : le "
                "profil WebView2 par défaut n'existe pas encore.");
            return;
          }
          g_default_profile->ClearBrowsingData(
              kinds,
              Microsoft::WRL::Callback<
                  ICoreWebView2ClearBrowsingDataCompletedHandler>(
                  [shared_result](HRESULT hr) -> HRESULT {
                    if (SUCCEEDED(hr)) {
                      shared_result->Success();
                    } else {
                      shared_result->Error("CLEAR_FAILED",
                                            "ClearBrowsingData a échoué");
                    }
                    return S_OK;
                  })
                  .Get());
        };

        std::shared_ptr<MethodResult<EncodableValue>> shared_result(
            result.release());

        if (method == "isRuntimeAvailable") {
          LPWSTR version = nullptr;
          const HRESULT hr =
              GetAvailableCoreWebView2BrowserVersionString(nullptr, &version);
          const bool available = SUCCEEDED(hr) && version && *version;
          CoTaskMemFree(version);
          shared_result->Success(EncodableValue(available));
        } else if (method == "prewarm" || method == "warmUp") {
          // Préchauffe l'environnement WebView2 du dossier de données voulu
          // + un contrôleur de réserve (processus de rendu démarré). Voir
          // `WebViewEnvironment.create` / `WebviewPlusPreloader.warmUp`.
          std::wstring folder = g_last_prewarm_folder;
          if (const auto* a = std::get_if<EncodableMap>(call.arguments())) {
            if (const auto* v = FindKey(*a, "userDataFolder")) {
              if (const auto* str = std::get_if<std::string>(v)) {
                folder = Utf8ToWide(*str);
              }
            }
          }
          g_last_prewarm_folder = folder;
          if (EnsurePlatform()) {
            HWND top = registrar->GetView()
                           ? registrar->GetView()->GetNativeWindow()
                           : nullptr;
            g_last_prewarm_top = top;
            CreateSpareController(top, folder);
          }
          shared_result->Success();
        } else if (method == "clearCache") {
          clear_data(static_cast<COREWEBVIEW2_BROWSING_DATA_KINDS>(
                         COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE |
                         COREWEBVIEW2_BROWSING_DATA_KINDS_CACHE_STORAGE),
                     shared_result);
        } else if (method == "getCookies" || method == "setCookies") {
          const bool write = method == "setCookies";
          const EncodableValue arguments =
              call.arguments() ? *call.arguments() : EncodableValue();
          auto run = [write, arguments, shared_result]() {
            HandleCookies(write, &arguments, shared_result);
          };
          HWND top = registrar->GetView()
                         ? registrar->GetView()->GetNativeWindow()
                         : nullptr;
          if (g_cookie_manager || !top || !EnsurePlatform()) {
            run();
          } else {
            // Aucune WebView affichée depuis le lancement : la WebView de
            // réserve, invisible, donne accès aux cookies du profil.
            g_cookie_waiters.push_back(run);
            g_last_prewarm_top = top;
            CreateSpareController(top, g_last_prewarm_folder);
            if (g_spare.ready) FlushCookieWaiters();
          }
        } else if (method == "clearCookies") {
          clear_data(COREWEBVIEW2_BROWSING_DATA_KINDS_COOKIES, shared_result);
        } else if (method == "clearAllData") {
          if (!g_default_profile) {
            shared_result->Error(
                "NO_PROFILE",
                "Aucune instance WebviewWidget n'a encore été créée : le "
                "profil WebView2 par défaut n'existe pas encore.");
            return;
          }
          g_default_profile->ClearBrowsingDataAll(
              Microsoft::WRL::Callback<
                  ICoreWebView2ClearBrowsingDataCompletedHandler>(
                  [shared_result](HRESULT hr) -> HRESULT {
                    if (SUCCEEDED(hr)) {
                      shared_result->Success();
                    } else {
                      shared_result->Error("CLEAR_FAILED",
                                            "ClearBrowsingDataAll a échoué");
                    }
                    return S_OK;
                  })
                  .Get());
        } else if (method == "setWebContentsDebuggingEnabled") {
          const auto* args = std::get_if<EncodableMap>(call.arguments());
          bool enabled = true;
          if (args) {
            auto it = args->find(EncodableValue(std::string("enabled")));
            if (it != args->end()) {
              if (auto b = std::get_if<bool>(&it->second)) {
                enabled = *b;
              }
            }
          }
          g_web_contents_debugging_enabled = enabled;
          for (auto& entry : g_instances) {
            entry.second->SetDevToolsEnabled(enabled);
          }
          shared_result->Success();
        } else {
          shared_result->NotImplemented();
        }
      });

  registrar->AddPlugin(std::move(plugin));
}

WebViewPlusPluginCApi::WebViewPlusPluginCApi(
    flutter::PluginRegistrarWindows* registrar)
    : registrar_(registrar) {}

WebViewPlusPluginCApi::~WebViewPlusPluginCApi() {}

}  // namespace webview_plus
