#ifndef FLUTTER_PLUGIN_webview_plus_PLUGIN_H_
#define FLUTTER_PLUGIN_webview_plus_PLUGIN_H_

#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>
#include <flutter/standard_method_codec.h>
#include <flutter/texture_registrar.h>
#include <windows.h>
#include <windows.ui.composition.h>
#include <wrl.h>
#include <commctrl.h>
#include "WebView2.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "platform/webview_platform.h"
#include "rendering/texture_bridge_gpu.h"

#ifdef FLUTTER_PLUGIN_IMPL
#define webview_plus_EXPORT __declspec(dllexport)
#else
#define webview_plus_EXPORT __declspec(dllimport)
#endif

namespace webview_plus {

struct VirtualKeyState {
  void set_isLeftButtonDown(bool is_down) {
    set(COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS::
            COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_LEFT_BUTTON,
        is_down);
  }

  void set_isRightButtonDown(bool is_down) {
    set(COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS::
            COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_RIGHT_BUTTON,
        is_down);
  }

  void set_isMiddleButtonDown(bool is_down) {
    set(COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS::
            COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_MIDDLE_BUTTON,
        is_down);
  }

  COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS state() const { return state_; }

 private:
  COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS state_ =
      COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS::
          COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_NONE;

  void set(COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS key, bool flag) {
    if (flag) {
      state_ |= key;
    } else {
      state_ &= ~key;
    }
  }
};

// Encapsule un contrôle WebView2 rendu via composition + texture Flutter.
class WebViewPlusInstance {
 public:
  WebViewPlusInstance(flutter::PluginRegistrarWindows* registrar,
                      WebviewPlatform* platform, HWND message_hwnd,
                      int64_t view_id, const std::string& initial_url,
                      const std::string& initial_asset,
                      const std::string& initial_file,
                      const flutter::EncodableMap& initial_settings,
                      const std::string& user_data_folder,
                      const flutter::EncodableMap& initial_data,
                      const flutter::EncodableMap& scrollbar_theme,
                      const std::string& initial_css,
                      std::function<void(int64_t texture_id)> on_ready,
                      std::function<void(const std::string&)> on_error);
  ~WebViewPlusInstance();

  // Démarre la création WebView2 (à appeler une fois les réglages posés).
  void Start() { InitializeWebView2(); }

  int64_t texture_id() const { return texture_id_; }

  void LoadUrl(const std::wstring& url);
  void LoadFlutterAsset(const std::string& asset_path);
  void LoadFile(const std::wstring& path);
  void LoadHtmlOrData(const std::wstring& html);
  void GetHtml(std::function<void(std::wstring)> callback);
  void InjectScriptFromUrl(const std::wstring& url);
  void InjectCssFromUrl(const std::wstring& url);

  // Injection brute (voir `WebviewPlusController.injectJsData` /
  // `.injectCssData` côté Dart), par opposition à `InjectScriptFromUrl` /
  // `InjectCssFromUrl` qui chargent une ressource distante.
  void InjectJsData(const std::wstring& js_data);
  void InjectCssData(const std::wstring& css_data);

  // Bascule les DevTools WebView2 pour cette instance (voir
  // `WebviewPlusController.setWebContentsDebuggingEnabled` côté Dart).
  void SetDevToolsEnabled(bool enabled);
  void EvaluateJavaScript(const std::wstring& code,
                          std::function<void(std::wstring)> callback);
  void SetSize(double width, double height, double scale_factor);
  void SetCursorPos(double x, double y);
  void SetPointerButtonState(int button, bool is_down);
  void SetVisible(bool visible);
  void SetScrollDelta(double dx, double dy);
  
  // Gestion du thème des barres de défilement (scrollbar)
  void SetScrollbarTheme(const flutter::EncodableMap& theme);
  void ApplyScrollbarThemeLive();

  // Doit être appelé chaque fois que la fenêtre native top-level qui
  // héberge cette instance change de position à l'écran (WM_MOVE /
  // WM_WINDOWPOSCHANGED). Sans cet appel, WebView2 positionne mal tout
  // ce qui est calculé en coordonnées écran pour un contrôle hébergé en
  // composition (menu contextuel par défaut, IME, etc.), car il n'a
  // aucun autre moyen de connaître la position réelle de la fenêtre.
  void NotifyWindowMoved();

