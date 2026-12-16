import 'package:flutter/material.dart';
import 'package:url_launcher/url_launcher.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';

class TripsScreen extends StatefulWidget {
  final void Function(int tripId) onOpenMap;

  const TripsScreen({super.key, required this.onOpenMap});

  @override
  State<TripsScreen> createState() => _TripsScreenState();
}

class _TripsScreenState extends State<TripsScreen> {
  List<Map<String, dynamic>> _trips = [];
  bool _loading = true;
  String? _error;

  @override
  void initState() {
    super.initState();
    _loadTrips();
  }

  Future<void> _loadTrips() async {
    setState(() {
      _loading = true;
      _error = null;
    });
    try {
      final res = await ApiService.instance.getTodayTrips();
      if (!mounted) return;
      if (res['status'] == 'ok') {
        final rawList = (res['trips'] as List?) ?? [];
        setState(() {
          _trips = rawList.whereType<Map>().map((e) => e.cast<String, dynamic>()).toList();
          _loading = false;
        });
      } else {
        setState(() {
          _error = (res['reason'] ?? 'Không tải được chuyến đi').toString();
          _loading = false;
        });
      }
    } catch (e) {
      if (!mounted) return;
      setState(() {
        _error = 'Lỗi kết nối: $e';
        _loading = false;
      });
    }
  }

  Future<void> _updateStop(int stopId, String status) async {
    final res = await ApiService.instance.updateStopStatus(stopId, status);
    if (!mounted) return;
    if (res['status'] == 'ok') {
      await _loadTrips();
      if (!mounted) return;
      ScaffoldMessenger.of(context).showSnackBar(
        SnackBar(content: Text('Đã cập nhật điểm giao: $status')),
      );
    } else {
      ScaffoldMessenger.of(context).showSnackBar(
        SnackBar(content: Text('Không cập nhật được: ${res['reason'] ?? 'Lỗi'}')),
      );
    }
  }

  Future<void> _openGoogleMaps(Map<String, dynamic> trip) async {
    final stops = ((trip['stops'] as List?) ?? [])
        .whereType<Map>()
        .map((e) => e.cast<String, dynamic>())
        .toList();

    Map<String, dynamic>? targetStop;
    for (final s in stops) {
      if (s['latitude'] != null && s['longitude'] != null && s['status'] != 'DELIVERED') {
        targetStop = s;
        if (s['stop_type'] != 'ORIGIN') break;
      }
    }

    Uri uri;
    if (targetStop != null && targetStop['latitude'] != null && targetStop['longitude'] != null) {
      final lat = targetStop['latitude'];
      final lng = targetStop['longitude'];
      uri = Uri.parse('https://www.google.com/maps/dir/?api=1&destination=$lat,$lng');
    } else {
      final dest = Uri.encodeComponent((trip['destination_name'] ?? '').toString());
      uri = Uri.parse('https://www.google.com/maps/search/?api=1&query=$dest');
    }
    await launchUrl(uri, mode: LaunchMode.externalApplication);
  }

