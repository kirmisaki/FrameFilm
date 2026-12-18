import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'device_gateway.dart';
import 'frame_io.dart' as frame_io;

// ─────────────────────────── 协议常量 ───────────────────────────
const chCtrlMode = 0x20;
const chCtrlReset = 0x22;
const chCtrlReboot = 0x24;
const chCtrlSdReset = 0x2B;
const chCtrlLedMode = 0x2C;
const chCtrlLedModeGet = 0x2D;
const chCtrlSettings = 0x62;
const chCtrlSettingsGet = 0x6F;
const chLogCtrl = 0x5E;
const chLogData = 0x5F;
const chCatalog = 0x5B;
const chDelete = 0x60;
const chRead = 0x61;
const chGamepad = 0x75;

const dirFilm = 1;
const dirAnimation = 2;
const dirScreenshot = 3;
const dirGb = 4;

// 系统设置 TLV 标签
const tlvSleepTimeout = 0x01;
const tlvLedBrightness = 0x02;
const tlvLedMode = 0x03;
const tlvLanguage = 0x04;
const tlvBootPage = 0x05;
const tlvStartApp = 0x06;
const tlvScreenshot = 0x07;
const tlvNfc = 0x08;
const tlvBt = 0x09;
const tlvWifi = 0x0A;
const tlvSleepMode = 0x0B;
const tlvAutoWake = 0x0C;
const tlvWakeInterval = 0x0D;
const tlvLedEffect = 0x0E;
const tlvLedBreathColor = 0x0F;
const tlvLedRainbowColor = 0x10;

const gamepadBits = <String, int>{
  'A': 0x001,
  'B': 0x002,
  'Select': 0x004,
  'Start': 0x008,
  '右': 0x010,
  '左': 0x020,
  '上': 0x040,
  '下': 0x080,
  'R': 0x100,
  'L': 0x200,
  '退出': 0x400,
};

List<int> be32(int value) => [
  (value >> 24) & 0xFF,
  (value >> 16) & 0xFF,
  (value >> 8) & 0xFF,
  value & 0xFF,
];

int readBe32(Uint8List bytes, int offset) =>
    ((bytes[offset] << 24) |
        (bytes[offset + 1] << 16) |
        (bytes[offset + 2] << 8) |
        bytes[offset + 3]) &
    0xFFFFFFFF;

Map<int, int> parseSettingsTlv(Uint8List bytes) {
  final out = <int, int>{};
  var i = 0;
  while (i + 2 <= bytes.length) {
    final tag = bytes[i], len = bytes[i + 1];
    if (i + 2 + len > bytes.length) break;
    if (len == 1) {
      out[tag] = bytes[i + 2];
    } else if (len == 2) {
      out[tag] = (bytes[i + 2] << 8) | bytes[i + 3];
    } else if (len == 3) {
      out[tag] = (bytes[i + 2] << 16) | (bytes[i + 3] << 8) | bytes[i + 4];
    }
    i += 2 + len;
  }
  return out;
}

List<int> tlvU8(int tag, int value) => [tag, 1, value & 0xFF];
List<int> tlvU16(int tag, int value) => [tag, 2, (value >> 8) & 0xFF, value & 0xFF];
List<int> tlvRgb(int tag, int rgb) =>
    [tag, 3, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF];

String _friendlyError(Object error) {
  final text = error.toString();
  final match = RegExp(r'PlatformException\([^,]*, ([^,)]*)').firstMatch(text);
  return match?.group(1) ?? text.replaceFirst('Exception: ', '');
}

/// 只读目录列表（0x5B）。目录号：1=film 2=animation 3=screenshot 4=gb。
Future<List<String>> catalogList(DeviceController controller, int dir) async {
  final out = <String>[];
  var count = 0;
  for (var i = 0; i < 4096; i++) {
    final rsp = await controller.bleRequest(
      chCatalog,
      payload: Uint8List.fromList([dir, ...be32(i)]),
      timeoutMs: 5000,
    );
    if (rsp.length < 5) throw StateError('目录列表回包无效');
    final status = rsp[0];
    count = readBe32(rsp, 1);
    if (status == 4) break;
    if (status != 0) {
      const names = ['OK', 'SD 卡未挂载', '读取失败', '参数错误', '索引越界', '文件名过长'];
      throw StateError('读取目录失败：${status < names.length ? names[status] : 'ERR $status'}');
    }
    var end = 5;
    while (end < rsp.length && rsp[end] != 0) {
      end++;
    }
    if (end == 5 && count > 0) throw StateError('目录列表文件名无效');
    out.add(utf8.decode(rsp.sublist(5, end), allowMalformed: true));
    if (i + 1 >= count) break;
  }
  return out;
}

Future<void> catalogDelete(
  DeviceController controller,
  int dir,
  String name,
) async {
  final enc = utf8.encode(name);
  final rsp = await controller.bleRequest(
    chDelete,
    payload: Uint8List.fromList([dir, ...enc, 0]),
    timeoutMs: 8000,
  );
  if (rsp.isEmpty) throw StateError('删除回包无效');
  if (rsp[0] != 0) {
    const names = ['OK', '文件不存在', '读写失败', '设备忙', '参数错误'];
    throw StateError('删除失败：${rsp[0] < names.length ? names[rsp[0]] : 'ERR ${rsp[0]}'}');
  }
}

Future<Uint8List> catalogRead(
  DeviceController controller,
  int dir,
  String name, {
  void Function(int done, int total)? onProgress,
}) async {
  final enc = utf8.encode(name);
  final builder = BytesBuilder(copy: false);
  var offset = 0;
  var total = 0;
  for (var guard = 0; guard < 100000; guard++) {
    final rsp = await controller.bleRequest(
      chRead,
      payload: Uint8List.fromList([
        dir,
        ...be32(offset),
        180,
        ...enc,
        0,
      ]),
      timeoutMs: 8000,
    );
    if (rsp.length < 9) throw StateError('文件读取回包无效');
    if (rsp[0] != 0) {
      const names = ['OK', '文件不存在', '读写失败', '设备忙', '参数错误'];
      throw StateError('读取失败：${rsp[0] < names.length ? names[rsp[0]] : 'ERR ${rsp[0]}'}');
    }
    total = readBe32(rsp, 5);
    final chunk = rsp.sublist(9);
    if (chunk.isEmpty) {
      if (offset < total) throw StateError('设备返回空数据');
      break;
    }
    builder.add(chunk);
    offset += chunk.length;
    onProgress?.call(offset, total);
    if (offset >= total) break;
  }
  return builder.takeBytes();
}

