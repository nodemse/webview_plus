import 'package:flutter/services.dart';

import 'webview_plus_controller.dart';

/// Opt-in owner of a Linux native view, independent of Flutter widget lifetime.
class WebviewPlusLinuxView {
  WebviewPlusLinuxView(this.id, this.controller);
  static const channel = MethodChannel('plugins.noam.me/webview_plus_linux');
  final WebviewBaseController controller;
  final int id;
  Map<dynamic, dynamic>? _surface;
  Future<Map<dynamic, dynamic>>? _creating;
  bool _closed = false;
  int attachment = 0;

  Future<Map<dynamic, dynamic>> attach(Map<String, dynamic> parameters) {
    if (_closed) throw StateError('Linux view closed');
    attachment++;
    return _creating ??= _create(parameters);
  }

  Future<Map<dynamic, dynamic>> _create(Map<String, dynamic> parameters) async {
    try {
      _surface = await channel.invokeMapMethod<dynamic, dynamic>('create', {
        ...parameters,
        'viewId': id,
        'retainedSession': true,
      });
      if (_surface == null) throw StateError('Linux view creation failed');
      return _surface!;
    } catch (_) {
      _creating = null;
      rethrow;
    }
  }

  Future<void> park([int? lease]) async {
    if (_closed || (lease != null && lease != attachment)) return;
    await channel.invokeMethod<void>('setVisible', {
      'viewId': id,
      'visible': false,
    });
  }

  Future<void> close() async {
    if (_closed) return;
    _closed = true;
    await _creating?.catchError((Object _) => <dynamic, dynamic>{});
    await channel.invokeMethod<void>('dispose', {'viewId': id});
  }
}
