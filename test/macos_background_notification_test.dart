import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:webview_plus/webview_plus.dart';

void main() {
  const info = MethodChannel('plugins.noam.me/webview_plus_info');
  const codec = StandardMethodCodec();

  testWidgets(
    'the retained macOS view receives notifications before, during and after attachment',
    (tester) async {
      final messenger = tester.binding.defaultBinaryMessenger;
      final calls = <MethodCall>[];
      final notifications = <String?>[];
      final controllers = <WebviewPlusController>[];
      late int id;
      messenger.setMockMethodCallHandler(info, (call) async {
        calls.add(call);
        if (call.method == 'startMacOSSession') {
          id = call.arguments['macOSSessionId'] as int;
          messenger.setMockMethodCallHandler(
            MethodChannel('webview_plus_$id'),
            (call) async {
              if (call.method == 'dispatchNotificationClick') calls.add(call);
              return null;
            },
          );
        }
        return null;
      });
      messenger.setMockMethodCallHandler(SystemChannels.platform_views, (
        call,
      ) async {
        if (call.method == 'create') {
          final data = call.arguments['params'] as Uint8List;
          expect(
            const StandardMessageCodec().decodeMessage(
              ByteData.sublistView(data),
            ),
            {'macOSSessionId': id},
          );
        }
        return null;
      });
      addTearDown(() {
        messenger.setMockMethodCallHandler(info, null);
        messenger.setMockMethodCallHandler(SystemChannels.platform_views, null);
        messenger.setMockMethodCallHandler(
          MethodChannel('webview_plus_$id'),
          null,
        );
      });
      final view = WebviewPlusMacOSView(
        onNotificationReceived:
            (
              id, {
              required origin,
              required title,
              required body,
              required silent,
            }) {
              expect(origin, Uri.parse('https://example.test'));
              notifications.add(title);
              return true;
            },
      );
      await view.startInBackground(url: Uri.parse('https://example.test/'));
      expect(calls.single.arguments['handlesMacOSNotifications'], isTrue);

      Future<Object?> notification(String? title) async {
        final response = await messenger.handlePlatformMessage(
          'webview_plus_$id',
          codec.encodeMethodCall(
            MethodCall('onNotification', {
              'id': 42,
              'origin': 'https://example.test',
              'title': title,
              'silent': true,
            }),
          ),
          (_) {},
        );
        return response == null ? null : codec.decodeEnvelope(response);
      }

      expect(await notification('Before opening'), isTrue);
      await view.reportNotificationClicked(42);

      Future<void> mount(String url) async {
        await tester.pumpWidget(
          MaterialApp(
            home: WebviewWidget(
              macOSView: view,
              initialUrl: url,
              onWebViewCreated: controllers.add,
            ),
          ),
        );
        await tester.pump();
        await tester.pump();
        expect(find.byType(AppKitView), findsOneWidget);
      }

      await mount('https://example.test/ignored');
      expect(await notification('Attached'), isTrue);
      await tester.pumpWidget(const SizedBox.shrink());
      expect(await notification(null), isTrue);
      await mount('https://example.test/still-ignored');
      expect(controllers, hasLength(2));
      await tester.pumpWidget(const SizedBox.shrink());

      await view.close();
      await view.close();
      expect(await notification('Closed'), isNull);
      expect(notifications, ['Before opening', 'Attached', null]);
      expect(calls.map((call) => call.method), [
        'startMacOSSession',
        'dispatchNotificationClick',
        'closeMacOSSession',
      ]);
    },
    variant: const TargetPlatformVariant({TargetPlatform.macOS}),
  );
}