/// 单帧 MonoFast .film（720×480）→ 竖屏 480×720 PNG。
Future<Uint8List> filmMonoToPng(Uint8List bytes) async {
  if (bytes.length < 32) throw StateError('截图文件过短');
  final dv = ByteData.sublistView(bytes);
  final w = dv.getUint16(4, Endian.little);
  final h = dv.getUint16(6, Endian.little);
  if (bytes[9] != 0x01) throw StateError('截图不是 MonoFast 格式');
  final frameBytes = (w * h + 7) ~/ 8;
  if (w == 0 || h == 0 || bytes.length < 32 + frameBytes) {
    throw StateError('截图数据不完整');
  }
  final body = bytes.sublist(32, 32 + frameBytes);
  final rowBytes = (w + 7) ~/ 8;
  final canvasW = h, canvasH = w;
  final rgba = Uint8List(canvasW * canvasH * 4);
  for (var sy = 0; sy < w; sy++) {
    for (var sx = 0; sx < h; sx++) {
      final dx = w - 1 - sy;
      final dy = sx;
      final bit = (body[dy * rowBytes + (dx >> 3)] >> (7 - (dx & 7))) & 1;
      final v = bit == 1 ? 0 : 255;
      final o = (sy * canvasW + sx) * 4;
      rgba[o] = v;
      rgba[o + 1] = v;
      rgba[o + 2] = v;
      rgba[o + 3] = 255;
    }
  }
  final completer = Completer<ui.Image>();
  ui.decodeImageFromPixels(
    rgba,
    canvasW,
    canvasH,
    ui.PixelFormat.rgba8888,
    completer.complete,
  );
  final image = await completer.future;
  try {
    final png = await image.toByteData(format: ui.ImageByteFormat.png);
    return png!.buffer.asUint8List();
  } finally {
    image.dispose();
  }
}

// ─────────────────────────── 系统设置 TLV ───────────────────────────
class DeviceSettingsTlvPanel extends StatefulWidget {
  const DeviceSettingsTlvPanel({super.key, required this.controller});
  final DeviceController controller;

  @override
  State<DeviceSettingsTlvPanel> createState() => _DeviceSettingsTlvPanelState();
}

class _DeviceSettingsTlvPanelState extends State<DeviceSettingsTlvPanel> {
  final Map<int, int> _settings = {};
  bool _loading = false;
  bool _writeBusy = false;
  int? _loadedSession;
  String _status = '';
  Future<void> _writeChain = Future<void>.value();

  DeviceController get c => widget.controller;

  @override
  void initState() {
    super.initState();
    c.addListener(_onChanged);
    _maybeLoad();
  }

  @override
  void dispose() {
    c.removeListener(_onChanged);
    super.dispose();
  }

  void _onChanged() {
    if (!mounted) return;
    if (!c.snapshot.connected) {
      _loadedSession = null;
      _settings.clear();
    } else {
      _maybeLoad();
    }
    setState(() {});
  }

  Future<void> _maybeLoad() async {
    final snapshot = c.snapshot;
    if (!snapshot.connected ||
        snapshot.settingsBusy ||
        _loading ||
        _loadedSession == c.connectionSession) {
      return;
    }
    _loading = true;
    final session = c.connectionSession;
    try {
      final rsp = await c.bleRequest(chCtrlSettingsGet, timeoutMs: 2500);
      if (!mounted || session != c.connectionSession) return;
      if (rsp.length < 3) {
        _loadedSession = session;
        _status = '设备未返回设置（可能需更新固件）';
      } else {
        _settings
          ..clear()
          ..addAll(parseSettingsTlv(rsp));
        _loadedSession = session;
        _status = '设置已读取。';
      }
    } catch (error) {
      if (mounted && session == c.connectionSession) {
        _loadedSession = session;
        _status = '读取设置失败：${_friendlyError(error)}';
      }
    } finally {
      _loading = false;
      if (mounted) setState(() {});
    }
  }

  Future<void> _write(List<int> payload, String okMessage) async {
    if (_writeBusy) return;
    _writeBusy = true;
    setState(() => _status = '正在写入设置…');
    _writeChain = _writeChain.then((_) async {
      try {
        final rsp = await c.bleRequest(
          chCtrlSettings,
          payload: Uint8List.fromList(payload),
          timeoutMs: 3000,
        );
        if (!mounted) return;
        if (rsp.length >= 3) {
          _settings
            ..clear()
            ..addAll(parseSettingsTlv(rsp));
          _status = okMessage;
        } else {
          _status = '设备未确认设置（可能正忙或固件不支持）';
        }
      } catch (error) {
        if (mounted) _status = '设置失败：${_friendlyError(error)}';
      } finally {
        _writeBusy = false;
        if (mounted) setState(() {});
      }
    });
  }

  Widget _dropdown(
    String label,
    int tag,
    List<(int, String)> options, {
    bool wide = false,
  }) {
    final current = _settings[tag];
    final value = options.any((o) => o.$1 == current) ? current : options.first.$1;
    return Padding(
      padding: const EdgeInsets.only(bottom: 12),
      child: DropdownButtonFormField<int>(
        key: ValueKey('tlv-$tag-$value'),
        initialValue: value,
        decoration: InputDecoration(labelText: label),
        isExpanded: true,
        items: options
            .map((o) => DropdownMenuItem(value: o.$1, child: Text(o.$2)))
            .toList(),
        onChanged: (v) {
          if (v == null) return;
          _write(wide ? tlvU16(tag, v) : tlvU8(tag, v), '$label 已更新');
        },
      ),
    );
  }

