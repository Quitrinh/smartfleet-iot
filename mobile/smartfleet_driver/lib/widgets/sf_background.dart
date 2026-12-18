import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../config/app_config.dart';

/// Paper-map style backdrop: contour lines and a dashed route, drawn flat
/// (no gradients or blur) so screens do not look like a generic template.
class SfMapBackground extends StatelessWidget {
  const SfMapBackground({
    super.key,
    required this.child,
    this.dark = false,
    this.expand = true,
  });

  final Widget child;
  final bool dark;

  /// When false the backdrop sizes itself to [child] (for use in scrollables).
  final bool expand;

  @override
  Widget build(BuildContext context) {
    return Stack(
      fit: expand ? StackFit.expand : StackFit.loose,
      children: [
        Positioned.fill(
          child: CustomPaint(painter: _TopoPainter(dark: dark)),
        ),
        child,
      ],
    );
  }
}

class _TopoPainter extends CustomPainter {
  _TopoPainter({required this.dark});

  final bool dark;

  @override
  void paint(Canvas canvas, Size size) {
    final base = dark ? AppConfig.navyDark : AppConfig.surfaceColor;
    canvas.drawRect(Offset.zero & size, Paint()..color = base);

    final line = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.1
      ..color = dark ? const Color(0x1AFFFFFF) : const Color(0x1F0F172A);

    // Two sets of concentric, slightly wobbling contours.
    _contours(canvas, size, Offset(size.width * 0.85, size.height * 0.12), 9,
        26, 1.3, line);
    _contours(canvas, size, Offset(size.width * 0.1, size.height * 0.88), 7, 30,
        2.1, line);

    // Dashed route with two waypoints.
    final route = Path()
      ..moveTo(-10, size.height * 0.62)
      ..cubicTo(size.width * 0.25, size.height * 0.45, size.width * 0.45,
          size.height * 0.8, size.width * 0.7, size.height * 0.55)
      ..cubicTo(size.width * 0.85, size.height * 0.42, size.width * 0.95,
          size.height * 0.5, size.width + 10, size.height * 0.36);
    final dash = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 2
      ..strokeCap = StrokeCap.round
      ..color = dark ? const Color(0x66FBBF24) : const Color(0x55D97706);
    for (final m in route.computeMetrics()) {
      double d = 0;
      while (d < m.length) {
        canvas.drawPath(m.extractPath(d, math.min(d + 9, m.length)), dash);
        d += 17;
      }
    }

    final pin = Paint()
      ..color = dark ? const Color(0x99FBBF24) : const Color(0x88D97706);
    canvas.drawCircle(Offset(size.width * 0.7, size.height * 0.55), 5, pin);
  }

  void _contours(Canvas canvas, Size size, Offset c, int rings, double step,
      double phase, Paint paint) {
    for (var i = 1; i <= rings; i++) {
      final r = i * step;
      final path = Path();
      const n = 72;
      for (var k = 0; k <= n; k++) {
        final a = k / n * math.pi * 2;
        final wobble = 1 +
            0.07 * math.sin(a * 3 + phase + i * 0.35) +
            0.04 * math.cos(a * 5 + i * 0.5);
        final p = Offset(c.dx + math.cos(a) * r * wobble * 1.25,
            c.dy + math.sin(a) * r * wobble);
        if (k == 0) {
          path.moveTo(p.dx, p.dy);
        } else {
          path.lineTo(p.dx, p.dy);
        }
      }
      path.close();
      canvas.drawPath(path, paint);
    }
  }

  @override
  bool shouldRepaint(covariant _TopoPainter old) => old.dark != dark;
}
