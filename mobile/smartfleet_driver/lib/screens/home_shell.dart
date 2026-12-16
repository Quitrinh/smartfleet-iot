import 'package:flutter/material.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import 'history_profile_screen.dart';
import 'otp_screen.dart';
import 'route_map_screen.dart';
import 'trips_screen.dart';

class HomeShell extends StatefulWidget {
  const HomeShell({super.key});

  @override
  State<HomeShell> createState() => _HomeShellState();
}

class _HomeShellState extends State<HomeShell> {
  int _tabIndex = 0;
  int? _mapTripId;

  static const _titles = [
    'Mã OTP mở khóa xe',
    'Chuyến đi hôm nay',
    'Bản đồ lộ trình',
    'Lịch sử & Tài khoản',
  ];

  void _openTripOnMap(int tripId) {
    setState(() {
      _mapTripId = tripId;
      _tabIndex = 2;
    });
  }

  @override
  Widget build(BuildContext context) {
    final driverCode = ApiService.instance.driverCode;
    final pages = [
      const OtpScreen(),
      TripsScreen(onOpenMap: _openTripOnMap),
      RouteMapScreen(initialTripId: _mapTripId),
      const HistoryProfileScreen(),
    ];

    return Scaffold(
      backgroundColor: AppConfig.surfaceColor,
      appBar: AppBar(
        backgroundColor: AppConfig.cardColor,
        surfaceTintColor: Colors.transparent,
        title: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(
              _titles[_tabIndex],
              style: const TextStyle(fontSize: 17, fontWeight: FontWeight.w800, color: AppConfig.textColor),
            ),
            if (driverCode.isNotEmpty)
              Text(
                'Tài xế: $driverCode',
                style: const TextStyle(fontSize: 12, color: AppConfig.mutedColor),
              ),
          ],
        ),
      ),
      body: IndexedStack(index: _tabIndex, children: pages),
      bottomNavigationBar: NavigationBar(
        selectedIndex: _tabIndex,
        onDestinationSelected: (idx) => setState(() => _tabIndex = idx),
        destinations: const [
          NavigationDestination(icon: Icon(Icons.password_outlined), selectedIcon: Icon(Icons.password), label: 'OTP'),
          NavigationDestination(icon: Icon(Icons.local_shipping_outlined), selectedIcon: Icon(Icons.local_shipping), label: 'Chuyến'),
          NavigationDestination(icon: Icon(Icons.map_outlined), selectedIcon: Icon(Icons.map), label: 'Bản đồ'),
          NavigationDestination(icon: Icon(Icons.history_outlined), selectedIcon: Icon(Icons.history), label: 'Lịch sử'),
        ],
      ),
    );
  }
}
