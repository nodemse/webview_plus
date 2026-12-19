import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:webview_plus/webview_plus.dart';

void main() {
  const channel = MethodChannel('plugins.noam.me/webview_plus_windows');
  final windows = TargetPlatformVariant({TargetPlatform.windows});

  testWidgets(
    'a supplied browser keeps its texture across widget attachments',
    (tester) async {
      final messenger = tester.binding.defaultBinaryMessenger;
      final methodCalls = <MethodCall>[];
      messenger.setMockMethodCallHandler(channel, (call) async {
        methodCalls.add(call);
        return call.method == 'create' ? {'textureId': 4} : null;
      });
      addTearDown(() => messenger.setMockMethodCallHandler(channel, null));
      final view = WebviewPlusWindowsView();
      final first = MaterialApp(
        home: WebviewWidget(
          windowsView: view,
          initialUrl: 'https://example.test/first',
        ),
      );
      final second = MaterialApp(
        home: WebviewWidget(
          windowsView: view,
          initialUrl: 'https://example.test/second',
          onNavigationRequest: (_, _) => true,
        ),
      );

      await tester.pumpWidget(first);
      await tester.pump();
      expect(tester.widget<Texture>(find.byType(Texture)).textureId, 4);
      await tester.pumpWidget(const SizedBox.shrink());
      await tester.pumpWidget(second);
      await tester.pump();
      expect(tester.widget<Texture>(find.byType(Texture)).textureId, 4);
      await tester.pumpWidget(const SizedBox.shrink());
      await view.close();
      await view.close();

      const lifecycle = {'create', 'park', 'resume', 'dispose'};
      final commands = methodCalls
          .where((call) => lifecycle.contains(call.method))
          .toList();
      expect(commands.map((call) => call.method), [
        'create',
        'park',
        'resume',
        'park',
        'dispose',
      ]);
      expect(
        commands.map((call) => call.arguments['viewId']).toSet(),
        hasLength(1),
      );
      expect(
        commands.first.arguments['initialUrl'],
        'https://example.test/first',
      );
      expect(commands.first.arguments['hasNavigationRequestCallback'], isFalse);
      final resume = commands.singleWhere((call) => call.method == 'resume');
      expect(resume.arguments['hasNavigationRequestCallback'], isTrue);
    },
    variant: windows,
  );

  testWidgets('a widget still owns and disposes its browser by default', (
    tester,
  ) async {
    final messenger = tester.binding.defaultBinaryMessenger;
    final methods = <String>[];
    messenger.setMockMethodCallHandler(channel, (call) async {
      methods.add(call.method);
      return call.method == 'create' ? {'textureId': 4} : null;
    });
    addTearDown(() => messenger.setMockMethodCallHandler(channel, null));

    await tester.pumpWidget(const MaterialApp(home: WebviewWidget()));
    await tester.pump();
    await tester.pumpWidget(const SizedBox.shrink());
    expect(methods, containsAllInOrder(['create', 'dispose']));
    expect(methods, isNot(contains('park')));
  }, variant: windows);

  testWidgets(
    'a replacement viewport can attach before native creation finishes',
    (tester) async {
      final messenger = tester.binding.defaultBinaryMessenger;
      final creation = Completer<Map<String, int>>();
      final calls = <String>[];
      messenger.setMockMethodCallHandler(channel, (call) async {
        calls.add(call.method);
        return call.method == 'create' ? await creation.future : null;
      });
      addTearDown(() => messenger.setMockMethodCallHandler(channel, null));
      final view = WebviewPlusWindowsView();
      Widget screen() => MaterialApp(home: WebviewWidget(windowsView: view));

      await tester.pumpWidget(screen());
      await tester.pumpWidget(const SizedBox.shrink());
      await tester.pumpWidget(screen());
      creation.complete({'textureId': 5});
      await tester.pump();
      expect(tester.widget<Texture>(find.byType(Texture)).textureId, 5);
      expect(calls.where((method) => method == 'create'), hasLength(1));
      expect(calls, containsAllInOrder(['create', 'park', 'resume']));
      await tester.pumpWidget(const SizedBox.shrink());
      await view.close();
    },
    variant: windows,
  );
}
