import 'dart:async';

import 'package:flutter/services.dart';

/// Called when a Windows WebView2 posts a notification. Return `true` after
/// displaying it, or `false` to let WebView2 display its own notification.
typedef WebviewWindowsNotificationCallback = FutureOr<bool> Function(
  WebviewWindowsNotification notification,
);

/// A notification posted by web content in a Windows WebView2.
class WebviewWindowsNotification {
  WebviewWindowsNotification._(this._channel, Map<Object?, Object?> data)
    : _id = data['id'] as int,
      origin = Uri.parse(data['origin'] as String),
      title = data['title'] as String,
      body = data['body'] as String,
      tag = data['tag'] as String,
      iconUri = _optionalUri(data['iconUri'] as String),
      bodyImageUri = _optionalUri(data['bodyImageUri'] as String),
      isSilent = data['isSilent'] as bool,
      requiresInteraction = data['requiresInteraction'] as bool,
      shouldRenotify = data['shouldRenotify'] as bool;

  final MethodChannel _channel;
  final int _id;
  final _closed = Completer<void>();

  final Uri origin;
  final String title;
  final String body;
  final String tag;
  final Uri? iconUri;
  final Uri? bodyImageUri;
  final bool isSilent;
  final bool requiresInteraction;
  final bool shouldRenotify;

  /// Completes when the host can remove its toast, including when the page
  /// closes it or the web view is disposed.
  Future<void> get closed => _closed.future;

  /// Dispatches a click to the page or its service worker.
  Future<void> reportClicked() => _report(clicked: true);

  /// Reports a dismissal by the host or by the user.
  Future<void> reportClosed() => _report(clicked: false);

  Future<void> _report({required bool clicked}) async {
    if (_closed.isCompleted) return;
    await _channel.invokeMethod<void>('finishNotification', {
      'id': _id,
      'clicked': clicked,
    });
  }

  static Uri? _optionalUri(String value) =>
      value.isEmpty ? null : Uri.tryParse(value);
}

/// Routes the native notification messages for a single Windows web view.
class WindowsNotificationHandler {
  WindowsNotificationHandler(int viewId, this._onReceived)
    : _channel = MethodChannel('webview_plus_$viewId/notifications') {
    _channel.setMethodCallHandler(_handle);
  }

  final MethodChannel _channel;
  final WebviewWindowsNotificationCallback _onReceived;
  final _active = <int, WebviewWindowsNotification>{};

  Future<Object?> _handle(MethodCall call) async {
    switch (call.method) {
      case 'notificationReceived':
        final notification = WebviewWindowsNotification._(
          _channel,
          call.arguments as Map<Object?, Object?>,
        );
        final id = notification._id;
        _active[id] = notification;
        var handled = false;
        try {
          handled = await Future.any([
            Future<bool>.sync(() => _onReceived(notification)),
            notification.closed.then((_) => false),
          ]);
          return handled;
        } finally {
          if (!handled) _close(id);
        }
      case 'notificationClosed':
        _close(call.arguments as int);
        return null;
      default:
        throw MissingPluginException();
    }
  }

  void _close(int id) => _active.remove(id)?._closed.complete();

  void dispose() {
    _channel.setMethodCallHandler(null);
    for (final notification in _active.values) {
      notification._closed.complete();
    }
    _active.clear();
  }
}