  // Taille réelle (pixels) de la texture livrée à Flutter -> `onTextureSize`.
  void NotifyTextureSize(size_t width, size_t height);

  // Redimensionnement fluide (voir `SetSize`) : début / fin du déplacement-
  // redimensionnement modal de la fenêtre (WM_ENTERSIZEMOVE/WM_EXITSIZEMOVE),
  // et minuteries Win32 (`ResizeTimerProc`).
  void BeginSizeMove();
  void EndSizeMove();
  void OnResizeTimer(UINT_PTR timer_id);

  // Éléments personnalisés du menu contextuel (voir `ContextMenuItem` côté
  // Dart). Liste d'`EncodableMap` {id, name, icon(PNG, optionnel)}.
  void SetContextMenuItems(const flutter::EncodableList& items);

  // `onLoadResource` : actif seulement si Dart a fourni le callback.
  void SetInterceptResources(bool enabled) { intercept_resources_ = enabled; }
  void SetInterceptNavigation(bool enabled) { intercept_navigation_ = enabled; }
  void SetHandleNotifications(bool enabled);
  void SetHandleNotificationPermission(bool enabled) {
    handle_notification_permission_ = enabled;
  }

 private:
  struct CustomMenuItem {
    std::string id;
    std::wstring name;
    std::vector<uint8_t> icon_png;
  };

  // Ajoute les éléments personnalisés et retire les éléments par défaut
  // désactivés au menu WebView2 en cours de construction.
  void CustomizeContextMenu(ICoreWebView2ContextMenuRequestedEventArgs* args);

  void InitializeWebView2();
  void SetupResourceInterception();
  void SetupNotifications();
  HRESULT ReceiveNotification(ICoreWebView2NotificationReceivedEventArgs* args);
  void FinishNotification(int64_t id, bool clicked);
  void RemoveNotification(int64_t id);
  void SetupNotificationPermission();
  bool CreateCompositionSurface();
  void RegisterTexture();
  void ApplySettings(const flutter::EncodableMap& settings);
  void InjectBridgeScript();
  void HandleWebMessage(const std::wstring& raw);
  void SendScroll(double delta, bool horizontal);
  
  // Génère le CSS injecté pour appliquer dynamiquement le thème de la scrollbar
  std::wstring BuildScrollbarStyleScript() const;

  // Traduit un HCURSOR renvoyé par WebView2 (CursorChanged) en un
  // identifiant générique envoyé à Dart, qui le mappe vers un
  // SystemMouseCursor. Nécessaire car en mode composition, WebView2 ne
  // possède pas de HWND visible sur lequel poser le curseur système
  // lui-même : c'est la fenêtre Flutter qui doit le faire.
  static std::string CursorKindFromHandle(HCURSOR cursor);

  static std::wstring GetExecutableDir();
  std::wstring BuildAssetUrl(const std::string& asset_path);
  static std::wstring EscapeJsonString(const std::wstring& s);
  static std::wstring EncodableValueToJsonLiteral(
      const flutter::EncodableValue& value);
  static std::wstring DecodeJsonStringResult(const std::wstring& raw);
  static flutter::EncodableValue ParseJsonToEncodableValue(
      const std::wstring& json);

  HWND message_hwnd_;
  int64_t view_id_;
  int64_t texture_id_ = -1;

  std::string initial_url_;
  bool capture_initial_navigation_ = false;
  std::optional<UINT64> initial_navigation_id_;
  std::optional<bool> initial_navigation_failed_;
  std::string initial_asset_;
  std::string initial_file_;
  std::string user_data_folder_;
  flutter::EncodableMap initial_settings_;
  
  // Nouveaux membres pour la persistance des données et le thème des barres de défilement
  flutter::EncodableMap initial_data_;
  flutter::EncodableMap scrollbar_theme_;
  std::wstring scrollbar_css_script_;

  // `initialCss` (voir `WebviewWidget.initialCss` côté Dart) : réinjecté à
  // chaque navigation, au même titre que le CSS de sélection (voir
  // `InjectBridgeScript`).
  std::wstring initial_css_;

