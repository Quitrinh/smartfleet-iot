import 'package:flutter/material.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../services/fcm_service.dart';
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
    'Hồ sơ & Lịch sử',
  ];

  void _openTripOnMap(int tripId) {
    setState(() {
      _mapTripId = tripId;
      _tabIndex = 2;
    });
  }

  @override
  Widget build(BuildContext context) {
    final driver = ApiService.instance.currentDriver ?? {};
    final driverCode = ApiService.instance.driverCode;
    final driverName = (driver['full_name'] ?? 'Tài xế').toString();
    final fcmReady = FcmService.instance.isFirebaseReady;

    final pages = [
      const OtpScreen(),
      TripsScreen(onOpenMap: _openTripOnMap),
      RouteMapScreen(initialTripId: _mapTripId),
      const HistoryProfileScreen(),
    ];

    return Scaffold(
      backgroundColor: AppConfig.surfaceColor,
      body: Column(
        children: [
          Container(
            decoration: const BoxDecoration(
              gradient: AppConfig.heroGradient,
              borderRadius: BorderRadius.vertical(bottom: Radius.circular(22)),
            ),
            child: SafeArea(
              bottom: false,
              child: Padding(
                padding: const EdgeInsets.fromLTRB(18, 12, 18, 16),
                child: Row(
                  children: [
                    Container(
                      width: 42,
                      height: 42,
                      decoration: BoxDecoration(
                        color: Colors.white.withValues(alpha: 0.16),
                        borderRadius: BorderRadius.circular(12),
                      ),
                      child: const Icon(Icons.local_shipping_rounded, color: Colors.white, size: 22),
                    ),
                    const SizedBox(width: 12),
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(
                            _titles[_tabIndex],
                            style: const TextStyle(
                              fontSize: 18,
                              fontWeight: FontWeight.w800,
                              color: Colors.white,
                            ),
                          ),
                          const SizedBox(height: 2),
                          Text(
                            driverCode.isNotEmpty ? '$driverName · $driverCode' : 'SmartFleet Driver',
                            maxLines: 1,
                            overflow: TextOverflow.ellipsis,
                            style: TextStyle(
                              fontSize: 12,
                              color: Colors.white.withValues(alpha: 0.82),
                              fontWeight: FontWeight.w500,
                            ),
                          ),
                        ],
                      ),
                    ),
                    Container(
                      padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 5),
                      decoration: BoxDecoration(
                        color: Colors.white.withValues(alpha: 0.16),
                        borderRadius: BorderRadius.circular(999),
                      ),
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Container(
                            width: 7,
                            height: 7,
                            decoration: BoxDecoration(
                              color: fcmReady ? const Color(0xFF4ADE80) : const Color(0xFFFBBF24),
                              shape: BoxShape.circle,
                            ),
                          ),
                          const SizedBox(width: 6),
                          Text(
                            fcmReady ? 'FCM ON' : 'API',
                            style: const TextStyle(
                              fontSize: 11,
                              fontWeight: FontWeight.w700,
                              color: Colors.white,
                            ),
                          ),
                        ],
                      ),
                    ),
                  ],
                ),
              ),
            ),
          ),
          Expanded(
            child: IndexedStack(index: _tabIndex, children: pages),
          ),
        ],
      ),
      bottomNavigationBar: NavigationBar(
        backgroundColor: AppConfig.cardColor,
        elevation: 8,
        indicatorColor: AppConfig.primaryColor.withValues(alpha: 0.14),
        selectedIndex: _tabIndex,
        onDestinationSelected: (idx) => setState(() => _tabIndex = idx),
        destinations: const [
          NavigationDestination(
            icon: Icon(Icons.password_outlined),
            selectedIcon: Icon(Icons.password, color: AppConfig.primaryColor),
            label: 'OTP',
          ),
          NavigationDestination(
            icon: Icon(Icons.local_shipping_outlined),
            selectedIcon: Icon(Icons.local_shipping, color: AppConfig.primaryColor),
            label: 'Chuyến đi',
          ),
          NavigationDestination(
            icon: Icon(Icons.map_outlined),
            selectedIcon: Icon(Icons.map, color: AppConfig.primaryColor),
            label: 'Bản đồ',
          ),
          NavigationDestination(
            icon: Icon(Icons.person_outline),
            selectedIcon: Icon(Icons.person, color: AppConfig.primaryColor),
            label: 'Tài khoản',
          ),
        ],
      ),
    );
  }
}
