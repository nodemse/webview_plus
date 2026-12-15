import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

/// Paramètres de configuration simplifiés pour l'environnement de la WebView.
class WebViewEnvironmentSettings {
  /// Le chemin absolu du répertoire où seront stockées les données utilisateur (cache, cookies, etc.).
  final String? userDataFolder;

  WebViewEnvironmentSettings({this.userDataFolder});

  Map<String, dynamic> toMap() {
    return {'userDataFolder': userDataFolder};
  }
}

/// Instance simplifiée représentant l'environnement d'exécution de la WebView (notamment pour Windows).
class WebViewEnvironment {
  /// L'identifiant interne généré automatiquement pour faire le pont avec le code natif.
  final String id;

  /// Les paramètres de configuration appliqués à cet environnement.
  final WebViewEnvironmentSettings? settings;

  /// Whether this Windows process can find a WebView2 Runtime. Returns false
  /// on other platforms and does not create an environment or a browser.
  static Future<bool> isWindowsRuntimeAvailable() async {
    if (kIsWeb || defaultTargetPlatform != TargetPlatform.windows) return false;
    try {
      return await const MethodChannel('plugins.noam.me/webview_plus_info')
              .invokeMethod<bool>('isRuntimeAvailable') ??
          false;
    } on MissingPluginException {
      return false;
    }
  }

  WebViewEnvironment._({required this.id, this.settings});

  /// Crée un nouvel environnement WebView avec les paramètres spécifiés.
  static Future<WebViewEnvironment> create({
    WebViewEnvironmentSettings? settings,
  }) async {
    // Génère un ID unique pour cet environnement (ex: timestamp ou uuid simple)
    final String uniqueId = DateTime.now().microsecondsSinceEpoch.toString();

    // Windows : démarre dès maintenant, côté natif, l'environnement WebView2
    // de ce dossier de données (processus navigateur) et un contrôleur de
    // réserve. La première `WebviewWidget` les adopte : plus d'attente de
    // 1-2 s à l'ouverture de la première Webview. Best-effort.
    if (!kIsWeb && defaultTargetPlatform == TargetPlatform.windows) {
      try {
        await const MethodChannel('plugins.noam.me/webview_plus_info')
            .invokeMethod<void>('prewarm', <String, dynamic>{
              'userDataFolder': settings?.userDataFolder,
            });
      } catch (_) {}
    }

    return WebViewEnvironment._(id: uniqueId, settings: settings);
  }
}
