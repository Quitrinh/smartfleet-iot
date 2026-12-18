import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';
import 'package:url_launcher/url_launcher.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../services/routing_service.dart';
import '../widgets/sf_widgets.dart';
import '../widgets/vehicle_marker.dart';

class RouteMapScreen extends StatefulWidget {
  final int? initialTripId;

  /// True only while this tab is visible; live polling is paused otherwise.
  final bool active;

  const RouteMapScreen({super.key, this.initialTripId, this.active = true});

  @override
  State<RouteMapScreen> createState() => _RouteMapScreenState();
}

class _RouteMapScreenState extends State<RouteMapScreen> {
  static const _pollInterval = Duration(seconds: 5);
  static const _defaultCenter = LatLng(10.8231, 106.6297);

  final MapController _mapController = MapController();
  Timer? _liveTimer;
  bool _mapReady = false;
  int _loadSeq = 0;

  List<Map<String, dynamic>> _trips = [];
  int? _selectedTripId;
  Map<String, dynamic>? _tripDetail;
  List<Map<String, dynamic>> _stops = [];
  List<LatLng> _tracePoints = [];
  List<LatLng> _plannedRoute = [];
  bool _plannedIsRoad = false;

  LatLng? _vehiclePoint;
  double? _heading;
  double? _speedKmh;
  bool _stale = false;
  int? _ageSec;
  bool _follow = true;

  bool _loading = true;
  String? _error;

  @override
  void initState() {
    super.initState();
    _selectedTripId = widget.initialTripId;
    _initData();
    _syncTimer();
  }

  @override
  void didUpdateWidget(covariant RouteMapScreen oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (widget.initialTripId != null &&
        widget.initialTripId != _selectedTripId) {
      _selectTrip(widget.initialTripId!);
    }
    if (widget.active != oldWidget.active) {
      _syncTimer();
      if (widget.active) _pollLive();
    }
  }

  @override
  void dispose() {
    _liveTimer?.cancel();
    _mapController.dispose();
    super.dispose();
  }

  void _syncTimer() {
    _liveTimer?.cancel();
    _liveTimer = null;
    if (widget.active) {
      _liveTimer = Timer.periodic(_pollInterval, (_) => _pollLive());
    }
  }

  bool get _tripFinished =>
      (_tripDetail?['status'] ?? '').toString() == 'COMPLETED';

  Future<void> _initData() async {
    setState(() {
      _loading = true;
      _error = null;
    });
    try {
      final res = await ApiService.instance.getTodayTrips();
      if (!mounted) return;
      final list = ((res['trips'] as List?) ?? [])
          .whereType<Map>()
          .map((e) => e.cast<String, dynamic>())
          .toList();
      setState(() => _trips = list);
      if (_selectedTripId == null && list.isNotEmpty) {
        _selectedTripId = list.first['id'] as int;
      }
      if (_selectedTripId != null) {
        await _loadTripRoute(_selectedTripId!);
      } else if (mounted) {
        setState(() => _loading = false);
      }
    } catch (_) {
      if (mounted) {
        setState(() {
          _loading = false;
          _error =
              'Không tải được danh sách chuyến đi. Kiểm tra kết nối rồi thử lại.';
        });
      }
    }
  }

  void _selectTrip(int tripId) {
    setState(() {
      _selectedTripId = tripId;
      _vehiclePoint = null;
      _heading = null;
      _speedKmh = null;
      _ageSec = null;
      _stale = false;
      _follow = true;
    });
    _loadTripRoute(tripId);
  }

  LatLng? _stopPoint(Map<String, dynamic> s) {
    final lat = s['latitude'];
    final lng = s['longitude'];
    if (lat is! num || lng is! num) return null;
    return LatLng(lat.toDouble(), lng.toDouble());
  }

