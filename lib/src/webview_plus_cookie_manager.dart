import 'package:flutter/services.dart';

/// Lit et écrit les cookies des Webviews, y compris les cookies `HttpOnly`
/// invisibles en JavaScript. Permet, après une connexion faite dans une Webview,
/// d'interroger un serveur directement depuis Dart avec la même session.
///
/// Les cookies donnent accès au compte : ne les journalisez pas et ne les
/// envoyez qu'au site qui les a posés.
///
/// - Android : `CookieManager`.
/// - iOS/macOS : `WKWebsiteDataStore.default()`.
/// - Windows : profil du dernier [WebViewEnvironment.create] (sinon le profil
///   par défaut). Aucune Webview affichée n'est nécessaire.
/// - Linux : contexte WebKit par défaut (sans `userDataFolder`).
/// - Web : non disponible.
class WebviewCookieManager {
  WebviewCookieManager._();

  static const MethodChannel _channel = MethodChannel(
    'plugins.noam.me/webview_plus_info',
  );

  /// Valeur de l'en-tête `Cookie` à envoyer à [url] (`a=1; b=2`), ou `null`
  /// s'il n'y a aucun cookie ou si la plateforme ne permet pas de les lire.
  static Future<String?> getCookies(String url) async {
    try {
      final cookies = await _channel.invokeMethod<String>('getCookies', {
        'url': url,
      });
      return cookies == null || cookies.isEmpty ? null : cookies;
    } on MissingPluginException {
      return null;
    }
  }

  /// Enregistre des en-têtes `Set-Cookie` reçus de [url] (cookies renouvelés).
  static Future<void> setCookies(
    String url,
    List<String> setCookieHeaders,
  ) async {
    try {
      await _channel.invokeMethod<void>('setCookies', {
        'url': url,
        'cookies': setCookieHeaders,
      });
    } on MissingPluginException {
      // Plateforme sans cette API : rien à faire
    }
  }
}
