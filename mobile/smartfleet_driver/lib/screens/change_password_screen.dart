import 'dart:async';

import 'package:flutter/material.dart';

import '../config/app_config.dart';
import '../config/password_rules.dart';
import '../services/api_service.dart';
import '../widgets/sf_background.dart';

/// Two-step password change: request an OTP code (delivered by push), then
/// enter the code and the new password twice.
class ChangePasswordScreen extends StatefulWidget {
  const ChangePasswordScreen({super.key});

  @override
  State<ChangePasswordScreen> createState() => _ChangePasswordScreenState();
}

class _ChangePasswordScreenState extends State<ChangePasswordScreen> {
  final _formKey = GlobalKey<FormState>();
  final _codeCtrl = TextEditingController();
  final _newCtrl = TextEditingController();
  final _confirmCtrl = TextEditingController();

  bool _codeSent = false;
  bool _busy = false;
  bool _obscure = true;
  String? _message;
  bool _messageIsError = false;
  int _cooldown = 0;
  Timer? _cooldownTimer;

  @override
  void dispose() {
    _cooldownTimer?.cancel();
    _codeCtrl.dispose();
    _newCtrl.dispose();
    _confirmCtrl.dispose();
    super.dispose();
  }

  void _startCooldown(int seconds) {
    _cooldownTimer?.cancel();
    setState(() => _cooldown = seconds);
    _cooldownTimer = Timer.periodic(const Duration(seconds: 1), (t) {
      if (!mounted) {
        t.cancel();
        return;
      }
      if (_cooldown <= 1) {
        t.cancel();
        setState(() => _cooldown = 0);
      } else {
        setState(() => _cooldown -= 1);
      }
    });
  }

  void _setMessage(String text, {bool error = false}) {
    setState(() {
      _message = text;
      _messageIsError = error;
    });
  }

  String _errorText(Map<String, dynamic> res, String fallback) {
    final msg = (res['message'] ?? '').toString();
    final reason = (res['reason'] ?? '').toString();
    if (reason == 'NO_NOTIFICATION_CHANNEL') {
      return '${msg.isNotEmpty ? msg : 'Chưa có kênh nhận mã.'} Vào Cài đặt > Đồng bộ thông báo rồi thử lại.';
    }
    return msg.isNotEmpty ? msg : fallback;
  }