  Future<void> _loadTripRoute(int tripId) async {
    final seq = ++_loadSeq;
    setState(() {
      _loading = true;
      _error = null;
    });
    try {
      final res = await ApiService.instance.getTripRoute(tripId);
      if (!mounted || seq != _loadSeq) return;
      if (res['status'] != 'ok') {
        setState(() {
          _loading = false;
          _error = 'Không tải được lộ trình chuyến đi.';
        });
        return;
      }
      final stops = ((res['stops'] as List?) ?? [])
          .whereType<Map>()
          .map((e) => e.cast<String, dynamic>())
          .toList();
      final trace = <LatLng>[];
      for (final e in (res['gps_points'] as List?) ?? const []) {
        if (e is Map && e['latitude'] is num && e['longitude'] is num) {
          trace.add(LatLng((e['latitude'] as num).toDouble(),
              (e['longitude'] as num).toDouble()));
        }
      }
      final stopPts = stops.map(_stopPoint).whereType<LatLng>().toList();

      setState(() {
        _tripDetail = (res['trip'] as Map?)?.cast<String, dynamic>();
        _stops = stops;
        _tracePoints = trace;
        _plannedRoute = stopPts;
        _plannedIsRoad = false;
        _loading = false;
      });
      _fitAll();
      unawaited(_pollLive());

      if (stopPts.length >= 2) {
        final road = await RoutingService.instance.roadRoute(stopPts);
        if (!mounted || seq != _loadSeq) return;
        if (road != null) {
          setState(() {
            _plannedRoute = road;
            _plannedIsRoad = true;
          });
        }
      }
    } catch (_) {
      if (!mounted || seq != _loadSeq) return;
      setState(() {
        _loading = false;
        _error = 'Lỗi kết nối khi tải lộ trình.';
      });
    }
  }

  Future<void> _pollLive() async {
    final tripId = _selectedTripId;
    if (tripId == null || !widget.active || !mounted) return;
    if (_tripFinished) return;
    try {
      final res = await ApiService.instance.getTripLive(tripId);
      if (!mounted || tripId != _selectedTripId) return;
      if (res['status'] != 'ok' || res['found'] != true) return;
      final loc = (res['location'] as Map?)?.cast<String, dynamic>();
      if (loc == null || loc['latitude'] is! num || loc['longitude'] is! num) {
        return;
      }
      final point = LatLng((loc['latitude'] as num).toDouble(),
          (loc['longitude'] as num).toDouble());
      setState(() {
        _vehiclePoint = point;
        if (loc['heading_deg'] is num) {
          _heading = (loc['heading_deg'] as num).toDouble();
        }
        _speedKmh = (loc['speed_kmh'] as num?)?.toDouble();
        _stale = loc['stale'] == true;
        _ageSec = (loc['age_sec'] as num?)?.toInt();
        if (_tracePoints.isEmpty ||
            haversineMeters(_tracePoints.last, point) > 3) {
          _tracePoints = [..._tracePoints, point];
        }
      });
      if (_follow && _mapReady) {
        final zoom = _mapController.camera.zoom;
        _mapController.move(point, zoom < 14 ? 15 : zoom);
      }
    } catch (_) {
      // A failed poll is silent; the "stale" badge reflects missing data.
    }
  }

