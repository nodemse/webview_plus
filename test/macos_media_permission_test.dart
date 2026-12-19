import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:webview_plus/webview_plus.dart';

void main() {
  const codec = StandardMethodCodec();

  testWidgets(
    'the macOS widget handles explicit media decisions and can clear saved choices',
    (tester) async {
      final messenger = tester.binding.defaultBinaryMessenger;
      late int id;
      final calls = <MethodCall>[];
      final decisions = <Set<WebviewMacOSMediaDevice>>[];
      late WebviewBaseController controller;
      messenger.setMockMethodCallHandler(SystemChannels.platform_views, (
        call,
      ) async {
        if (call.method != 'create') return null;
        id = call.arguments['id'] as int;
        final params = const StandardMessageCodec().decodeMessage(
          ByteData.sublistView(call.arguments['params'] as Uint8List),
        ) as Map;
        expect(params['handlesMacOSMediaPermission'], isTrue);
        expect(
          params['initialSettings']['macOSRememberMediaPermissions'],
          isTrue,
        );
        messenger.setMockMethodCallHandler(MethodChannel('webview_plus_$id'), (
          call,
        ) async {
          calls.add(call);
          return null;
        });
        return null;
      });
      addTearDown(() {
        messenger.setMockMethodCallHandler(SystemChannels.platform_views, null);
        messenger.setMockMethodCallHandler(
          MethodChannel('webview_plus_$id'),
          null,
        );
      });

      await tester.pumpWidget(
        MaterialApp(
          home: WebviewWidget(
            initialSettings: const WebviewSettings(
              macOSRememberMediaPermissions: true,
            ),
            onWebViewCreated: (value) =>
                controller = value as WebviewBaseController,
            onMacOSMediaPermissionRequested: (origin, devices) {
              expect(origin, Uri.parse('https://example.test'));
              decisions.add(devices);
              return devices.contains(WebviewMacOSMediaDevice.microphone);
            },
          ),
        ),
      );
      await tester.pump();

      Future<Object?> request(List<String> devices) async {
        final response = await messenger.handlePlatformMessage(
          'webview_plus_$id',
          codec.encodeMethodCall(
            MethodCall('onMacOSMediaPermissionRequested', {
              'origin': 'https://example.test',
              'resources': devices,
            }),
          ),
          (_) {},
        );
        return response == null ? null : codec.decodeEnvelope(response);
      }

      expect(await request(['microphone', 'camera']), isTrue);
      expect(await request(['camera']), isFalse);
      expect(await request(['invalid']), isNull);
      expect(decisions, [
        {WebviewMacOSMediaDevice.microphone, WebviewMacOSMediaDevice.camera},
        {WebviewMacOSMediaDevice.camera},
      ]);

      await controller.clearMacOSMediaPermissions();
      expect(
        calls.map((call) => call.method),
        contains('clearMacOSMediaPermissions'),
      );
    },
    variant: const TargetPlatformVariant({TargetPlatform.macOS}),
  );

  test('remembering macOS media permissions is opt-in', () {
    expect(
      const WebviewSettings().toMap(),
      isNot(contains('macOSRememberMediaPermissions')),
    );
  });
}
