import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:smartfleet_driver/config/password_rules.dart';
import 'package:smartfleet_driver/screens/change_password_screen.dart';
import 'package:smartfleet_driver/widgets/sf_background.dart';
import 'package:smartfleet_driver/widgets/vehicle_marker.dart';

void main() {
  group('validateNewPassword', () {
    test('rejects short, letters-only, digits-only and mismatched passwords', () {
      expect(validateNewPassword('abc123', 'abc123'), isNotNull);
      expect(validateNewPassword('abcdefgh', 'abcdefgh'), isNotNull);
      expect(validateNewPassword('12345678', '12345678'), isNotNull);
      expect(validateNewPassword('abcd1234', 'abcd12345'), isNotNull);
    });

    test('accepts valid matching password', () {
      expect(validateNewPassword('abcd1234', 'abcd1234'), isNull);
    });
  });

  testWidgets('VehicleMarker and background render at 320px width', (tester) async {
    tester.view.physicalSize = const Size(320, 640);
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.reset);

    await tester.pumpWidget(
      const MaterialApp(
        home: Scaffold(
          body: SfMapBackground(
            child: Center(child: VehicleMarker(headingDeg: 90)),
          ),
        ),
      ),
    );
    expect(find.byType(VehicleMarker), findsOneWidget);
    expect(tester.takeException(), isNull);
  });

  testWidgets('ChangePasswordScreen shows only the request step first', (tester) async {
    tester.view.physicalSize = const Size(320, 640);
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.reset);

    await tester.pumpWidget(const MaterialApp(home: ChangePasswordScreen()));
    expect(find.text('Gửi mã xác nhận'), findsOneWidget);
    expect(find.text('Mật khẩu mới'), findsNothing);
    expect(tester.takeException(), isNull);
  });
}
