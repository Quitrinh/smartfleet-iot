import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../services/fcm_service.dart';
import '../widgets/sf_widgets.dart';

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
  bool _fetching = false;
  bool _loadFailed = false;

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
    if (data['found'] == true &&
        (data['otp_code'] ?? '').toString().isNotEmpty) {
      final parsedExp =
          DateTime.tryParse((data['expires_at'] ?? '').toString());
      setState(() {
        _otpCode = data['otp_code'].toString();
        _vehicleCode = (data['vehicle_code'] ?? '').toString();
        _channel = (data['channel'] ?? 'FCM+SMS').toString();
        // Without a parseable expiry, fall back to the 3-minute server window
        // so a code is never shown without a countdown.
        _expiresAt =
            (parsedExp ?? DateTime.now().add(const Duration(seconds: 180)))
                .toUtc();
        _loading = false;
        _loadFailed = false;
      });
      _updateRemaining();
    } else {
      setState(() {
        _otpCode = null;
        _expiresAt = null;
        _remainingSec = 0;
        _loading = false;
        _loadFailed = false;
      });
    }
  }

  Future<void> _fetchActiveOtp({bool silent = false}) async {
    if (_fetching) return;
    _fetching = true;
    if (!silent && mounted) setState(() => _loading = true);
    try {
      final res = await ApiService.instance.getActiveOtp();
      _applyOtpData(res);
    } catch (_) {
      if (mounted) {
        setState(() {
          _loading = false;
          if (!silent) _loadFailed = true;
        });
      }
    } finally {
      _fetching = false;
    }
  }

  String _formatCountdown(int sec) {
    final m = (sec ~/ 60).toString().padLeft(2, '0');
    final s = (sec % 60).toString().padLeft(2, '0');
    return '$m:$s';
  }

  Widget _buildStepTile(String numLabel, String title, String subtitle) {
    return Padding(
      padding: const EdgeInsets.only(bottom: 12),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Container(
            width: 28,
            height: 28,
            alignment: Alignment.center,
            decoration: BoxDecoration(
              color: AppConfig.primaryColor.withValues(alpha: 0.12),
              borderRadius: BorderRadius.circular(8),
            ),
            child: Text(
              numLabel,
              style: const TextStyle(
                  fontWeight: FontWeight.w800,
                  color: AppConfig.primaryDark,
                  fontSize: 13),
            ),
          ),
          const SizedBox(width: 12),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(title,
                    style: const TextStyle(
                        fontWeight: FontWeight.w700, fontSize: 13.5)),
                const SizedBox(height: 2),
                Text(subtitle,
                    style: const TextStyle(
                        fontSize: 12.5,
                        color: AppConfig.mutedColor,
                        height: 1.35)),
              ],
            ),
          ),
        ],
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final fcmReady = FcmService.instance.isFirebaseReady;
    final digits = (_otpCode ?? '').padRight(6, ' ').split('').take(6).toList();

    return RefreshIndicator(
      onRefresh: () => _fetchActiveOtp(),
      child: ListView(
        padding: const EdgeInsets.all(16),
        children: [
          Container(
            padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 11),
            decoration: BoxDecoration(
              color: AppConfig.cardColor,
              borderRadius: BorderRadius.circular(14),
              border: Border.all(color: AppConfig.borderColor),
            ),
            child: Row(
              children: [
                Container(
                  width: 34,
                  height: 34,
                  decoration: BoxDecoration(
                    color: (fcmReady
                            ? AppConfig.successColor
                            : AppConfig.primaryColor)
                        .withValues(alpha: 0.12),
                    borderRadius: BorderRadius.circular(10),
                  ),
                  child: Icon(
                    fcmReady ? Icons.notifications_active : Icons.sync,
                    size: 18,
                    color: fcmReady
                        ? AppConfig.successColor
                        : AppConfig.primaryColor,
                  ),
                ),
                const SizedBox(width: 12),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      const Text('Kênh nhận OTP tự động',
                          style: TextStyle(
                              fontSize: 11.5, color: AppConfig.mutedColor)),
                      Text(
                        FcmService.instance.statusNote,
                        style: const TextStyle(
                            fontSize: 13,
                            fontWeight: FontWeight.w700,
                            color: AppConfig.textColor),
                      ),
                    ],
                  ),
                ),
                IconButton(
                  icon:
                      const Icon(Icons.refresh, color: AppConfig.primaryColor),
                  onPressed: () => _fetchActiveOtp(),
                  tooltip: 'Làm mới OTP',
                ),
              ],
            ),
          ),
          const SizedBox(height: 16),
          if (_loading)
            const SfCard(
              padding: EdgeInsets.all(42),
              child: Center(child: CircularProgressIndicator()),
            )
          else if (_loadFailed && _otpCode == null)
            SfCard(
              child: SfStateMessage(
                icon: Icons.cloud_off_rounded,
                title: 'Không tải được mã OTP',
                message: 'Kiểm tra kết nối mạng rồi thử lại.',
                actionLabel: 'Thử lại',
                onAction: () => _fetchActiveOtp(),
              ),
            )
          else if (_otpCode != null)
            Container(
              padding: const EdgeInsets.all(22),
              decoration: BoxDecoration(
                gradient: AppConfig.heroGradient,
                borderRadius: BorderRadius.circular(22),
                boxShadow: [
                  BoxShadow(
                    color: AppConfig.primaryDark.withValues(alpha: 0.25),
                    blurRadius: 20,
                    offset: const Offset(0, 8),
                  ),
                ],
              ),
              child: Column(
                children: [
                  Row(
                    mainAxisAlignment: MainAxisAlignment.spaceBetween,
                    children: [
                      Container(
                        padding: const EdgeInsets.symmetric(
                            horizontal: 10, vertical: 5),
                        decoration: BoxDecoration(
                          color: Colors.white.withValues(alpha: 0.16),
                          borderRadius: BorderRadius.circular(999),
                        ),
                        child: Text(
                          'Xe ${_vehicleCode ?? '--'}',
                          style: const TextStyle(
                              color: Colors.white,
                              fontWeight: FontWeight.w700,
                              fontSize: 12),
                        ),
                      ),
                      Container(
                        padding: const EdgeInsets.symmetric(
                            horizontal: 10, vertical: 5),
                        decoration: BoxDecoration(
                          color: const Color(0xFF4ADE80).withValues(alpha: 0.2),
                          borderRadius: BorderRadius.circular(999),
                        ),
                        child: Text(
                          _channel ?? 'FCM+SMS',
                          style: const TextStyle(
                              color: Color(0xFF86EFAC),
                              fontWeight: FontWeight.w800,
                              fontSize: 11.5),
                        ),
                      ),
                    ],
                  ),
                  const SizedBox(height: 18),
                  Text(
                    'MÃ XÁC THỰC MỞ KHÓA XE',
                    style: TextStyle(
                      fontSize: 12,
                      fontWeight: FontWeight.w700,
                      letterSpacing: 1.2,
                      color: Colors.white.withValues(alpha: 0.8),
                    ),
                  ),
                  const SizedBox(height: 14),
                  Semantics(
                    label: 'Mã OTP: ${(_otpCode ?? '').split('').join(' ')}',
                    child: ExcludeSemantics(
                      child: Row(
                        children: [
                          for (var i = 0; i < digits.length; i++) ...[
                            if (i > 0) const SizedBox(width: 6),
                            Expanded(
                              child: AspectRatio(
                                aspectRatio: 0.8,
                                child: Container(
                                  alignment: Alignment.center,
                                  decoration: BoxDecoration(
                                    color: Colors.white,
                                    borderRadius: BorderRadius.circular(
                                        AppConfig.radiusControl),
                                  ),
                                  child: FittedBox(
                                    fit: BoxFit.scaleDown,
                                    child: Padding(
                                      padding: const EdgeInsets.all(4),
                                      child: Text(
                                        digits[i],
                                        style: const TextStyle(
                                          fontSize: 28,
                                          fontWeight: FontWeight.w900,
                                          color: AppConfig.navyDark,
                                        ),
                                      ),
                                    ),
                                  ),
                                ),
                              ),
                            ),
                          ],
                        ],
                      ),
                    ),
                  ),
                  const SizedBox(height: 20),
                  ClipRRect(
                    borderRadius: BorderRadius.circular(8),
                    child: LinearProgressIndicator(
                      value: (_remainingSec / 180).clamp(0.0, 1.0),
                      minHeight: 7,
                      backgroundColor: Colors.white.withValues(alpha: 0.2),
                      valueColor: AlwaysStoppedAnimation<Color>(
                        _remainingSec <= 30
                            ? const Color(0xFFFCA5A5)
                            : const Color(0xFF4ADE80),
                      ),
                    ),
                  ),
                  const SizedBox(height: 10),
                  Text(
                    'Hiệu lực còn ${_formatCountdown(_remainingSec)} · Nhập 6 số + phím # trên xe',
                    style: TextStyle(
                      fontSize: 13,
                      fontWeight: FontWeight.w700,
                      color: _remainingSec <= 30
                          ? const Color(0xFFFECACA)
                          : Colors.white,
                    ),
                  ),
                  const SizedBox(height: 16),
                  SizedBox(
                    width: double.infinity,
                    child: FilledButton.icon(
                      style: FilledButton.styleFrom(
                        backgroundColor: Colors.white,
                        foregroundColor: AppConfig.navyDark,
                      ),
                      onPressed: () async {
                        final messenger = ScaffoldMessenger.of(context);
                        await Clipboard.setData(ClipboardData(text: _otpCode!));
                        if (!mounted) return;
                        messenger.showSnackBar(const SnackBar(
                            content: Text('Đã sao chép mã OTP')));
                      },
                      icon: const Icon(Icons.copy, size: 18),
                      label: const Text('Sao chép mã OTP'),
                    ),
                  ),
                ],
              ),
            )
          else
            Container(
              padding: const EdgeInsets.all(22),
              decoration: BoxDecoration(
                color: AppConfig.cardColor,
                borderRadius: BorderRadius.circular(20),
                border: Border.all(color: AppConfig.borderColor),
              ),
              child: Column(
                children: [
                  Container(
                    width: 64,
                    height: 64,
                    decoration: BoxDecoration(
                      color: AppConfig.primaryColor.withValues(alpha: 0.1),
                      borderRadius: BorderRadius.circular(18),
                    ),
                    child: const Icon(Icons.contactless_rounded,
                        size: 34, color: AppConfig.primaryColor),
                  ),
                  const SizedBox(height: 14),
                  const Text(
                    'Sẵn sàng nhận mã OTP cabin',
                    style: TextStyle(
                        fontSize: 17,
                        fontWeight: FontWeight.w800,
                        color: AppConfig.textColor),
                  ),
                  const SizedBox(height: 6),
                  const Text(
                    'Chưa có phiên quẹt thẻ nào đang chờ xác thực.',
                    textAlign: TextAlign.center,
                    style: TextStyle(fontSize: 13, color: AppConfig.mutedColor),
                  ),
                  const SizedBox(height: 18),
                  const Divider(height: 1),
                  const SizedBox(height: 16),
                  _buildStepTile('1', 'Nhận chuyến ở tab Chuyến đi',
                      'Kiểm tra chuyến được phân công và bấm "Nhận chuyến & Bắt đầu".'),
                  _buildStepTile('2', 'Quẹt thẻ RFID trên xe',
                      'Hệ thống gửi đồng thời mã OTP 6 số lên App (FCM) và tin nhắn SIM.'),
                  _buildStepTile('3', 'Nhập 6 số + phím # trên keypad',
                      'Mở khóa xe và bắt đầu ghi hành trình GPS + giám sát cabin.'),
                  const SizedBox(height: 6),
                  SizedBox(
                    width: double.infinity,
                    child: FilledButton.icon(
                      onPressed: () => _fetchActiveOtp(),
                      icon: const Icon(Icons.refresh),
                      label: const Text('Kiểm tra OTP ngay'),
                    ),
                  ),
                ],
              ),
            ),
        ],
      ),
    );
  }
}
