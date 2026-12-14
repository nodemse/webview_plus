import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:webview_plus/webview_plus.dart';

void main() {
  const windowsChannel = MethodChannel('plugins.noam.me/webview_plus_windows');
  const codec = StandardMethodCodec();
  final windows = TargetPlatformVariant({TargetPlatform.windows});

  for (final decision in [true, false, null]) {
    testWidgets('returns the host decision $decision to WebView2', (
      tester,
    ) async {
      final messenger = tester.binding.defaultBinaryMessenger;
      late int id;
      messenger.setMockMethodCallHandler(windowsChannel, (call) async {
        if (call.method != 'create') return null;
        id = call.arguments['viewId'] as int;
        expect(call.arguments['hasNotificationPermissionCallback'], isTrue);
        return {'textureId': 4};
      });
      addTearDown(
        () => messenger.setMockMethodCallHandler(windowsChannel, null),
      );
      await tester.pumpWidget(
        MaterialApp(
          home: WebviewWidget(
            onNotificationPermissionRequested: (origin) async {
              expect(origin, Uri.parse('https://example.test'));
              return decision;
            },
          ),
        ),
      );
      final response = await messenger.handlePlatformMessage(
        'webview_plus_$id/permissions',
        codec.encodeMethodCall(
          const MethodCall(
            'notificationPermissionRequested',
            'https://example.test',
          ),
        ),
        (_) {},
      );
      expect(codec.decodeEnvelope(response!), decision);
    }, variant: windows);
  }

  testWidgets('disposing the view releases a deferred permission request', (
    tester,
  ) async {
    final messenger = tester.binding.defaultBinaryMessenger;
    late int id;
    messenger.setMockMethodCallHandler(windowsChannel, (call) async {
      if (call.method != 'create') return null;
      id = call.arguments['viewId'] as int;
      return {'textureId': 4};
    });
    addTearDown(() => messenger.setMockMethodCallHandler(windowsChannel, null));
    final decision = Completer<bool?>();
    var requested = false;
    await tester.pumpWidget(
      MaterialApp(
        home: WebviewWidget(
          onNotificationPermissionRequested: (_) {
            requested = true;
            return decision.future;
          },
        ),
      ),
    );

    final response = messenger.handlePlatformMessage(
      'webview_plus_$id/permissions',
      codec.encodeMethodCall(
        const MethodCall(
          'notificationPermissionRequested',
          'https://example.test',
        ),
      ),
      (_) {},
    );
    await tester.pump();
    expect(requested, isTrue);
    await tester.pumpWidget(const SizedBox.shrink());
    expect(codec.decodeEnvelope((await response)!), isNull);
    decision.complete(true);
  }, variant: windows);

  testWidgets('the permission bridge is opt-in', (tester) async {
    final messenger = tester.binding.defaultBinaryMessenger;
    var created = false;
    messenger.setMockMethodCallHandler(windowsChannel, (call) async {
      if (call.method != 'create') return null;
      created = true;
      expect(call.arguments['hasNotificationPermissionCallback'], isFalse);
      return {'textureId': 4};
    });
    addTearDown(() => messenger.setMockMethodCallHandler(windowsChannel, null));
    await tester.pumpWidget(const MaterialApp(home: WebviewWidget()));
    expect(created, isTrue);
  }, variant: windows);
}
