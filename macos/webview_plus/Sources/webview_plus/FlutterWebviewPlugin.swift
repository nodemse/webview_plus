import Cocoa
import FlutterMacOS
import WebKit

public class WebviewPlusPlugin: NSObject, FlutterPlugin {
  public static func register(with registrar: FlutterPluginRegistrar) {
    let channel = FlutterMethodChannel(name: "webview_plus", binaryMessenger: registrar.messenger)
    let instance = WebviewPlusPlugin()
    registrar.addMethodCallDelegate(instance, channel: channel)

    // Enregistre la factory de PlatformView native (WKWebview)
    let factory = WebviewPlusFactory(registrar: registrar)
    registrar.register(factory, withId: "plugins.noam.me/webview_plus")

    // Canal global partagé avec les autres plateformes pour les API qui ne
    // sont pas rattachées à une instance de Webview précise (voir
    // `WebviewCacheManager` et `WebviewPlusController.setWebContentsDebuggingEnabled`
    // côté Dart).
    let infoChannel = FlutterMethodChannel(
      name: "plugins.noam.me/webview_plus_info", binaryMessenger: registrar.messenger)
    infoChannel.setMethodCallHandler { call, result in
      switch call.method {
      case "clearCache":
        clearWebsiteData(ofTypes: [WKWebsiteDataTypeDiskCache, WKWebsiteDataTypeMemoryCache], result: result)
      case "clearCookies":
        clearWebsiteData(ofTypes: [WKWebsiteDataTypeCookies], result: result)
      case "clearAllData":
        clearWebsiteData(ofTypes: WKWebsiteDataStore.allWebsiteDataTypes(), result: result)
      case "warmUp":
        WebviewPlusPlugin.warmUpWebKit()
        result(nil)
      case "startMacOSSession":
        guard let parameters = call.arguments as? [String: Any?],
              let id = parameters["macOSSessionId"] as? NSNumber, id.int64Value < 0 else {
          result(FlutterError(code: "INVALID_ARGUMENT", message: "Missing macOS browser session ID.", details: nil))
          return
        }
        factory.startSession(id.int64Value, parameters: parameters)
        result(nil)
      case "closeMacOSSession":
        if let id = call.arguments as? NSNumber { factory.closeSession(id.int64Value) }
        result(nil)
      case "setWebContentsDebuggingEnabled":
        let args = call.arguments as? [String: Any]
        let enabled = (args?["enabled"] as? Bool) ?? true
        WebviewPlusPlatformView.setWebContentsDebuggingEnabled(enabled)
        result(nil)
      default:
        result(FlutterMethodNotImplemented)
      }
    }
  }

  /// Préchauffage : une `WKWebView` jetable qui charge `about:blank` fait
  /// démarrer le processus WebContent AVANT la première vraie Webview (coût
  /// notable au tout premier affichage). Libérée après quelques secondes.
  private static var warmView: WKWebView?
  static func warmUpWebKit() {
    guard warmView == nil else { return }
    let view = WKWebView(frame: .zero, configuration: WKWebViewConfiguration())
    view.loadHTMLString("", baseURL: nil)
    warmView = view
    DispatchQueue.main.asyncAfter(deadline: .now() + 20) { warmView = nil }
  }

  /// Vide les données de `WKWebsiteDataStore.default()` (voir
  /// `WebviewCacheManager` côté Dart) : ne nécessite aucune `WKWebView` déjà
  /// créée, contrairement à l'équivalent Windows.
  private static func clearWebsiteData(ofTypes types: Set<String>, result: @escaping FlutterResult) {
    WKWebsiteDataStore.default().removeData(ofTypes: types, modifiedSince: .distantPast) {
      result(nil)
    }
  }

  public func handle(_ call: FlutterMethodCall, result: @escaping FlutterResult) {
    switch call.method {
    case "getPlatformVersion":
      result("macOS " + ProcessInfo.processInfo.operatingSystemVersionString)
    default:
      result(FlutterMethodNotImplemented)
    }
  }
}