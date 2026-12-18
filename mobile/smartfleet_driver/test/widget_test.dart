import 'package:flutter_test/flutter_test.dart';
import 'package:smartfleet_driver/main.dart';

void main() {
  testWidgets('SmartFleetDriverApp builds cleanly',
      (WidgetTester tester) async {
    await tester.pumpWidget(const SmartFleetDriverApp());
    expect(find.text('SmartFleet Driver'), findsOneWidget);
  });
}