  Widget _switchRow(String label, String hint, int tag) {
    final enabled = (_settings[tag] ?? 0) == 1;
    return SwitchListTile(
      contentPadding: EdgeInsets.zero,
      title: Text(label),
      subtitle: Text(hint),
      value: enabled,
      onChanged: (v) => _write(tlvU8(tag, v ? 1 : 0), '$label 已${v ? '开启' : '关闭'}'),
    );
  }

  Widget _colorRow(String label, int tag, int effect) {
    final current = _settings[tag];
    const presets = <(String, int)>[
      ('白', 0xFFFFFF),
      ('青', 0x00FFFF),
      ('红', 0xFF0000),
      ('绿', 0x00FF00),
      ('蓝', 0x0000FF),
      ('黄', 0xFFFF00),
    ];
    return Padding(
      padding: const EdgeInsets.only(bottom: 12),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text('$label：${current == null ? '未读取' : '#${current.toRadixString(16).padLeft(6, '0').toUpperCase()}'}'),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: presets.map((p) {
              final selected = current == p.$2;
              return ChoiceChip(
                label: Text(p.$1),
                selected: selected,
                onSelected: (_) => _write(
                  [...tlvU8(tlvLedEffect, effect), ...tlvRgb(tag, p.$2)],
                  '$label已更新',
                ),
              );
            }).toList(),
          ),
        ],
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final snapshot = c.snapshot;
    final ready = snapshot.connected && !snapshot.settingsBusy;
    final hasSettings = _settings.isNotEmpty;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text('系统设置（0x62 / 0x6F）', style: Theme.of(context).textTheme.titleLarge),
        const SizedBox(height: 8),
        const Text('自动休眠、LED、语言、开机画面与启动应用等 TLV 设置；经典三机型与通行证版共用。'),
        const SizedBox(height: 8),
        if (_status.isNotEmpty)
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: Text(_status, style: Theme.of(context).textTheme.bodySmall),
          ),
        if (!snapshot.connected)
          const Text('连接设备后可读取与修改系统设置。')
        else if (_loading)
          const LinearProgressIndicator()
        else ...[
          DropdownButtonFormField<int>(
            key: ValueKey('tlv-sleep-${_settings[tlvSleepTimeout]}'),
            initialValue: [30, 60, 120, 300, 600, 1800].contains(_settings[tlvSleepTimeout])
                ? _settings[tlvSleepTimeout]
                : 60,
            decoration: const InputDecoration(labelText: '自动休眠时长'),
            isExpanded: true,
            items: const [
              DropdownMenuItem(value: 30, child: Text('30 秒')),
              DropdownMenuItem(value: 60, child: Text('1 分钟')),
              DropdownMenuItem(value: 120, child: Text('2 分钟')),
              DropdownMenuItem(value: 300, child: Text('5 分钟')),
              DropdownMenuItem(value: 600, child: Text('10 分钟')),
              DropdownMenuItem(value: 1800, child: Text('30 分钟')),
            ],
            onChanged: (v) {
              if (v != null) _write(tlvU16(tlvSleepTimeout, v), '自动休眠时长已更新');
            },
          ),
          const SizedBox(height: 12),
          Row(
            children: [
              Expanded(child: Text('LED 亮度 ${_settings[tlvLedBrightness] ?? 50}%')),
              Expanded(
                child: Slider(
                  value: ((_settings[tlvLedBrightness] ?? 50).clamp(1, 100)).toDouble(),
                  min: 1,
                  max: 100,
                  divisions: 99,
                  onChanged: ready && !_writeBusy
                      ? (v) => setState(() => _settings[tlvLedBrightness] = v.round())
                      : null,
                  onChangeEnd: (v) => _write(
                    tlvU8(tlvLedBrightness, v.round()),
                    'LED 亮度已设为 ${v.round()}%',
                  ),
                ),
              ),
            ],
          ),
          _dropdown('LED 模式', tlvLedMode, const [
            (0, '常亮'),
            (1, '常灭'),
            (2, '自动'),
          ]),
          _dropdown('LED 灯效', tlvLedEffect, const [
            (0, '呼吸'),
            (1, '渐变'),
          ]),
          if ((_settings[tlvLedMode] ?? 0) != 1) ...[
            _colorRow('呼吸颜色', tlvLedBreathColor, 0),
            _colorRow('渐变主色', tlvLedRainbowColor, 1),
          ],
          if (snapshot.isArk) ...[
            _dropdown('语言', tlvLanguage, const [
              (0, '简体中文'),
              (1, 'English'),
            ]),
            _dropdown('开机画面', tlvBootPage, const [
              (0, '显示'),
              (1, '跳过'),
            ]),
            _dropdown('启动应用', tlvStartApp, const [
              (0, '主菜单'),
              (1, '上次应用'),
              (2, '图片'),
              (3, '模板'),
              (4, '时钟'),
              (5, '动图'),
              (6, '系统设置'),
              (7, '通行证'),
              (8, '卡包'),
              (9, '宠物'),
            ]),
          ],
          if (snapshot.isArk)
            _switchRow('返回键双击截图', '开启后双击返回键截取当前 UI 页面', tlvScreenshot),
          if (snapshot.isArk)
            _switchRow('NFC', '关闭后卡包停止模拟与读卡', tlvNfc),
          _switchRow('蓝牙', '关闭会立即断开连接，需在设备设置页或重启设备后重新开启', tlvBt),
          _switchRow('WiFi', '开启/关闭设备 WiFi 功能', tlvWifi),
          _switchRow('休眠模式', '定时休眠开关', tlvSleepMode),
          _switchRow('自动唤醒', '定时唤醒开关', tlvAutoWake),
          _dropdown('唤醒间隔（分钟）', tlvWakeInterval, const [
            (10, '10 分钟'),
            (30, '30 分钟'),
            (60, '1 小时'),
            (180, '3 小时'),
            (720, '12 小时'),
            (1440, '24 小时'),
          ], wide: true),
          if (!hasSettings)
            TextButton(
              onPressed: _loading ? null : () {
                _loadedSession = null;
                _maybeLoad();
              },
              child: const Text('重新读取设置'),
            ),
        ],
      ],
    );
  }
}