  @override
  Widget build(BuildContext context) {
    if (_loading) {
      return const Center(child: CircularProgressIndicator());
    }
    if (_error != null) {
      return Center(
        child: Padding(
          padding: const EdgeInsets.all(24),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(_error!, style: const TextStyle(color: AppConfig.dangerColor)),
              const SizedBox(height: 12),
              FilledButton(onPressed: _loadTrips, child: const Text('Thử lại')),
            ],
          ),
        ),
      );
    }
    if (_trips.isEmpty) {
      return RefreshIndicator(
        onRefresh: _loadTrips,
        child: ListView(
          padding: const EdgeInsets.all(32),
          children: const [
            SizedBox(height: 80),
            Icon(Icons.route_outlined, size: 54, color: AppConfig.mutedColor),
            SizedBox(height: 12),
            Text(
              'Hôm nay chưa có chuyến đi nào được phân công.',
              textAlign: TextAlign.center,
              style: TextStyle(fontSize: 15, fontWeight: FontWeight.w600, color: AppConfig.mutedColor),
            ),
          ],
        ),
      );
    }

    return RefreshIndicator(
      onRefresh: _loadTrips,
      child: ListView.separated(
        padding: const EdgeInsets.all(16),
        itemCount: _trips.length,
        separatorBuilder: (_, _) => const SizedBox(height: 14),
        itemBuilder: (context, idx) {
          final t = _trips[idx];
          final stops = ((t['stops'] as List?) ?? [])
              .whereType<Map>()
              .map((e) => e.cast<String, dynamic>())
              .toList();
          final tripStatus = (t['status'] ?? '').toString();
          final isProgress = tripStatus == 'IN_PROGRESS';

          return Container(
            padding: const EdgeInsets.all(16),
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
                    Expanded(
                      child: Text(
                        '${t['trip_code'] ?? '--'} · ${t['vehicle_code'] ?? '--'}',
                        style: const TextStyle(fontSize: 16, fontWeight: FontWeight.w800, color: AppConfig.textColor),
                      ),
                    ),
                    Container(
                      padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 4),
                      decoration: BoxDecoration(
                        color: (isProgress ? AppConfig.successColor : AppConfig.primaryColor).withValues(alpha: 0.12),
                        borderRadius: BorderRadius.circular(999),
                      ),
                      child: Text(
                        tripStatus,
                        style: TextStyle(
                          fontSize: 11,
                          fontWeight: FontWeight.w700,
                          color: isProgress ? AppConfig.successColor : AppConfig.primaryDark,
                        ),
                      ),
                    ),
                  ],
                ),
                const SizedBox(height: 8),
                Text(
                  '${t['origin_name'] ?? 'Điểm đi'} → ${t['destination_name'] ?? 'Điểm đến'}',
                  style: const TextStyle(fontSize: 14, color: AppConfig.mutedColor, fontWeight: FontWeight.w500),
                ),
                if (stops.isNotEmpty) ...[
                  const Divider(height: 22),
                  const Text(
                    'DANH SÁCH ĐIỂM GIAO',
                    style: TextStyle(fontSize: 11, fontWeight: FontWeight.w800, color: AppConfig.mutedColor),
                  ),
                  const SizedBox(height: 8),
                  for (final s in stops)
                    Padding(
                      padding: const EdgeInsets.only(bottom: 8),
                      child: Row(
                        children: [
                          Icon(
                            s['status'] == 'DELIVERED'
                                ? Icons.check_circle
                                : (s['status'] == 'ARRIVED' ? Icons.location_on : Icons.radio_button_unchecked),
                            size: 18,
                            color: s['status'] == 'DELIVERED'
                                ? AppConfig.successColor
                                : (s['status'] == 'ARRIVED' ? AppConfig.warningColor : AppConfig.mutedColor),
                          ),
                          const SizedBox(width: 8),
                          Expanded(
                            child: Text(
                              '${s['stop_order']}. ${s['name']} (${s['stop_type']})',
                              style: const TextStyle(fontSize: 13, fontWeight: FontWeight.w600),
                            ),
                          ),
                          if (s['stop_type'] != 'ORIGIN' && s['status'] != 'DELIVERED') ...[
                            if (s['status'] == 'PENDING')
                              TextButton(
                                onPressed: () => _updateStop(s['id'] as int, 'ARRIVED'),
                                child: const Text('Đã đến'),
                              ),
                            TextButton(
                              onPressed: () => _updateStop(s['id'] as int, 'DELIVERED'),
                              child: const Text('Đã giao'),
                            ),
                          ],
                        ],
                      ),
                    ),
                ],
                const SizedBox(height: 8),
                Row(
                  children: [
                    Expanded(
                      child: OutlinedButton.icon(
                        onPressed: () => widget.onOpenMap(t['id'] as int),
                        icon: const Icon(Icons.map_outlined, size: 18),
                        label: const Text('Xem bản đồ'),
                      ),
                    ),
                    const SizedBox(width: 10),
                    Expanded(
                      child: FilledButton.icon(
                        onPressed: () => _openGoogleMaps(t),
                        icon: const Icon(Icons.navigation_outlined, size: 18),
                        label: const Text('Google Maps'),
                      ),
                    ),
                  ],
                ),
              ],
            ),
          );
        },
      ),
    );
  }
}
