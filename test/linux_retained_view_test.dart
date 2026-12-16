import 'dart:async';

import 'package:flutter/services.dart';
import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:webview_plus/webview_plus.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  final messenger =
      TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
  test('concurrent attaches create once; an old lease cannot hide the current widget', () async {
    final calls = <MethodCall>[];
    messenger.setMockMethodCallHandler(WebviewPlusLinuxView.channel, (
      call,
    ) async {
      calls.add(call);
      return call.method == 'create' ? {'embedded': true} : null;
    });
    final view = WebviewPlusLinuxView(42, WebviewBaseController.init(42));
    await Future.wait([view.attach({}), view.attach({})]);
    expect(calls.where((c) => c.method == 'create'), hasLength(1));
    await view.park(view.attachment - 1);
    expect(calls.where((c) => c.method == 'setVisible'), isEmpty);
    await view.park(view.attachment);
    expect(calls.last.method, 'setVisible');
    await view.close();
    await view.close();
    expect(calls.where((c) => c.method == 'dispose'), hasLength(1));
    messenger.setMockMethodCallHandler(WebviewPlusLinuxView.channel, null);
  });
  test('permission callback exists before native creation and preserves nullable decisions', () async {
    var requests = 0;
    WebviewBaseController.init(
      88,
      onLinuxPermissionRequested: (origin, resources) async {
        requests++;
        expect(origin.origin, 'https://example.test');
        expect(resources, ['microphone']);
        return null;
      },
    );
    const codec = StandardMethodCodec();
    final done = Completer<ByteData?>();
    await messenger.handlePlatformMessage(
      'webview_plus_88',
      codec.encodeMethodCall(
        const MethodCall('onLinuxPermissionRequested', {
          'origin': 'https://example.test',
          'resources': ['microphone'],
        }),
      ),
      done.complete,
    );
    expect(codec.decodeEnvelope((await done.future)!), isNull);
    expect(requests, 1);
  });
  testWidgets(
    'a Flutter overlay inside the browser rectangle releases GTK keyboard focus',
    (tester) async {
      debugDefaultTargetPlatformOverride = TargetPlatform.linux;
      addTearDown(() => debugDefaultTargetPlatformOverride = null);
      final calls = <MethodCall>[];
      messenger.setMockMethodCallHandler(WebviewPlusLinuxView.channel, (
        call,
      ) async {
        calls.add(call);
        return call.method == 'create' ? {'embedded': true} : null;
      });
      final view = WebviewPlusLinuxView(90, WebviewBaseController.init(90));
      await tester.pumpWidget(
        MaterialApp(
          home: Scaffold(
            body: Stack(
              children: [
                Positioned.fill(child: WebviewWidget(linuxView: view)),
                Positioned(
                  left: 20,
                  top: 20,
                  width: 120,
                  height: 80,
                  child: GestureDetector(
                    behavior: HitTestBehavior.opaque,
                    onTap: () {},
                    child: const Text('Flutter dialog'),
                  ),
                ),
              ],
            ),
          ),
        ),
      );
      await tester.pumpAndSettle();
      calls.clear();
      await tester.tapAt(const Offset(250, 150));
      await tester.pump();
      expect(calls.where((call) => call.method == 'blurFocus'), isEmpty);
      expect(
        calls.where((call) => call.method == 'setPointerButton'),
        isNotEmpty,
      );
      calls.clear();
      await tester.tapAt(const Offset(60, 50));
      await tester.pump();
      expect(calls.where((call) => call.method == 'blurFocus'), hasLength(1));
      expect(calls.where((call) => call.method == 'setPointerButton'), isEmpty);
      await tester.pumpWidget(const SizedBox.shrink());
      await view.close();
      messenger.setMockMethodCallHandler(WebviewPlusLinuxView.channel, null);
    },
  );
}
