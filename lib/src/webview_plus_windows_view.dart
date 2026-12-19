part of 'webview_plus_widget.dart';

/// Owns a Windows WebView2 that can be reused by successive [WebviewWidget]s.
/// Attach it to one widget at a time in the same Flutter window. Disposing that
/// widget hides the native view and leaves the page running. The owner must
/// call [close] when the browser is no longer needed.
class WebviewPlusWindowsView {
  static const _channel = MethodChannel('plugins.noam.me/webview_plus_windows');
  static int _nextId = DateTime.now().microsecondsSinceEpoch;

  final int _id = _nextId++;
  Object? _owner;
  Future<int>? _creation;
  Future<void> _visibility = Future<void>.value();
  Future<void>? _closing;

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
      hasNavigationRequestCallback:
          options['hasNavigationRequestCallback'] as bool,
    ).then((_) => creation);
  }

  Future<int> _create(Map<String, Object?> options) async {
    final result = await _channel.invokeMapMethod<String, Object?>('create', {
      ...options,
      'viewId': _id,
    });
    return result?['textureId'] as int? ??
        (throw StateError('The Windows web view returned no texture.'));
  }

  Future<void> _detach(Object owner) {
    if (!identical(_owner, owner)) return Future<void>.value();
    _owner = null;
    return _setVisibility('park');
  }

  Future<void> _setVisibility(
    String method, {
    bool? hasNavigationRequestCallback,
  }) {
    final result = _visibility.then((_) async {
      await _creation;
      if (_closing != null) return;
      await _channel.invokeMethod<void>(method, {
        'viewId': _id,
        'hasNavigationRequestCallback': ?hasNavigationRequestCallback,
      });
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
