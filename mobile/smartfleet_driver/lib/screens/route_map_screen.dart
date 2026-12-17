import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';
import 'package:url_launcher/url_launcher.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';

class RouteMapScreen extends StatefulWidget {
  final int? initialTripId;

  const RouteMapScreen({super.key, this.initialTripId});

  @override
  State<RouteMapScreen> createState() => _RouteMapScreenState();
}

class _RouteMapScreenState extends State<RouteMapScreen> {
  final MapController _mapController = MapController();

  List<Map<String, dynamic>> _trips = [];
  int? _selectedTripId;
  Map<String, dynamic>? _tripDetail;
  List<Map<String, dynamic>> _stops = [];
  List<LatLng> _routePoints = [];
  bool _loading = true;

  @override
  void initState() {
    super.initState();
    _selectedTripId = widget.initialTripId;
    _initData();
  }

  @override
  void didUpdateWidget(covariant RouteMapScreen oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (widget.initialTripId != null && widget.initialTripId != _selectedTripId) {
      _selectedTripId = widget.initialTripId;
      _loadTripRoute(widget.initialTripId!);
    }
  }

  Future<void> _initData() async {
    setState(() => _loading = true);
    try {
      final res = await ApiService.instance.getTodayTrips();
      final list = ((res['trips'] as List?) ?? [])
          .whereType<Map>()
          .map((e) => e.cast<String, dynamic>())
          .toList();
      if (!mounted) return;
      setState(() => _trips = list);
      if (_selectedTripId == null && list.isNotEmpty) {
        _selectedTripId = list.first['id'] as int;
      }
      if (_selectedTripId != null) {
        await _loadTripRoute(_selectedTripId!);
      } else {
        setState(() => _loading = false);
      }
    } catch (_) {
      if (mounted) setState(() => _loading = false);
    }
  }

  Future<void> _loadTripRoute(int tripId) async {
    setState(() => _loading = true);
    try {
      final res = await ApiService.instance.getTripRoute(tripId);
      if (!mounted) return;
      if (res['status'] == 'ok') {
        final stops = ((res['stops'] as List?) ?? [])
            .whereType<Map>()
            .map((e) => e.cast<String, dynamic>())
            .toList();
        final gps = ((res['gps_points'] as List?) ?? [])
            .whereType<Map>()
            .map((e) => LatLng((e['latitude'] as num).toDouble(), (e['longitude'] as num).toDouble()))
            .toList();

        setState(() {
          _tripDetail = (res['trip'] as Map?)?.cast<String, dynamic>();
          _stops = stops;
          _routePoints = gps;
          _loading = false;
        });

        final focus = _firstPoint();
        if (focus != null) {
          WidgetsBinding.instance.addPostFrameCallback((_) {
            _mapController.move(focus, 13.5);
          });
        }
      } else {
        setState(() => _loading = false);
      }
    } catch (_) {
      if (mounted) setState(() => _loading = false);
    }
  }

  LatLng? _firstPoint() {
    if (_routePoints.isNotEmpty) return _routePoints.last;
    for (final s in _stops) {
      if (s['latitude'] != null && s['longitude'] != null) {
        return LatLng((s['latitude'] as num).toDouble(), (s['longitude'] as num).toDouble());
      }
    }
    return null;
  }

  Future<void> _openGoogleMaps() async {
    LatLng? dest;
    for (final s in _stops.reversed) {
      if (s['latitude'] != null && s['longitude'] != null) {
        dest = LatLng((s['latitude'] as num).toDouble(), (s['longitude'] as num).toDouble());
        break;
      }
    }
    final uri = dest != null
        ? Uri.parse('https://www.google.com/maps/dir/?api=1&destination=${dest.latitude},${dest.longitude}')
        : Uri.parse(
            'https://www.google.com/maps/search/?api=1&query=${Uri.encodeComponent((_tripDetail?['destination_name'] ?? 'Ho Chi Minh City').toString())}',
          );
    await launchUrl(uri, mode: LaunchMode.externalApplication);
  }

