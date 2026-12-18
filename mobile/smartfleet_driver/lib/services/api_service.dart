import 'dart:convert';

import 'package:http/http.dart' as http;
import 'package:shared_preferences/shared_preferences.dart';

import '../config/app_config.dart';

class ApiService {
  static const String _kAccessTokenKey = 'sf_access_token';
  static const String _kRefreshTokenKey = 'sf_refresh_token';
  static const String _kDriverJsonKey = 'sf_driver_json';
  static const String _kBaseUrlKey = 'sf_base_url';

  static final ApiService instance = ApiService._internal();
  ApiService._internal();

  String _baseUrl = AppConfig.baseUrl;
  String? _accessToken;
  String? _refreshToken;
  Map<String, dynamic>? _driver;

  String get baseUrl => _baseUrl;
  bool get isLoggedIn => (_accessToken ?? '').isNotEmpty && _driver != null;
  Map<String, dynamic>? get currentDriver => _driver;
  String get driverCode => (_driver?['driver_code'] ?? '').toString();

  Future<void> init() async {
    final prefs = await SharedPreferences.getInstance();
    _baseUrl = prefs.getString(_kBaseUrlKey) ?? AppConfig.baseUrl;
    _accessToken = prefs.getString(_kAccessTokenKey);
    _refreshToken = prefs.getString(_kRefreshTokenKey);
    final rawDriver = prefs.getString(_kDriverJsonKey);
    if (rawDriver != null && rawDriver.isNotEmpty) {
      try {
        final decoded = jsonDecode(rawDriver);
        if (decoded is Map<String, dynamic>) {
          _driver = decoded;
        }
      } catch (_) {
        _driver = null;
      }
    }
  }

  Future<void> setBaseUrl(String url) async {
    final clean = url.trim().replaceAll(RegExp(r'/+$'), '');
    if (clean.isEmpty) return;
    _baseUrl = clean;
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString(_kBaseUrlKey, _baseUrl);
  }

  Future<void> _saveSession(
    String accessToken,
    String refreshToken,
    Map<String, dynamic> driver,
  ) async {
    _accessToken = accessToken;
    _refreshToken = refreshToken;
    _driver = driver;
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString(_kAccessTokenKey, accessToken);
    await prefs.setString(_kRefreshTokenKey, refreshToken);
    await prefs.setString(_kDriverJsonKey, jsonEncode(driver));
  }

  Future<void> logout() async {
    _accessToken = null;
    _refreshToken = null;
    _driver = null;
    final prefs = await SharedPreferences.getInstance();
    await prefs.remove(_kAccessTokenKey);
    await prefs.remove(_kRefreshTokenKey);
    await prefs.remove(_kDriverJsonKey);
  }

  Map<String, String> _headers({bool withAuth = true}) {
    final map = <String, String>{'Content-Type': 'application/json'};
    if (withAuth && (_accessToken ?? '').isNotEmpty) {
      map['Authorization'] = 'Bearer $_accessToken';
    }
    return map;
  }

  Future<bool> _tryRefreshToken() async {
    final rt = _refreshToken;
    if (rt == null || rt.isEmpty) return false;
    try {
      final res = await http
          .post(
            Uri.parse('$_baseUrl/api/driver/auth/refresh'),
            headers: _headers(withAuth: false),
            body: jsonEncode({'refresh_token': rt}),
          )
          .timeout(const Duration(seconds: 12));
      if (res.statusCode == 200) {
        final body = jsonDecode(res.body) as Map<String, dynamic>;
        final newAccess = (body['access_token'] ?? '').toString();
        final newRefresh = (body['refresh_token'] ?? rt).toString();
        if (newAccess.isNotEmpty) {
          _accessToken = newAccess;
          _refreshToken = newRefresh;
          final prefs = await SharedPreferences.getInstance();
          await prefs.setString(_kAccessTokenKey, newAccess);
          await prefs.setString(_kRefreshTokenKey, newRefresh);
          return true;
        }
      }
    } catch (_) {}
    return false;
  }

  Future<Map<String, dynamic>> _authedRequest(
    String method,
    String path, {
    Map<String, dynamic>? body,
  }) async {
    Future<http.Response> send() {
      final uri = Uri.parse('$_baseUrl$path');
      if (method == 'POST') {
        return http
            .post(uri, headers: _headers(), body: jsonEncode(body ?? {}))
            .timeout(const Duration(seconds: 15));
      }
      if (method == 'PUT') {
        return http
            .put(uri, headers: _headers(), body: jsonEncode(body ?? {}))
            .timeout(const Duration(seconds: 15));
      }
      if (method == 'DELETE') {
        return http
            .delete(uri, headers: _headers())
            .timeout(const Duration(seconds: 15));
      }
      return http
          .get(uri, headers: _headers())
          .timeout(const Duration(seconds: 15));
    }

    var res = await send();
    if (res.statusCode == 401 && await _tryRefreshToken()) {
      res = await send();
    }
    final dynamic decoded;
    try {
      decoded = jsonDecode(res.body);
    } catch (_) {
      return {
        'status': 'error',
        'reason': 'BAD_RESPONSE',
        '_http_status': res.statusCode
      };
    }
    if (decoded is Map<String, dynamic>) {
      decoded['_http_status'] = res.statusCode;
      return decoded;
    }
    return {'status': 'error', '_http_status': res.statusCode};
  }

