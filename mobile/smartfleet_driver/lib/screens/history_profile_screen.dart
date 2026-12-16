import 'package:flutter/material.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../services/fcm_service.dart';
import 'login_screen.dart';

class HistoryProfileScreen extends StatefulWidget {
  const HistoryProfileScreen({super.key});

  @override
  State<HistoryProfileScreen> createState() => _HistoryProfileScreenState();
}

class _HistoryProfileScreenState extends State<HistoryProfileScreen> {
  List<Map<String, dynamic>> _history = [];
  bool _loading = true;

  @override
  void initState() {
    super.initState();
    _loadHistory();
  }

  Future<void> _loadHistory() async {
    setState(() => _loading = true);
    try {
      final res = await ApiService.instance.getHistory();
      if (!mounted) return;
      final list = ((res['trips'] as List?) ?? [])
          .whereType<Map>()
          .map((e) => e.cast<String, dynamic>())
          .toList();
      setState(() {
        _history = list;
        _loading = false;
      });
    } catch (_) {
      if (mounted) setState(() => _loading = false);
    }
  }

  Future<void> _logout() async {
    await ApiService.instance.logout();
    if (!mounted) return;
    Navigator.of(context).pushAndRemoveUntil(
      MaterialPageRoute(builder: (_) => const LoginScreen()),
      (_) => false,
    );
  }

  @override
  Widget build(BuildContext context) {
    final driver = ApiService.instance.currentDriver ?? {};
    return RefreshIndicator(
      onRefresh: _loadHistory,
      child: ListView(
        padding: const EdgeInsets.all(16),
        children: [
          Container(
            padding: const EdgeInsets.all(18),
            decoration: BoxDecoration(
              color: AppConfig.cardColor,
              borderRadius: BorderRadius.circular(16),
              border: Border.all(color: AppConfig.borderColor),
            ),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  children: [
                    CircleAvatar(
                      radius: 24,
                      backgroundColor: AppConfig.primaryColor.withValues(alpha: 0.12),
                      child: const Icon(Icons.person, color: AppConfig.primaryDark),
                    ),
                    const SizedBox(width: 14),
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(
                            (driver['full_name'] ?? 'Tài xế').toString(),
                            style: const TextStyle(fontSize: 16, fontWeight: FontWeight.w800),
                          ),
                          Text(
                            '${driver['driver_code'] ?? '--'} · ${(driver['phone'] ?? '').toString().isNotEmpty ? driver['phone'] : driver['email'] ?? ''}',
                            style: const TextStyle(fontSize: 13, color: AppConfig.mutedColor),
                          ),
                        ],
                      ),
                    ),
                  ],
                ),
                const SizedBox(height: 12),
                Text(
                  'FCM: ${FcmService.instance.statusNote}',
                  style: const TextStyle(fontSize: 12, color: AppConfig.mutedColor),
                ),
                const SizedBox(height: 12),
                Row(
                  children: [
                    Expanded(
                      child: OutlinedButton.icon(
                        onPressed: () async {
                          final messenger = ScaffoldMessenger.of(context);
                          final ok = await FcmService.instance.syncTokenIfLoggedIn();
                          if (!mounted) return;
                          messenger.showSnackBar(
                            SnackBar(
                              content: Text(
                                ok
                                    ? 'Đã đồng bộ FCM Token lên máy chủ'
                                    : 'Chưa có google-services.json hoặc FCM token',
                              ),
                            ),
                          );
                        },
                        icon: const Icon(Icons.sync, size: 18),
                        label: const Text('Đồng bộ FCM'),
                      ),
                    ),
                    const SizedBox(width: 10),
                    Expanded(
                      child: OutlinedButton.icon(
                        onPressed: _logout,
                        style: OutlinedButton.styleFrom(foregroundColor: AppConfig.dangerColor),
                        icon: const Icon(Icons.logout, size: 18),
                        label: const Text('Đăng xuất'),
                      ),
                    ),
                  ],
                ),
              ],
            ),
          ),
          const SizedBox(height: 18),
          const Text(
            'LỊCH SỬ CHUYẾN ĐI',
            style: TextStyle(fontSize: 12, fontWeight: FontWeight.w800, color: AppConfig.mutedColor),
          ),
          const SizedBox(height: 10),
          if (_loading)
            const Center(child: Padding(padding: EdgeInsets.all(24), child: CircularProgressIndicator()))
          else if (_history.isEmpty)
            const Padding(
              padding: EdgeInsets.all(24),
              child: Text('Chưa có lịch sử chuyến đi.', textAlign: TextAlign.center),
            )
          else
            for (final h in _history)
              Container(
                margin: const EdgeInsets.only(bottom: 10),
                padding: const EdgeInsets.all(14),
                decoration: BoxDecoration(
                  color: AppConfig.cardColor,
                  borderRadius: BorderRadius.circular(14),
                  border: Border.all(color: AppConfig.borderColor),
                ),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Row(
                      mainAxisAlignment: MainAxisAlignment.spaceBetween,
                      children: [
                        Text(
                          '${h['trip_code'] ?? '--'} (${h['vehicle_code'] ?? '--'})',
                          style: const TextStyle(fontWeight: FontWeight.w700),
                        ),
                        Text(
                          (h['status'] ?? '--').toString(),
                          style: const TextStyle(
                            fontSize: 12,
                            fontWeight: FontWeight.w700,
                            color: AppConfig.primaryDark,
                          ),
                        ),
                      ],
                    ),
                    const SizedBox(height: 4),
                    Text(
                      '${h['origin_name'] ?? '--'} → ${h['destination_name'] ?? '--'}',
                      style: const TextStyle(fontSize: 13, color: AppConfig.mutedColor),
                    ),
                    const SizedBox(height: 4),
                    Text(
                      'Điểm GPS đã ghi: ${h['gps_count'] ?? 0}',
                      style: const TextStyle(fontSize: 12, color: AppConfig.mutedColor),
                    ),
                  ],
                ),
              ),
        ],
      ),
    );
  }
}
