import 'dart:convert';

import 'package:http/http.dart' as http;
import 'package:latlong2/latlong.dart';

/// Great-circle distance in metres.
double haversineMeters(LatLng a, LatLng b) =>
    const Distance().as(LengthUnit.Meter, a, b);

/// Road-following route between waypoints using the public OSRM demo server.
/// Returns null on any failure so callers can fall back to straight lines.
class RoutingService {
  RoutingService._();
  static final RoutingService instance = RoutingService._();

  static const int _maxWaypoints = 25;
  final Map<String, List<LatLng>> _cache = {};

  Future<List<LatLng>?> roadRoute(List<LatLng> waypoints) async {
    if (waypoints.length < 2) return null;
    final pts = waypoints.length > _maxWaypoints
        ? waypoints.sublist(0, _maxWaypoints)
        : waypoints;
    final coords = pts
        .map((p) =>
            '${p.longitude.toStringAsFixed(6)},${p.latitude.toStringAsFixed(6)}')
        .join(';');
    final cached = _cache[coords];
    if (cached != null) return cached;

    try {
      final uri = Uri.parse(
        'https://router.project-osrm.org/route/v1/driving/$coords?overview=full&geometries=geojson',
      );
      final res = await http
          .get(uri, headers: {'User-Agent': 'smartfleet_driver'}).timeout(
        const Duration(seconds: 12),
      );
      if (res.statusCode != 200) return null;
      final body = jsonDecode(res.body);
      if (body is! Map || body['code'] != 'Ok') return null;
      final routes = body['routes'];
      if (routes is! List || routes.isEmpty) return null;
      final geometry = (routes.first as Map)['geometry'];
      final coordinates = geometry is Map ? geometry['coordinates'] : null;
      if (coordinates is! List) return null;
      final line = <LatLng>[];
      for (final c in coordinates) {
        if (c is List && c.length >= 2) {
          line.add(LatLng((c[1] as num).toDouble(), (c[0] as num).toDouble()));
        }
      }
      if (line.length < 2) return null;
      _cache[coords] = line;
      return line;
    } catch (_) {
      return null;
    }
  }
}