  Future<Map<String, dynamic>> login(String identifier, String password) async {
    final res = await http
        .post(
          Uri.parse('$_baseUrl/api/driver/auth/login'),
          headers: _headers(withAuth: false),
          body: jsonEncode({'identifier': identifier, 'password': password}),
        )
        .timeout(const Duration(seconds: 15));
    final body = jsonDecode(res.body) as Map<String, dynamic>;
    if (res.statusCode == 200 && body['status'] == 'ok') {
      await _saveSession(
        (body['access_token'] ?? '').toString(),
        (body['refresh_token'] ?? '').toString(),
        (body['driver'] as Map?)?.cast<String, dynamic>() ?? {},
      );
    }
    body['_http_status'] = res.statusCode;
    return body;
  }

  Future<Map<String, dynamic>> forgotPassword(String identifier) async {
    final res = await http
        .post(
          Uri.parse('$_baseUrl/api/driver/auth/forgot'),
          headers: _headers(withAuth: false),
          body: jsonEncode({'identifier': identifier}),
        )
        .timeout(const Duration(seconds: 15));
    final body = jsonDecode(res.body) as Map<String, dynamic>;
    body['_http_status'] = res.statusCode;
    return body;
  }

  Future<Map<String, dynamic>> resetPassword(
    String identifier,
    String code,
    String newPassword,
  ) async {
    final res = await http
        .post(
          Uri.parse('$_baseUrl/api/driver/auth/reset'),
          headers: _headers(withAuth: false),
          body: jsonEncode({
            'identifier': identifier,
            'code': code,
            'new_password': newPassword,
          }),
        )
        .timeout(const Duration(seconds: 15));
    final body = jsonDecode(res.body) as Map<String, dynamic>;
    body['_http_status'] = res.statusCode;
    return body;
  }

  Future<bool> registerFcmToken(String fcmToken) async {
    if (!isLoggedIn || fcmToken.isEmpty) return false;
    try {
      final res = await http
          .put(
            Uri.parse('$_baseUrl/api/me/fcm-token'),
            headers: _headers(),
            body: jsonEncode({
              'driver_code': driverCode,
              'fcm_token': fcmToken,
              'phone': (_driver?['phone'] ?? '').toString(),
            }),
          )
          .timeout(const Duration(seconds: 12));
      return res.statusCode == 200;
    } catch (_) {
      return false;
    }
  }

  Future<Map<String, dynamic>> getActiveOtp() =>
      _authedRequest('GET', '/api/me/otp/active');

  Future<Map<String, dynamic>> getTodayTrips() =>
      _authedRequest('GET', '/api/me/trips/today');

  Future<Map<String, dynamic>> startTrip(int tripId) =>
      _authedRequest('POST', '/api/me/trips/$tripId/start');

  Future<Map<String, dynamic>> completeTrip(int tripId) =>
      _authedRequest('POST', '/api/me/trips/$tripId/complete');

  Future<Map<String, dynamic>> getTripRoute(int tripId, {int limit = 800}) =>
      _authedRequest('GET', '/api/me/route/$tripId?limit=$limit');

  Future<Map<String, dynamic>> getTripLive(int tripId) =>
      _authedRequest('GET', '/api/me/trips/$tripId/live');

  Future<Map<String, dynamic>> requestPasswordCode() =>
      _authedRequest('POST', '/api/me/password/request-code');

  Future<Map<String, dynamic>> confirmPasswordChange(
    String code,
    String newPassword,
    String confirmPassword,
  ) =>
      _authedRequest('POST', '/api/me/password/confirm', body: {
        'code': code,
        'new_password': newPassword,
        'confirm_password': confirmPassword,
      });

  Future<Map<String, dynamic>> getDrowsinessEvents() =>
      _authedRequest('GET', '/api/me/drowsiness-events');

  Future<Map<String, dynamic>> hideDrowsinessEvent(int id) =>
      _authedRequest('DELETE', '/api/me/drowsiness-events/$id');

  /// Headers for loading protected images with Image.network.
  Map<String, String> get imageHeaders => {
        if ((_accessToken ?? '').isNotEmpty)
          'Authorization': 'Bearer $_accessToken',
      };

  String absoluteUrl(String path) =>
      path.startsWith('http') ? path : '$_baseUrl$path';

  Future<Map<String, dynamic>> updateStopStatus(int stopId, String status) =>
      _authedRequest('PUT', '/api/me/stops/$stopId', body: {'status': status});

  Future<Map<String, dynamic>> getHistory() =>
      _authedRequest('GET', '/api/me/history');
}
