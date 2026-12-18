import 'package:flutter/material.dart';

import '../config/app_config.dart';
import '../services/api_service.dart';
import '../widgets/sf_widgets.dart';

String formatDateTime(String? iso) {
  final t = DateTime.tryParse(iso ?? '');
  if (t == null) return '--';
  final l = t.toLocal();
  String two(int v) => v.toString().padLeft(2, '0');
  return '${two(l.hour)}:${two(l.minute)} ${two(l.day)}/${two(l.month)}/${l.year}';
}

/// Drowsiness alerts for the signed-in driver. Deleting only hides an event
/// for this driver; administrators keep the original record.
class DrowsyEventsView extends StatefulWidget {
  const DrowsyEventsView({super.key});

  @override
  State<DrowsyEventsView> createState() => _DrowsyEventsViewState();
}

class _DrowsyEventsViewState extends State<DrowsyEventsView> {
  List<Map<String, dynamic>> _events = [];
  bool _loading = true;
  String? _error;

  @override
  void initState() {
    super.initState();
    _load();
  }

  Future<void> _load() async {
    setState(() {
      _loading = true;
      _error = null;
    });
    try {
      final res = await ApiService.instance.getDrowsinessEvents();
      if (!mounted) return;
      if (res['status'] != 'ok') {
        setState(() {
          _loading = false;
          _error = 'Không tải được danh sách cảnh báo.';
        });
        return;
      }
      setState(() {
        _events = ((res['events'] as List?) ?? [])
            .whereType<Map>()
            .map((e) => e.cast<String, dynamic>())
            .toList();
        _loading = false;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() {
        _loading = false;
        _error = 'Lỗi kết nối. Kéo xuống hoặc bấm thử lại.';
      });
    }
  }

  Widget _image(Map<String, dynamic> e, {BoxFit fit = BoxFit.cover}) {
    final url = e['image_url']?.toString();
    if (e['has_image'] != true || url == null) {
      return const ColoredBox(
        color: Color(0xFFE2E8F0),
        child: Center(
            child: Icon(Icons.no_photography_outlined,
                color: AppConfig.mutedColor)),
      );
    }
    return Image.network(
      ApiService.instance.absoluteUrl(url),
      headers: ApiService.instance.imageHeaders,
      fit: fit,
      loadingBuilder: (c, child, progress) => progress == null
          ? child
          : const Center(child: CircularProgressIndicator(strokeWidth: 2)),
      errorBuilder: (c, err, st) => const ColoredBox(
        color: Color(0xFFE2E8F0),
        child: Center(
            child:
                Icon(Icons.broken_image_outlined, color: AppConfig.mutedColor)),
      ),
    );
  }

  void _viewFull(Map<String, dynamic> e) {
    if (e['has_image'] != true) return;
    showDialog<void>(
      context: context,
      builder: (ctx) => Dialog(
        backgroundColor: Colors.black,
        insetPadding: const EdgeInsets.all(12),
        child: Stack(
          children: [
            InteractiveViewer(
              child: AspectRatio(
                  aspectRatio: 4 / 3, child: _image(e, fit: BoxFit.contain)),
            ),
            Positioned(
              top: 4,
              right: 4,
              child: IconButton(
                tooltip: 'Đóng',
                icon: const Icon(Icons.close, color: Colors.white),
                onPressed: () => Navigator.of(ctx).pop(),
              ),
            ),
          ],
        ),
      ),
    );
  }

  Future<void> _delete(Map<String, dynamic> e) async {
    final confirmed = await showDialog<bool>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Xóa cảnh báo này?',
            style: TextStyle(fontWeight: FontWeight.w800)),
        content: const Text(
          'Cảnh báo và ảnh sẽ biến mất khỏi ứng dụng của bạn. Quản trị viên vẫn lưu bản ghi gốc.',
        ),
        actions: [
          TextButton(
              onPressed: () => Navigator.of(ctx).pop(false),
              child: const Text('Hủy')),
          FilledButton(
            style:
                FilledButton.styleFrom(backgroundColor: AppConfig.dangerColor),
            onPressed: () => Navigator.of(ctx).pop(true),
            child: const Text('Xóa'),
          ),
        ],
      ),
    );
    if (confirmed != true || !mounted) return;
    final messenger = ScaffoldMessenger.of(context);
    try {
      final res = await ApiService.instance.hideDrowsinessEvent(e['id'] as int);
      if (!mounted) return;
      if (res['status'] == 'ok') {
        setState(() => _events.removeWhere((x) => x['id'] == e['id']));
        messenger.showSnackBar(
            const SnackBar(content: Text('Đã xóa khỏi ứng dụng của bạn.')));
      } else {
        messenger.showSnackBar(
            const SnackBar(content: Text('Không xóa được, vui lòng thử lại.')));
      }
    } catch (_) {
      messenger.showSnackBar(
          const SnackBar(content: Text('Lỗi kết nối, chưa xóa được.')));
    }
  }

  @override
  Widget build(BuildContext context) {
    if (_loading) return const Center(child: CircularProgressIndicator());
    if (_error != null) {
      return Center(
        child: SfStateMessage(
            icon: Icons.cloud_off,
            title: _error!,
            actionLabel: 'Thử lại',
            onAction: _load),
      );
    }
    if (_events.isEmpty) {
      return RefreshIndicator(
        onRefresh: _load,
        child: ListView(
          children: const [
            SizedBox(height: 60),
            SfStateMessage(
              icon: Icons.verified_outlined,
              title: 'Không có cảnh báo buồn ngủ',
              message:
                  'Các lần hệ thống phát hiện buồn ngủ kèm ảnh sẽ hiện ở đây.',
            ),
          ],
        ),
      );
    }
    return RefreshIndicator(
      onRefresh: _load,
      child: ListView.separated(
        padding: const EdgeInsets.all(16),
        itemCount: _events.length,
        separatorBuilder: (_, __) => const SizedBox(height: 10),
        itemBuilder: (context, i) {
          final e = _events[i];
          final perclos = e['perclos'];
          return SfCard(
            padding: const EdgeInsets.all(10),
            child: Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                GestureDetector(
                  onTap: () => _viewFull(e),
                  child: ClipRRect(
                    borderRadius: BorderRadius.circular(10),
                    child: SizedBox(width: 96, height: 72, child: _image(e)),
                  ),
                ),
                const SizedBox(width: 12),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(
                        formatDateTime(e['created_at']?.toString()),
                        style: const TextStyle(
                            fontWeight: FontWeight.w800, fontSize: 14),
                      ),
                      const SizedBox(height: 2),
                      Text(
                        '${e['trip_code'] ?? '--'} · ${e['vehicle_code'] ?? '--'}',
                        style: const TextStyle(
                            fontSize: 12.5, color: AppConfig.mutedColor),
                      ),
                      if ((e['reason'] ?? '').toString().isNotEmpty)
                        Text(
                          e['reason'].toString(),
                          maxLines: 2,
                          overflow: TextOverflow.ellipsis,
                          style: const TextStyle(fontSize: 12.5),
                        ),
                      const SizedBox(height: 6),
                      Wrap(
                        spacing: 6,
                        runSpacing: 4,
                        children: [
                          const SfBadge(
                              label: 'Buồn ngủ',
                              tone: SfTone.danger,
                              icon: Icons.bedtime_outlined),
                          if (perclos is num)
                            SfBadge(
                                label: 'PERCLOS ${perclos.toStringAsFixed(1)}%',
                                tone: SfTone.warning),
                        ],
                      ),
                    ],
                  ),
                ),
                IconButton(
                  tooltip: 'Xóa khỏi ứng dụng',
                  icon: const Icon(Icons.delete_outline,
                      color: AppConfig.mutedColor),
                  onPressed: () => _delete(e),
                ),
              ],
            ),
          );
        },
      ),
    );
  }
}
