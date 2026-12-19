import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:webview_plus/webview_plus.dart';

void main() {
  final windows = TargetPlatformVariant({TargetPlatform.windows});

  testWidgets('checks the runtime without creating a web view', (tester) async {
    const info = MethodChannel('plugins.noam.me/webview_plus_info');
    final messenger = tester.binding.defaultBinaryMessenger;
    final methods = <String>[];
    messenger.setMockMethodCallHandler(info, (call) async {
      methods.add(call.method);
      return true;
    });
    addTearDown(() => messenger.setMockMethodCallHandler(info, null));
    expect(await WebViewEnvironment.isWindowsRuntimeAvailable(), isTrue);
    expect(methods, ['isRuntimeAvailable']);
  }, variant: windows);

  testWidgets('reports a native creation failure to the widget', (
    tester,
  ) async {
    const channel = MethodChannel('plugins.noam.me/webview_plus_windows');
    final messenger = tester.binding.defaultBinaryMessenger;
    final errors = <Object>[];
    messenger.setMockMethodCallHandler(channel, (call) async {
      if (call.method == 'create') {
        throw PlatformException(code: 'creation_failed');
      }
      return null;
    });
    addTearDown(() => messenger.setMockMethodCallHandler(channel, null));
    await tester.pumpWidget(
      MaterialApp(
        home: WebviewWidget(
          onCreationError: errors.add,
          onWebViewCreated: (_) => fail('The browser should not have started'),
        ),
      ),
    );
    await tester.pump();
    expect(
      errors.single,
      isA<PlatformException>().having(
        (error) => error.code,
        'code',
        'creation_failed',
      ),
    );
    await tester.pumpWidget(const SizedBox.shrink());
  }, variant: windows);
}