// ─────────────────────────── 设备控制 ───────────────────────────
class DeviceControlPanel extends StatefulWidget {
  const DeviceControlPanel({super.key, required this.controller});
  final DeviceController controller;

  @override
  State<DeviceControlPanel> createState() => _DeviceControlPanelState();
}

class _DeviceControlPanelState extends State<DeviceControlPanel> {
  String _status = '';
  bool _busy = false;
  int? _ledMode;
  int? _photoMode;

  DeviceController get c => widget.controller;

  @override
  void initState() {
    super.initState();
    c.addListener(_onChanged);
  }

  @override
  void dispose() {
    c.removeListener(_onChanged);
    super.dispose();
  }

  void _onChanged() {
    if (!mounted) return;
    if (!c.snapshot.connected) {
      _ledMode = null;
      _photoMode = null;
    }
    setState(() {});
  }

  Future<void> _send(int channel, [List<int>? payload]) async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _status = '正在发送命令…';
    });
    try {
      await c.bleWrite(channel, Uint8List.fromList(payload ?? const []));
      if (mounted) setState(() => _status = '命令已发送');
    } catch (error) {
      if (mounted) setState(() => _status = '发送失败：${_friendlyError(error)}');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<bool> _confirm(String title, String message) async {
    final ok = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: Text(title),
        content: Text(message),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('取消')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('确定')),
        ],
      ),
    );
    return ok == true;
  }

  Future<void> _readLedMode() async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _status = '正在读取 LED 模式…';
    });
    try {
      final rsp = await c.bleRequest(chCtrlLedModeGet, timeoutMs: 2500);
      if (!mounted) return;
      if (rsp.isEmpty) throw StateError('回包无效');
      setState(() {
        _ledMode = rsp[0];
        _status = '当前 LED 模式：${const ['常亮', '常灭', '自动'][rsp[0].clamp(0, 2)]}';
      });
    } catch (error) {
      if (mounted) setState(() => _status = '读取失败：${_friendlyError(error)}');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _writeLedMode(int value) async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _status = '正在保存 LED 模式…';
    });
    try {
      final rsp = await c.bleRequest(
        chCtrlLedMode,
        payload: Uint8List.fromList([value]),
        timeoutMs: 3000,
      );
      if (!mounted) return;
      final mode = rsp.isNotEmpty ? rsp[0] : value;
      setState(() {
        _ledMode = mode;
        _status = '已保存 LED 模式：${const ['常亮', '常灭', '自动'][mode.clamp(0, 2)]}';
      });
    } catch (error) {
      if (mounted) setState(() => _status = '保存失败：${_friendlyError(error)}');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final snapshot = c.snapshot;
    final connected = snapshot.connected && !snapshot.settingsBusy;
    final classic = snapshot.isClassic;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text('设备控制', style: Theme.of(context).textTheme.titleLarge),
        const SizedBox(height: 8),
        const Text('重启、恢复出厂重置、格式化 SD 卡与拍照轮播模式；经典固件还支持 RGB 指示灯控制。'),
        const SizedBox(height: 12),
        if (_status.isNotEmpty)
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: Text(_status, style: Theme.of(context).textTheme.bodySmall),
          ),
        Wrap(
          spacing: 12,
          runSpacing: 12,
          children: [
            OutlinedButton.icon(
              onPressed: connected && !_busy ? () => _send(chCtrlReboot) : null,
              icon: const Icon(Icons.restart_alt),
              label: const Text('重启设备'),
            ),
            OutlinedButton.icon(
              onPressed: connected && !_busy
                  ? () async {
                      if (await _confirm('恢复出厂重置', '确定要重置设备吗？设备将恢复出厂设置并重启。')) {
                        await _send(chCtrlReset);
                      }
                    }
                  : null,
              icon: const Icon(Icons.factory_outlined),
              label: const Text('恢复出厂重置'),
            ),
            OutlinedButton.icon(
              onPressed: connected && !_busy
                  ? () async {
                      if (!await _confirm('格式化 SD 卡', '此操作将清除 SD 卡上所有数据，确定继续吗？')) return;
                      if (!await _confirm('再次确认', '格式化后 SD 卡所有数据将永久丢失，确定继续吗？')) return;
                      await _send(chCtrlSdReset);
                    }
                  : null,
              icon: const Icon(Icons.sd_card_alert_outlined),
              label: const Text('格式化 SD 卡'),
            ),
          ],
        ),
        if (classic) ...[
          const SizedBox(height: 16),
          Text('照片切换模式', style: Theme.of(context).textTheme.titleMedium),
          const SizedBox(height: 8),
          SegmentedButton<int>(
            segments: const [
              ButtonSegment(value: 0, label: Text('关闭')),
              ButtonSegment(value: 1, label: Text('本地轮播')),
              ButtonSegment(value: 2, label: Text('WiFi 轮播')),
            ],
            selected: {_photoMode ?? 0},
            onSelectionChanged: connected && !_busy
                ? (v) {
                    setState(() => _photoMode = v.first);
                    _send(chCtrlMode, [v.first]);
                  }
                : null,
          ),
          const SizedBox(height: 16),
          Text('RGB 指示灯', style: Theme.of(context).textTheme.titleMedium),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              OutlinedButton(
                onPressed: connected && !_busy ? _readLedMode : null,
                child: const Text('读取 LED 模式'),
              ),
              for (final entry in const [(0, '常亮'), (1, '常灭'), (2, '自动')])
                ChoiceChip(
                  label: Text(entry.$2),
                  selected: _ledMode == entry.$1,
                  onSelected: connected && !_busy ? (_) => _writeLedMode(entry.$1) : null,
                ),
            ],
          ),
        ],
      ],
    );
  }
}

