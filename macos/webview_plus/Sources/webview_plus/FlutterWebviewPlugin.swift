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
      case "getCookies":
        getCookies(arguments: call.arguments, result: result)
      case "setCookies":
        setCookies(arguments: call.arguments, result: result)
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

// -- WebviewCookieManager ---------------------------------------------------

private func getCookies(arguments: Any?, result: @escaping FlutterResult) {
  guard let args = arguments as? [String: Any],
        let address = args["url"] as? String,
        let url = URLComponents(string: address),
        let host = url.host else {
    result(nil)
    return
  }
  let path = url.path.isEmpty ? "/" : url.path
  WKWebsiteDataStore.default().httpCookieStore.getAllCookies { cookies in
    let now = Date()
    let matching = cookies.filter { cookie in
      let domain = cookie.domain
      let domainMatches = domain.hasPrefix(".")
        ? host == String(domain.dropFirst()) || host.hasSuffix(domain)
        : host == domain
      let prefix = cookie.path.hasSuffix("/") ? cookie.path : cookie.path + "/"
      let pathMatches = path == cookie.path || path.hasPrefix(prefix)
      let alive = cookie.expiresDate.map { $0 > now } ?? true
      return domainMatches && pathMatches && alive && (url.scheme == "https" || !cookie.isSecure)
    }
    result(matching.isEmpty ? nil : matching.map { "\($0.name)=\($0.value)" }.joined(separator: "; "))
  }
}

private func setCookies(arguments: Any?, result: @escaping FlutterResult) {
  guard let args = arguments as? [String: Any],
        let address = args["url"] as? String,
        let url = URL(string: address),
        let headers = args["cookies"] as? [String] else {
    result(nil)
    return
  }
  let store = WKWebsiteDataStore.default().httpCookieStore
  let group = DispatchGroup()
  for header in headers {
    for cookie in HTTPCookie.cookies(withResponseHeaderFields: ["Set-Cookie": header], for: url) {
      group.enter()
      store.setCookie(cookie) { group.leave() }
    }
  }
  group.notify(queue: .main) { result(nil) }
}
