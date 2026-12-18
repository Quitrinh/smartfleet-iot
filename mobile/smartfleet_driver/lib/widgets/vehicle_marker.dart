import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../config/app_config.dart';

/// Truck badge used as the live vehicle marker. [headingDeg] rotates the pointer ring.
class VehicleMarker extends StatelessWidget {
  const VehicleMarker(
      {super.key, this.headingDeg, this.stale = false, this.size = 52});

  final double? headingDeg;
  final bool stale;
  final double size;

  @override
  Widget build(BuildContext context) {
    final color = stale ? AppConfig.mutedColor : AppConfig.navyDark;
    return SizedBox(
      width: size,
      height: size,
      child: Stack(
        alignment: Alignment.center,
        children: [
          if (headingDeg != null)
            Transform.rotate(
              angle: headingDeg! * math.pi / 180,
              child: Align(
                alignment: Alignment.topCenter,
                child: Icon(Icons.arrow_drop_up_rounded,
                    size: size * 0.5, color: AppConfig.accentAmber),
              ),
            ),
          Container(
            width: size * 0.68,
            height: size * 0.68,
            decoration: BoxDecoration(
              color: color,
              shape: BoxShape.circle,
              border: Border.all(color: AppConfig.accentAmber, width: 2.5),
              boxShadow: [
                BoxShadow(
                    color: Colors.black.withValues(alpha: 0.3),
                    blurRadius: 6,
                    offset: const Offset(0, 2)),
              ],
            ),
            child: Icon(Icons.local_shipping_rounded,
                color: Colors.white, size: size * 0.38),
          ),
        ],
      ),
    );
  }
}
