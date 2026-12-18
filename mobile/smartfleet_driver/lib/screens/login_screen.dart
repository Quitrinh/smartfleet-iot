import 'package:flutter/material.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../services/fcm_service.dart';
import '../widgets/sf_background.dart';
import '../config/password_rules.dart';
import 'home_shell.dart';

class LoginScreen extends StatefulWidget {
  const LoginScreen({super.key});

  @override
  State<LoginScreen> createState() => _LoginScreenState();
}

class _LoginScreenState extends State<LoginScreen> {
  final _identifierCtrl = TextEditingController();
  final _passwordCtrl = TextEditingController();
  bool _loading = false;
  bool _obscure = true;
  String? _error;

  @override
  void dispose() {
    _identifierCtrl.dispose();
    _passwordCtrl.dispose();
    super.dispose();
  }

  Future<void> _submitLogin() async {
    final ident = _identifierCtrl.text.trim();
    final pass = _passwordCtrl.text;
    if (ident.isEmpty || pass.isEmpty) {
      setState(() => _error =
          'Vui lòng nhập Email / Mã tài xế (VD: BTN_002) / SĐT và mật khẩu.');
      return;
    }

    setState(() {
      _loading = true;
      _error = null;
    });

    try {
      final res = await ApiService.instance.login(ident, pass);
      if (res['status'] == 'ok') {
        await FcmService.instance.syncTokenIfLoggedIn();
        if (!mounted) return;
        Navigator.of(context).pushReplacement(
          MaterialPageRoute(builder: (_) => const HomeShell()),
        );
      } else {
        setState(() {
          _error = (res['message'] ?? res['reason'] ?? 'Đăng nhập thất bại.')
              .toString();
        });
      }
    } catch (e) {
      setState(() => _error = 'Không thể kết nối máy chủ: $e');
    } finally {
      if (mounted) setState(() => _loading = false);
    }
  }

