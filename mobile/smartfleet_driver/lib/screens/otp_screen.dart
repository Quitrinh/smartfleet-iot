import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../services/fcm_service.dart';

class OtpScreen extends StatefulWidget {
  const OtpScreen({super.key});

  @override
  State<OtpScreen> createState() => _OtpScreenState();
}

class _OtpScreenState extends State<OtpScreen> {
  String? _otpCode;
  String? _vehicleCode;
  String? _channel;
  DateTime? _expiresAt;
  int _remainingSec = 0;
  bool _loading = true;

  Timer? _countdownTimer;
  Timer? _pollTimer;
  StreamSubscription<Map<String, dynamic>>? _fcmSub;

  @override
  void initState() {
    super.initState();
    _fetchActiveOtp();
    _fcmSub = FcmService.instance.otpStream.listen(_applyOtpData);
    _countdownTimer = Timer.periodic(const Duration(seconds: 1), (_) {
      if (!mounted) return;
      _updateRemaining();
    });
    _pollTimer = Timer.periodic(const Duration(seconds: 5), (_) {
      _fetchActiveOtp(silent: true);
    });
  }

  @override
  void dispose() {
    _countdownTimer?.cancel();
    _pollTimer?.cancel();
    _fcmSub?.cancel();
    super.dispose();
  }

  void _updateRemaining() {
    if (_expiresAt == null) {
      if (_remainingSec != 0) setState(() => _remainingSec = 0);
      return;
    }
    final diff = _expiresAt!.difference(DateTime.now().toUtc()).inSeconds;
    if (diff <= 0) {
      setState(() {
        _remainingSec = 0;
        _otpCode = null;
        _expiresAt = null;
      });
    } else {
      setState(() => _remainingSec = diff);
    }
  }

  void _applyOtpData(Map<String, dynamic> data) {
    if (!mounted) return;
    if (data['found'] == true && (data['otp_code'] ?? '').toString().isNotEmpty) {
      final parsedExp = DateTime.tryParse((data['expires_at'] ?? '').toString());
      setState(() {
        _otpCode = data['otp_code'].toString();
        _vehicleCode = (data['vehicle_code'] ?? '').toString();
        _channel = (data['channel'] ?? 'APP').toString();
        _expiresAt = parsedExp?.toUtc();
        _loading = false;
      });
      _updateRemaining();
    } else {
      setState(() {
        _otpCode = null;
        _expiresAt = null;
        _remainingSec = 0;
        _loading = false;
      });
    }
  }

  Future<void> _fetchActiveOtp({bool silent = false}) async {
    if (!silent && mounted) setState(() => _loading = true);
    try {
      final res = await ApiService.instance.getActiveOtp();
      _applyOtpData(res);
    } catch (_) {
      if (mounted) setState(() => _loading = false);
    }
  }

  String _formatCountdown(int sec) {
    final m = (sec ~/ 60).toString().padLeft(2, '0');
    final s = (sec % 60).toString().padLeft(2, '0');
    return '$m:$s';
  }