// ─────────────────────────── 设备终端日志 ───────────────────────────
class DeviceLogPanel extends StatefulWidget {
  const DeviceLogPanel({super.key, required this.controller});
  final DeviceController controller;

  @override
  State<DeviceLogPanel> createState() => _DeviceLogPanelState();
}

class _DeviceLogPanelState extends State<DeviceLogPanel> {
  final List<String> _lines = [];
  String _pending = '';
  StreamSubscription<BlePacket>? _sub;
  bool _enabled = false;
  final _scroll = ScrollController();

  DeviceController get c => widget.controller;

  @override
  void initState() {
    super.initState();
    _sub = c.gateway.packets.listen(_onPacket);
  }

  @override
  void dispose() {
    _sub?.cancel();
    _scroll.dispose();
    super.dispose();
  }

  void _onPacket(BlePacket packet) {
    if (packet.channel == chLogData) {
      _append(utf8.decode(packet.data, allowMalformed: true));
    } else if (packet.channel == chLogCtrl && packet.data.length == 1) {
      if (mounted) setState(() => _enabled = packet.data[0] == 1);
    }
  }

  void _append(String text) {
    if (!mounted) return;
    setState(() {
      _pending += text;
      final parts = _pending.split('\n');
      _pending = parts.removeLast();
      for (final line in parts) {
        _lines.add(line);
      }
      while (_lines.length > 800) {
        _lines.removeAt(0);
      }
      if (_pending.length > 8192) {
        _lines.add(_pending);
        _pending = '';
      }
    });
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (_scroll.hasClients) {
        _scroll.jumpTo(_scroll.position.maxScrollExtent);
      }
    });
  }

  Future<void> _toggle() async {
    final target = !_enabled;
    try {
      await c.bleWrite(chLogCtrl, Uint8List.fromList([target ? 1 : 0]));
      if (!mounted) return;
      setState(() => _enabled = target);
      if (target) {
        _append('[终端已打开，等待设备日志...]\n');
      } else {
        _pending = '';
        _append('[终端已关闭]\n');
      }
    } catch (error) {
      if (mounted) _append('[日志开关失败] ${_friendlyError(error)}\n');
    }
  }

  @override
  Widget build(BuildContext context) {
    final snapshot = c.snapshot;
    final supported = snapshot.connected && snapshot.logSupported;
    final text = [
      ..._lines,
      if (_pending.isNotEmpty) _pending,
    ].join('\n');
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Expanded(
              child: Text('设备终端', style: Theme.of(context).textTheme.titleLarge),
            ),
            OutlinedButton(
              onPressed: supported ? _toggle : null,
              child: Text(_enabled ? '关闭日志' : '打开日志'),
            ),
            const SizedBox(width: 8),
            OutlinedButton(
              onPressed: () => setState(() {
                _lines.clear();
                _pending = '';
              }),
              child: const Text('清空'),
            ),
            const SizedBox(width: 8),
            OutlinedButton(
              onPressed: text.isEmpty
                  ? null
                  : () => Clipboard.setData(ClipboardData(text: text)),
              child: const Text('复制'),
            ),
          ],
        ),
        const SizedBox(height: 8),
        const Text('蓝牙实时日志（0x5E/0x5F）；经典固件与通行证版均支持，内容按 192B 分块可能半行。'),
        const SizedBox(height: 12),
        Container(
          constraints: const BoxConstraints(minHeight: 120, maxHeight: 280),
          width: double.infinity,
          padding: const EdgeInsets.all(12),
          decoration: BoxDecoration(
            color: Colors.black87,
            borderRadius: BorderRadius.circular(8),
          ),
          child: SingleChildScrollView(
            controller: _scroll,
            child: SelectableText(
              text.isEmpty ? (supported ? '点击「打开日志」开始接收设备日志' : '连接设备后可打开蓝牙实时日志') : text,
              style: const TextStyle(
                fontFamily: 'monospace',
                fontSize: 12,
                color: Color(0xFFE0E0E0),
                height: 1.35,
              ),
            ),
          ),
        ),
      ],
    );
  }
}

// ─────────────────────────── 截图管理 ───────────────────────────
class ScreenshotPanel extends StatefulWidget {
  const ScreenshotPanel({super.key, required this.controller});
  final DeviceController controller;

  @override
  State<ScreenshotPanel> createState() => _ScreenshotPanelState();
}

class _ScreenshotPanelState extends State<ScreenshotPanel> {
  List<String> _shots = [];
  bool _busy = false;
  bool _loaded = false;
  String _status = '';

  DeviceController get c => widget.controller;

