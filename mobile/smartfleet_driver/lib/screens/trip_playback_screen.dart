import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../services/routing_service.dart';
import '../widgets/sf_widgets.dart';
import '../widgets/vehicle_marker.dart';

class _TracePoint {
  _TracePoint(this.point, this.speedKmh, this.time);
  final LatLng point;
  final double speedKmh;
  final DateTime? time;
}

/// Replays the recorded GPS trace of a finished or running trip.
class TripPlaybackScreen extends StatefulWidget {
  const TripPlaybackScreen(
      {super.key, required this.tripId, required this.title});

  final int tripId;
  final String title;

  @override
  State<TripPlaybackScreen> createState() => _TripPlaybackScreenState();
}

class _TripPlaybackScreenState extends State<TripPlaybackScreen> {
  final MapController _mapController = MapController();
  Timer? _timer;
  bool _mapReady = false;

  List<_TracePoint> _trace = [];
  List<Map<String, dynamic>> _stops = [];
  bool _loading = true;
  String? _error;

  int _index = 0;
  bool _playing = false;
  int _speedMult = 1;

  double _totalMeters = 0;
  double _maxSpeed = 0;
  Duration? _duration;

  @override
  void initState() {
    super.initState();
    _load();
  }

  @override
  void dispose() {
    _timer?.cancel();
    _mapController.dispose();
    super.dispose();
  }

