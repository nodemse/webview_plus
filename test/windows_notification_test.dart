import 'dart:async';

import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:webview_plus/src/webview_plus_windows_notification.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  const channel = MethodChannel('webview_plus_4/notifications');
  const codec = StandardMethodCodec();
  final messenger =
      TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
  const payload = {
    'id': 5,
    'origin': 'https://example.test',
    'title': 'A test notification',
    'body': 'From a site',
    'tag': 'one',
    'iconUri': '',
    'bodyImageUri': '',
    'isSilent': true,
    'requiresInteraction': false,
    'shouldRenotify': false,
  };

  Future<Object?> send(String method, Object arguments) async {
    final response = await messenger.handlePlatformMessage(
      channel.name,
      codec.encodeMethodCall(MethodCall(method, arguments)),
      (_) {},
    );
    return codec.decodeEnvelope(response!);
  }

  test(
    'a handled notification forwards the click to its own web view',
    () async {
      late WebviewWindowsNotification notification;
      final handler = WindowsNotificationHandler(4, (value) {
        notification = value;
        return true;
      });
      final commands = <MethodCall>[];
      messenger.setMockMethodCallHandler(channel, (call) async {
        commands.add(call);
        return null;
      });
      addTearDown(handler.dispose);
      addTearDown(() => messenger.setMockMethodCallHandler(channel, null));

      expect(await send('notificationReceived', payload), isTrue);
      expect(notification.origin, Uri.parse('https://example.test'));
      expect(notification.title, 'A test notification');
      expect(notification.isSilent, isTrue);
      await notification.reportClicked();
      expect(commands.single.method, 'finishNotification');
      expect(commands.single.arguments, {'id': 5, 'clicked': true});

      await send('notificationClosed', 5);
      await notification.closed;
      await notification.reportClosed();
      expect(commands, hasLength(1));
    },
  );

  test(
    'declining a notification leaves the default presentation available',
    () async {
      late WebviewWindowsNotification notification;
      final handler = WindowsNotificationHandler(4, (value) {
        notification = value;
        return false;
      });
      addTearDown(handler.dispose);

      expect(await send('notificationReceived', payload), isFalse);
      await notification.closed;
    },
  );

  test('disposing the view releases a deferred notification', () async {
    final callbackEntered = Completer<void>();
    final decision = Completer<bool>();
    final handler = WindowsNotificationHandler(4, (value) {
      callbackEntered.complete();
      return decision.future;
    });
    final result = send('notificationReceived', payload);
    await callbackEntered.future;
    handler.dispose();
    expect(await result, isFalse);
    decision.complete(true);
  });
}