  @override
  Widget build(BuildContext context) {
    final fcmReady = FcmService.instance.isFirebaseReady;
    final spacedOtp = (_otpCode ?? '').split('').join(' ');

    return RefreshIndicator(
      onRefresh: () => _fetchActiveOtp(),
      child: ListView(
        padding: const EdgeInsets.all(16),
        children: [
          Container(
            padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 10),
            decoration: BoxDecoration(
              color: (fcmReady ? AppConfig.successColor : AppConfig.primaryColor).withValues(alpha: 0.08),
              borderRadius: BorderRadius.circular(12),
              border: Border.all(
                color: (fcmReady ? AppConfig.successColor : AppConfig.primaryColor).withValues(alpha: 0.25),
              ),
            ),
            child: Row(
              children: [
                Icon(
                  fcmReady ? Icons.notifications_active : Icons.sync,
                  size: 18,
                  color: fcmReady ? AppConfig.successColor : AppConfig.primaryColor,
                ),
                const SizedBox(width: 10),
                Expanded(
                  child: Text(
                    FcmService.instance.statusNote,
                    style: TextStyle(
                      fontSize: 13,
                      fontWeight: FontWeight.w600,
                      color: fcmReady ? AppConfig.successColor : AppConfig.primaryDark,
                    ),
                  ),
                ),
              ],
            ),
          ),
          const SizedBox(height: 16),
          Container(
            padding: const EdgeInsets.all(24),
            decoration: BoxDecoration(
              color: AppConfig.cardColor,
              borderRadius: BorderRadius.circular(18),
              border: Border.all(color: AppConfig.borderColor),
            ),
            child: _loading
                ? const Center(child: Padding(padding: EdgeInsets.all(32), child: CircularProgressIndicator()))
                : _otpCode != null
                    ? Column(
                        children: [
                          const Text(
                            'MÃ OTP MỞ KHÓA XE',
                            style: TextStyle(
                              fontSize: 12,
                              fontWeight: FontWeight.w700,
                              letterSpacing: 1.1,
                              color: AppConfig.mutedColor,
                            ),
                          ),
                          const SizedBox(height: 8),
                          Text(
                            'Xe: ${_vehicleCode ?? '--'} · Kênh: ${_channel ?? 'APP'}',
                            style: const TextStyle(fontSize: 14, fontWeight: FontWeight.w600, color: AppConfig.textColor),
                          ),
                          const SizedBox(height: 20),
                          Container(
                            padding: const EdgeInsets.symmetric(horizontal: 20, vertical: 18),
                            decoration: BoxDecoration(
                              color: AppConfig.primaryColor.withValues(alpha: 0.07),
                              borderRadius: BorderRadius.circular(14),
                              border: Border.all(color: AppConfig.primaryColor.withValues(alpha: 0.25)),
                            ),
                            child: Text(
                              spacedOtp,
                              style: const TextStyle(
                                fontSize: 38,
                                fontWeight: FontWeight.w900,
                                letterSpacing: 2,
                                color: AppConfig.primaryDark,
                              ),
                            ),
                          ),
                          const SizedBox(height: 18),
                          LinearProgressIndicator(
                            value: (_remainingSec / 180).clamp(0.0, 1.0),
                            minHeight: 8,
                            borderRadius: BorderRadius.circular(6),
                          ),
                          const SizedBox(height: 10),
                          Text(
                            'Hết hạn sau ${_formatCountdown(_remainingSec)}',
                            style: TextStyle(
                              fontSize: 15,
                              fontWeight: FontWeight.w700,
                              color: _remainingSec <= 30 ? AppConfig.dangerColor : AppConfig.textColor,
                            ),
                          ),
                          const SizedBox(height: 14),
                          OutlinedButton.icon(
                            onPressed: () async {
                              await Clipboard.setData(ClipboardData(text: _otpCode!));
                              if (!context.mounted) return;
                              ScaffoldMessenger.of(context).showSnackBar(
                                const SnackBar(content: Text('Đã sao chép mã OTP')),
                              );
                            },
                            icon: const Icon(Icons.copy, size: 18),
                            label: const Text('Sao chép mã OTP'),
                          ),
                        ],
                      )
                    : Column(
                        children: [
                          Icon(Icons.credit_card, size: 54, color: AppConfig.mutedColor.withValues(alpha: 0.6)),
                          const SizedBox(height: 12),
                          const Text(
                            'Chưa có mã OTP đang hoạt động',
                            style: TextStyle(fontSize: 16, fontWeight: FontWeight.w700, color: AppConfig.textColor),
                          ),
                          const SizedBox(height: 6),
                          const Text(
                            'Hãy quẹt thẻ RFID trên đầu đọc trong cabin xe. Mã OTP 6 số sẽ tự động hiển thị tại đây và gửi về SIM SMS.',
                            textAlign: TextAlign.center,
                            style: TextStyle(fontSize: 13, color: AppConfig.mutedColor, height: 1.45),
                          ),
                          const SizedBox(height: 16),
                          FilledButton.icon(
                            onPressed: () => _fetchActiveOtp(),
                            icon: const Icon(Icons.refresh),
                            label: const Text('Kiểm tra OTP ngay'),
                          ),
                        ],
                      ),
          ),
        ],
      ),
    );
  }
}
