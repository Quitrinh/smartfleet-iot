import 'package:flutter/material.dart';

class AppConfig {
  static const String baseUrl =
      'https://smartfleet-api-dev-hdffarevhgdzbzbv.eastasia-01.azurewebsites.net';

  static const Color navyDark = Color(0xFF0F172A);
  static const Color navyMid = Color(0xFF1E3A8A);
  static const Color primaryColor = Color(0xFF2563EB);
  static const Color primaryDark = Color(0xFF1D4ED8);
  static const Color accentCyan = Color(0xFF0EA5E9);
  static const Color surfaceColor = Color(0xFFF1F5F9);
  static const Color cardColor = Color(0xFFFFFFFF);
  static const Color textColor = Color(0xFF0F172A);
  static const Color mutedColor = Color(0xFF64748B);
  static const Color borderColor = Color(0xFFE2E8F0);
  static const Color successColor = Color(0xFF16A34A);
  static const Color warningColor = Color(0xFFD97706);
  static const Color dangerColor = Color(0xFFDC2626);

  static const LinearGradient heroGradient = LinearGradient(
    begin: Alignment.topLeft,
    end: Alignment.bottomRight,
    colors: [navyDark, navyMid, primaryColor],
  );
}