  void _fitAll() {
    if (!_mapReady) return;
    final pts = <LatLng>[
      ..._stops.map(_stopPoint).whereType<LatLng>(),
      if (_tracePoints.isNotEmpty) _tracePoints.last,
      if (_vehiclePoint != null) _vehiclePoint!,
    ];
    if (pts.isEmpty) return;
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted || !_mapReady) return;
      if (pts.length == 1) {
        _mapController.move(pts.first, 14);
      } else {
        _mapController.fitCamera(
          CameraFit.bounds(
            bounds: LatLngBounds.fromPoints(pts),
            padding: const EdgeInsets.fromLTRB(40, 90, 40, 120),
            maxZoom: 16,
          ),
        );
      }
    });
  }

  Future<void> _openGoogleMaps() async {
    LatLng? dest;
    for (final s in _stops.reversed) {
      dest = _stopPoint(s);
      if (dest != null) break;
    }
    final uri = dest != null
        ? Uri.parse(
            'https://www.google.com/maps/dir/?api=1&destination=${dest.latitude},${dest.longitude}')
        : Uri.parse(
            'https://www.google.com/maps/search/?api=1&query=${Uri.encodeComponent((_tripDetail?['destination_name'] ?? 'Ho Chi Minh City').toString())}',
          );
    await launchUrl(uri, mode: LaunchMode.externalApplication);
  }

  String _ageLabel() {
    final age = _ageSec;
    if (_vehiclePoint == null) return 'Chưa có tín hiệu GPS';
    if (age == null) return 'Không rõ thời điểm cập nhật';
    if (age < 60) return 'Cập nhật $age giây trước';
    if (age < 3600) return 'Cập nhật ${age ~/ 60} phút trước';
    return 'Cập nhật ${age ~/ 3600} giờ trước';
  }

  Widget _mapControlButton({
    required IconData icon,
    required String tooltip,
    required VoidCallback onTap,
    bool selected = false,
  }) {
    return Material(
      color: selected ? AppConfig.navyDark : AppConfig.cardColor,
      borderRadius: BorderRadius.circular(12),
      elevation: 2,
      child: IconButton(
        tooltip: tooltip,
        onPressed: onTap,
        icon: Icon(icon,
            color: selected ? AppConfig.accentAmber : AppConfig.navyDark),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final markers = <Marker>[];

    for (final s in _stops) {
      final pt = _stopPoint(s);
      if (pt == null) continue;
      final type = (s['stop_type'] ?? 'DELIVERY').toString();
      final color = type == 'ORIGIN'
          ? AppConfig.successColor
          : (type == 'DESTINATION'
              ? AppConfig.dangerColor
              : AppConfig.primaryColor);

      markers.add(
        Marker(
          point: pt,
          width: 36,
          height: 36,
          child: Tooltip(
            message: '${s['stop_order']}. ${s['name']}',
            child: Container(
              decoration: BoxDecoration(
                color: color,
                shape: BoxShape.circle,
                border: Border.all(color: Colors.white, width: 2.5),
                boxShadow: [
                  BoxShadow(
                      color: Colors.black.withValues(alpha: 0.28),
                      blurRadius: 6,
                      offset: const Offset(0, 2)),
                ],
              ),
              child: Center(
                child: Text(
                  '${s['stop_order']}',
                  style: const TextStyle(
                      color: Colors.white,
                      fontWeight: FontWeight.w900,
                      fontSize: 12),
                ),
              ),
            ),
          ),
        ),
      );
    }

    if (_vehiclePoint != null) {
      markers.add(
        Marker(
          point: _vehiclePoint!,
          width: 56,
          height: 56,
          child: VehicleMarker(headingDeg: _heading, stale: _stale, size: 56),
        ),
      );
    }

    return Stack(
      children: [
        FlutterMap(
          mapController: _mapController,
          options: MapOptions(
            initialCenter: _vehiclePoint ?? _defaultCenter,
            initialZoom: 13.0,
            onMapReady: () {
              _mapReady = true;
              _fitAll();
            },
            onPositionChanged: (camera, hasGesture) {
              if (hasGesture && _follow) setState(() => _follow = false);
            },
          ),
          children: [
            TileLayer(
              urlTemplate: 'https://tile.openstreetmap.org/{z}/{x}/{y}.png',
              userAgentPackageName: 'com.smartfleet.driver',
            ),
            if (_plannedRoute.length >= 2)
              PolylineLayer(
                polylines: [
                  Polyline(
                    points: _plannedRoute,
                    color: AppConfig.accentAmber,
                    strokeWidth: 7,
                    borderColor: AppConfig.warningColor,
                    borderStrokeWidth: 1.2,
                  ),
                ],
              ),
            if (_tracePoints.length >= 2)
              PolylineLayer(
                polylines: [
                  Polyline(
                      points: _tracePoints,
                      color: AppConfig.navyDark,
                      strokeWidth: 3.5),
                ],
              ),
            MarkerLayer(markers: markers),
            const SimpleAttributionWidget(
              source: Text('© OpenStreetMap · Định tuyến OSRM',
                  style: TextStyle(fontSize: 10)),
            ),
          ],
        ),
        Positioned(
          top: 12,
          left: 14,
          right: 14,
          child: Column(
            children: [
              if (_trips.isNotEmpty)
                Container(
                  padding:
                      const EdgeInsets.symmetric(horizontal: 14, vertical: 4),
                  decoration: BoxDecoration(
                    color: AppConfig.cardColor,
                    borderRadius: BorderRadius.circular(14),
                    border: Border.all(color: AppConfig.borderColor),
                    boxShadow: [
                      BoxShadow(
                          color: Colors.black.withValues(alpha: 0.1),
                          blurRadius: 12,
                          offset: const Offset(0, 4)),
                    ],
                  ),
                  child: Row(
                    children: [
                      const Icon(Icons.alt_route,
                          size: 20, color: AppConfig.navyDark),
                      const SizedBox(width: 10),
                      Expanded(
                        child: DropdownButtonHideUnderline(
                          child: DropdownButton<int>(
                            value: _trips.any((t) => t['id'] == _selectedTripId)
                                ? _selectedTripId
                                : null,
                            isExpanded: true,
                            hint: const Text('Chọn chuyến đi'),
                            items: _trips
                                .map(
                                  (t) => DropdownMenuItem<int>(
                                    value: t['id'] as int,
                                    child: Text(
                                      '${t['trip_code']} — ${t['destination_name'] ?? ''}',
                                      overflow: TextOverflow.ellipsis,
                                      style: const TextStyle(
                                          fontSize: 13.5,
                                          fontWeight: FontWeight.w700),
                                    ),
                                  ),
                                )
                                .toList(),
                            onChanged: (val) {
                              if (val != null) _selectTrip(val);
                            },
                          ),
                        ),
                      ),
                      IconButton(
                        tooltip: 'Tải lại',
                        icon: const Icon(Icons.refresh,
                            color: AppConfig.navyDark),
                        onPressed: _selectedTripId == null
                            ? _initData
                            : () => _loadTripRoute(_selectedTripId!),
                      ),
                    ],
                  ),
                ),
              if (_error != null) ...[
                const SizedBox(height: 8),
                Container(
                  width: double.infinity,
                  padding: const EdgeInsets.all(10),
                  decoration: BoxDecoration(
                    color: AppConfig.dangerColor,
                    borderRadius: BorderRadius.circular(12),
                  ),
                  child: Text(
                    _error!,
                    style: const TextStyle(
                        color: Colors.white,
                        fontSize: 12.5,
                        fontWeight: FontWeight.w600),
                  ),
                ),
              ],
              if (_trips.isEmpty && !_loading && _error == null)
                const Padding(
                  padding: EdgeInsets.only(top: 40),
                  child: SfCard(
                    child: SfStateMessage(
                      icon: Icons.map_outlined,
                      title: 'Chưa có chuyến đi để hiển thị',
                      message:
                          'Khi được phân chuyến, vị trí xe và lộ trình sẽ hiện ở đây.',
                    ),
                  ),
                ),
            ],
          ),
        ),
        Positioned(
          right: 14,
          bottom: 150,
          child: Column(
            children: [
              _mapControlButton(
                icon: Icons.fit_screen_rounded,
                tooltip: 'Xem toàn tuyến',
                onTap: () {
                  setState(() => _follow = false);
                  _fitAll();
                },
              ),
              const SizedBox(height: 8),
              _mapControlButton(
                icon: Icons.my_location,
                tooltip: 'Bám theo xe',
                selected: _follow,
                onTap: () {
                  setState(() => _follow = true);
                  final p = _vehiclePoint;
                  if (p != null && _mapReady) _mapController.move(p, 16);
                },
              ),
            ],
          ),
        ),
        if (_loading) const Center(child: CircularProgressIndicator()),
        Positioned(
          left: 14,
          right: 14,
          bottom: 24,
          child: Container(
            padding: const EdgeInsets.all(12),
            decoration: BoxDecoration(
              color: AppConfig.cardColor,
              borderRadius: BorderRadius.circular(16),
              border: Border.all(color: AppConfig.borderColor),
              boxShadow: [
                BoxShadow(
                    color: Colors.black.withValues(alpha: 0.12),
                    blurRadius: 16,
                    offset: const Offset(0, 6)),
              ],
            ),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  children: [
                    Expanded(
                      child: Text(
                        '${_tripDetail?['vehicle_code'] ?? 'Xe'} → ${_tripDetail?['destination_name'] ?? 'Chuyến đi SmartFleet'}',
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                        style: const TextStyle(
                            fontWeight: FontWeight.w800, fontSize: 14),
                      ),
                    ),
                    const SizedBox(width: 8),
                    if (_vehiclePoint != null)
                      SfBadge(
                        label: _stale ? 'Mất tín hiệu' : 'Trực tiếp',
                        tone: _stale ? SfTone.warning : SfTone.success,
                        icon: _stale
                            ? Icons.signal_cellular_connected_no_internet_0_bar
                            : Icons.sensors,
                      ),
                  ],
                ),
                const SizedBox(height: 4),
                Text(
                  [
                    _ageLabel(),
                    if (_speedKmh != null && _vehiclePoint != null)
                      '${_speedKmh!.toStringAsFixed(0)} km/h',
                    '${_stops.length} điểm dừng',
                    if (_plannedRoute.length >= 2 &&
                        !_plannedIsRoad &&
                        _stops.length >= 2)
                      'đường chim bay',
                  ].join(' · '),
                  style: const TextStyle(
                      fontSize: 12, color: AppConfig.mutedColor),
                ),
                const SizedBox(height: 10),
                SizedBox(
                  width: double.infinity,
                  child: OutlinedButton.icon(
                    onPressed: _openGoogleMaps,
                    icon: const Icon(Icons.navigation, size: 18),
                    label: const Text('Dẫn đường bằng Google Maps'),
                  ),
                ),
              ],
            ),
          ),
        ),
      ],
    );
  }
}
