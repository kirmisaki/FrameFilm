// 喔INK：用设备的 NFC 给华为 3.98" 无源四色墨水屏刷图。
//
// 交互与主 Film（照片转换）页一致：上传 → 算法/强度/对比度/饱和度 → 预览（可拖动/缩放/旋转）
// → 发送。区别只有两点：画布固定 552x768，且调色板只有四色（黑/白/黄/红）。
//
// 主机侧算、设备侧只转发：量化 / 2bpp 打包 / LZO / D3 分包都在 woink_codec.dart，
// 本页只负责选图、画布合成、预览与 BLE 0x70~0x74 会话（与 tools/ForFilm/js/woink.js 对齐）。

import 'dart:async';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import 'device_gateway.dart';
import 'frame_media.dart';
import 'frame_quick_page.dart';
import 'workbench_widgets.dart';
import 'woink_codec.dart';

class _WoinkError implements Exception {
  const _WoinkError(this.message);
  final String message;
  @override
  String toString() => message;
}

class _WoinkCancelled implements Exception {
  const _WoinkCancelled();
  @override
  String toString() => '操作已取消';
}

/// 让预览区的手势优先于外层 ListView 的滚动（与 Film 编辑页同一做法）。
class _WoinkScaleRecognizer extends ScaleGestureRecognizer {
  @override
  void addAllowedPointer(PointerDownEvent event) {
    super.addAllowedPointer(event);
    resolve(GestureDisposition.accepted);
  }
}

class _WoinkGestures extends StatelessWidget {
  const _WoinkGestures({
    super.key,
    required this.child,
    this.onScaleStart,
    this.onScaleUpdate,
  });
  final Widget child;
  final GestureScaleStartCallback? onScaleStart;
  final GestureScaleUpdateCallback? onScaleUpdate;
  @override
  Widget build(BuildContext context) => RawGestureDetector(
    behavior: HitTestBehavior.opaque,
    gestures: onScaleStart == null
        ? const {}
        : {
            _WoinkScaleRecognizer:
                GestureRecognizerFactoryWithHandlers<_WoinkScaleRecognizer>(
                  () => _WoinkScaleRecognizer(),
                  (recognizer) {
                    recognizer.onStart = onScaleStart;
                    recognizer.onUpdate = onScaleUpdate;
                  },
                ),
          },
    child: child,
  );
}

class WoinkPage extends StatefulWidget {
  const WoinkPage({super.key, required this.controller});

  final DeviceController controller;

  @override
  State<WoinkPage> createState() => _WoinkPageState();
}

class _WoinkPageState extends State<WoinkPage> {
  // 原始图片与画布几何（旋转 0/1、绘制缩放、拖动偏移），与网页端 drawSource 一致。
  ui.Image? _source;
  String _imageName = '';
  int _rot = 0;
  double _scale = 1;
  double _offX = 0;
  double _offY = 0;

  // 算法参数。
  WoinkDitherAlgorithm _algorithm = WoinkDitherAlgorithm.atkinsonEnhanced;
  WoinkPanelVariant _variant = WoinkPanelVariant.a1;
  bool _dither = true;
  double _strength = 1.0;
  double _contrast = 1.0;
  double _saturation = 1.0;

  // 量化结果与预览。
  Uint8List? _codes;
  ui.Image? _previewImage;
  int? _panelCrc;
  bool _previewDirty = false;
  bool _rendering = false;
  bool _renderQueued = false;
  int _revision = 0;
  Timer? _renderTimer;
  final List<Completer<void>> _renderWaiters = [];
  final List<ui.Image> _retired = [];

  // 手势状态。
  double _gestureScale = 1;
  double _gestureOffX = 0;
  double _gestureOffY = 0;
  Offset _gestureStart = Offset.zero;

  // 上传/刷屏状态。
  bool _picking = false;
  bool _busy = false;
  bool _cancelRequested = false;
  double _progress = 0;
  String _status = '准备传输...';
  String _deviceText = '请先在设备上进入「喔Ink」，并把墨水屏贴在设备的 NFC 区域';
  bool _deviceError = false;

  @override
  void initState() {
    super.initState();
    widget.controller.addListener(_onControllerChanged);
  }

