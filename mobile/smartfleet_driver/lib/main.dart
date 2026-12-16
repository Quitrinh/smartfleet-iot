import 'package:flutter/material.dart';

import 'config/app_config.dart';
import 'screens/home_shell.dart';
import 'screens/login_screen.dart';
import 'services/api_service.dart';
import 'services/fcm_service.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  await ApiService.instance.init();
  await FcmService.instance.init();
  runApp(const SmartFleetDriverApp());
}

class SmartFleetDriverApp extends StatelessWidget {
  const SmartFleetDriverApp({super.key});

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      title: 'SmartFleet Driver',
      debugShowCheckedModeBanner: false,
      theme: ThemeData(
        useMaterial3: true,
        colorScheme: ColorScheme.fromSeed(seedColor: AppConfig.primaryColor),
        scaffoldBackgroundColor: AppConfig.surfaceColor,
      ),
      home: ApiService.instance.isLoggedIn ? const HomeShell() : const LoginScreen(),
    );
  }
}