  Future<void> _requestCode() async {
    setState(() {
      _busy = true;
      _message = null;
    });
    try {
      final res = await ApiService.instance.requestPasswordCode();
      if (!mounted) return;
      if (res['status'] == 'ok') {
        setState(() => _codeSent = true);
        _startCooldown(60);
        _setMessage(
            (res['message'] ?? 'Đã gửi mã xác nhận về thiết bị của bạn.')
                .toString());
      } else {
        final retry = (res['retry_after_sec'] as num?)?.toInt();
        if (retry != null && retry > 0) _startCooldown(retry);
        _setMessage(_errorText(res, 'Không gửi được mã xác nhận.'),
            error: true);
      }
    } catch (_) {
      if (mounted) _setMessage('Lỗi kết nối, chưa gửi được mã.', error: true);
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _submit() async {
    if (!_formKey.currentState!.validate()) return;
    setState(() {
      _busy = true;
      _message = null;
    });
    try {
      final res = await ApiService.instance.confirmPasswordChange(
        _codeCtrl.text.trim(),
        _newCtrl.text,
        _confirmCtrl.text,
      );
      if (!mounted) return;
      if (res['status'] == 'ok') {
        ScaffoldMessenger.of(context).showSnackBar(
          const SnackBar(content: Text('Đổi mật khẩu thành công.')),
        );
        Navigator.of(context).pop(true);
      } else {
        _setMessage(_errorText(res, 'Không đổi được mật khẩu.'), error: true);
      }
    } catch (_) {
      if (mounted) {
        _setMessage('Lỗi kết nối, chưa đổi được mật khẩu.', error: true);
      }
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      appBar: AppBar(
        title: const Text('Đổi mật khẩu',
            style: TextStyle(fontWeight: FontWeight.w800, fontSize: 17)),
        backgroundColor: AppConfig.navyDark,
        foregroundColor: Colors.white,
      ),
      body: SfMapBackground(
        child: SingleChildScrollView(
          padding: const EdgeInsets.all(20),
          child: Center(
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxWidth: 440),
              child: Container(
                padding: const EdgeInsets.all(20),
                decoration: BoxDecoration(
                  color: AppConfig.cardColor,
                  borderRadius: BorderRadius.circular(AppConfig.radiusCard),
                  border: Border.all(color: AppConfig.borderColor),
                ),
                child: Form(
                  key: _formKey,
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      const Text(
                        'Xác minh bằng mã OTP',
                        style: TextStyle(
                            fontSize: 17, fontWeight: FontWeight.w800),
                      ),
                      const SizedBox(height: 6),
                      const Text(
                        'Bấm gửi mã, hệ thống sẽ gửi mã 6 số về thiết bị này. Sau đó nhập mã và mật khẩu mới hai lần.',
                        style: TextStyle(
                            fontSize: 13,
                            color: AppConfig.mutedColor,
                            height: 1.4),
                      ),
                      const SizedBox(height: 16),
                      OutlinedButton.icon(
                        onPressed:
                            (_busy || _cooldown > 0) ? null : _requestCode,
                        icon: const Icon(Icons.sms_outlined, size: 18),
                        label: Text(
                          _cooldown > 0
                              ? 'Gửi lại sau ${_cooldown}s'
                              : (_codeSent ? 'Gửi lại mã' : 'Gửi mã xác nhận'),
                        ),
                      ),
                      if (_codeSent) ...[
                        const SizedBox(height: 16),
                        TextFormField(
                          controller: _codeCtrl,
                          keyboardType: TextInputType.number,
                          maxLength: 6,
                          decoration: const InputDecoration(
                            labelText: 'Mã xác nhận 6 số',
                            prefixIcon: Icon(Icons.pin_outlined),
                            counterText: '',
                          ),
                          validator: (v) =>
                              RegExp(r'^\d{6}$').hasMatch((v ?? '').trim())
                                  ? null
                                  : 'Nhập đúng mã gồm 6 chữ số.',
                        ),
                        const SizedBox(height: 12),
                        TextFormField(
                          controller: _newCtrl,
                          obscureText: _obscure,
                          decoration: InputDecoration(
                            labelText: 'Mật khẩu mới',
                            helperText: 'Tối thiểu 8 ký tự, gồm chữ và số',
                            prefixIcon: const Icon(Icons.lock_outline),
                            suffixIcon: IconButton(
                              tooltip:
                                  _obscure ? 'Hiện mật khẩu' : 'Ẩn mật khẩu',
                              icon: Icon(_obscure
                                  ? Icons.visibility_off
                                  : Icons.visibility),
                              onPressed: () =>
                                  setState(() => _obscure = !_obscure),
                            ),
                          ),
                          validator: (v) =>
                              validateNewPassword(v ?? '', v ?? ''),
                        ),
                        const SizedBox(height: 12),
                        TextFormField(
                          controller: _confirmCtrl,
                          obscureText: _obscure,
                          decoration: const InputDecoration(
                            labelText: 'Nhập lại mật khẩu mới',
                            prefixIcon: Icon(Icons.lock_reset),
                          ),
                          validator: (v) => (v ?? '') == _newCtrl.text
                              ? null
                              : 'Hai lần nhập mật khẩu không khớp.',
                        ),
                        const SizedBox(height: 18),
                        FilledButton(
                          onPressed: _busy ? null : _submit,
                          child: _busy
                              ? const SizedBox(
                                  width: 20,
                                  height: 20,
                                  child: CircularProgressIndicator(
                                      strokeWidth: 2.2, color: Colors.white),
                                )
                              : const Text('Đổi mật khẩu'),
                        ),
                      ],
                      if (_message != null) ...[
                        const SizedBox(height: 14),
                        Container(
                          padding: const EdgeInsets.all(12),
                          decoration: BoxDecoration(
                            color: (_messageIsError
                                    ? AppConfig.dangerColor
                                    : AppConfig.successColor)
                                .withValues(alpha: 0.1),
                            borderRadius: BorderRadius.circular(12),
                          ),
                          child: Text(
                            _message!,
                            style: TextStyle(
                              fontSize: 13,
                              fontWeight: FontWeight.w600,
                              color: _messageIsError
                                  ? AppConfig.dangerColor
                                  : AppConfig.successColor,
                            ),
                          ),
                        ),
                      ],
                    ],
                  ),
                ),
              ),
            ),
          ),
        ),
      ),
    );
  }
}