  @override
  void didUpdateWidget(covariant WoinkPage oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.controller != widget.controller) {
      oldWidget.controller.removeListener(_onControllerChanged);
      widget.controller.addListener(_onControllerChanged);
      _onControllerChanged();
    }
  }

  @override
  void dispose() {
    widget.controller.removeListener(_onControllerChanged);
    _renderTimer?.cancel();
    _revision += 1;
    final images = <ui.Image>[
      if (_source != null) _source!,
      if (_previewImage != null) _previewImage!,
      ..._retired,
    ];
    _source = null;
    _previewImage = null;
    _retired.clear();
    if (_rendering) {
      // 正在进行的渲染可能还在引用这些图片，等 _runRender 收尾时统一释放。
      _retired.addAll(images);
    } else {
      for (final image in images) {
        image.dispose();
      }
    }
    super.dispose();
  }

  void _onControllerChanged() {
    if (!mounted) return;
    setState(() {});
  }

  void _retire(ui.Image? image) {
    if (image == null) return;
    if (_rendering) {
      _retired.add(image);
    } else {
      image.dispose();
    }
  }

  void _flushRetired() {
    if (_rendering || _retired.isEmpty) return;
    for (final image in _retired) {
      image.dispose();
    }
    _retired.clear();
  }

  String _errorText(Object error) {
    if (error is _WoinkError) return error.message;
    if (error is _WoinkCancelled) return '操作已取消';
    if (error is PlatformException) return error.message ?? error.code;
    final text = error.toString();
    const prefix = 'Exception: ';
    return text.startsWith(prefix) ? text.substring(prefix.length) : text;
  }

  void _showMessage(String message) {
    if (!mounted) return;
    final messenger = ScaffoldMessenger.maybeOf(context);
    if (messenger != null) {
      messenger.showSnackBar(SnackBar(content: Text(message)));
    }
  }

  void _throwIfCancelled() {
    if (_cancelRequested) throw const _WoinkCancelled();
  }

  Future<void> _sleep(int milliseconds) async {
    await Future<void>.delayed(Duration(milliseconds: milliseconds));
    _throwIfCancelled();
  }

  WoinkEncodeOptions _currentOptions() => WoinkEncodeOptions(
    algorithm: _algorithm,
    strength: _strength,
    contrast: _contrast,
    saturation: _saturation,
    dither: _dither,
    variant: _variant,
  );

  /* ================= 几何 / 渲染 ================= */

  void _fitImage({required bool resetOffset}) {
    final image = _source;
    if (image == null) return;
    final effW = _rot == 1 ? woinkHeight : woinkWidth;
    final effH = _rot == 1 ? woinkWidth : woinkHeight;
    var scale = math.min(effW / image.width, effH / image.height);
    if (!scale.isFinite || scale <= 0) scale = 1;
    _scale = scale;
    if (resetOffset) {
      _offX = 0;
      _offY = 0;
    }
  }

  Future<Uint8List> _renderSourceRgba() async {
    final image = _source;
    if (image == null) throw const _WoinkError('未选择图片');
    final recorder = ui.PictureRecorder();
    final canvas = Canvas(recorder);
    final canvasRect = Rect.fromLTWH(
      0,
      0,
      woinkWidth.toDouble(),
      woinkHeight.toDouble(),
    );
    canvas.drawRect(canvasRect, Paint()..color = const Color(0xffffffff));
    canvas.save();
    var effW = woinkWidth.toDouble();
    var effH = woinkHeight.toDouble();
    if (_rot == 1) {
      canvas.translate(0, woinkHeight.toDouble());
      canvas.rotate(-math.pi / 2);
      effW = woinkHeight.toDouble();
      effH = woinkWidth.toDouble();
    }
    final iw = image.width * _scale;
    final ih = image.height * _scale;
    final dx = (effW - iw) / 2 + _offX;
    final dy = (effH - ih) / 2 + _offY;
    final paint = Paint()
      ..filterQuality = FilterQuality.high
      ..isAntiAlias = true;
    canvas.drawImageRect(
      image,
      Rect.fromLTWH(0, 0, image.width.toDouble(), image.height.toDouble()),
      Rect.fromLTWH(dx, dy, iw, ih),
      paint,
    );
    canvas.restore();
    final picture = recorder.endRecording();
    ui.Image? rendered;
    try {
      rendered = await picture.toImage(woinkWidth, woinkHeight);
      final data = await rendered.toByteData(format: ui.ImageByteFormat.rawRgba);
      if (data == null) throw const _WoinkError('无法读取画布像素');
      return data.buffer.asUint8List(data.offsetInBytes, data.lengthInBytes);
    } finally {
      rendered?.dispose();
      picture.dispose();
    }
  }

  Future<ui.Image> _imageFromRgba(Uint8List rgba, int width, int height) async {
    final buffer = await ui.ImmutableBuffer.fromUint8List(rgba);
    final descriptor = ui.ImageDescriptor.raw(
      buffer,
      width: width,
      height: height,
      pixelFormat: ui.PixelFormat.rgba8888,
    );
    ui.Codec? codec;
    try {
      final loaded = await descriptor.instantiateCodec();
      codec = loaded;
      final frame = await loaded.getNextFrame();
      return frame.image;
    } finally {
      codec?.dispose();
      descriptor.dispose();
      buffer.dispose();
    }
  }

  void _requestRender({bool immediate = false}) {
    if (_source == null) return;
    _previewDirty = true;
    _revision += 1;
    _renderTimer?.cancel();
    _renderTimer = null;
    if (!immediate) {
      _renderTimer = Timer(const Duration(milliseconds: 120), () {
        _renderTimer = null;
        unawaited(_renderNow());
      });
      return;
    }
    unawaited(_renderNow());
  }

  Future<void> _renderNow() {
    if (!mounted || _source == null) return Future<void>.value();
    final waiter = Completer<void>();
    _renderWaiters.add(waiter);
    if (_rendering) {
      _renderQueued = true;
    } else {
      unawaited(_runRender());
    }
    return waiter.future;
  }

  Future<void> _waitForRender() {
    if (!_rendering) return Future<void>.value();
    final waiter = Completer<void>();
    _renderWaiters.add(waiter);
    return waiter.future;
  }

  Future<void> _runRender() async {
    _rendering = true;
    try {
      while (true) {
        _renderQueued = false;
        final revision = _revision;
        try {
          final rgba = await _renderSourceRgba();
          if (!mounted) return;
          if (revision != _revision) {
            if (!_renderQueued) break;
            continue;
          }
          final quantized = prepareWoinkImage(rgba, options: _currentOptions());
          final preview = await _imageFromRgba(
            quantized.previewRgba,
            woinkWidth,
            woinkHeight,
          );
          if (!mounted) {
            preview.dispose();
            return;
          }
          if (revision != _revision) {
            preview.dispose();
            if (!_renderQueued) break;
            continue;
          }
          final panelCrc = woinkCrc32(
            mapWoinkPanelType(packWoinkCodes(quantized.codes), _variant),
          );
          final oldPreview = _previewImage;
          setState(() {
            _codes = quantized.codes;
            _previewImage = preview;
            _panelCrc = panelCrc;
            _previewDirty = false;
          });
          _retire(oldPreview);
        } catch (error) {
          if (!mounted) return;
          if (revision == _revision) {
            setState(() {
              _deviceError = true;
              _deviceText = '预览生成失败：${_errorText(error)}';
            });
          }
          if (!_renderQueued) break;
          continue;
        }
        if (!_renderQueued || !mounted || _source == null) break;
      }
    } finally {
      _rendering = false;
      _flushRetired();
      final waiters = List<Completer<void>>.of(_renderWaiters);
      _renderWaiters.clear();
      for (final waiter in waiters) {
        if (!waiter.isCompleted) waiter.complete();
      }
    }
  }

  /* ================= 交互 ================= */

  Future<void> _pickImage() async {
    if (_picking || _busy) return;
    setState(() => _picking = true);
    try {
      final photos = await pickFramePhotos(multiple: false);
      if (!mounted) return;
      if (photos.isEmpty) {
        setState(() {
          _picking = false;
          _deviceError = false;
          _deviceText = '已取消选择';
        });
        return;
      }
      final FramePhoto photo = photos.first;
      ui.Codec? codec;
      ui.Image? image;
      try {
        final loaded = await ui.instantiateImageCodec(photo.bytes);
        codec = loaded;
        final frame = await loaded.getNextFrame();
        image = frame.image;
      } finally {
        codec?.dispose();
      }
      if (!mounted) {
        image?.dispose();
        return;
      }
      final previousSource = _source;
      final previousPreview = _previewImage;
      setState(() {
        _source = image;
        _previewImage = null;
        _imageName = photo.name;
        _rot = 0;
        _fitImage(resetOffset: true);
        _codes = null;
        _panelCrc = null;
        _deviceText = '图片已就绪，确认效果后点「发送到墨水屏」';
        _deviceError = false;
        _status = '准备传输...';
        _progress = 0;
        _picking = false;
      });
      _retire(previousSource);
      _retire(previousPreview);
      _requestRender(immediate: true);
    } catch (_) {
      if (!mounted) return;
      final oldSource = _source;
      final oldPreview = _previewImage;
      _renderTimer?.cancel();
      _renderTimer = null;
      _revision += 1;
      _renderQueued = false;
      _previewDirty = false;
      setState(() {
        _picking = false;
        _source = null;
        _previewImage = null;
        _codes = null;
        _panelCrc = null;
        _deviceError = true;
        _deviceText = '图片解析失败，请选择有效的图片文件';
      });
      _retire(oldSource);
      _retire(oldPreview);
      _flushRetired();
      _showMessage('图片解析失败，请选择有效的图片文件');
    }
  }

  void _resetAll() {
    if (_busy || _picking) return;
    _renderTimer?.cancel();
    _renderTimer = null;
    _revision += 1;
    _renderQueued = false;
    _previewDirty = false;
    final oldSource = _source;
    final oldPreview = _previewImage;
    setState(() {
      _source = null;
      _previewImage = null;
      _imageName = '';
      _rot = 0;
      _scale = 1;
      _offX = 0;
      _offY = 0;
      _dither = true;
      _codes = null;
      _panelCrc = null;
      _deviceText = '请先在设备上进入「喔Ink」，并把墨水屏贴在设备的 NFC 区域';
      _deviceError = false;
      _status = '准备传输...';
      _progress = 0;
    });
    _retire(oldSource);
    _retire(oldPreview);
    _flushRetired();
  }

  void _rotate() {
    if (_source == null || _busy) return;
    setState(() {
      _rot = (_rot + 1) % 2;
      _fitImage(resetOffset: true);
    });
    _requestRender(immediate: true);
  }

  void _resetZoom() {
    if (_source == null || _busy) return;
    setState(() => _fitImage(resetOffset: true));
    _requestRender(immediate: true);
  }

  void _zoomAt(double factor, double px, double py) {
    final image = _source;
    if (image == null) return;
    final next = (_scale * factor).clamp(0.05, 10.0).toDouble();
    if (next == _scale) return;
    setState(() {
      _offX += px * (image.width * next - image.width * _scale);
      _offY += py * (image.height * next - image.height * _scale);
      _scale = next;
    });
    _requestRender(immediate: true);
  }

  void _zoomBy(double factor) => _zoomAt(factor, 0.5, 0.5);

  void _onScaleStart(ScaleStartDetails details) {
    _gestureScale = _scale;
    _gestureOffX = _offX;
    _gestureOffY = _offY;
    _gestureStart = details.localFocalPoint;
  }

  void _onScaleUpdate(
    ScaleUpdateDetails details,
    double boxWidth,
    double boxHeight,
  ) {
    final image = _source;
    if (image == null || boxWidth <= 0 || boxHeight <= 0) return;
    if (details.pointerCount >= 2) {
      final next = (_gestureScale * details.scale).clamp(0.05, 10.0).toDouble();
      final cx = (details.localFocalPoint.dx / boxWidth)
          .clamp(0.0, 1.0)
          .toDouble();
      final cy = (details.localFocalPoint.dy / boxHeight)
          .clamp(0.0, 1.0)
          .toDouble();
      setState(() {
        _offX =
            _gestureOffX +
            cx * (image.width * next - image.width * _gestureScale);
        _offY =
            _gestureOffY +
            cy * (image.height * next - image.height * _gestureScale);
        _scale = next;
      });
    } else {
      final k = woinkWidth / boxWidth;
      final dx = (details.localFocalPoint.dx - _gestureStart.dx) * k;
      final dy = (details.localFocalPoint.dy - _gestureStart.dy) * k;
      setState(() {
        if (_rot == 1) {
          _offX = _gestureOffX - dy;
          _offY = _gestureOffY + dx;
        } else {
          _offX = _gestureOffX + dx;
          _offY = _gestureOffY + dy;
        }
      });
    }
    _requestRender(immediate: true);
  }

  void _setAlgorithm(WoinkDitherAlgorithm value) {
    if (_busy || _algorithm == value) return;
    setState(() => _algorithm = value);
    _requestRender();
  }

  void _updateVariant(WoinkPanelVariant value) {
    if (_busy) return;
    int? crc;
    final codes = _codes;
    if (codes != null) {
      crc = woinkCrc32(mapWoinkPanelType(packWoinkCodes(codes), value));
    }
    setState(() {
      _variant = value;
      _panelCrc = crc;
      if (!_busy) {
        _deviceText = '屏幕版本已切换为 ${value.shortName}（刷出来上下颠倒就换另一版）';
        _deviceError = false;
      }
    });
  }

  void _toggleDither() {
    if (_busy) return;
    setState(() => _dither = !_dither);
    _requestRender();
  }

  void _setStrength(double value) {
    if (_busy) return;
    setState(() => _strength = value);
    _requestRender();
  }

  void _setContrast(double value) {
    if (_busy) return;
    setState(() => _contrast = value);
    _requestRender();
  }

  void _setSaturation(double value) {
    if (_busy) return;
    setState(() => _saturation = value);
    _requestRender();
  }

  /* ================= BLE 上传 ================= */

  void _setTransfer(String message, double progress) {
    if (!mounted) return;
    setState(() {
      _status = message;
      _progress = progress.clamp(0.0, 100.0).toDouble();
    });
  }

  void _setDeviceText(String text, {bool error = false}) {
    if (!mounted) return;
    setState(() {
      _deviceText = text;
      _deviceError = error;
    });
  }

  void _cancelUpload() {
    if (!_busy || _cancelRequested) return;
    setState(() {
      _cancelRequested = true;
      _status = '正在取消…';
    });
  }

  bool _hasNfcCapability(Uint8List? caps) => woinkHasNfcCapability(caps);

  /// 轮询 0x73，直到屏幕被检测到（或失败）。
  Future<void> _waitDetected(DeviceController controller) async {
    final deadline = DateTime.now().add(const Duration(seconds: 120));
    while (DateTime.now().isBefore(deadline)) {
      _throwIfCancelled();
      final st = await controller.bleRequest(woinkChStatus, timeoutMs: 4000);
      _throwIfCancelled();
      final state = st.isNotEmpty ? st[0] : 0;
      if (state >= woinkStateDetected && state != woinkStateError) {
        return;
      }
      if (state == woinkStateError) {
        throw const _WoinkError('设备报告屏幕异常，请重新贴屏');
      }
      _setDeviceText('等待设备检测墨水屏…（把屏幕贴在设备的 NFC 区域）');
      _setTransfer('等待设备检测屏幕…', 0);
      await _sleep(1500);
    }
    throw const _WoinkError('设备一直没有检测到墨水屏，请确认屏幕贴在 NFC 区域');
  }

  /// 轮询 0x73，直到刷屏结束。
  Future<void> _pollFlashing(DeviceController controller) async {
    final deadline = DateTime.now().add(const Duration(seconds: 180));
    var idle = 0;
    while (DateTime.now().isBefore(deadline)) {
      _throwIfCancelled();
      final st = await controller.bleRequest(woinkChStatus, timeoutMs: 5000);
      _throwIfCancelled();
      if (st.length < 3) {
        throw const _WoinkError('设备状态查询无响应');
      }
      final state = st[0];
      final progress = st[1];
      final error = st[2];
      if (state == woinkStateDone) {
        _setTransfer('刷新完成', 100);
        _setDeviceText('墨水屏已刷新完成，可继续调整后再次发送');
        return;
      }
      if (state == woinkStateError) {
        const reasons = [
          '',
          '屏幕不在线，请重新贴屏',
          '图片数据无效',
          '内存不足',
          '已取消',
          '屏幕未应答，请重新贴屏',
        ];
        final reason = error >= 0 &&
                error < reasons.length &&
                reasons[error].isNotEmpty
            ? reasons[error]
            : '刷屏失败';
        throw _WoinkError(reason);
      }
      if (state == woinkStateFlashing) {
        idle = 0;
        _setTransfer('正在刷新屏幕 $progress%', 90 + progress * 0.1);
        _setDeviceText('正在刷新屏幕，请保持屏幕贴在 NFC 区域');
      } else if (state == woinkStateReceiving) {
        // 设备可能正在重新检测屏幕（会话被释放后需要重新上电）。
        idle = 0;
        _setTransfer('设备正在重新检测屏幕…', 90);
        _setDeviceText('设备正在检测屏幕，请保持屏幕贴在 NFC 区域');
      } else {
        idle += 1;
        if (idle >= 6) {
          throw const _WoinkError('设备已停止刷屏（屏幕可能被移开）');
        }
      }
      await _sleep(1000);
    }
    throw const _WoinkError('刷屏超时，请重试');
  }

  Future<void> _startUpload() async {
    if (_busy) return;
    final controller = widget.controller;
    if (!controller.snapshot.connected) {
      _showMessage('请先连接设备');
      return;
    }
    if (!controller.snapshot.woinkSupported) {
      _showMessage('当前设备不支持喔INK（需 n16r8 通行证版且 NFC 能力）');
      return;
    }
    if (_source == null) {
      _showMessage('请先上传图片');
      return;
    }

    final variant = _variant;
    setState(() {
      _busy = true;
      _cancelRequested = false;
      _progress = 0;
      _deviceError = false;
      _status = '正在准备刷屏数据…';
      _deviceText = '正在准备刷屏数据…';
    });

    try {
      // 参数刚改过、预览还在去抖窗口里：先按最新参数重算一次，避免发出去的是旧图。
      _renderTimer?.cancel();
      _renderTimer = null;
      if (_previewDirty) {
        await _renderNow();
      } else if (_rendering) {
        await _waitForRender();
      }
      _throwIfCancelled();
      if (!mounted) return;
      if (_previewDirty || _codes == null) {
        final message = _codes == null ? '请先上传图片' : '预览生成失败，请重试';
        _setTransfer('失败：$message', 0);
        _setDeviceText('刷屏失败：$message', error: true);
        _showMessage(message);
        return;
      }
      final codes = _codes!;

      // 打包要跑 53 块 LZO，先让提示画出来再做（否则界面会僵住几百毫秒）。
      _setTransfer('正在打包刷屏数据…', 0);
      await Future<void>.delayed(const Duration(milliseconds: 30));
      _throwIfCancelled();
      final payload = buildWoinkPayload(codes, variant: variant);
      final blob = payload.blob;
      final blobCrc = payload.crc32;
      final crcHex = blobCrc.toRadixString(16).toUpperCase().padLeft(8, '0');
      _setDeviceText(
        '数据已打包（${(blob.length / 1024).toStringAsFixed(1)} KB · ${variant.shortName}）',
      );

      // 再次查询 0x59 能力位，确认当前固件带 NFC 能力。
      Uint8List? caps;
      try {
        caps = await controller.bleRequest(woinkChCapabilities, timeoutMs: 2500);
      } catch (_) {
        caps = null;
      }
      _throwIfCancelled();
      if (!_hasNfcCapability(caps)) {
        throw const _WoinkError('此设备不是 NFC 版固件，不支持喔Ink');
      }

      await _waitDetected(controller);

      // BEGIN：总长 + CRC（均为 32 位大端）。
      final begin = Uint8List(8);
      final beginView = ByteData.sublistView(begin);
      beginView.setUint32(0, blob.length, Endian.big);
      beginView.setUint32(4, blobCrc, Endian.big);
      final beginResp = await controller.bleRequest(
        woinkChBegin,
        payload: begin,
        timeoutMs: 8000,
      );
      _throwIfCancelled();
      if (beginResp.isEmpty || beginResp[0] != 0) {
        final code = beginResp.isEmpty ? -1 : beginResp[0];
        throw _WoinkError('设备拒绝接收（${woinkStatusName(code)}）');
      }

      // DATA：4 字节大端偏移 + 最多 176 字节数据；无回包写入，按本地偏移顺序推进。
      var cursor = 0;
      var rejectGuard = 0;
      _setDeviceText(
        '正在传输图片… · ${variant.shortName} · CRC $crcHex',
      );
      while (cursor < blob.length) {
        _throwIfCancelled();
        final end = math.min(cursor + woinkBleChunk, blob.length);
        final chunk = Uint8List(4 + (end - cursor));
        ByteData.sublistView(chunk).setUint32(0, cursor, Endian.big);
        chunk.setRange(4, chunk.length, blob, cursor);
        final resp = await controller.bleRequest(
          woinkChData,
          payload: chunk,
          timeoutMs: 8000,
        );
        _throwIfCancelled();
        if (resp.length < 5) {
          throw const _WoinkError('设备未确认数据包');
        }
        final received = ByteData.sublistView(resp).getUint32(1, Endian.big);
        if (resp[0] != 0) {
          if (++rejectGuard > 20) {
            throw _WoinkError('设备持续拒收数据（${woinkStatusName(resp[0])}）');
          }
        } else {
          rejectGuard = 0;
        }
        if (received > blob.length) {
          throw const _WoinkError('设备返回的偏移非法');
        }
        cursor = received;
        final value = cursor * 90 / blob.length;
        _setTransfer('传输中 ${value.round()}%', value);
      }

      // COMMIT：设备开始刷屏。
      final commit = await controller.bleRequest(
        woinkChCommit,
        timeoutMs: 8000,
      );
      _throwIfCancelled();
      if (commit.isEmpty || commit[0] != 0) {
        final code = commit.isEmpty ? -1 : commit[0];
        throw _WoinkError('设备未受理刷屏（${woinkStatusName(code)}）');
      }
      _setTransfer('正在刷新屏幕…', 90);
      _setDeviceText('正在刷新屏幕，请保持屏幕贴在 NFC 区域');
      await _pollFlashing(controller);
      _showMessage('墨水屏已刷新');
    } catch (error) {
      if (!mounted) return;
      final cancelled = _cancelRequested || error is _WoinkCancelled;
      if (cancelled) {
        // 用户主动取消：不算失败，也不弹错误提示。
        _setTransfer('已取消', 0);
        _setDeviceText('已取消本次发送，可以重新点「发送到墨水屏」');
      } else {
        final message = _errorText(error);
        _setTransfer('失败：$message', 0);
        _setDeviceText('刷屏失败：$message', error: true);
        _showMessage('刷屏失败: $message');
      }
      // 无论取消还是异常，都让设备尽快释放会话，射频回到检测状态。
      if (controller.snapshot.connected) {
        try {
          await controller.bleRequest(woinkChAbort, timeoutMs: 3000);
        } catch (error) {
          // 忽略中止失败：连接已断开或设备已自行释放。
          debugPrint('喔Ink 中止请求失败：$error');
        }
      }
    } finally {
      if (mounted) {
        setState(() {
          _busy = false;
          _cancelRequested = false;
        });
      }
    }
  }

  /* ================= UI ================= */

  String _variantHint() {
    final base = _variant == WoinkPanelVariant.a0
        ? '当前：A0 —— 上下翻转 + 中心向外交错（实机标定）'
        : '当前：A1 —— 直通排布';
    final crc = _panelCrc;
    if (crc == null) return base;
    final hex = crc.toRadixString(16).toUpperCase().padLeft(8, '0');
    return '$base · 点阵 CRC $hex';
  }

  Widget _section(String title, List<Widget> children) => WorkbenchPanel(
    padding: EdgeInsets.zero,
    child: Padding(
      padding: const EdgeInsets.all(20),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(title, style: Theme.of(context).textTheme.titleLarge),
          const SizedBox(height: 16),
          ...children,
        ],
      ),
    ),
  );

  Widget _slider(
    String title,
    double value,
    double min,
    double max,
    int divisions,
    ValueChanged<double>? onChanged,
  ) {
    final safe = value.clamp(min, max).toDouble();
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text('$title  ${safe.toStringAsFixed(1)}'),
        Slider(
          value: safe,
          min: min,
          max: max,
          divisions: divisions,
          label: safe.toStringAsFixed(1),
          onChanged: onChanged,
        ),
      ],
    );
  }

  Widget _notice(IconData icon, String title, String detail) => WorkbenchPanel(
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Icon(icon, size: 24),
            const SizedBox(width: 10),
            Expanded(
              child: Text(title, style: Theme.of(context).textTheme.titleLarge),
            ),
          ],
        ),
        const SizedBox(height: 12),
        Text(detail, style: Theme.of(context).textTheme.bodyMedium),
      ],
    ),
  );

  Widget _buildPreview(BuildContext context, bool busy, ColorScheme scheme) {
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Center(
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 480),
            child: AspectRatio(
              aspectRatio: woinkWidth / woinkHeight,
              child: LayoutBuilder(
                builder: (context, constraints) {
                  final boxWidth = constraints.maxWidth;
                  final boxHeight = constraints.maxHeight.isFinite
                      ? constraints.maxHeight
                      : boxWidth * woinkHeight / woinkWidth;
                  return Listener(
                    onPointerSignal: (event) {
                      if (event is PointerScrollEvent &&
                          _source != null &&
                          !busy) {
                        GestureBinding.instance.pointerSignalResolver.register(
                          event,
                          (signal) {
                            if (!mounted || _source == null || _busy) return;
                            final px = (event.localPosition.dx / boxWidth)
                                .clamp(0.0, 1.0)
                                .toDouble();
                            final py = (event.localPosition.dy / boxHeight)
                                .clamp(0.0, 1.0)
                                .toDouble();
                            _zoomAt(
                              event.scrollDelta.dy > 0 ? 0.9 : 1.1,
                              px,
                              py,
                            );
                          },
                        );
                      }
                    },
                    child: _WoinkGestures(
                      key: const ValueKey('woink-gestures'),
                      onScaleStart: _source == null || busy
                          ? null
                          : _onScaleStart,
                      onScaleUpdate: _source == null || busy
                          ? null
                          : (details) => _onScaleUpdate(
                              details,
                              boxWidth,
                              boxHeight,
                            ),
                      child: SizedBox.expand(
                        child: DecoratedBox(
                          decoration: BoxDecoration(
                            color: Colors.white,
                            border: Border.all(color: scheme.outline),
                          ),
                          child: _previewImage == null
                              ? Center(
                                  child: _source == null
                                      ? const Icon(
                                          Icons.image_outlined,
                                          color: Colors.black38,
                                          size: 48,
                                        )
                                      : const SizedBox(
                                          width: 28,
                                          height: 28,
                                          child: CircularProgressIndicator(
                                            strokeWidth: 2,
                                          ),
                                        ),
                                )
                              : RawImage(
                                  key: const ValueKey('woink-preview'),
                                  image: _previewImage,
                                  fit: BoxFit.contain,
                                  filterQuality: FilterQuality.low,
                                ),
                        ),
                      ),
                    ),
                  );
                },
              ),
            ),
          ),
        ),
        const SizedBox(height: 12),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          crossAxisAlignment: WrapCrossAlignment.center,
          children: [
            IconButton(
              tooltip: '缩小',
              onPressed: _source == null || busy
                  ? null
                  : () => _zoomBy(0.9),
              icon: const Icon(Icons.zoom_out),
            ),
            Text('缩放 ${_scale.toStringAsFixed(2)}×'),
            IconButton(
              tooltip: '放大',
              onPressed: _source == null || busy
                  ? null
                  : () => _zoomBy(1.1),
              icon: const Icon(Icons.zoom_in),
            ),
            TextButton(
              key: const ValueKey('woink-reset-zoom'),
              onPressed: _source == null || busy ? null : _resetZoom,
              child: const Text('重置缩放'),
            ),
          ],
        ),
        const Text('双指缩放调整图片大小，拖动调整位置'),
      ],
    );
  }

  @override
  Widget build(BuildContext context) {
    final snapshot = widget.controller.snapshot;
    if (!snapshot.connected) {
      return _notice(
        Icons.bluetooth_disabled,
        '请先连接设备',
        '连接 Ark 后可使用喔INK 给华为 3.98" 无源四色墨水屏刷图。',
      );
    }
    if (!snapshot.woinkSupported) {
      return _notice(
        Icons.nfc,
        '当前设备不支持喔INK',
        '需 n16r8 通行证版且 NFC 能力（n4r2 或经典固件不支持）。',
      );
    }

    final theme = Theme.of(context);
    final scheme = theme.colorScheme;
    final busy = _busy;

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        _section('上传与算法', [
          Wrap(
            spacing: 12,
            runSpacing: 8,
            crossAxisAlignment: WrapCrossAlignment.center,
            children: [
              FilledButton.icon(
                key: const ValueKey('woink-upload-btn'),
                onPressed: _picking || busy ? null : _pickImage,
                icon: const Icon(Icons.add_photo_alternate_outlined),
                label: const Text('上传图像'),
              ),
              const Text('支持各种常见图片格式，自动按 552×768 居中适配'),
            ],
          ),
          if (_imageName.isNotEmpty) ...[
            const SizedBox(height: 8),
            Text('当前图片：$_imageName', style: theme.textTheme.bodySmall),
          ],
          const SizedBox(height: 16),
          DropdownButtonFormField<WoinkDitherAlgorithm>(
            key: ValueKey('woink-dither-type-${_algorithm.wireName}'),
            initialValue: _algorithm,
            isExpanded: true,
            decoration: const InputDecoration(labelText: '抖动算法'),
            items: WoinkDitherAlgorithm.values
                .map(
                  (item) => DropdownMenuItem(
                    value: item,
                    child: Text(item.label),
                  ),
                )
                .toList(),
            onChanged: busy
                ? null
                : (value) {
                    if (value != null) _setAlgorithm(value);
                  },
          ),
          const SizedBox(height: 6),
          const Text('华为 3.98 寸无源四色屏：黑 / 白 / 黄 / 红'),
          const SizedBox(height: 12),
          DropdownButtonFormField<WoinkPanelVariant>(
            key: ValueKey('woink-variant-${_variant.wireName}'),
            initialValue: _variant,
            isExpanded: true,
            decoration: const InputDecoration(labelText: '屏幕版本'),
            items: WoinkPanelVariant.values
                .map(
                  (item) => DropdownMenuItem(
                    value: item,
                    child: Text(item.label),
                  ),
                )
                .toList(),
            onChanged: busy
                ? null
                : (value) {
                    if (value != null) _updateVariant(value);
                  },
          ),
          const SizedBox(height: 6),
          Text(_variantHint()),
          const SizedBox(height: 12),
          _slider(
            '抖动强度',
            _strength,
            0,
            5,
            50,
            busy ? null : _setStrength,
          ),
          _slider(
            '对比度',
            _contrast,
            0.5,
            2,
            15,
            busy ? null : _setContrast,
          ),
          _slider(
            '饱和度',
            _saturation,
            0,
            3,
            30,
            busy ? null : _setSaturation,
          ),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              OutlinedButton(
                key: const ValueKey('woink-toggle-dither'),
                onPressed: busy ? null : _toggleDither,
                child: Text(_dither ? '禁用抖动' : '启用抖动'),
              ),
              OutlinedButton.icon(
                key: const ValueKey('woink-rotate-btn'),
                onPressed: busy || _source == null ? null : _rotate,
                icon: const Icon(Icons.rotate_right, size: 18),
                label: const Text('旋转90度'),
              ),
              TextButton(
                key: const ValueKey('woink-reset-btn'),
                onPressed: busy || _picking ? null : _resetAll,
                child: const Text('重置'),
              ),
            ],
          ),
          const SizedBox(height: 8),
          const Text('可拖动、双指或滚轮缩放调整构图。'),
        ]),
        const SizedBox(height: 16),
        _section('预览', [_buildPreview(context, busy, scheme)]),
        const SizedBox(height: 16),
        _section('输出', [
          Text(
            _deviceText,
            key: const ValueKey('woink-device-state'),
            style: theme.textTheme.bodyMedium?.copyWith(
              color: _deviceError ? scheme.error : scheme.onSurfaceVariant,
            ),
          ),
          const SizedBox(height: 12),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [
              FilledButton.icon(
                key: const ValueKey('woink-send-btn'),
                onPressed: busy || _codes == null ? null : _startUpload,
                icon: const Icon(Icons.send_outlined),
                label: const Text('发送到墨水屏'),
              ),
              if (busy)
                OutlinedButton.icon(
                  key: const ValueKey('woink-cancel-btn'),
                  onPressed: _cancelRequested ? null : _cancelUpload,
                  icon: const Icon(Icons.cancel_outlined),
                  label: Text(_cancelRequested ? '正在取消…' : '取消'),
                ),
            ],
          ),
          const SizedBox(height: 12),
          LinearProgressIndicator(value: _progress / 100),
          const SizedBox(height: 6),
          Row(
            children: [
              Expanded(child: Text(_status)),
              Text('${_progress.round()}%'),
            ],
          ),
        ]),
      ],
    );
  }
}