  Future<void> _load() async {
    setState(() {
      _loading = true;
      _error = null;
    });
    try {
      final res =
          await ApiService.instance.getTripRoute(widget.tripId, limit: 3000);
      if (!mounted) return;
      if (res['status'] != 'ok') {
        setState(() {
          _loading = false;
          _error = 'Không tải được dữ liệu hành trình.';
        });
        return;
      }
      final trace = <_TracePoint>[];
      for (final e in (res['gps_points'] as List?) ?? const []) {
        if (e is Map && e['latitude'] is num && e['longitude'] is num) {
          trace.add(
            _TracePoint(
              LatLng((e['latitude'] as num).toDouble(),
                  (e['longitude'] as num).toDouble()),
              (e['speed_kmh'] as num?)?.toDouble() ?? 0,
              DateTime.tryParse((e['recorded_at'] ?? '').toString()),
            ),
          );
        }
      }
      double meters = 0;
      double maxSpeed = 0;
      for (var i = 0; i < trace.length; i++) {
        if (i > 0) {
          meters += haversineMeters(trace[i - 1].point, trace[i].point);
        }
        maxSpeed = math.max(maxSpeed, trace[i].speedKmh);
      }
      Duration? duration;
      if (trace.length >= 2 &&
          trace.first.time != null &&
          trace.last.time != null) {
        duration = trace.last.time!.difference(trace.first.time!);
      }
      setState(() {
        _trace = trace;
        _stops = ((res['stops'] as List?) ?? [])
            .whereType<Map>()
            .map((e) => e.cast<String, dynamic>())
            .toList();
        _totalMeters = meters;
        _maxSpeed = maxSpeed;
        _duration = duration;
        _index = 0;
        _loading = false;
      });
      _fit();
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _loading = false;
        _error = 'Lỗi kết nối khi tải hành trình.';
      });
    }
  }

  void _fit() {
    if (!_mapReady || _trace.isEmpty) return;
    final pts = _trace.map((t) => t.point).toList();
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted || !_mapReady) return;
      if (pts.length == 1) {
        _mapController.move(pts.first, 15);
      } else {
        _mapController.fitCamera(
          CameraFit.bounds(
            bounds: LatLngBounds.fromPoints(pts),
            padding: const EdgeInsets.fromLTRB(40, 40, 40, 40),
            maxZoom: 16,
          ),
        );
      }
    });
  }

  void _togglePlay() {
    if (_trace.length < 2) return;
    if (_playing) {
      _timer?.cancel();
      setState(() => _playing = false);
      return;
    }
    if (_index >= _trace.length - 1) _index = 0;
    setState(() => _playing = true);
    final base = math.max(1, _trace.length ~/ 200);
    _timer = Timer.periodic(const Duration(milliseconds: 150), (t) {
      final next = _index + base * _speedMult;
      if (next >= _trace.length - 1) {
        t.cancel();
        setState(() {
          _index = _trace.length - 1;
          _playing = false;
        });
      } else {
        setState(() => _index = next);
      }
      if (_mapReady) {
        _mapController.move(_trace[_index].point, _mapController.camera.zoom);
      }
    });
  }

  double? _heading() {
    if (_index <= 0 || _index >= _trace.length) return null;
    final a = _trace[_index - 1].point;
    final b = _trace[_index].point;
    if (a == b) return null;
    final y = math.sin((b.longitude - a.longitude) * math.pi / 180) *
        math.cos(b.latitude * math.pi / 180);
    final x = math.cos(a.latitude * math.pi / 180) *
            math.sin(b.latitude * math.pi / 180) -
        math.sin(a.latitude * math.pi / 180) *
            math.cos(b.latitude * math.pi / 180) *
            math.cos((b.longitude - a.longitude) * math.pi / 180);
    return (math.atan2(y, x) * 180 / math.pi + 360) % 360;
  }

  String _fmtDuration(Duration? d) {
    if (d == null) return '--';
    final h = d.inHours;
    final m = d.inMinutes % 60;
    return h > 0 ? '${h}h ${m}p' : '$m phút';
  }

  String _fmtTime(DateTime? t) {
    if (t == null) return '--';
    final l = t.toLocal();
    String two(int v) => v.toString().padLeft(2, '0');
    return '${two(l.hour)}:${two(l.minute)}:${two(l.second)} ${two(l.day)}/${two(l.month)}';
  }

  Widget _stat(String label, String value) {
    return Expanded(
      child: Column(
        children: [
          Text(value,
              style: const TextStyle(fontSize: 15, fontWeight: FontWeight.w800),
              textAlign: TextAlign.center),
          const SizedBox(height: 2),
          Text(label,
              style: const TextStyle(fontSize: 11, color: AppConfig.mutedColor),
              textAlign: TextAlign.center),
        ],
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final hasTrace = _trace.length >= 2;
    final current =
        _trace.isNotEmpty ? _trace[_index.clamp(0, _trace.length - 1)] : null;
    final avgSpeed = (_duration != null && _duration!.inSeconds > 0)
        ? (_totalMeters / 1000) / (_duration!.inSeconds / 3600)
        : null;

    final stopMarkers = <Marker>[];
    for (final s in _stops) {
      final lat = s['latitude'];
      final lng = s['longitude'];
      if (lat is! num || lng is! num) continue;
      stopMarkers.add(
        Marker(
          point: LatLng(lat.toDouble(), lng.toDouble()),
          width: 28,
          height: 28,
          child: Container(
            decoration: BoxDecoration(
              color: AppConfig.primaryColor,
              shape: BoxShape.circle,
              border: Border.all(color: Colors.white, width: 2),
            ),
            child: Center(
              child: Text('${s['stop_order']}',
                  style: const TextStyle(
                      color: Colors.white,
                      fontSize: 11,
                      fontWeight: FontWeight.w800)),
            ),
          ),
        ),
      );
    }

    return Scaffold(
      appBar: AppBar(
        title: Text(widget.title,
            style: const TextStyle(fontSize: 16, fontWeight: FontWeight.w800)),
        backgroundColor: AppConfig.navyDark,
        foregroundColor: Colors.white,
      ),
      body: _loading
          ? const Center(child: CircularProgressIndicator())
          : _error != null
              ? Center(
                  child: SfStateMessage(
                    icon: Icons.cloud_off,
                    title: _error!,
                    actionLabel: 'Thử lại',
                    onAction: _load,
                  ),
                )
              : !hasTrace
                  ? const Center(
                      child: SfStateMessage(
                        icon: Icons.route_outlined,
                        title: 'Chưa có dữ liệu GPS',
                        message:
                            'Chuyến đi này chưa ghi nhận đủ điểm để phát lại hành trình.',
                      ),
                    )
                  : Column(
                      children: [
                        Expanded(
                          child: FlutterMap(
                            mapController: _mapController,
                            options: MapOptions(
                              initialCenter: _trace.first.point,
                              initialZoom: 13,
                              onMapReady: () {
                                _mapReady = true;
                                _fit();
                              },
                            ),
                            children: [
                              TileLayer(
                                urlTemplate:
                                    'https://tile.openstreetmap.org/{z}/{x}/{y}.png',
                                userAgentPackageName: 'com.smartfleet.driver',
                              ),
                              PolylineLayer(
                                polylines: [
                                  Polyline(
                                    points: _trace.map((t) => t.point).toList(),
                                    color: AppConfig.mutedColor
                                        .withValues(alpha: 0.6),
                                    strokeWidth: 4,
                                  ),
                                  Polyline(
                                    points: _trace
                                        .sublist(0, _index + 1)
                                        .map((t) => t.point)
                                        .toList(),
                                    color: AppConfig.navyDark,
                                    strokeWidth: 5,
                                  ),
                                ],
                              ),
                              MarkerLayer(
                                markers: [
                                  ...stopMarkers,
                                  Marker(
                                    point: _trace.first.point,
                                    width: 20,
                                    height: 20,
                                    child: const Icon(Icons.trip_origin,
                                        color: AppConfig.successColor,
                                        size: 20),
                                  ),
                                  Marker(
                                    point: _trace.last.point,
                                    width: 24,
                                    height: 24,
                                    child: const Icon(Icons.flag_rounded,
                                        color: AppConfig.dangerColor, size: 24),
                                  ),
                                  if (current != null)
                                    Marker(
                                      point: current.point,
                                      width: 52,
                                      height: 52,
                                      child:
                                          VehicleMarker(headingDeg: _heading()),
                                    ),
                                ],
                              ),
                              const SimpleAttributionWidget(
                                source: Text('© OpenStreetMap',
                                    style: TextStyle(fontSize: 10)),
                              ),
                            ],
                          ),
                        ),
                        Container(
                          padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
                          decoration: const BoxDecoration(
                            color: AppConfig.cardColor,
                            border: Border(
                                top: BorderSide(color: AppConfig.borderColor)),
                          ),
                          child: SafeArea(
                            top: false,
                            child: Column(
                              mainAxisSize: MainAxisSize.min,
                              children: [
                                Row(
                                  children: [
                                    IconButton.filled(
                                      style: IconButton.styleFrom(
                                          backgroundColor: AppConfig.navyDark),
                                      tooltip: _playing ? 'Tạm dừng' : 'Phát',
                                      onPressed: _togglePlay,
                                      icon: Icon(_playing
                                          ? Icons.pause
                                          : Icons.play_arrow),
                                    ),
                                    Expanded(
                                      child: Slider(
                                        value: _index.toDouble(),
                                        min: 0,
                                        max: (_trace.length - 1).toDouble(),
                                        onChanged: (v) {
                                          setState(() => _index = v.round());
                                          if (_mapReady) {
                                            _mapController.move(
                                                _trace[_index].point,
                                                _mapController.camera.zoom);
                                          }
                                        },
                                      ),
                                    ),
                                    SegmentedButton<int>(
                                      showSelectedIcon: false,
                                      style: const ButtonStyle(
                                          visualDensity: VisualDensity.compact),
                                      segments: const [
                                        ButtonSegment(
                                            value: 1, label: Text('x1')),
                                        ButtonSegment(
                                            value: 4, label: Text('x4')),
                                        ButtonSegment(
                                            value: 10, label: Text('x10')),
                                      ],
                                      selected: {_speedMult},
                                      onSelectionChanged: (s) {
                                        final wasPlaying = _playing;
                                        _timer?.cancel();
                                        setState(() {
                                          _speedMult = s.first;
                                          _playing = false;
                                        });
                                        if (wasPlaying) _togglePlay();
                                      },
                                    ),
                                  ],
                                ),
                                Text(
                                  current == null
                                      ? ''
                                      : '${_fmtTime(current.time)} · ${current.speedKmh.toStringAsFixed(0)} km/h',
                                  style: const TextStyle(
                                      fontSize: 12.5,
                                      fontWeight: FontWeight.w600,
                                      color: AppConfig.mutedColor),
                                ),
                                const SizedBox(height: 10),
                                Row(
                                  children: [
                                    _stat('Quãng đường',
                                        '${(_totalMeters / 1000).toStringAsFixed(1)} km'),
                                    _stat('Thời gian', _fmtDuration(_duration)),
                                    _stat(
                                        'TB',
                                        avgSpeed == null
                                            ? '--'
                                            : '${avgSpeed.toStringAsFixed(0)} km/h'),
                                    _stat('Tối đa',
                                        '${_maxSpeed.toStringAsFixed(0)} km/h'),
                                  ],
                                ),
                              ],
                            ),
                          ),
                        ),
                      ],
                    ),
    );
  }
}
