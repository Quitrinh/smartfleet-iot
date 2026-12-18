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
          _trips = rawList
              .whereType<Map>()
              .map((e) => e.cast<String, dynamic>())
              .toList();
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

  Future<void> _confirmAndStartTrip(Map<String, dynamic> trip) async {
    final tripId = trip['id'] as int;
    final code = (trip['trip_code'] ?? '').toString();
    final vehicle = (trip['vehicle_code'] ?? '').toString();

    final confirmed = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(18)),
        title: const Text('Nhận & Bắt đầu chuyến đi?',
            style: TextStyle(fontWeight: FontWeight.w800)),
        content: Text(
            'Xác nhận nhận chuyến $code trên xe $vehicle và chuyển sang trạng thái ĐANG CHẠY?'),
        actions: [
          TextButton(
              onPressed: () => Navigator.of(ctx).pop(false),
              child: const Text('Hủy')),
          FilledButton(
              onPressed: () => Navigator.of(ctx).pop(true),
              child: const Text('Bắt đầu ngay')),
        ],
      ),
    );
    if (confirmed != true || !mounted) return;

    final messenger = ScaffoldMessenger.of(context);
    final res = await ApiService.instance.startTrip(tripId);
    if (!mounted) return;
    if (res['status'] == 'ok' && res['started'] == true) {
      await _loadTrips();
      messenger.showSnackBar(
        SnackBar(
            content: Text(
                'Đã nhận chuyến $code. Quẹt thẻ RFID trên xe để mở khóa!')),
      );
    } else {
      messenger.showSnackBar(
        SnackBar(
            content: Text('Không nhận được chuyến: ${res['reason'] ?? 'Lỗi'}')),
      );
    }
  }

  Future<void> _confirmAndCompleteTrip(Map<String, dynamic> trip) async {
    final tripId = trip['id'] as int;
    final code = (trip['trip_code'] ?? '').toString();

    final confirmed = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(18)),
        title: const Text('Hoàn thành chuyến đi?',
            style: TextStyle(fontWeight: FontWeight.w800)),
        content: Text('Xác nhận đã giao xong và kết thúc chuyến $code?'),
        actions: [
          TextButton(
              onPressed: () => Navigator.of(ctx).pop(false),
              child: const Text('Chưa')),
          FilledButton(
            style:
                FilledButton.styleFrom(backgroundColor: AppConfig.successColor),
            onPressed: () => Navigator.of(ctx).pop(true),
            child: const Text('Hoàn thành'),
          ),
        ],
      ),
    );
    if (confirmed != true || !mounted) return;

    final messenger = ScaffoldMessenger.of(context);
    final res = await ApiService.instance.completeTrip(tripId);
    if (!mounted) return;
    if (res['status'] == 'ok' && res['completed'] == true) {
      await _loadTrips();
      messenger
          .showSnackBar(SnackBar(content: Text('Đã hoàn thành chuyến $code!')));
    } else {
      messenger.showSnackBar(
        SnackBar(
            content: Text('Chưa thể hoàn thành: ${res['reason'] ?? 'Lỗi'}')),
      );
    }
  }

  Future<void> _updateStop(int stopId, String status) async {
    final messenger = ScaffoldMessenger.of(context);
    final res = await ApiService.instance.updateStopStatus(stopId, status);
    if (!mounted) return;
    if (res['status'] == 'ok') {
      await _loadTrips();
      messenger.showSnackBar(
          SnackBar(content: Text('Đã cập nhật điểm giao: $status')));
    } else {
      messenger.showSnackBar(SnackBar(
          content: Text('Không cập nhật được: ${res['reason'] ?? 'Lỗi'}')));
    }
  }

  Future<void> _openGoogleMaps(Map<String, dynamic> trip) async {
    final stops = ((trip['stops'] as List?) ?? [])
        .whereType<Map>()
        .map((e) => e.cast<String, dynamic>())
        .toList();

    Map<String, dynamic>? targetStop;
    for (final s in stops) {
      if (s['latitude'] != null &&
          s['longitude'] != null &&
          s['status'] != 'DELIVERED') {
        targetStop = s;
        if (s['stop_type'] != 'ORIGIN') break;
      }
    }

    Uri uri;
    if (targetStop != null &&
        targetStop['latitude'] != null &&
        targetStop['longitude'] != null) {
      final lat = targetStop['latitude'];
      final lng = targetStop['longitude'];
      uri = Uri.parse(
          'https://www.google.com/maps/dir/?api=1&destination=$lat,$lng');
    } else {
      final dest =
          Uri.encodeComponent((trip['destination_name'] ?? '').toString());
      uri = Uri.parse('https://www.google.com/maps/search/?api=1&query=$dest');
    }
    await launchUrl(uri, mode: LaunchMode.externalApplication);
  }

  (String, Color) _statusBadge(String status) {
    switch (status) {
      case 'IN_PROGRESS':
        return ('ĐANG CHẠY', AppConfig.successColor);
      case 'COMPLETED':
        return ('HOÀN THÀNH', AppConfig.mutedColor);
      default:
        return ('CHỜ NHẬN CHUYẾN', AppConfig.warningColor);
    }
  }

  @override
  Widget build(BuildContext context) {
    if (_loading) return const Center(child: CircularProgressIndicator());

    if (_error != null) {
      return Center(
        child: Padding(
          padding: const EdgeInsets.all(24),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              const Icon(Icons.cloud_off,
                  size: 48, color: AppConfig.dangerColor),
              const SizedBox(height: 10),
              Text(_error!,
                  textAlign: TextAlign.center,
                  style: const TextStyle(color: AppConfig.dangerColor)),
              const SizedBox(height: 14),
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
          children: [
            const SizedBox(height: 70),
            Icon(Icons.local_shipping_outlined,
                size: 60, color: AppConfig.mutedColor.withValues(alpha: 0.5)),
            const SizedBox(height: 14),
            const Text(
              'Chưa có chuyến đi được phân công',
              textAlign: TextAlign.center,
              style: TextStyle(
                  fontSize: 16,
                  fontWeight: FontWeight.w800,
                  color: AppConfig.textColor),
            ),
            const SizedBox(height: 6),
            const Text(
              'Khi Admin phân công chuyến cho bạn trên Web, chuyến đi sẽ hiện tại đây để bạn bấm Nhận chuyến.',
              textAlign: TextAlign.center,
              style: TextStyle(fontSize: 13, color: AppConfig.mutedColor),
            ),
            const SizedBox(height: 18),
            Center(
              child: FilledButton.icon(
                onPressed: _loadTrips,
                icon: const Icon(Icons.refresh),
                label: const Text('Tải lại danh sách'),
              ),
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
          final tripStatus = (t['status'] ?? 'ASSIGNED').toString();
          final (badgeText, badgeColor) = _statusBadge(tripStatus);
          final canStart = tripStatus == 'ASSIGNED' || tripStatus == 'READY';
          final canComplete = tripStatus == 'IN_PROGRESS';

          return Container(
            padding: const EdgeInsets.all(16),
            decoration: BoxDecoration(
              color: AppConfig.cardColor,
              borderRadius: BorderRadius.circular(18),
              border: Border.all(color: AppConfig.borderColor),
              boxShadow: [
                BoxShadow(
                  color: Colors.black.withValues(alpha: 0.04),
                  blurRadius: 12,
                  offset: const Offset(0, 4),
                ),
              ],
            ),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  children: [
                    Container(
                      padding: const EdgeInsets.symmetric(
                          horizontal: 10, vertical: 5),
                      decoration: BoxDecoration(
                        color: AppConfig.primaryColor.withValues(alpha: 0.1),
                        borderRadius: BorderRadius.circular(8),
                      ),
                      child: Text(
                        '${t['trip_code'] ?? '--'} · ${t['vehicle_code'] ?? '--'}',
                        style: const TextStyle(
                          fontSize: 13,
                          fontWeight: FontWeight.w800,
                          color: AppConfig.primaryDark,
                        ),
                      ),
                    ),
                    const Spacer(),
                    Container(
                      padding: const EdgeInsets.symmetric(
                          horizontal: 10, vertical: 5),
                      decoration: BoxDecoration(
                        color: badgeColor.withValues(alpha: 0.12),
                        borderRadius: BorderRadius.circular(999),
                      ),
                      child: Text(
                        badgeText,
                        style: TextStyle(
                            fontSize: 11,
                            fontWeight: FontWeight.w800,
                            color: badgeColor),
                      ),
                    ),
                  ],
                ),
                const SizedBox(height: 14),
                Row(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Column(
                      children: [
                        const Icon(Icons.trip_origin,
                            size: 16, color: AppConfig.successColor),
                        Container(
                            width: 2, height: 18, color: AppConfig.borderColor),
                        const Icon(Icons.location_on,
                            size: 17, color: AppConfig.dangerColor),
                      ],
                    ),
                    const SizedBox(width: 10),
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(
                            (t['origin_name'] ?? 'Điểm xuất phát').toString(),
                            style: const TextStyle(
                                fontSize: 13.5, fontWeight: FontWeight.w700),
                          ),
                          const SizedBox(height: 12),
                          Text(
                            (t['destination_name'] ?? 'Điểm đến').toString(),
                            style: const TextStyle(
                                fontSize: 13.5, fontWeight: FontWeight.w700),
                          ),
                        ],
                      ),
                    ),
                  ],
                ),
                if (stops.isNotEmpty) ...[
                  const Divider(height: 22),
                  const Text(
                    'ĐIỂM GIAO HÀNG',
                    style: TextStyle(
                        fontSize: 11,
                        fontWeight: FontWeight.w800,
                        color: AppConfig.mutedColor),
                  ),
                  const SizedBox(height: 8),
                  for (final s in stops)
                    Padding(
                      padding: const EdgeInsets.only(bottom: 8),
                      child: Row(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Padding(
                            padding: const EdgeInsets.only(top: 2),
                            child: Icon(
                              s['status'] == 'DELIVERED'
                                  ? Icons.check_circle
                                  : (s['status'] == 'ARRIVED'
                                      ? Icons.location_on
                                      : Icons.radio_button_unchecked),
                              size: 18,
                              semanticLabel: s['status'] == 'DELIVERED'
                                  ? 'Đã giao'
                                  : (s['status'] == 'ARRIVED'
                                      ? 'Đã đến'
                                      : 'Chờ giao'),
                              color: s['status'] == 'DELIVERED'
                                  ? AppConfig.successColor
                                  : (s['status'] == 'ARRIVED'
                                      ? AppConfig.warningColor
                                      : AppConfig.mutedColor),
                            ),
                          ),
                          const SizedBox(width: 8),
                          Expanded(
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Text(
                                  '${s['stop_order']}. ${s['name']}',
                                  style: const TextStyle(
                                      fontSize: 13,
                                      fontWeight: FontWeight.w600),
                                ),
                                if (s['stop_type'] != 'ORIGIN' &&
                                    s['status'] != 'DELIVERED')
                                  Wrap(
                                    spacing: 4,
                                    children: [
                                      if (s['status'] == 'PENDING')
                                        TextButton(
                                          style: TextButton.styleFrom(
                                              minimumSize: const Size(48, 44)),
                                          onPressed: () => _updateStop(
                                              s['id'] as int, 'ARRIVED'),
                                          child: const Text('Đã đến'),
                                        ),
                                      TextButton(
                                        style: TextButton.styleFrom(
                                            minimumSize: const Size(48, 44)),
                                        onPressed: () => _updateStop(
                                            s['id'] as int, 'DELIVERED'),
                                        child: const Text('Đã giao'),
                                      ),
                                    ],
                                  ),
                              ],
                            ),
                          ),
                        ],
                      ),
                    ),
                ],
                const SizedBox(height: 10),
                if (canStart) ...[
                  SizedBox(
                    width: double.infinity,
                    child: FilledButton.icon(
                      onPressed: () => _confirmAndStartTrip(t),
                      icon: const Icon(Icons.play_arrow_rounded, size: 20),
                      label: const Text('Nhận chuyến & Bắt đầu'),
                    ),
                  ),
                  const SizedBox(height: 8),
                ] else if (canComplete) ...[
                  SizedBox(
                    width: double.infinity,
                    child: FilledButton.icon(
                      style: FilledButton.styleFrom(
                          backgroundColor: AppConfig.successColor),
                      onPressed: () => _confirmAndCompleteTrip(t),
                      icon: const Icon(Icons.task_alt_rounded, size: 19),
                      label: const Text('Hoàn thành chuyến'),
                    ),
                  ),
                  const SizedBox(height: 8),
                ],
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
                      child: OutlinedButton.icon(
                        onPressed: () => _openGoogleMaps(t),
                        icon: const Icon(Icons.navigation_outlined,
                            size: 18, color: AppConfig.primaryColor),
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
