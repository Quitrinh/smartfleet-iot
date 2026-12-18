import 'dart:async';

import 'package:firebase_core/firebase_core.dart';
import 'package:firebase_messaging/firebase_messaging.dart';

import 'api_service.dart';

@pragma('vm:entry-point')
Future<void> _firebaseBackgroundHandler(RemoteMessage message) async {
  try {
    await Firebase.initializeApp();
  } catch (_) {}
}

class FcmService {
  static final FcmService instance = FcmService._internal();
  FcmService._internal();

  final StreamController<Map<String, dynamic>> _otpController =
      StreamController<Map<String, dynamic>>.broadcast();

  Stream<Map<String, dynamic>> get otpStream => _otpController.stream;

  bool _firebaseReady = false;
  String? _fcmToken;
  bool _syncedWithServer = false;
  String _statusNote = 'Chưa cấu hình google-services.json';

  bool get isFirebaseReady => _firebaseReady;
  String? get fcmToken => _fcmToken;
  bool get isSyncedWithServer => _syncedWithServer;
  String get statusNote => _statusNote;

  Future<void> init() async {
    try {
      await Firebase.initializeApp();
      _firebaseReady = true;
      FirebaseMessaging.onBackgroundMessage(_firebaseBackgroundHandler);

      final messaging = FirebaseMessaging.instance;
      final settings = await messaging.requestPermission(
        alert: true,
        badge: true,
        sound: true,
      );

      if (settings.authorizationStatus == AuthorizationStatus.denied) {
        _statusNote = 'Quyền thông báo bị từ chối';
      } else {
        _statusNote = 'FCM đã sẵn sàng';
      }

      _fcmToken = await messaging.getToken();
      if (_fcmToken != null && _fcmToken!.isNotEmpty) {
        await syncTokenIfLoggedIn();
      }

      messaging.onTokenRefresh.listen((newToken) async {
        _fcmToken = newToken;
        _syncedWithServer = false;
        await syncTokenIfLoggedIn();
      });

      FirebaseMessaging.onMessage.listen((RemoteMessage msg) {
        _handleIncomingMessage(msg.data);
      });

      FirebaseMessaging.onMessageOpenedApp.listen((RemoteMessage msg) {
        _handleIncomingMessage(msg.data);
      });

      final initialMsg = await messaging.getInitialMessage();
      if (initialMsg != null) {
        _handleIncomingMessage(initialMsg.data);
      }
    } catch (_) {
      _firebaseReady = false;
      _statusNote = 'Chế độ đồng bộ API (chưa có google-services.json)';
    }
  }

  void _handleIncomingMessage(Map<String, dynamic> data) {
    if (data['type'] == 'TRIP_OTP' &&
        (data['otp'] ?? '').toString().isNotEmpty) {
      final sec =
          int.tryParse((data['expires_in_sec'] ?? '180').toString()) ?? 180;
      final expiresAt = DateTime.now().toUtc().add(Duration(seconds: sec));
      _otpController.add({
        'found': true,
        'otp_code': data['otp'].toString(),
        'vehicle_code': (data['vehicle_code'] ?? '').toString(),
        'expires_at': expiresAt.toIso8601String(),
        'channel': 'FCM+SMS',
      });
    }
  }

  Future<bool> syncTokenIfLoggedIn() async {
    if (!_firebaseReady || (_fcmToken ?? '').isEmpty) return false;
    if (!ApiService.instance.isLoggedIn) return false;
    final ok = await ApiService.instance.registerFcmToken(_fcmToken!);
    _syncedWithServer = ok;
    if (ok) {
      _statusNote = 'Đã liên kết FCM với tài xế';
    }
    return ok;
  }
}
