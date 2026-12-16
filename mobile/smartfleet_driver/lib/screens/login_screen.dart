import 'package:flutter/material.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../services/fcm_service.dart';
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
      setState(() => _error = 'Nhập Email / Mã tài xế (VD: DRV_001) / SĐT và mật khẩu.');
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
          _error = (res['message'] ?? res['reason'] ?? 'Đăng nhập thất bại.').toString();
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
    bool stepReset = false;
    bool busy = false;
    String? msg;

    await showDialog<void>(
      context: context,
      builder: (ctx) => StatefulBuilder(
        builder: (ctx, setModalState) => AlertDialog(
          title: Text(stepReset ? 'Nhập mã đặt lại mật khẩu' : 'Quên mật khẩu tài xế'),
          content: SingleChildScrollView(
            child: Column(
              mainAxisSize: MainAxisSize.min,
              children: [
                TextField(
                  controller: identCtrl,
                  decoration: const InputDecoration(
                    labelText: 'Email / Mã tài xế / SĐT',
                    border: OutlineInputBorder(),
                  ),
                ),
                if (stepReset) ...[
                  const SizedBox(height: 12),
                  TextField(
                    controller: codeCtrl,
                    keyboardType: TextInputType.number,
                    decoration: const InputDecoration(
                      labelText: 'Mã xác nhận 6 số',
                      border: OutlineInputBorder(),
                    ),
                  ),
                  const SizedBox(height: 12),
                  TextField(
                    controller: newPassCtrl,
                    obscureText: true,
                    decoration: const InputDecoration(
                      labelText: 'Mật khẩu mới (tối thiểu 6 ký tự)',
                      border: OutlineInputBorder(),
                    ),
                  ),
                ],
                if (msg != null) ...[
                  const SizedBox(height: 12),
                  Text(
                    msg!,
                    style: const TextStyle(fontSize: 13, color: AppConfig.primaryDark),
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
                          final r = await ApiService.instance.forgotPassword(identCtrl.text.trim());
                          setModalState(() {
                            if (r['status'] == 'ok') {
                              stepReset = true;
                              msg = (r['message'] ?? 'Đã gửi mã xác nhận.').toString();
                            } else {
                              msg = (r['message'] ?? r['reason'] ?? 'Lỗi gửi mã.').toString();
                            }
                          });
                        } else {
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
                              const SnackBar(content: Text('Đổi mật khẩu thành công, hãy đăng nhập lại.')),
                            );
                          } else {
                            setModalState(() {
                              msg = (r['message'] ?? r['reason'] ?? 'Mã không hợp lệ.').toString();
                            });
                          }
                        }
                      } catch (e) {
                        setModalState(() => msg = 'Lỗi kết nối: $e');
                      } finally {
                        setModalState(() => busy = false);
                      }
                    },
              child: Text(stepReset ? 'Đổi mật khẩu' : 'Gửi mã xác nhận'),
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
      body: SafeArea(
        child: Center(
          child: SingleChildScrollView(
            padding: const EdgeInsets.all(24),
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxWidth: 420),
              child: Container(
                padding: const EdgeInsets.all(24),
                decoration: BoxDecoration(
                  color: AppConfig.cardColor,
                  borderRadius: BorderRadius.circular(18),
                  border: Border.all(color: AppConfig.borderColor),
                ),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    Row(
                      children: [
                        Container(
                          width: 48,
                          height: 48,
                          decoration: BoxDecoration(
                            color: AppConfig.primaryColor,
                            borderRadius: BorderRadius.circular(12),
                          ),
                          child: const Icon(Icons.local_shipping_rounded, color: Colors.white, size: 28),
                        ),
                        const SizedBox(width: 14),
                        const Expanded(
                          child: Column(
                            crossAxisAlignment: CrossAxisAlignment.start,
                            children: [
                              Text(
                                'SmartFleet Driver',
                                style: TextStyle(fontSize: 20, fontWeight: FontWeight.w800, color: AppConfig.textColor),
                              ),
                              Text(
                                'Nhận OTP 2FA & Điều phối chuyến đi',
                                style: TextStyle(fontSize: 13, color: AppConfig.mutedColor),
                              ),
                            ],
                          ),
                        ),
                      ],
                    ),
                    const SizedBox(height: 24),
                    TextField(
                      controller: _identifierCtrl,
                      textInputAction: TextInputAction.next,
                      decoration: const InputDecoration(
                        labelText: 'Email / Mã tài xế / SĐT',
                        hintText: 'VD: DRV_001 hoặc driver@smartfleet.vn',
                        prefixIcon: Icon(Icons.person_outline),
                        border: OutlineInputBorder(),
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
                        border: const OutlineInputBorder(),
                        suffixIcon: IconButton(
                          icon: Icon(_obscure ? Icons.visibility_off : Icons.visibility),
                          onPressed: () => setState(() => _obscure = !_obscure),
                        ),
                      ),
                    ),
                    if (_error != null) ...[
                      const SizedBox(height: 12),
                      Container(
                        padding: const EdgeInsets.all(10),
                        decoration: BoxDecoration(
                          color: AppConfig.dangerColor.withValues(alpha: 0.08),
                          borderRadius: BorderRadius.circular(8),
                        ),
                        child: Text(
                          _error!,
                          style: const TextStyle(color: AppConfig.dangerColor, fontSize: 13, fontWeight: FontWeight.w600),
                        ),
                      ),
                    ],
                    const SizedBox(height: 18),
                    SizedBox(
                      height: 48,
                      child: FilledButton(
                        onPressed: _loading ? null : _submitLogin,
                        child: _loading
                            ? const SizedBox(
                                width: 20,
                                height: 20,
                                child: CircularProgressIndicator(strokeWidth: 2, color: Colors.white),
                              )
                            : const Text('Đăng nhập tài xế', style: TextStyle(fontSize: 15, fontWeight: FontWeight.w700)),
                      ),
                    ),
                    const SizedBox(height: 10),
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
      ),
    );
  }
}
