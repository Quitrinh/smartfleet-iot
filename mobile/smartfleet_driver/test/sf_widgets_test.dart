import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:smartfleet_driver/widgets/sf_widgets.dart';

void main() {
  testWidgets(
      'SfStateMessage fits 320px width with 2x text scale and fires retry',
      (tester) async {
    tester.view.physicalSize = const Size(320, 640);
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.reset);

    var retried = false;
    await tester.pumpWidget(
      MaterialApp(
        home: MediaQuery(
          data: const MediaQueryData(textScaler: TextScaler.linear(2.0)),
          child: Scaffold(
            body: SingleChildScrollView(
              child: SfCard(
                child: SfStateMessage(
                  icon: Icons.cloud_off_rounded,
                  title: 'Không tải được mã OTP',
                  message: 'Kiểm tra kết nối mạng rồi thử lại.',
                  actionLabel: 'Thử lại',
                  onAction: () => retried = true,
                ),
              ),
            ),
          ),
        ),
      ),
    );

    expect(tester.takeException(), isNull);
    await tester.tap(find.text('Thử lại'));
    expect(retried, isTrue);
  });
}