  @override
  Widget build(BuildContext context) {
    final center = _firstPoint() ?? const LatLng(10.8231, 106.6297);
    final markers = <Marker>[];

    for (final s in _stops) {
      if (s['latitude'] == null || s['longitude'] == null) continue;
      final pt = LatLng((s['latitude'] as num).toDouble(), (s['longitude'] as num).toDouble());
      final type = (s['stop_type'] ?? 'DELIVERY').toString();
      final color = type == 'ORIGIN'
          ? AppConfig.successColor
          : (type == 'DESTINATION' ? AppConfig.dangerColor : AppConfig.primaryColor);

      markers.add(
        Marker(
          point: pt,
          width: 42,
          height: 42,
          child: Tooltip(
            message: '${s['stop_order']}. ${s['name']}',
            child: Container(
              decoration: BoxDecoration(
                color: color,
                shape: BoxShape.circle,
                border: Border.all(color: Colors.white, width: 2.5),
                boxShadow: [
                  BoxShadow(color: Colors.black.withValues(alpha: 0.28), blurRadius: 8, offset: const Offset(0, 3)),
                ],
              ),
              child: Center(
                child: Text(
                  '${s['stop_order']}',
                  style: const TextStyle(color: Colors.white, fontWeight: FontWeight.w900, fontSize: 13),
                ),
              ),
            ),
          ),
        ),
      );
    }

    return Stack(
      children: [
        FlutterMap(
          mapController: _mapController,
          options: MapOptions(initialCenter: center, initialZoom: 13.0),
          children: [
            TileLayer(
              urlTemplate: 'https://tile.openstreetmap.org/{z}/{x}/{y}.png',
              userAgentPackageName: 'com.smartfleet.driver',
            ),
            if (_routePoints.length >= 2)
              PolylineLayer(
                polylines: [
                  Polyline(points: _routePoints, color: AppConfig.primaryColor, strokeWidth: 4.5),
                ],
              ),
            MarkerLayer(markers: markers),
          ],
        ),
        if (_trips.isNotEmpty)
          Positioned(
            top: 12,
            left: 14,
            right: 14,
            child: Container(
              padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 6),
              decoration: BoxDecoration(
                color: AppConfig.cardColor,
                borderRadius: BorderRadius.circular(14),
                border: Border.all(color: AppConfig.borderColor),
                boxShadow: [
                  BoxShadow(color: Colors.black.withValues(alpha: 0.1), blurRadius: 12, offset: const Offset(0, 4)),
                ],
              ),
              child: Row(
                children: [
                  const Icon(Icons.alt_route, size: 20, color: AppConfig.primaryColor),
                  const SizedBox(width: 10),
                  Expanded(
                    child: DropdownButtonHideUnderline(
                      child: DropdownButton<int>(
                        value: _selectedTripId,
                        isExpanded: true,
                        items: _trips
                            .map(
                              (t) => DropdownMenuItem<int>(
                                value: t['id'] as int,
                                child: Text(
                                  '${t['trip_code']} — ${t['destination_name'] ?? ''}',
                                  overflow: TextOverflow.ellipsis,
                                  style: const TextStyle(fontSize: 13.5, fontWeight: FontWeight.w700),
                                ),
                              ),
                            )
                            .toList(),
                        onChanged: (val) {
                          if (val != null) {
                            setState(() => _selectedTripId = val);
                            _loadTripRoute(val);
                          }
                        },
                      ),
                    ),
                  ),
                  IconButton(
                    icon: const Icon(Icons.refresh, color: AppConfig.primaryColor),
                    onPressed: _selectedTripId == null ? _initData : () => _loadTripRoute(_selectedTripId!),
                  ),
                ],
              ),
            ),
          ),
        if (_loading) const Center(child: CircularProgressIndicator()),
        Positioned(
          left: 14,
          right: 14,
          bottom: 14,
          child: Container(
            padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 10),
            decoration: BoxDecoration(
              color: AppConfig.cardColor,
              borderRadius: BorderRadius.circular(16),
              border: Border.all(color: AppConfig.borderColor),
              boxShadow: [
                BoxShadow(color: Colors.black.withValues(alpha: 0.12), blurRadius: 16, offset: const Offset(0, 6)),
              ],
            ),
            child: Row(
              children: [
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Text(
                        (_tripDetail?['destination_name'] ?? 'Chuyến đi SmartFleet').toString(),
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                        style: const TextStyle(fontWeight: FontWeight.w800, fontSize: 13.5),
                      ),
                      Text(
                        '${_stops.length} điểm dừng · ${_routePoints.length} điểm GPS',
                        style: const TextStyle(fontSize: 12, color: AppConfig.mutedColor),
                      ),
                    ],
                  ),
                ),
                const SizedBox(width: 10),
                FilledButton.icon(
                  onPressed: _openGoogleMaps,
                  icon: const Icon(Icons.navigation, size: 18),
                  label: const Text('Google Maps'),
                ),
              ],
            ),
          ),
        ),
      ],
    );
  }
}
