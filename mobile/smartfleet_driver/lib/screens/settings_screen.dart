import 'package:flutter/material.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../services/fcm_service.dart';
import '../widgets/sf_widgets.dart';
import 'change_password_screen.dart';
import 'login_screen.dart';

/// Profile, notification sync, password change and sign-out.
class SettingsScreen extends StatefulWidget {
  const SettingsScreen({super.key});

  @override
  State<SettingsScreen> createState() => _SettingsScreenState();
}

class _SettingsScreenState extends State<SettingsScreen> {
  bool _syncing = false;

  String _initials(String name) {
    final parts =
        name.trim().split(RegExp(r'\s+')).where((p) => p.isNotEmpty).toList();
    if (parts.isEmpty) return 'TX';
    if (parts.length == 1) return parts.first.substring(0, 1).toUpperCase();
    return (parts.first.substring(0, 1) + parts.last.substring(0, 1))
        .toUpperCase();
  }

  Future<void> _syncFcm() async {
    setState(() => _syncing = true);
    final messenger = ScaffoldMessenger.of(context);
    final ok = await FcmService.instance.syncTokenIfLoggedIn();
    if (!mounted) return;
    setState(() => _syncing = false);
    messenger.showSnackBar(
      SnackBar(
        content: Text(ok
            ? 'Đã đồng bộ thông báo lên máy chủ.'
            : 'Chưa có token thông báo (FCM) để đồng bộ.'),
      ),
    );
  }

  Future<void> _logout() async {
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Đăng xuất?',
            style: TextStyle(fontWeight: FontWeight.w800)),
        content:
            const Text('Bạn sẽ cần đăng nhập lại để nhận OTP và chuyến đi.'),
        actions: [
          TextButton(
              onPressed: () => Navigator.of(ctx).pop(false),
              child: const Text('Hủy')),
          FilledButton(
              onPressed: () => Navigator.of(ctx).pop(true),
              child: const Text('Đăng xuất')),
        ],
      ),
    );
    if (confirmed != true) return;
    await ApiService.instance.logout();
    if (!mounted) return;
    Navigator.of(context).pushAndRemoveUntil(
      MaterialPageRoute(builder: (_) => const LoginScreen()),
      (_) => false,
    );
  }

  Widget _tile({
    required IconData icon,
    required String title,
    String? subtitle,
    VoidCallback? onTap,
    Widget? trailing,
    Color? color,
  }) {
    return Material(
      type: MaterialType.transparency,
      child: ListTile(
        contentPadding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
        leading: Container(
          width: 40,
          height: 40,
          decoration: BoxDecoration(
            color: (color ?? AppConfig.navyDark).withValues(alpha: 0.08),
            borderRadius: BorderRadius.circular(10),
          ),
          child: Icon(icon, color: color ?? AppConfig.navyDark, size: 20),
        ),
        title: Text(title,
            style: TextStyle(
                fontWeight: FontWeight.w700, fontSize: 14.5, color: color)),
        subtitle: subtitle == null
            ? null
            : Text(subtitle, style: const TextStyle(fontSize: 12.5)),
        trailing: trailing ??
            (onTap == null ? null : const Icon(Icons.chevron_right)),
        onTap: onTap,
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final driver = ApiService.instance.currentDriver ?? {};
    final fullName = (driver['full_name'] ?? 'Tài xế').toString();
    final contact = (driver['phone'] ?? '').toString().isNotEmpty
        ? driver['phone'].toString()
        : (driver['email'] ?? '').toString();

    return ListView(
      padding: const EdgeInsets.all(16),
      children: [
        SfCard(
          child: Row(
            children: [
              CircleAvatar(
                radius: 28,
                backgroundColor: AppConfig.navyDark,
                child: Text(
                  _initials(fullName),
                  style: const TextStyle(
                      color: AppConfig.accentAmber,
                      fontWeight: FontWeight.w900,
                      fontSize: 18),
                ),
              ),
              const SizedBox(width: 14),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(fullName,
                        style: const TextStyle(
                            fontSize: 17, fontWeight: FontWeight.w800)),
                    const SizedBox(height: 2),
                    Text(
                      '${driver['driver_code'] ?? '--'}${contact.isNotEmpty ? ' · $contact' : ''}',
                      style: const TextStyle(
                          fontSize: 13, color: AppConfig.mutedColor),
                    ),
                  ],
                ),
              ),
            ],
          ),
        ),
        const SizedBox(height: 16),
        const Padding(
          padding: EdgeInsets.only(left: 4, bottom: 6),
          child: Text(
            'BẢO MẬT',
            style: TextStyle(
                fontSize: 12,
                fontWeight: FontWeight.w800,
                color: AppConfig.mutedColor,
                letterSpacing: 0.8),
          ),
        ),
        SfCard(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 4),
          child: _tile(
            icon: Icons.lock_reset,
            title: 'Đổi mật khẩu',
            subtitle: 'Xác minh bằng mã OTP gửi về thiết bị',
            onTap: () => Navigator.of(context).push(
              MaterialPageRoute(builder: (_) => const ChangePasswordScreen()),
            ),
          ),
        ),
        const SizedBox(height: 16),
        const Padding(
          padding: EdgeInsets.only(left: 4, bottom: 6),
          child: Text(
            'THÔNG BÁO',
            style: TextStyle(
                fontSize: 12,
                fontWeight: FontWeight.w800,
                color: AppConfig.mutedColor,
                letterSpacing: 0.8),
          ),
        ),
        SfCard(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 4),
          child: _tile(
            icon: Icons.notifications_active_outlined,
            title: 'Đồng bộ thông báo',
            subtitle: FcmService.instance.statusNote,
            trailing: _syncing
                ? const SizedBox(
                    width: 20,
                    height: 20,
                    child: CircularProgressIndicator(strokeWidth: 2))
                : const Icon(Icons.sync),
            onTap: _syncing ? null : _syncFcm,
          ),
        ),
        const SizedBox(height: 16),
        SfCard(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 4),
          child: _tile(
            icon: Icons.logout,
            title: 'Đăng xuất',
            color: AppConfig.dangerColor,
            onTap: _logout,
          ),
        ),
      ],
    );
  }
}