  Future<void> _openForgotDialog() async {
    final identCtrl = TextEditingController(text: _identifierCtrl.text.trim());
    final codeCtrl = TextEditingController();
    final newPassCtrl = TextEditingController();
    final confirmCtrl = TextEditingController();
    bool stepReset = false;
    bool busy = false;
    String? msg;

    await showDialog<void>(
      context: context,
      builder: (ctx) => StatefulBuilder(
        builder: (ctx, setModalState) => AlertDialog(
          shape:
              RoundedRectangleBorder(borderRadius: BorderRadius.circular(20)),
          title: Text(
            stepReset ? 'Đặt lại mật khẩu mới' : 'Quên mật khẩu tài xế',
            style: const TextStyle(fontWeight: FontWeight.w800, fontSize: 18),
          ),
          content: SingleChildScrollView(
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                TextField(
                  controller: identCtrl,
                  decoration: const InputDecoration(
                    labelText: 'Email / Mã tài xế / SĐT',
                    prefixIcon: Icon(Icons.badge_outlined),
                  ),
                ),
                if (stepReset) ...[
                  const SizedBox(height: 12),
                  TextField(
                    controller: codeCtrl,
                    keyboardType: TextInputType.number,
                    decoration: const InputDecoration(
                      labelText: 'Mã xác nhận 6 số',
                      prefixIcon: Icon(Icons.pin_outlined),
                    ),
                  ),
                  const SizedBox(height: 12),
                  TextField(
                    controller: newPassCtrl,
                    obscureText: true,
                    decoration: const InputDecoration(
                      labelText: 'Mật khẩu mới (≥ 8 ký tự, có chữ và số)',
                      prefixIcon: Icon(Icons.lock_reset),
                    ),
                  ),
                  const SizedBox(height: 12),
                  TextField(
                    controller: confirmCtrl,
                    obscureText: true,
                    decoration: const InputDecoration(
                      labelText: 'Nhập lại mật khẩu mới',
                      prefixIcon: Icon(Icons.lock_outline),
                    ),
                  ),
                ],
                if (msg != null) ...[
                  const SizedBox(height: 12),
                  Container(
                    width: double.infinity,
                    padding: const EdgeInsets.all(10),
                    decoration: BoxDecoration(
                      color: AppConfig.primaryColor.withValues(alpha: 0.08),
                      borderRadius: BorderRadius.circular(10),
                    ),
                    child: Text(
                      msg!,
                      style: const TextStyle(
                          fontSize: 13,
                          color: AppConfig.primaryDark,
                          fontWeight: FontWeight.w600),
                    ),
                  ),
                ],
              ],
            ),
          ),
          actions: [
            TextButton(
              onPressed: busy ? null : () => Navigator.of(ctx).pop(),
              child: const Text('Đóng'),
            ),
            FilledButton(
              onPressed: busy
                  ? null
                  : () async {
                      setModalState(() {
                        busy = true;
                        msg = null;
                      });
                      try {
                        if (!stepReset) {
                          final r = await ApiService.instance
                              .forgotPassword(identCtrl.text.trim());
                          setModalState(() {
                            if (r['status'] == 'ok') {
                              stepReset = true;
                              msg = (r['message'] ?? 'Đã gửi mã xác nhận.')
                                  .toString();
                            } else {
                              msg =
                                  (r['message'] ?? r['reason'] ?? 'Lỗi gửi mã.')
                                      .toString();
                            }
                          });
                        } else {
                          final pwError = validateNewPassword(
                              newPassCtrl.text, confirmCtrl.text);
                          if (pwError != null) {
                            setModalState(() => msg = pwError);
                            return;
                          }
                          final r = await ApiService.instance.resetPassword(
                            identCtrl.text.trim(),
                            codeCtrl.text.trim(),
                            newPassCtrl.text,
                          );
                          if (r['status'] == 'ok') {
                            if (!ctx.mounted) return;
                            Navigator.of(ctx).pop();
                            if (!mounted) return;
                            ScaffoldMessenger.of(context).showSnackBar(
                              const SnackBar(
                                  content: Text(
                                      'Đổi mật khẩu thành công, hãy đăng nhập lại.')),
                            );
                          } else {
                            setModalState(() {
                              msg = (r['message'] ??
                                      r['reason'] ??
                                      'Mã không hợp lệ.')
                                  .toString();
                            });
                          }
                        }
                      } catch (e) {
                        setModalState(() => msg = 'Lỗi kết nối: $e');
                      } finally {
                        if (ctx.mounted) setModalState(() => busy = false);
                      }
                    },
              child: Text(stepReset ? 'Xác nhận đổi' : 'Gửi mã'),
            ),
          ],
        ),
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      backgroundColor: AppConfig.surfaceColor,
      body: SfMapBackground(
        child: SingleChildScrollView(
          child: Column(
            children: [
              SfMapBackground(
                dark: true,
                expand: false,
                child: Container(
                  width: double.infinity,
                  padding: const EdgeInsets.fromLTRB(24, 64, 24, 54),
                  decoration: const BoxDecoration(
                    border: Border(
                        bottom:
                            BorderSide(color: AppConfig.accentAmber, width: 4)),
                  ),
                  child: Column(
                    children: [
                      Container(
                        width: 68,
                        height: 68,
                        decoration: BoxDecoration(
                          color: AppConfig.accentAmber,
                          borderRadius: BorderRadius.circular(18),
                        ),
                        child: const Icon(Icons.local_shipping_rounded,
                            color: AppConfig.navyDark, size: 36),
                      ),
                      const SizedBox(height: 14),
                      const Text(
                        'SmartFleet Driver',
                        style: TextStyle(
                            fontSize: 24,
                            fontWeight: FontWeight.w900,
                            color: Colors.white),
                      ),
                      const SizedBox(height: 6),
                      Text(
                        'Nhận OTP 2FA · Nhận chuyến & Điều hướng thông minh',
                        textAlign: TextAlign.center,
                        style: TextStyle(
                            fontSize: 13,
                            color: Colors.white.withValues(alpha: 0.85)),
                      ),
                    ],
                  ),
                ),
              ),
              Transform.translate(
                offset: const Offset(0, -28),
                child: Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 20),
                  child: ConstrainedBox(
                    constraints: const BoxConstraints(maxWidth: 440),
                    child: Container(
                      padding: const EdgeInsets.all(22),
                      decoration: BoxDecoration(
                        color: AppConfig.cardColor,
                        borderRadius: BorderRadius.circular(22),
                        border: Border.all(color: AppConfig.borderColor),
                        boxShadow: [
                          BoxShadow(
                            color: Colors.black.withValues(alpha: 0.06),
                            blurRadius: 24,
                            offset: const Offset(0, 10),
                          ),
                        ],
                      ),
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          const Text(
                            'Đăng nhập tài xế',
                            style: TextStyle(
                                fontSize: 18,
                                fontWeight: FontWeight.w800,
                                color: AppConfig.textColor),
                          ),
                          const SizedBox(height: 4),
                          const Text(
                            'Sử dụng Mã tài xế, Email hoặc Số điện thoại đã đăng ký',
                            style: TextStyle(
                                fontSize: 12.5, color: AppConfig.mutedColor),
                          ),
                          const SizedBox(height: 20),
                          TextField(
                            controller: _identifierCtrl,
                            textInputAction: TextInputAction.next,
                            decoration: const InputDecoration(
                              labelText: 'Email / Mã tài xế / SĐT',
                              hintText: 'VD: BTN_002 hoặc 0799592117',
                              prefixIcon: Icon(Icons.person_outline),
                            ),
                          ),
                          const SizedBox(height: 14),
                          TextField(
                            controller: _passwordCtrl,
                            obscureText: _obscure,
                            onSubmitted: (_) => _submitLogin(),
                            decoration: InputDecoration(
                              labelText: 'Mật khẩu',
                              prefixIcon: const Icon(Icons.lock_outline),
                              suffixIcon: IconButton(
                                icon: Icon(_obscure
                                    ? Icons.visibility_off
                                    : Icons.visibility),
                                onPressed: () =>
                                    setState(() => _obscure = !_obscure),
                              ),
                            ),
                          ),
                          if (_error != null) ...[
                            const SizedBox(height: 14),
                            Container(
                              padding: const EdgeInsets.all(12),
                              decoration: BoxDecoration(
                                color: AppConfig.dangerColor
                                    .withValues(alpha: 0.08),
                                borderRadius: BorderRadius.circular(12),
                                border: Border.all(
                                    color: AppConfig.dangerColor
                                        .withValues(alpha: 0.25)),
                              ),
                              child: Row(
                                children: [
                                  const Icon(Icons.error_outline,
                                      color: AppConfig.dangerColor, size: 18),
                                  const SizedBox(width: 8),
                                  Expanded(
                                    child: Text(
                                      _error!,
                                      style: const TextStyle(
                                        color: AppConfig.dangerColor,
                                        fontSize: 13,
                                        fontWeight: FontWeight.w600,
                                      ),
                                    ),
                                  ),
                                ],
                              ),
                            ),
                          ],
                          const SizedBox(height: 20),
                          SizedBox(
                            height: 50,
                            child: FilledButton(
                              onPressed: _loading ? null : _submitLogin,
                              child: _loading
                                  ? const SizedBox(
                                      width: 22,
                                      height: 22,
                                      child: CircularProgressIndicator(
                                          strokeWidth: 2.2,
                                          color: Colors.white),
                                    )
                                  : const Text('Đăng nhập ngay',
                                      style: TextStyle(
                                          fontSize: 15.5,
                                          fontWeight: FontWeight.w800)),
                            ),
                          ),
                          const SizedBox(height: 8),
                          TextButton(
                            onPressed: _loading ? null : _openForgotDialog,
                            child: const Text('Quên mật khẩu?'),
                          ),
                        ],
                      ),
                    ),
                  ),
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }
}