  bool is_navigating_internally_ = false;
  bool intercept_navigation_ = false;
  bool disable_context_menu_ = false;
  bool disable_long_press_links_ = false;
  std::wstring selection_css_color_;
  std::wstring selection_text_css_color_;
  bool disable_link_hover_preview_ = true;
  bool disable_printing_ = false;
  bool intercept_resources_ = false;
  bool handle_notifications_ = false;
  bool visible_ = true;
  BOOL script_dialogs_enabled_ = TRUE;
  struct ActiveNotification {
    Microsoft::WRL::ComPtr<ICoreWebView2Notification> notification;
    EventRegistrationToken close_token{};
    bool shown = false;
    std::optional<bool> early_click;
  };
  int64_t next_notification_id_ = 0;
  std::map<int64_t, ActiveNotification> notifications_;
  std::unique_ptr<flutter::MethodChannel<flutter::EncodableValue>>
      notifications_channel_;
  bool handle_notification_permission_ = false;
  std::unique_ptr<flutter::MethodChannel<flutter::EncodableValue>>
      permission_channel_;
  std::vector<std::wstring> intercepted_exts_;  // minuscules, sans point
  std::vector<CustomMenuItem> custom_menu_items_;
  std::vector<std::wstring> disabled_default_menu_items_;  // en minuscules

  // Passe à `false` à la destruction : les callbacks asynchrones WebView2
  // (environnement, contrôleur) qui capturent `this` s'en servent pour ne
  // rien toucher d'une instance déjà détruite.
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  Microsoft::WRL::ComPtr<ICoreWebView2Environment3> environment_;

  // `initialUserScripts` (voir `WebviewSettings.initialUserScripts` côté
  // Dart / `UserScript.toMap()`), partitionnés par moment d'injection.
  // Remplis par `ApplySettings`, consommés par `InjectBridgeScript`.
  std::vector<std::wstring> user_scripts_at_start_;
  std::vector<std::wstring> user_scripts_at_end_;

  float scale_factor_ = 1.0f;
  bool scale_applied_ = false;

  // -- Redimensionnement fluide ------------------------------------------
  // `target_*` : taille demandée par Dart (pixels physiques).
  // `applied_*` : bornes WebView2 réellement appliquées (>= cible en live).
  LONG target_width_ = 0;
  LONG target_height_ = 0;
  LONG applied_width_ = 0;
  LONG applied_height_ = 0;
  LONG tick_ref_width_ = 0;
  LONG tick_ref_height_ = 0;
  bool live_resize_ = false;
  bool in_size_move_ = false;
  ULONGLONG last_size_change_ms_ = 0;
  ULONGLONG last_reflow_ms_ = 0;
  UINT_PTR live_tick_timer_ = 0;
  UINT_PTR settle_timer_ = 0;
  void ApplyBounds(LONG width, LONG height);
  void EnterLiveResize();
  void SettleResize();
  void KillResizeTimers();
  POINT last_cursor_pos_ = {0, 0};
  VirtualKeyState virtual_keys_;
  double horizontal_scroll_remainder_ = 0.0;
  double vertical_scroll_remainder_ = 0.0;

  std::function<void(int64_t texture_id)> on_ready_;
  std::function<void(const std::string&)> on_error_;

  std::unique_ptr<flutter::MethodChannel<flutter::EncodableValue>> channel_;
  std::unique_ptr<flutter::TextureVariant> flutter_texture_;
  std::unique_ptr<TextureBridgeGpu> texture_bridge_;

  Microsoft::WRL::ComPtr<ICoreWebView2CompositionController>
      composition_controller_;
  Microsoft::WRL::ComPtr<ICoreWebView2Controller3> controller_;
  Microsoft::WRL::ComPtr<ICoreWebView2> webview_;
  Microsoft::WRL::ComPtr<ABI::Windows::UI::Composition::IVisual> surface_visual_;

  flutter::PluginRegistrarWindows* registrar_;
  WebviewPlatform* platform_;
};

class WebViewPlusPluginCApi : public flutter::Plugin {
 public:
  static void RegisterWithRegistrar(flutter::PluginRegistrarWindows* registrar);

  WebViewPlusPluginCApi(flutter::PluginRegistrarWindows* registrar);
  virtual ~WebViewPlusPluginCApi();

 private:
  flutter::PluginRegistrarWindows* registrar_;
};

}  // namespace webview_plus

extern "C" {
webview_plus_EXPORT void WebViewPlusPluginCApiRegisterWithRegistrar(
    FlutterDesktopPluginRegistrarRef registrar);
}

#endif  // FLUTTER_PLUGIN_webview_plus_PLUGIN_H_
