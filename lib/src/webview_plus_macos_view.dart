part of 'webview_plus_widget.dart';

/// Owns a macOS WKWebView independently of its [WebviewWidget].
///
/// The same native browser can move between widgets in one Flutter window.
/// Attach it to one widget at a time and call [close] when it is no longer needed.
class WebviewPlusMacOSView {
  WebviewPlusMacOSView({this.onNotificationReceived});

  static const _channel = MethodChannel('plugins.noam.me/webview_plus_info');
  // Flutter allocates nonnegative IDs to normal platform views.
  static int _nextId = -1;

  final int _id = _nextId--;
  Object? _owner;
  Future<void>? _creation;
  Future<void>? _closing;

  /// Handles notifications even when the browser has no attached widget.
  final WebviewMacOSNotificationCallback? onNotificationReceived;

  /// Loads a web page once, before its first widget is attached.
  ///
  /// The app must have a Flutter window. On later attachment the widget displays
  /// the existing document. Set [onNotificationReceived] on this handle before
  /// starting if the app should receive notifications while parked.
  Future<void> startInBackground({
    required Uri url,
    WebviewSettings settings = const WebviewSettings(),
  }) async {
    if (!url.hasAuthority || !['https', 'http'].contains(url.scheme)) {
      throw ArgumentError.value(url, 'url', 'Expected an HTTP or HTTPS URL.');
    }
    await _ensureStarted({
      'initialUrl': url.toString(),
      'initialSettings': settings.toMap(),
    });
  }

  /// Reports a click on a notification displayed by the host.
  Future<void> reportNotificationClicked(int id) async {
    if (_closing != null || _creation == null) return;
    await _creation;
    if (_closing != null) return;
    await MethodChannel('webview_plus_$_id')
        .invokeMethod<void>('dispatchNotificationClick', id);
  }

  Future<void> _ensureStarted(Map<String, Object?> options) async {
    if (_closing != null) throw StateError('The macOS web view is closed.');
    if (kIsWeb || defaultTargetPlatform != TargetPlatform.macOS) {
      throw UnsupportedError('Retained WKWebView is available on macOS only.');
    }
    if (_creation case final creation?) return creation;
    if (_owner == null) _bindBackgroundCallbacks();
    final pending = _channel.invokeMethod<void>('startMacOSSession', {
      ...options,
      'macOSSessionId': _id,
      'handlesMacOSNotifications':
          onNotificationReceived != null ||
          options['handlesMacOSNotifications'] == true,
    });
    _creation = pending;
    try {
      await pending;
    } catch (_) {
      if (_closing == null) _creation = null;
      rethrow;
    }
  }

  Future<void> _attach(
    Object owner,
    Map<String, Object?> options,
    VoidCallback bindCallbacks,
  ) async {
    if (_closing != null) throw StateError('The macOS web view is closed.');
    if (_owner != null) {
      throw StateError('The macOS web view already has an attached widget.');
    }
    _owner = owner;
    try {
      bindCallbacks();
      await _ensureStarted(options);
    } catch (_) {
      _detach(owner);
      rethrow;
    }
  }

  void _detach(Object owner) {
    if (!identical(_owner, owner)) return;
    _owner = null;
    if (_closing == null) _bindBackgroundCallbacks();
  }

  void _bindBackgroundCallbacks() {
    WebviewBaseController.init(
      _id,
      onMacOSNotificationReceived: onNotificationReceived,
    );
  }

  /// Releases the browser. Remove any attached widget before calling this.
  Future<void> close() => _closing ??= _dispose();

  Future<void> _dispose() async {
    try {
      if (_creation case final creation?) {
        try {
          await creation;
        } finally {
          await _channel.invokeMethod<void>('closeMacOSSession', _id);
        }
      }
    } finally {
      MethodChannel('webview_plus_$_id').setMethodCallHandler(null);
    }
  }
}