  @override
  void initState() {
    super.initState();
    c.addListener(_onChanged);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (mounted) _onChanged();
    });
  }

  @override
  void dispose() {
    c.removeListener(_onChanged);
    super.dispose();
  }

  void _onChanged() {
    if (!mounted) return;
    if (!c.snapshot.connected) {
      _shots = [];
      _loaded = false;
    } else if (!_loaded && !_busy && c.snapshot.screenshotSupported && !c.snapshot.settingsBusy) {
      unawaited(_refresh());
    }
    setState(() {});
  }

  Future<void> _refresh() async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _status = '正在读取截图…';
    });
    try {
      final list = await catalogList(c, dirScreenshot);
      if (!mounted) return;
      setState(() {
        _shots = list;
        _loaded = true;
        _status = '已读取 ${list.length} 张截图';
      });
    } catch (error) {
      if (mounted) setState(() => _status = '读取失败：${_friendlyError(error)}');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _download(String name) async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _status = '正在下载 $name…';
    });
    try {
      final film = await catalogRead(
        c,
        dirScreenshot,
        name,
        onProgress: (done, total) {
          if (!mounted) return;
          final pct = total > 0 ? (done * 100 / total).round() : 0;
          setState(() => _status = '正在下载 $name · $pct%');
        },
      );
      final png = await filmMonoToPng(film);
      final pngName = name.replaceFirst(RegExp(r'\.film$', caseSensitive: false), '.png');
      await frame_io.downloadFrame(png, pngName);
      if (mounted) setState(() => _status = '已保存 $pngName');
    } catch (error) {
      if (mounted) setState(() => _status = '下载失败：${_friendlyError(error)}');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _delete(String name) async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _status = '正在删除 $name…';
    });
    try {
      await catalogDelete(c, dirScreenshot, name);
      if (!mounted) return;
      setState(() {
        _shots.remove(name);
        _status = '已删除 $name';
      });
    } catch (error) {
      if (mounted) setState(() => _status = '删除失败：${_friendlyError(error)}');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final snapshot = c.snapshot;
    if (!snapshot.connected || !snapshot.screenshotSupported) {
      return const SizedBox.shrink();
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Expanded(
              child: Text('截图管理', style: Theme.of(context).textTheme.titleLarge),
            ),
            OutlinedButton(
              onPressed: _busy ? null : _refresh,
              child: const Text('刷新'),
            ),
          ],
        ),
        const SizedBox(height: 8),
        const Text('返回键双击截图保存在 /sdcard/screenshot（MonoFast .film），可下载为 PNG 或删除。'),
        if (_status.isNotEmpty)
          Padding(
            padding: const EdgeInsets.only(top: 8),
            child: Text(_status, style: Theme.of(context).textTheme.bodySmall),
          ),
        const SizedBox(height: 12),
        if (_busy) const LinearProgressIndicator(),
        if (_shots.isEmpty)
          const Padding(
            padding: EdgeInsets.symmetric(vertical: 8),
            child: Text('还没有截图。在设备上双击返回键即可截图。'),
          )
        else
          ..._shots.map(
            (name) => ListTile(
              contentPadding: EdgeInsets.zero,
              dense: true,
              title: Text(name),
              subtitle: const Text('/sdcard/screenshot · MonoFast .film'),
              trailing: Wrap(
                spacing: 8,
                children: [
                  OutlinedButton(
                    onPressed: _busy ? null : () => _download(name),
                    child: const Text('下载'),
                  ),
                  OutlinedButton(
                    onPressed: _busy ? null : () => _delete(name),
                    child: const Text('删除'),
                  ),
                ],
              ),
            ),
          ),
      ],
    );
  }
}

// ─────────────────────────── 游戏手柄 ───────────────────────────
class GamepadDialog extends StatefulWidget {
  const GamepadDialog({super.key, required this.controller});
  final DeviceController controller;

  @override
  State<GamepadDialog> createState() => _GamepadDialogState();
}

class _GamepadDialogState extends State<GamepadDialog> {
  final Map<int, int> _pointers = {};
  int _mask = 0;
  Timer? _keepAlive;
  int? _dpadPointer;

  DeviceController get c => widget.controller;

  @override
  void dispose() {
    _keepAlive?.cancel();
    super.dispose();
  }

  void _apply() {
    var mask = 0;
    for (final bits in _pointers.values) {
      mask |= bits;
    }
    _mask = mask & 0x7FF;
    setState(() {});
    if (_mask != 0) {
      _keepAlive ??= Timer.periodic(const Duration(milliseconds: 400), (_) {
        if (_mask != 0) _send(_mask);
      });
    } else {
      _keepAlive?.cancel();
      _keepAlive = null;
    }
    _send(_mask);
  }

  Future<void> _send(int mask) async {
    if (!c.snapshot.connected) return;
    try {
      await c.bleWrite(
        chGamepad,
        Uint8List.fromList([(mask >> 8) & 0xFF, mask & 0xFF]),
      );
    } catch (_) {
      // 高频输入允许丢帧；断开由状态栏提示。
    }
  }

  void _releaseAll() {
    if (_pointers.isEmpty && _mask == 0) return;
    _pointers.clear();
    _dpadPointer = null;
    _apply();
  }

  Widget _keyButton(String label, int bit, {double size = 72}) {
    return GestureDetector(
      onTapDown: (_) {
        _pointers[0x1000 + bit] = bit;
        _apply();
      },
      onTapUp: (_) {
        _pointers.remove(0x1000 + bit);
        _apply();
      },
      onTapCancel: () {
        _pointers.remove(0x1000 + bit);
        _apply();
      },
      child: Container(
        width: size,
        height: size,
        alignment: Alignment.center,
        decoration: BoxDecoration(
          color: (_mask & bit) != 0
              ? Theme.of(context).colorScheme.primary
              : Colors.grey.shade800,
          shape: BoxShape.circle,
          border: Border.all(color: Colors.white24),
        ),
        child: Text(
          label,
          style: const TextStyle(color: Colors.white, fontWeight: FontWeight.bold),
        ),
      ),
    );
  }

  void _updateDpad(Offset local, Size size) {
    if (size.width <= 0 || size.height <= 0) return;
    final dx = (local.dx - size.width / 2) / (size.width / 2);
    final dy = (local.dy - size.height / 2) / (size.height / 2);
    var bits = 0;
    const dead = 0.26;
    if (dx <= -dead) bits |= gamepadBits['左']!;
    if (dx >= dead) bits |= gamepadBits['右']!;
    if (dy <= -dead) bits |= gamepadBits['上']!;
    if (dy >= dead) bits |= gamepadBits['下']!;
    if (bits != 0) {
      _pointers[-1] = bits;
    } else {
      _pointers.remove(-1);
    }
    _apply();
  }

