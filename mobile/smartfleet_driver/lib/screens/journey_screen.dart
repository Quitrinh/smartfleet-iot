import 'package:flutter/material.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../widgets/sf_widgets.dart';
import 'drowsy_events_view.dart';
import 'trip_playback_screen.dart';

/// Past trips (tap to replay the route) and drowsiness alerts with photos.
class JourneyScreen extends StatelessWidget {
  const JourneyScreen({super.key});

  @override
  Widget build(BuildContext context) {
    return DefaultTabController(
      length: 2,
      child: Column(
        children: [
          Container(
            color: AppConfig.cardColor,
            child: const TabBar(
              labelColor: AppConfig.navyDark,
              unselectedLabelColor: AppConfig.mutedColor,
              indicatorColor: AppConfig.accentAmber,
              labelStyle:
                  TextStyle(fontWeight: FontWeight.w800, fontSize: 13.5),
              tabs: [
                Tab(text: 'Chuyến đã chạy'),
                Tab(text: 'Cảnh báo buồn ngủ'),
              ],
            ),
          ),
          const Expanded(
            child: TabBarView(
              children: [
                _TripHistoryView(),
                DrowsyEventsView(),
              ],
            ),
          ),
        ],
      ),
    );
  }
}

class _TripHistoryView extends StatefulWidget {
  const _TripHistoryView();

  @override
  State<_TripHistoryView> createState() => _TripHistoryViewState();
}

class _TripHistoryViewState extends State<_TripHistoryView>
    with AutomaticKeepAliveClientMixin {
  List<Map<String, dynamic>> _history = [];
  bool _loading = true;
  String? _error;

  @override
  bool get wantKeepAlive => true;

  @override
  void initState() {
    super.initState();
    _load();
  }

  Future<void> _load() async {
    setState(() {
      _loading = true;
      _error = null;
    });
    try {
      final res = await ApiService.instance.getHistory();
      if (!mounted) return;
      if (res['status'] != 'ok') {
        setState(() {
          _loading = false;
          _error = 'Không tải được lịch sử chuyến đi.';
        });
        return;
      }
      setState(() {
        _history = ((res['trips'] as List?) ?? [])
            .whereType<Map>()
            .map((e) => e.cast<String, dynamic>())
            .toList();
        _loading = false;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _loading = false;
        _error = 'Lỗi kết nối. Kiểm tra mạng rồi thử lại.';
      });
    }
  }

  void _openPlayback(Map<String, dynamic> h) {
    final id = h['id'] ?? h['trip_id'];
    if (id is! int) return;
    Navigator.of(context).push(
      MaterialPageRoute(
        builder: (_) => TripPlaybackScreen(
          tripId: id,
          title:
              '${h['trip_code'] ?? 'Chuyến đi'} · ${h['vehicle_code'] ?? ''}',
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    super.build(context);
    if (_loading) return const Center(child: CircularProgressIndicator());
    if (_error != null) {
      return Center(
        child: SfStateMessage(
            icon: Icons.cloud_off,
            title: _error!,
            actionLabel: 'Thử lại',
            onAction: _load),
      );
    }
    if (_history.isEmpty) {
      return RefreshIndicator(
        onRefresh: _load,
        child: ListView(
          children: const [
            SizedBox(height: 60),
            SfStateMessage(
              icon: Icons.history,
              title: 'Chưa có lịch sử chuyến đi',
              message:
                  'Các chuyến đã chạy sẽ hiện ở đây để xem lại hành trình.',
            ),
          ],
        ),
      );
    }
    return RefreshIndicator(
      onRefresh: _load,
      child: ListView.separated(
        padding: const EdgeInsets.all(16),
        itemCount: _history.length,
        separatorBuilder: (_, __) => const SizedBox(height: 10),
        itemBuilder: (context, i) {
          final h = _history[i];
          final completed = h['status'] == 'COMPLETED';
          final gps = (h['gps_count'] as num?)?.toInt() ?? 0;
          return InkWell(
            borderRadius: BorderRadius.circular(AppConfig.radiusCard),
            onTap: gps > 1 ? () => _openPlayback(h) : null,
            child: SfCard(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Row(
                    children: [
                      Expanded(
                        child: Text(
                          '${h['trip_code'] ?? '--'} · ${h['vehicle_code'] ?? '--'}',
                          style: const TextStyle(
                              fontWeight: FontWeight.w800, fontSize: 14),
                        ),
                      ),
                      SfBadge(
                        label: (h['status'] ?? '--').toString(),
                        tone: completed ? SfTone.success : SfTone.info,
                      ),
                    ],
                  ),
                  const SizedBox(height: 6),
                  Text(
                    '${h['origin_name'] ?? '--'} → ${h['destination_name'] ?? '--'}',
                    style: const TextStyle(
                        fontSize: 13, color: AppConfig.mutedColor),
                  ),
                  const SizedBox(height: 8),
                  Row(
                    children: [
                      Icon(
                        gps > 1
                            ? Icons.play_circle_outline
                            : Icons.location_off_outlined,
                        size: 18,
                        color:
                            gps > 1 ? AppConfig.navyDark : AppConfig.mutedColor,
                      ),
                      const SizedBox(width: 6),
                      Text(
                        gps > 1
                            ? 'Xem lại hành trình · $gps điểm GPS'
                            : 'Chưa đủ dữ liệu GPS',
                        style: TextStyle(
                          fontSize: 12.5,
                          fontWeight: FontWeight.w700,
                          color: gps > 1
                              ? AppConfig.navyDark
                              : AppConfig.mutedColor,
                        ),
                      ),
                    ],
                  ),
                ],
              ),
            ),
          );
        },
      ),
    );
  }
}
