import 'package:flutter/material.dart';

import '../config/app_config.dart';

/// Shared surface card: one radius/border/padding for the whole app.
class SfCard extends StatelessWidget {
  const SfCard({
    super.key,
    required this.child,
    this.padding = const EdgeInsets.all(AppConfig.space16),
    this.gradient,
    this.shadow = false,
  });

  final Widget child;
  final EdgeInsetsGeometry padding;
  final Gradient? gradient;
  final bool shadow;

  @override
  Widget build(BuildContext context) {
    return Container(
      padding: padding,
      decoration: BoxDecoration(
        color: gradient == null ? AppConfig.cardColor : null,
        gradient: gradient,
        borderRadius: BorderRadius.circular(AppConfig.radiusCard),
        border:
            gradient == null ? Border.all(color: AppConfig.borderColor) : null,
        boxShadow: shadow
            ? [
                BoxShadow(
                  color: AppConfig.primaryDark.withValues(alpha: 0.18),
                  blurRadius: 18,
                  offset: const Offset(0, 8),
                ),
              ]
            : null,
      ),
      child: child,
    );
  }
}

enum SfTone { success, warning, danger, info, neutral }

/// Status chip that never relies on color alone (icon + text).
class SfBadge extends StatelessWidget {
  const SfBadge(
      {super.key, required this.label, this.tone = SfTone.neutral, this.icon});

  final String label;
  final SfTone tone;
  final IconData? icon;

  Color get _color {
    switch (tone) {
      case SfTone.success:
        return AppConfig.successColor;
      case SfTone.warning:
        return AppConfig.warningColor;
      case SfTone.danger:
        return AppConfig.dangerColor;
      case SfTone.info:
        return AppConfig.primaryColor;
      case SfTone.neutral:
        return AppConfig.mutedColor;
    }
  }

  @override
  Widget build(BuildContext context) {
    final color = _color;
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 5),
      decoration: BoxDecoration(
        color: color.withValues(alpha: 0.12),
        borderRadius: BorderRadius.circular(999),
      ),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          if (icon != null) ...[
            Icon(icon, size: 14, color: color),
            const SizedBox(width: 5),
          ],
          Flexible(
            child: Text(
              label,
              overflow: TextOverflow.ellipsis,
              style: TextStyle(
                  fontSize: 12, fontWeight: FontWeight.w700, color: color),
            ),
          ),
        ],
      ),
    );
  }
}

/// Empty / error placeholder with an optional retry action.
class SfStateMessage extends StatelessWidget {
  const SfStateMessage({
    super.key,
    required this.icon,
    required this.title,
    this.message,
    this.actionLabel,
    this.onAction,
  });

  final IconData icon;
  final String title;
  final String? message;
  final String? actionLabel;
  final VoidCallback? onAction;

  @override
  Widget build(BuildContext context) {
    return Padding(
      padding: const EdgeInsets.all(AppConfig.space24),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          Icon(icon, size: 40, color: AppConfig.mutedColor),
          const SizedBox(height: AppConfig.space12),
          Text(
            title,
            textAlign: TextAlign.center,
            style: const TextStyle(
                fontSize: 16,
                fontWeight: FontWeight.w800,
                color: AppConfig.textColor),
          ),
          if (message != null) ...[
            const SizedBox(height: 6),
            Text(
              message!,
              textAlign: TextAlign.center,
              style: const TextStyle(
                  fontSize: 13, color: AppConfig.mutedColor, height: 1.4),
            ),
          ],
          if (actionLabel != null && onAction != null) ...[
            const SizedBox(height: AppConfig.space16),
            OutlinedButton.icon(
              onPressed: onAction,
              icon: const Icon(Icons.refresh),
              label: Text(actionLabel!),
            ),
          ],
        ],
      ),
    );
  }
}