  @override
  Widget build(BuildContext context) {
    final connected = c.snapshot.connected;
    return Dialog.fullscreen(
      backgroundColor: const Color(0xFF121212),
      child: SafeArea(
        child: Column(
          children: [
            Row(
              children: [
                const SizedBox(width: 12),
                const Expanded(
                  child: Text('游戏手柄（0x75）', style: TextStyle(color: Colors.white, fontSize: 18)),
                ),
                TextButton(
                  onPressed: () async {
                    await _send(gamepadBits['退出']!);
                    if (context.mounted) Navigator.pop(context);
                  },
                  child: const Text('退出游戏'),
                ),
                TextButton(
                  onPressed: () {
                    _releaseAll();
                    Navigator.pop(context);
                  },
                  child: const Text('关闭'),
                ),
              ],
            ),
            if (!connected)
              const Padding(
                padding: EdgeInsets.all(8),
                child: Text('设备已断开', style: TextStyle(color: Colors.redAccent)),
              ),
            Expanded(
              child: LayoutBuilder(
                builder: (context, constraints) {
                  final dpad = constraints.maxWidth < 500 ? 150.0 : 200.0;
                  return Column(
                    mainAxisAlignment: MainAxisAlignment.spaceBetween,
                    children: [
                      Row(
                        mainAxisAlignment: MainAxisAlignment.center,
                        children: [
                          _keyButton('L', gamepadBits['L']!, size: 56),
                          const SizedBox(width: 16),
                          _keyButton('R', gamepadBits['R']!, size: 56),
                        ],
                      ),
                      Expanded(
                        child: Row(
                          mainAxisAlignment: MainAxisAlignment.spaceAround,
                          children: [
                            Listener(
                              onPointerDown: (e) {
                                _dpadPointer = e.pointer;
                                _updateDpad(e.localPosition, Size(dpad, dpad));
                              },
                              onPointerMove: (e) {
                                if (_dpadPointer == e.pointer) {
                                  _updateDpad(e.localPosition, Size(dpad, dpad));
                                }
                              },
                              onPointerUp: (e) {
                                if (_dpadPointer == e.pointer) {
                                  _dpadPointer = null;
                                  _pointers.remove(-1);
                                  _apply();
                                }
                              },
                              onPointerCancel: (e) {
                                if (_dpadPointer == e.pointer) {
                                  _dpadPointer = null;
                                  _pointers.remove(-1);
                                  _apply();
                                }
                              },
                              child: Container(
                                width: dpad,
                                height: dpad,
                                decoration: BoxDecoration(
                                  color: Colors.grey.shade900,
                                  shape: BoxShape.circle,
                                  border: Border.all(color: Colors.white24),
                                ),
                                child: const Center(
                                  child: Icon(Icons.control_point, color: Colors.white38, size: 48),
                                ),
                              ),
                            ),
                            Column(
                              mainAxisAlignment: MainAxisAlignment.center,
                              children: [
                                _keyButton('B', gamepadBits['B']!),
                                const SizedBox(height: 20),
                                _keyButton('A', gamepadBits['A']!),
                              ],
                            ),
                          ],
                        ),
                      ),
                      Padding(
                        padding: const EdgeInsets.only(bottom: 16),
                        child: Row(
                          mainAxisAlignment: MainAxisAlignment.center,
                          children: [
                            _keyButton('Select', gamepadBits['Select']!, size: 64),
                            const SizedBox(width: 24),
                            _keyButton('Start', gamepadBits['Start']!, size: 64),
                          ],
                        ),
                      ),
                    ],
                  );
                },
              ),
            ),
          ],
        ),
      ),
    );
  }
}

// ─────────────────────────── 经典固件升级 ───────────────────────────
class ClassicFirmwarePanel extends StatefulWidget {
  const ClassicFirmwarePanel({super.key, required this.controller});
  final DeviceController controller;

  @override
  State<ClassicFirmwarePanel> createState() => _ClassicFirmwarePanelState();
}

class _ClassicFirmwarePanelState extends State<ClassicFirmwarePanel> {
  String _name = '';
  int _size = 0;
  bool _picking = false;
  String _status = '';

  DeviceController get c => widget.controller;

  Future<void> _pick() async {
    if (_picking) return;
    setState(() {
      _picking = true;
      _status = '正在选择固件…';
    });
    try {
      final result = await c.gateway.call('pickClassicFirmware');
      if (!mounted) return;
      if (result is Map) {
        setState(() {
          _name = result['name']?.toString() ?? 'firmware.bin';
          _size = (result['size'] as num?)?.toInt() ?? 0;
          _status = '已选择 $_name（$_size 字节）';
        });
      } else {
        setState(() => _status = '已取消选择');
      }
    } catch (error) {
      if (mounted) setState(() => _status = '选择失败：${_friendlyError(error)}');
    } finally {
      if (mounted) setState(() => _picking = false);
    }
  }

