part of 'webview_plus_widget.dart';

/// Owns a Windows WebView2 that can be reused by successive [WebviewWidget]s.
/// Attach it to one widget at a time in the same Flutter window. Disposing that
/// widget hides the native view and leaves the page running. The owner must
/// call [close] when the browser is no longer needed.
class WebviewPlusWindowsView {
  WebviewPlusWindowsView({this.onWindowsNotificationReceived});

  static const _channel = MethodChannel('plugins.noam.me/webview_plus_windows');
  static int _nextId = DateTime.now().microsecondsSinceEpoch;

  final int _id = _nextId++;
  Object? _owner;
  Future<int>? _creation;
  Future<void> _visibility = Future<void>.value();
  Future<void>? _closing;
  WindowsNotificationHandler? _notifications;

  /// Owns notification presentation for the lifetime of this browser, even
  /// when no widget is attached. Takes precedence over the widget callback.
  final WebviewWindowsNotificationCallback? onWindowsNotificationReceived;

  /// Starts loading [initialUrl] on Windows without showing the browser.
  /// The first initialization determines the page, environment and settings.
  /// Passing this handle to a widget later shows the same browser.
  Future<void> startInBackground({
    required String initialUrl,
    WebViewEnvironment? webViewEnvironment,
    WebviewSettings initialSettings = const WebviewSettings(),
  }) async {
    if (kIsWeb || defaultTargetPlatform != TargetPlatform.windows) {
      throw UnsupportedError(
        'Background WebView2 is only available on Windows.',
      );
    }
    if (_closing != null) throw StateError('The Windows web view is closed.');
    await (_creation ??= _create({
      'initialUrl': initialUrl,
      'initialSettings': initialSettings.toMap(),
      'userDataFolder': webViewEnvironment?.settings?.userDataFolder,
      'startsHidden': true,
    }));
  }

  /// Whether [startInBackground] failed to load its initial URL.
  /// Returns null if there was no preload or its result is still pending.
  Future<bool?> getInitialNavigationFailed() async {
    if (_closing != null || _creation == null) return null;
    await _creation;
    if (_closing != null) return null;
    return MethodChannel('webview_plus_$_id')
        .invokeMethod<bool>('getInitialNavigationFailed');
  }

  Future<int> _attach(Object owner, Map<String, Object?> options) {
    if (_closing != null) throw StateError('The Windows web view is closed.');
    if (_owner != null) {
      throw StateError('The Windows web view already has an attached widget.');
    }
    _owner = owner;
    final creation = _creation;
    if (creation == null) return _creation = _create(options);
    return _setVisibility(
      'resume',
      callbacks: {
        'hasNavigationRequestCallback':
            options['hasNavigationRequestCallback'] == true,
        'hasWindowsNotificationCallback':
            _notifications != null ||
            options['hasWindowsNotificationCallback'] == true,
        'hasNotificationPermissionCallback':
            options['hasNotificationPermissionCallback'] == true,
      },
    ).then((_) => creation);
  }

  Future<int> _create(Map<String, Object?> options) async {
    if (onWindowsNotificationReceived case final callback?) {
      _notifications = WindowsNotificationHandler(_id, callback);
    }
    try {
      final result = await _channel.invokeMapMethod<String, Object?>('create', {
        ...options,
        'viewId': _id,
        if (_notifications != null) 'hasWindowsNotificationCallback': true,
      });
      return result?['textureId'] as int? ??
          (throw StateError('The Windows web view returned no texture.'));
    } catch (_) {
      _notifications?.dispose();
      _notifications = null;
      rethrow;
    }
  }

  Future<void> _detach(Object owner) {
    if (!identical(_owner, owner)) return Future<void>.value();
    _owner = null;
    return _setVisibility('park');
  }

  Future<void> _setVisibility(
    String method, {
    Map<String, Object?> callbacks = const {},
  }) {
    final result = _visibility.then((_) async {
      await _creation;
      if (_closing != null) return;
      await _channel.invokeMethod<void>(method, {'viewId': _id, ...callbacks});
    });
    // Keep commands ordered when one widget leaves as another enters.
    _visibility = result.then<void>(
      (_) {},
      onError: (Object _, StackTrace _) {},
    );
    return result;
  }

  /// Releases the native browser. A closed instance cannot be reattached.
  /// Remove the attached widget before closing its browser.
  Future<void> close() => _closing ??= _dispose();

  Future<void> _dispose() async {
    _notifications?.dispose();
    _notifications = null;
    final creation = _creation;
    if (creation == null) return;
    await _visibility;
    try {
      await creation;
    } finally {
      MethodChannel('webview_plus_$_id').setMethodCallHandler(null);
      await _channel.invokeMethod<void>('dispose', {'viewId': _id});
    }
  }
}