  Future<void> _start() async {
    final ok = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('升级经典固件'),
        content: Text('将通过蓝牙把 $_name 写入设备。升级期间请保持 App 前台、不要断开连接或操作设备；写入完成后设备会自动重启。'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('取消')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('开始升级')),
        ],
      ),
    );
    if (ok != true) return;
    await c.command('startClassicOta');
    if (!mounted) return;
    setState(() => _status = c.errorMessage ?? c.snapshot.firmwareDownload.message);
  }

  Future<void> _cancel() async {
    await c.command('cancelClassicOta');
    if (!mounted) return;
    setState(() => _status = '已请求取消升级');
  }

  @override
  Widget build(BuildContext context) => AnimatedBuilder(
    animation: c,
    builder: (context, _) {
      final snapshot = c.snapshot;
      final download = snapshot.firmwareDownload;
      final active = download.phase == 'erasing' ||
          download.phase == 'uploading' ||
          download.phase == 'applying';
      final connected = snapshot.connected && !snapshot.settingsBusy;
      return Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text('经典固件升级（BLE OTA）', style: Theme.of(context).textTheme.titleLarge),
          const SizedBox(height: 8),
          const Text('通过蓝牙升级 FRAMEFILM / PRO / MAX 固件（0x10 擦除 → 0x11 写入 → 0x13 重启）。升级过程请保持连接，切勿断电。'),
          const SizedBox(height: 12),
          Wrap(
            spacing: 12,
            runSpacing: 12,
            children: [
              OutlinedButton.icon(
                onPressed: connected && !active && !_picking ? _pick : null,
                icon: const Icon(Icons.file_open_outlined),
                label: Text(_name.isEmpty ? '选择固件 .bin' : '重新选择固件'),
              ),
              FilledButton.icon(
                onPressed: connected && !active && _name.isNotEmpty ? _start : null,
                icon: const Icon(Icons.system_update_alt),
                label: const Text('开始升级'),
              ),
              if (download.canCancel)
                OutlinedButton.icon(
                  onPressed: _cancel,
                  icon: const Icon(Icons.cancel_outlined),
                  label: const Text('取消升级'),
                ),
            ],
          ),
          if (_name.isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(top: 8),
              child: Text('已选固件：$_name · ${(_size / 1024).toStringAsFixed(1)} KB'),
            ),
          if (_status.isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(top: 8),
              child: Text(_status, style: Theme.of(context).textTheme.bodySmall),
            ),
          if (active || download.phase == 'error' || download.phase == 'done' || download.phase == 'cancelled') ...[
            const SizedBox(height: 12),
            LinearProgressIndicator(value: active ? download.progress : null),
            const SizedBox(height: 6),
            Text(
              '${download.message}'
              '${download.total > 0 ? '（${download.received} / ${download.total} 字节）' : ''}',
              style: Theme.of(context).textTheme.bodySmall,
            ),
          ],
          if (!connected)
            const Padding(
              padding: EdgeInsets.only(top: 8),
              child: Text('连接经典设备后可升级固件。'),
            ),
        ],
      );
    },
  );
}

// ─────────────────────────── 游戏管理 ───────────────────────────
class GameManagerDialog extends StatefulWidget {
  const GameManagerDialog({super.key, required this.controller});
  final DeviceController controller;

  @override
  State<GameManagerDialog> createState() => _GameManagerDialogState();
}

class _GameManagerDialogState extends State<GameManagerDialog> {
  List<String> _games = [];
  bool _busy = false;
  String _status = '';

  DeviceController get c => widget.controller;

  @override
  void initState() {
    super.initState();
    unawaited(_refresh());
  }

  Future<void> _refresh() async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _status = '正在读取游戏列表…';
    });
    try {
      final list = await catalogList(c, dirGb);
      if (!mounted) return;
      setState(() {
        _games = list;
        _status = '共 ${list.length} 个游戏 · /sdcard/gb';
      });
    } catch (error) {
      if (mounted) setState(() => _status = '读取失败：${_friendlyError(error)}');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _delete(String name) async {
    if (_busy) return;
    final ok = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('删除游戏'),
        content: Text('从设备删除游戏 $name？删除后设备「游戏」里将不再显示该游戏。'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('取消')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('删除')),
        ],
      ),
    );
    if (ok != true) return;
    setState(() {
      _busy = true;
      _status = '正在删除 $name…';
    });
    try {
      await catalogDelete(c, dirGb, name);
      if (!mounted) return;
      setState(() {
        _games.remove(name);
        _status = '已删除 $name · 剩余 ${_games.length} 个';
      });
    } catch (error) {
      if (mounted) setState(() => _status = '删除失败：${_friendlyError(error)}');
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _upload() async {
    if (_busy) return;
    setState(() {
      _busy = true;
      _status = '正在选择 ROM…';
    });
    try {
      final result = await c.gateway.call('pickGameRom');
      if (!mounted) return;
      if (result is! Map) {
        setState(() {
          _busy = false;
          _status = '已取消选择';
        });
        return;
      }
      final name = result['name']?.toString() ?? 'game.gb';
      setState(() => _status = '正在上传 $name…');
      final before = c.snapshot.transfer;
      await c.gateway.call('uploadGameRom');
      if (!mounted) return;
      final done = Completer<void>();
      void check() {
        final t = c.snapshot.transfer;
        if (identical(t, before)) return;
        if (t.active) return;
        if (!done.isCompleted) done.complete();
      }
      c.addListener(check);
      try {
        check();
        await done.future.timeout(const Duration(minutes: 8));
      } finally {
        c.removeListener(check);
      }
      if (!mounted) return;
      final finalState = c.snapshot.transfer;
      setState(() => _status = finalState.success ? '已上传 $name' : '上传未完成：${finalState.message}');
      _busy = false;
      await _refresh();
    } catch (error) {
      if (mounted) {
        setState(() {
          _busy = false;
          _status = '上传失败：${_friendlyError(error)}';
        });
      }
    }
  }

  @override
  Widget build(BuildContext context) {
    return AlertDialog(
      title: const Text('游戏管理'),
      content: SizedBox(
        width: 420,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Wrap(
              spacing: 8,
              children: [
                OutlinedButton(
                  onPressed: _busy ? null : _refresh,
                  child: const Text('刷新'),
                ),
                OutlinedButton(
                  onPressed: _busy || !c.snapshot.connected ? null : _upload,
                  child: const Text('上传游戏'),
                ),
              ],
            ),
            const SizedBox(height: 8),
            Text(_status, style: Theme.of(context).textTheme.bodySmall),
            if (_busy) const LinearProgressIndicator(),
            const SizedBox(height: 8),
            ConstrainedBox(
              constraints: const BoxConstraints(maxHeight: 320),
              child: _games.isEmpty
                  ? const Padding(
                      padding: EdgeInsets.symmetric(vertical: 16),
                      child: Text('设备里还没有游戏，或尚未读取游戏列表。'),
                    )
                  : ListView(
                      shrinkWrap: true,
                      children: _games
                          .map(
                            (name) => ListTile(
                              dense: true,
                              contentPadding: EdgeInsets.zero,
                              title: Text(name),
                              subtitle: const Text('/sdcard/gb'),
                              trailing: OutlinedButton(
                                onPressed: _busy ? null : () => _delete(name),
                                child: const Text('删除'),
                              ),
                            ),
                          )
                          .toList(),
                    ),
            ),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('关闭'),
        ),
      ],
    );
  }
}
