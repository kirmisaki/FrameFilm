// 喔INK（华为 3.98" 无源四色墨水屏）主机侧编解码。
//
// 移植自 tools/ForFilm/js/woink.js，必须保持与网页端逐位一致：
//   552x768 四色量化 → 2bpp 列优先反向打包 → 屏幕版本列映射
//   → 每 2000 字节 LZO1X 压缩 → 每 250 字节切 D3 子包 → 拼成 BLE 整块 blob。
//
// 本文件为纯 Dart（仅依赖 dart:math / dart:typed_data），不依赖 Flutter UI，
// 方便单独做单元测试；页面层的图片解码与画布合成在 woink_page.dart。

import 'dart:math' as math;
import 'dart:typed_data';

const int woinkWidth = 552;
const int woinkHeight = 768;
const int woinkBlockSize = 2000; // D3 压缩分块（固定值，改了这个屏幕解不开）
const int woinkChunkSize = 250; // 应用层子包（固定值）
const int woinkBleChunk = 176; // 单次 BLE DATA 负载上限（4 字节偏移 + 176 = 180）

const int woinkChBegin = 0x70;
const int woinkChData = 0x71;
const int woinkChCommit = 0x72;
const int woinkChStatus = 0x73;
const int woinkChAbort = 0x74;
const int woinkChCapabilities = 0x59;

const int woinkStateScan = 0;
const int woinkStateDetected = 1;
const int woinkStateReceiving = 2;
const int woinkStateFlashing = 3;
const int woinkStateDone = 4;
const int woinkStateError = 5;

/// 华为四色屏调色板：色码即 2bpp 值（0 黑 / 1 白 / 2 黄 / 3 红）。
class WoinkPaletteEntry {
  const WoinkPaletteEntry(this.r, this.g, this.b, this.code);
  final int r;
  final int g;
  final int b;
  final int code;
}

const List<WoinkPaletteEntry> woinkPalette = [
  WoinkPaletteEntry(0, 0, 0, 0),
  WoinkPaletteEntry(255, 255, 255, 1),
  WoinkPaletteEntry(245, 205, 0, 2),
  WoinkPaletteEntry(200, 0, 0, 3),
];

final Float64List _paletteMetric = Float64List.fromList([
  0.0,
  0.0,
  0.0,
  255.0,
  255.0,
  255.0,
  245.0,
  205.0,
  0.0,
  200.0,
  0.0,
  0.0,
]);

/// 抖动算法（wireName 与网页端 `<option value>` 一致）。
enum WoinkDitherAlgorithm {
  atkinsonEnhanced('atkinsonEnhanced', 'Atkinson 增强（四色）'),
  floydSteinberg('floydSteinberg', 'Floyd-Steinberg'),
  atkinson('atkinson', 'Atkinson'),
  stucki('stucki', 'Stucki'),
  bayer('bayer', 'Bayer 4×4 有序抖动'),
  nearest('nearest', '最近色（不抖动）');

  const WoinkDitherAlgorithm(this.wireName, this.label);
  final String wireName;
  final String label;

  static WoinkDitherAlgorithm fromWireName(String value) =>
      WoinkDitherAlgorithm.values.firstWhere(
        (item) => item.wireName == value,
        orElse: () => WoinkDitherAlgorithm.atkinsonEnhanced,
      );
}

/// 屏幕版本：两版屏的像素排布方向相反，默认 A1（当前验证可用的那版）。
enum WoinkPanelVariant {
  a1('a1', 'A1', 'A1（直通）'),
  a0('a0', 'A0', 'A0（上下翻转 + 中心向外交错）');

  const WoinkPanelVariant(this.wireName, this.shortName, this.label);
  final String wireName;
  final String shortName;
  final String label;

  static WoinkPanelVariant fromWireName(String value) =>
      value == 'a0' ? WoinkPanelVariant.a0 : WoinkPanelVariant.a1;
}

class WoinkEncodeOptions {
  const WoinkEncodeOptions({
    this.algorithm = WoinkDitherAlgorithm.atkinsonEnhanced,
    this.strength = 1.0,
    this.contrast = 1.0,
    this.saturation = 1.0,
    this.dither = true,
    this.variant = WoinkPanelVariant.a1,
  });

  final WoinkDitherAlgorithm algorithm;
  final double strength;
  final double contrast;
  final double saturation;
  final bool dither;
  final WoinkPanelVariant variant;
}

/// 量化结果：四色码（每像素 1 字节，0..3）与对应的四色预览 RGBA。
class WoinkQuantized {
  const WoinkQuantized({
    required this.width,
    required this.height,
    required this.codes,
    required this.previewRgba,
  });

  final int width;
  final int height;
  final Uint8List codes;
  final Uint8List previewRgba;
}

/// 发送载荷：已做屏幕版本映射的 2bpp 点阵、D3 整块 blob 与其 CRC-32。
class WoinkPayload {
  const WoinkPayload({
    required this.width,
    required this.height,
    required this.variant,
    required this.packed,
    required this.blob,
    required this.crc32,
  });

  final int width;
  final int height;
  final WoinkPanelVariant variant;
  final Uint8List packed;
  final Uint8List blob;
  final int crc32;
}

/// 一步到位的转换结果（供单元测试与外部调用）。
class WoinkEncodeResult {
  const WoinkEncodeResult({
    required this.width,
    required this.height,
    required this.variant,
    required this.codes,
    required this.previewRgba,
    required this.packed,
    required this.blob,
    required this.crc32,
  });

  final int width;
  final int height;
  final WoinkPanelVariant variant;
  final Uint8List codes;
  final Uint8List previewRgba;
  final Uint8List packed;
  final Uint8List blob;
  final int crc32;
}

void _checkRgba(Uint8List rgba, int width, int height) {
  if (width <= 0 || height <= 0) {
    throw ArgumentError('图片尺寸无效：${width}x$height');
  }
  if (height % 4 != 0) {
    throw ArgumentError('高度必须是 4 的倍数：$height');
  }
  if (rgba.length != width * height * 4) {
    throw ArgumentError(
      'RGBA 长度不匹配：期望 ${width * height * 4}，实际 ${rgba.length}',
    );
  }
}

/// Uint8ClampedArray 的赋值规则：四舍六入、恰好 .5 时取偶数。
int _clampToByte(double value) {
  if (value <= 0) return 0;
  if (value >= 255) return 255;
  final n = value.floor();
  final fraction = value - n;
  return fraction > 0.5 || (fraction == 0.5 && n.isOdd) ? n + 1 : n;
}

double _clamp8(double value) =>
    value < 0 ? 0.0 : (value > 255 ? 255.0 : value);

double _jsTrunc(double value) => value.truncateToDouble();

/// 与网页端一致的顺序：先对比度，再饱和度（就地修改 RGBA）。
void applyWoinkToneAdjustments(
  Uint8List rgba, {
  double contrast = 1.0,
  double saturation = 1.0,
}) {
  for (var i = 0; i < rgba.length; i += 4) {
    for (var c = 0; c < 3; c++) {
      final value = (rgba[i + c] - 128) * contrast + 128;
      rgba[i + c] = _clampToByte(value);
    }
    final r = rgba[i].toDouble();
    final g = rgba[i + 1].toDouble();
    final b = rgba[i + 2].toDouble();
    final gray = 0.299 * r + 0.587 * g + 0.114 * b;
    rgba[i] = _clampToByte(gray + (r - gray) * saturation);
    rgba[i + 1] = _clampToByte(gray + (g - gray) * saturation);
    rgba[i + 2] = _clampToByte(gray + (b - gray) * saturation);
  }
}

int _nearestIndex(double r, double g, double b) {
  var best = 0;
  var bestDistance = double.maxFinite;
  var index = 0;
  for (var offset = 0; offset < _paletteMetric.length; offset += 3) {
    final dr = r - _paletteMetric[offset];
    final dg = g - _paletteMetric[offset + 1];
    final db = b - _paletteMetric[offset + 2];
    final distance = dr * dr + dg * dg + db * db;
    if (distance < bestDistance) {
      bestDistance = distance;
      best = index;
    }
    index += 1;
  }
  return best;
}

class _DiffusionTap {
  const _DiffusionTap(this.dx, this.dy, this.weight);
  final int dx;
  final int dy;
  final double weight;
}

const List<_DiffusionTap> _floydSteinbergRule = [
  _DiffusionTap(1, 0, 7 / 16),
  _DiffusionTap(-1, 1, 3 / 16),
  _DiffusionTap(0, 1, 5 / 16),
  _DiffusionTap(1, 1, 1 / 16),
];

const List<_DiffusionTap> _atkinsonRule = [
  _DiffusionTap(1, 0, 1 / 8),
  _DiffusionTap(2, 0, 1 / 8),
  _DiffusionTap(-1, 1, 1 / 8),
  _DiffusionTap(0, 1, 1 / 8),
  _DiffusionTap(1, 1, 1 / 8),
  _DiffusionTap(0, 2, 1 / 8),
];

const List<_DiffusionTap> _stuckiRule = [
  _DiffusionTap(1, 0, 8 / 42),
  _DiffusionTap(2, 0, 4 / 42),
  _DiffusionTap(-2, 1, 2 / 42),
  _DiffusionTap(-1, 1, 4 / 42),
  _DiffusionTap(0, 1, 8 / 42),
  _DiffusionTap(1, 1, 4 / 42),
  _DiffusionTap(2, 1, 2 / 42),
  _DiffusionTap(-2, 2, 1 / 42),
  _DiffusionTap(-1, 2, 2 / 42),
  _DiffusionTap(0, 2, 4 / 42),
  _DiffusionTap(1, 2, 2 / 42),
  _DiffusionTap(2, 2, 1 / 42),
];

const List<int> _bayer4 = [
  0, 8, 2, 10,
  12, 4, 14, 6,
  3, 11, 1, 9,
  15, 7, 13, 5,
];

/// 把 RGBA 像素量化成四色码（0..3），逐像素逻辑与 woink.js 的 quantize 一致。
Uint8List quantizeWoink(
  Uint8List rgba, {
  int width = woinkWidth,
  int height = woinkHeight,
  WoinkDitherAlgorithm algorithm = WoinkDitherAlgorithm.atkinsonEnhanced,
  double strength = 1.0,
}) {
  _checkRgba(rgba, width, height);
  final codes = Uint8List(width * height);

  final isDiffusion =
      algorithm == WoinkDitherAlgorithm.atkinsonEnhanced ||
      algorithm == WoinkDitherAlgorithm.floydSteinberg ||
      algorithm == WoinkDitherAlgorithm.atkinson ||
      algorithm == WoinkDitherAlgorithm.stucki;

  if (!isDiffusion) {
    if (algorithm == WoinkDitherAlgorithm.bayer && strength > 0) {
      final amplitude = 64 * strength;
      for (var y = 0; y < height; y += 1) {
        for (var x = 0; x < width; x += 1) {
          final bo = y * width + x;
          final po = bo * 4;
          final t = (_bayer4[(y & 3) * 4 + (x & 3)] / 16 - 0.5) * amplitude;
          codes[bo] = _nearestIndex(
            _clamp8(rgba[po] + t),
            _clamp8(rgba[po + 1] + t),
            _clamp8(rgba[po + 2] + t),
          );
        }
      }
      return codes;
    }
    for (var i = 0; i < width * height; i += 1) {
      codes[i] = _nearestIndex(
        rgba[i * 4].toDouble(),
        rgba[i * 4 + 1].toDouble(),
        rgba[i * 4 + 2].toDouble(),
      );
    }
    return codes;
  }

  // atkinsonEnhanced = 参考实现的整除误差扩散（1/8 权重 + x=0 左下回绕），
  // 与厂商 App 的固定向量逐位一致；其余核按连续误差扩散。
  final truncate = algorithm == WoinkDitherAlgorithm.atkinsonEnhanced;
  final wrapLeft = truncate;
  final List<_DiffusionTap> rule =
      algorithm == WoinkDitherAlgorithm.atkinsonEnhanced ||
          algorithm == WoinkDitherAlgorithm.atkinson
      ? _atkinsonRule
      : (algorithm == WoinkDitherAlgorithm.floydSteinberg
            ? _floydSteinbergRule
            : _stuckiRule);
  final work = Float32List(width * height * 3);

  for (var i = 0; i < width * height; i += 1) {
    work[i * 3] = rgba[i * 4].toDouble();
    work[i * 3 + 1] = rgba[i * 4 + 1].toDouble();
    work[i * 3 + 2] = rgba[i * 4 + 2].toDouble();
  }

  for (var y = 0; y < height; y += 1) {
    for (var x = 0; x < width; x += 1) {
      final index = y * width + x;
      final offset = index * 3;
      final red = _clamp8(work[offset]);
      final green = _clamp8(work[offset + 1]);
      final blue = _clamp8(work[offset + 2]);

      final choice = _nearestIndex(red, green, blue);
      codes[index] = choice;

      final entry = woinkPalette[choice];
      final errorR = red - entry.r;
      final errorG = green - entry.g;
      final errorB = blue - entry.b;

      var truncR = 0.0;
      var truncG = 0.0;
      var truncB = 0.0;
      if (truncate) {
        // 整除扩散：权重固定 1/8，误差先量化到整数再发给每个邻居。
        truncR = _jsTrunc(errorR * strength / 8);
        truncG = _jsTrunc(errorG * strength / 8);
        truncB = _jsTrunc(errorB * strength / 8);
      }

      for (final item in rule) {
        var nx = x + item.dx;
        var ny = y + item.dy;
        if (nx < 0) {
          if (!wrapLeft) continue;
          nx = width - 1;
          ny = y;
        }
        if (nx >= width || ny < 0 || ny >= height) continue;
        final target = (ny * width + nx) * 3;
        final double scaledR;
        final double scaledG;
        final double scaledB;
        if (truncate) {
          scaledR = truncR;
          scaledG = truncG;
          scaledB = truncB;
        } else {
          scaledR = errorR * strength * item.weight;
          scaledG = errorG * strength * item.weight;
          scaledB = errorB * strength * item.weight;
        }
        work[target] = work[target] + scaledR;
        work[target + 1] = work[target + 1] + scaledG;
        work[target + 2] = work[target + 2] + scaledB;
      }
    }
  }
  return codes;
}

/// 预览：把量化结果按调色板画回 RGBA（所见即所得）。
Uint8List renderWoinkPreviewRgba(Uint8List codes) {
  final data = Uint8List(codes.length * 4);
  for (var i = 0; i < codes.length; i += 1) {
    final entry = woinkPalette[codes[i] & 3];
    final o = i * 4;
    data[o] = entry.r;
    data[o + 1] = entry.g;
    data[o + 2] = entry.b;
    data[o + 3] = 255;
  }
  return data;
}

/// 2bpp 打包（A1 屏体：直通排布）。
///
/// 每字节 4 像素，列优先：x 从宽-1 到 0，y 从高-1 到 0 每 4 行一字节，MSB 优先。
Uint8List packWoinkCodes(
  Uint8List codes, {
  int width = woinkWidth,
  int height = woinkHeight,
}) {
  if (codes.length != width * height) {
    throw ArgumentError('四色码长度不匹配：期望 ${width * height}，实际 ${codes.length}');
  }
  if (height % 4 != 0) {
    throw ArgumentError('高度必须是 4 的倍数：$height');
  }
  final packed = Uint8List((width * height) ~/ 4);
  var offset = 0;
  for (var x = width - 1; x >= 0; x -= 1) {
    for (var y = height - 1; y >= 0; y -= 4) {
      var value = 0;
      for (var bit = 0; bit < 4; bit += 1) {
        value |= codes[(y - bit) * width + x] << (6 - 2 * bit);
      }
      packed[offset++] = value;
    }
  }
  return packed;
}

/// 把打包结果的每一列做上下翻转（等价于先把图片上下翻转再打包）。
Uint8List flipWoinkPackedY(
  Uint8List packed, {
  int width = woinkWidth,
  int height = woinkHeight,
}) {
  if (height % 4 != 0) {
    throw ArgumentError('高度必须是 4 的倍数：$height');
  }
  final stride = height ~/ 4;
  if (packed.length != width * stride) {
    throw ArgumentError('点阵长度不匹配');
  }
  final out = Uint8List(packed.length);
  for (var col = 0; col < width; col += 1) {
    final base = col * stride;
    for (var i = 0; i < stride; i += 1) {
      final b = packed[base + i];
      out[base + stride - 1 - i] =
          ((b & 3) << 6) |
          ((b & 12) << 2) |
          ((b & 48) >> 2) |
          ((b & 192) >> 6);
    }
  }
  return out;
}

/// A0 / A1 屏体的列映射。
///
/// 'a1' 直通；'a0' 上下翻转 + 中心向外交错：图第 p 列落在第 t 块，
/// p < W/2 时 t = (W-1) - 2p，否则 t = 2(p - W/2)。
Uint8List mapWoinkPanelType(
  Uint8List packed,
  WoinkPanelVariant variant, {
  int width = woinkWidth,
  int height = woinkHeight,
}) {
  if (variant != WoinkPanelVariant.a0) {
    return packed;
  }
  final stride = height ~/ 4;
  if (packed.length != width * stride) {
    throw ArgumentError('点阵长度不匹配');
  }
  final flipped = flipWoinkPackedY(packed, width: width, height: height);
  final out = Uint8List(packed.length);
  for (var p = 0; p < width; p += 1) {
    final target = p >= width / 2 ? (2 * p - width) : ((width - 1) - 2 * p);
    final sourceStart = (width - 1 - p) * stride;
    out.setRange(
      target * stride,
      target * stride + stride,
      flipped,
      sourceStart,
    );
  }
  return out;
}

/* ================= LZO1X 压缩器 ================= */
/* 移植自 woink.js（其本身移植自 design/NFC-card-reader-main/web/src/core/epd/lzo.ts，
   LZ👌 / MIT），只保留压缩：设备侧由屏幕固件解压。 */

const int _lzoHashSize = 0x4000;
const int _lzoMaxDist = 0xbfff;
const int _lzoMaxMatchLen = 0x800;
const int _lzoBufSize = _lzoMaxDist + _lzoMaxMatchLen;
const int _lzoUint16Max = 0xffff;
const int _lzoM1MaxOffset = 0x0400;
const int _lzoM2MaxOffset = 0x0800;
const int _lzoM3MaxOffset = 0x4000;
const int _lzoM2MinLen = 3;
const int _lzoM2MaxLen = 8;
const int _lzoM3MaxLen = 33;
const int _lzoM4MaxLen = 9;
const int _lzoM1Marker = 0x00;
const int _lzoM3Marker = 0x20;
const int _lzoM4Marker = 0x10;
const int _lzoMaxMatchByLengthLen = 34;

int _lzoWorstSize(int size) => size + size ~/ 16 + 64 + 3;

class _LzoCompressor {
  final Uint16List _head = Uint16List(_lzoHashSize);
  final Uint16List _chainSize = Uint16List(_lzoHashSize);
  final Uint16List _chain = Uint16List(_lzoBufSize);
  final Uint16List _bestLen = Uint16List(_lzoBufSize);
  final Uint16List _head2 = Uint16List(1 << 16);
  final Uint8List _buffer = Uint8List(_lzoBufSize + _lzoMaxMatchLen);
  final Uint32List _bestOffset = Uint32List(_lzoMaxMatchByLengthLen);

  Uint8List _src = Uint8List(0);
  int _srcEnd = 0;
  int _inp = 0;
  int _windSize = 0;
  int _windBegin = 0;
  int _windEnd = 0;
  int _cycle1Countdown = 0;
  int _bufSize = 0;
  int _bufPointer = 0;
  int _lbOffset = 0;
  int _lbLength = 0;

  Uint8List compress(Uint8List source) {
    final out = Uint8List(_lzoWorstSize(source.length));
    var outLength = 0;
    var literalLength = 0;
    var literalPointer = 0;

    _initState(source);
    literalPointer = _inp;
    _advance(false);

    while (_bufSize > 0) {
      if (literalLength == 0) {
        literalPointer = _bufPointer;
      }
      if (_lbLength < 2 ||
          (_lbLength == 2 &&
              (_lbOffset > _lzoM1MaxOffset ||
                  literalLength == 0 ||
                  literalLength >= 4)) ||
          (_lbLength == 2 && outLength == 0) ||
          (outLength == 0 && literalLength == 0)) {
        _lbLength = 0;
      } else if (_lbLength == _lzoM2MinLen &&
          _lbOffset > _lzoM1MaxOffset + _lzoM2MaxOffset &&
          literalLength >= 4) {
        _lbLength = 0;
      }
      if (_lbLength == 0) {
        literalLength += 1;
        _advance(false);
        continue;
      }
      _findBetterMatch();
      outLength = _encodeLiteralRun(
        out,
        outLength,
        literalPointer,
        literalLength,
      );
      outLength = _encodeLookbackMatch(out, outLength, literalLength);
      literalLength = 0;
      _advance(true);
    }

    outLength = _encodeLiteralRun(out, outLength, literalPointer, literalLength);
    out[outLength++] = _lzoM4Marker | 1;
    out[outLength++] = 0;
    out[outLength++] = 0;
    return Uint8List.sublistView(out, 0, outLength);
  }

  void _initState(Uint8List source) {
    _chainSize.fillRange(0, _chainSize.length, 0);
    _head2.fillRange(0, _head2.length, _lzoUint16Max);
    _src = source;
    _srcEnd = source.length;
    _inp = 0;
    _cycle1Countdown = _lzoMaxDist;
    _windSize = math.min(source.length, _lzoMaxMatchLen);
    _windBegin = 0;
    _windEnd = _windSize;
    _buffer.setRange(0, _windSize, source);
    _inp = _windSize;
    if (_windEnd == _lzoBufSize) {
      _windEnd = 0;
    }
    if (_windSize < 3) {
      _buffer.fillRange(_windBegin + _windSize, _windBegin + _windSize + 3, 0);
    }
  }

  void _getByte() {
    final buffer = _buffer;
    if (_inp >= _srcEnd) {
      if (_windSize > 0) {
        _windSize -= 1;
      }
      buffer[_windEnd] = 0;
      if (_windEnd < _lzoMaxMatchLen) {
        buffer[_lzoBufSize + _windEnd] = 0;
      }
    } else {
      buffer[_windEnd] = _src[_inp];
      if (_windEnd < _lzoMaxMatchLen) {
        buffer[_lzoBufSize + _windEnd] = _src[_inp];
      }
      _inp += 1;
    }
    _windEnd += 1;
    if (_windEnd == _lzoBufSize) {
      _windEnd = 0;
    }
    _windBegin += 1;
    if (_windBegin == _lzoBufSize) {
      _windBegin = 0;
    }
  }

  int _posToOffset(int pos) =>
      _windBegin > pos ? _windBegin - pos : _lzoBufSize - (pos - _windBegin);

  int _makeKey3(int offset) {
    final data = _buffer;
    final a = data[offset];
    final b = data[offset + 1];
    final c = data[offset + 2];
    final mixed = (((a << 5) ^ b) << 5) ^ c;
    return (((0x9f5f * mixed) & 0xffffffff) >> 5) & 0x3fff;
  }

  int _makeKey2(int offset) => _buffer[offset] ^ (_buffer[offset + 1] << 8);

  void _resetNextInputEntry() {
    if (_cycle1Countdown == 0) {
      final key3 = _makeKey3(_windEnd);
      if (_chainSize[key3] > 0) {
        _chainSize[key3] = _chainSize[key3] - 1;
      }
      final key2 = _makeKey2(_windEnd);
      if (_head2[key2] == _windEnd) {
        _head2[key2] = _lzoUint16Max;
      }
    } else {
      _cycle1Countdown -= 1;
    }
  }

  void _advance(bool skip) {
    final buffer = _buffer;
    var i = 0;

    if (skip) {
      for (i = 0; i < _lbLength - 1; i += 1) {
        _resetNextInputEntry();
        final skipKey = _makeKey3(_windBegin);
        _chain[_windBegin] = _chainSize[skipKey] == 0
            ? _lzoUint16Max
            : _head[skipKey];
        _head[skipKey] = _windBegin;
        _bestLen[_windBegin] = _lzoMaxMatchLen + 1;
        _chainSize[skipKey] = (_chainSize[skipKey] + 1) & 0xffff;
        _head2[_makeKey2(_windBegin)] = _windBegin;
        _getByte();
      }
    }

    var lbLength = 1;
    var lbOffset = 0;
    var lbPos = 0;
    final bestPos = Uint32List(_lzoMaxMatchByLengthLen);

    final key3 = _makeKey3(_windBegin);
    final matchPos = _chainSize[key3] == 0 ? _lzoUint16Max : _head[key3];
    _chain[_windBegin] = matchPos;
    var matchCount = _chainSize[key3];
    _chainSize[key3] = (_chainSize[key3] + 1) & 0xffff;
    if (matchCount > _lzoMaxMatchLen) {
      matchCount = _lzoMaxMatchLen;
    }
    _head[key3] = _windBegin;

    var bestChar = buffer[_windBegin];
    final bestLength = lbLength;
    if (lbLength >= _windSize) {
      if (_windSize == 0) {
        bestChar = -1;
      }
      lbOffset = 0;
      _bestLen[_windBegin] = _lzoMaxMatchLen + 1;
    } else {
      final key2 = _makeKey2(_windBegin);
      final head2Pos = _head2[key2];
      if (head2Pos != _lzoUint16Max) {
        if (bestPos[2] == 0) {
          bestPos[2] = head2Pos + 1;
        }
        if (lbLength < 2) {
          lbLength = 2;
          lbPos = head2Pos;
        }
      }
      if (lbLength >= 2 && _windSize >= 3) {
        var pos = matchPos;
        for (i = 0; i < matchCount; i += 1) {
          if (pos >= _lzoBufSize) {
            break;
          }
          var length = 0;
          final limit = _windSize;
          while (length < limit &&
              buffer[_windBegin + length] == buffer[pos + length]) {
            length += 1;
          }
          if (length < 2) {
            pos = _chain[pos];
            continue;
          }
          if (length < _lzoMaxMatchByLengthLen && bestPos[length] == 0) {
            bestPos[length] = pos + 1;
          }
          if (length > lbLength) {
            lbLength = length;
            lbPos = pos;
            if (length == _windSize || length > _bestLen[pos]) {
              pos = _chain[pos];
              break;
            }
          }
          pos = _chain[pos];
        }
      }
      if (lbLength > bestLength) {
        lbOffset = _posToOffset(lbPos);
      }
      _bestLen[_windBegin] = lbLength;
      for (var index = 2; index < _lzoMaxMatchByLengthLen; index += 1) {
        _bestOffset[index] = bestPos[index] > 0
            ? _posToOffset(bestPos[index] - 1)
            : 0;
      }
    }

    _resetNextInputEntry();
    _head2[_makeKey2(_windBegin)] = _windBegin;
    _getByte();

    if (bestChar < 0) {
      _bufSize = 0;
      lbLength = 0;
    } else {
      _bufSize = _windSize + 1;
    }
    _bufPointer = _inp - _bufSize;
    _lbOffset = lbOffset;
    _lbLength = lbLength;
  }

  void _findBetterMatch() {
    final bestOffset = _bestOffset;
    var lbLength = _lbLength;
    var lbOffset = _lbOffset;
    if (lbLength <= _lzoM2MinLen || lbOffset <= _lzoM2MaxOffset) {
      return;
    }
    if (lbOffset > _lzoM2MaxOffset &&
        lbLength >= _lzoM2MinLen + 1 &&
        lbLength <= _lzoM2MaxLen + 1 &&
        bestOffset[lbLength - 1] != 0 &&
        bestOffset[lbLength - 1] <= _lzoM2MaxOffset) {
      lbLength -= 1;
      lbOffset = bestOffset[lbLength];
    } else if (lbOffset > _lzoM3MaxOffset &&
        lbLength >= _lzoM4MaxLen + 1 &&
        lbLength <= _lzoM2MaxLen + 2 &&
        bestOffset[lbLength - 2] != 0 &&
        bestOffset[lbLength] <= _lzoM2MaxOffset) {
      lbLength -= 2;
      lbOffset = bestOffset[lbLength];
    } else if (lbOffset > _lzoM3MaxOffset &&
        lbLength >= _lzoM4MaxLen + 1 &&
        lbLength <= _lzoM3MaxLen + 1 &&
        bestOffset[lbLength - 1] != 0 &&
        bestOffset[lbLength - 2] <= _lzoM3MaxOffset) {
      lbLength -= 1;
      lbOffset = bestOffset[lbLength];
    }
    _lbLength = lbLength;
    _lbOffset = lbOffset;
  }

  int _encodeLiteralRun(
    Uint8List out,
    int outLength,
    int literalPointer,
    int literalLength,
  ) {
    var length = outLength;
    if (length == 0 && literalLength <= 238) {
      out[length++] = 17 + literalLength;
    } else if (literalLength <= 3) {
      out[length - 2] |= literalLength;
    } else if (literalLength <= 18) {
      out[length++] = literalLength - 3;
    } else {
      out[length++] = 0;
      var rest = literalLength - 18;
      while (rest > 255) {
        out[length++] = 0;
        rest -= 255;
      }
      out[length++] = rest;
    }
    final start = math.min(literalPointer, _src.length);
    final end = math.min(literalPointer + literalLength, _src.length);
    if (end > start) {
      out.setRange(length, length + (end - start), _src, start);
    }
    return length + literalLength;
  }

  int _encodeLookbackMatch(
    Uint8List out,
    int outLength,
    int lastLiteralLength,
  ) {
    var length = outLength;
    var lbLength = _lbLength;
    var lbOffset = _lbOffset;

    if (lbLength == 2) {
      lbOffset -= 1;
      out[length++] = _lzoM1Marker | ((lbOffset & 0x3) << 2);
      out[length++] = lbOffset >> 2;
    } else if (lbLength <= _lzoM2MaxLen && lbOffset <= _lzoM2MaxOffset) {
      lbOffset -= 1;
      out[length++] = ((lbLength - 1) << 5) | ((lbOffset & 0x7) << 2);
      out[length++] = lbOffset >> 3;
    } else if (lbLength == _lzoM2MinLen &&
        lbOffset <= _lzoM1MaxOffset + _lzoM2MaxOffset &&
        lastLiteralLength >= 4) {
      lbOffset -= 1 + _lzoM2MaxOffset;
      out[length++] = _lzoM1Marker | ((lbOffset & 0x3) << 2);
      out[length++] = lbOffset >> 2;
    } else if (lbOffset <= _lzoM3MaxOffset) {
      lbOffset -= 1;
      if (lbLength <= _lzoM3MaxLen) {
        out[length++] = _lzoM3Marker | (lbLength - 2);
      } else {
        lbLength -= _lzoM3MaxLen;
        out[length++] = _lzoM3Marker;
        var rest = lbLength;
        while (rest > 255) {
          out[length++] = 0;
          rest -= 255;
        }
        out[length++] = rest;
      }
      out[length++] = (lbOffset << 2) & 0xff;
      out[length++] = (lbOffset >> 6) & 0xff;
    } else {
      lbOffset -= 0x4000;
      if (lbLength <= _lzoM4MaxLen) {
        out[length++] =
            _lzoM4Marker |
            ((lbOffset & 0x4000) >> 11) |
            (lbLength - 2);
      } else {
        lbLength -= _lzoM4MaxLen;
        out[length++] = _lzoM4Marker | ((lbOffset & 0x4000) >> 11);
        var rest4 = lbLength;
        while (rest4 > 255) {
          out[length++] = 0;
          rest4 -= 255;
        }
        out[length++] = rest4;
      }
      out[length++] = (lbOffset << 2) & 0xff;
      out[length++] = (lbOffset >> 6) & 0xff;
    }
    return length;
  }
}

/// 对单块数据做 LZO1X 压缩（与 woink.js 的 LzoCompressor.compress 一致）。
Uint8List compressWoinkLzo(Uint8List source) =>
    _LzoCompressor().compress(source);

final Uint32List _crcTable = _buildCrcTable();

Uint32List _buildCrcTable() {
  final table = Uint32List(256);
  for (var n = 0; n < 256; n += 1) {
    var c = n;
    for (var k = 0; k < 8; k += 1) {
      c = (c & 1) != 0 ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
    }
    table[n] = c & 0xffffffff;
  }
  return table;
}

int woinkCrc32(List<int> bytes) {
  var c = 0xffffffff;
  for (var i = 0; i < bytes.length; i += 1) {
    c = _crcTable[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) & 0xffffffff;
}

/// 把打包点阵切成 D3 应用层子包并拼成整块 blob。
Uint8List buildWoinkBlob(Uint8List packed) {
  final parts = <Uint8List>[];
  var total = 0;
  var blockIndex = 0;
  final lzo = _LzoCompressor();

  for (var start = 0; start < packed.length; start += woinkBlockSize) {
    final end = math.min(start + woinkBlockSize, packed.length);
    final block = Uint8List.sublistView(packed, start, end);
    final compressed = lzo.compress(block);
    var subIndex = 0;
    for (var i = 0; i < compressed.length; i += woinkChunkSize) {
      final pieceEnd = math.min(i + woinkChunkSize, compressed.length);
      final pieceLength = pieceEnd - i;
      final last = (i + pieceLength) == compressed.length;
      final packet = Uint8List(7 + pieceLength);
      packet[0] = 0xf0;
      packet[1] = 0xd3;
      packet[2] = 0x00;
      packet[3] = last ? 1 : 0;
      packet[4] = pieceLength + 2;
      packet[5] = blockIndex & 0xff;
      packet[6] = subIndex & 0xff;
      packet.setRange(7, 7 + pieceLength, compressed, i);
      parts.add(packet);
      total += packet.length;
      subIndex += 1;
    }
    blockIndex += 1;
  }

  final blob = Uint8List(total);
  var offset = 0;
  for (final part in parts) {
    blob.setRange(offset, offset + part.length, part);
    offset += part.length;
  }
  return blob;
}

/// 对 RGBA 做对比度/饱和度调整 + 四色量化，并生成四色预览（页面预览用）。
WoinkQuantized prepareWoinkImage(
  Uint8List rgba, {
  int width = woinkWidth,
  int height = woinkHeight,
  WoinkEncodeOptions options = const WoinkEncodeOptions(),
}) {
  _checkRgba(rgba, width, height);
  final adjusted = Uint8List.fromList(rgba);
  applyWoinkToneAdjustments(
    adjusted,
    contrast: options.contrast,
    saturation: options.saturation,
  );
  final algorithm = options.dither
      ? options.algorithm
      : WoinkDitherAlgorithm.nearest;
  final strength = options.dither ? options.strength : 0.0;
  final codes = quantizeWoink(
    adjusted,
    width: width,
    height: height,
    algorithm: algorithm,
    strength: strength,
  );
  return WoinkQuantized(
    width: width,
    height: height,
    codes: codes,
    previewRgba: renderWoinkPreviewRgba(codes),
  );
}

/// 把四色码按屏幕版本打包、压缩并计算 CRC（发送前调用）。
WoinkPayload buildWoinkPayload(
  Uint8List codes, {
  int width = woinkWidth,
  int height = woinkHeight,
  WoinkPanelVariant variant = WoinkPanelVariant.a1,
}) {
  if (codes.length != width * height) {
    throw ArgumentError('四色码长度不匹配');
  }
  final packed = packWoinkCodes(codes, width: width, height: height);
  final mapped = mapWoinkPanelType(
    packed,
    variant,
    width: width,
    height: height,
  );
  final blob = buildWoinkBlob(mapped);
  return WoinkPayload(
    width: width,
    height: height,
    variant: variant,
    packed: mapped,
    blob: blob,
    crc32: woinkCrc32(blob),
  );
}

/// 端到端转换：RGBA → 四色码 / 预览 / D3 blob / CRC-32。
WoinkEncodeResult encodeWoink(
  Uint8List rgba, {
  int width = woinkWidth,
  int height = woinkHeight,
  WoinkEncodeOptions options = const WoinkEncodeOptions(),
}) {
  final quantized = prepareWoinkImage(
    rgba,
    width: width,
    height: height,
    options: options,
  );
  final payload = buildWoinkPayload(
    quantized.codes,
    width: width,
    height: height,
    variant: options.variant,
  );
  return WoinkEncodeResult(
    width: width,
    height: height,
    variant: options.variant,
    codes: quantized.codes,
    previewRgba: quantized.previewRgba,
    packed: payload.packed,
    blob: payload.blob,
    crc32: payload.crc32,
  );
}

/// BLE 回包状态码名称（与网页端 statusName 一致）。
String woinkStatusName(int code) {
  const names = ['OK', 'BUSY', 'PARAM', 'ERR 3', 'NO SESSION', 'NO MEM'];
  return code >= 0 && code < names.length ? names[code] : 'ERR $code';
}

/// 0x59 能力位：长度 5、版本 1、bit7（caps[4] & 0x80）为 NFC 能力。
bool woinkHasNfcCapability(Uint8List? caps) =>
    caps != null &&
    caps.length == 5 &&
    caps[0] == 1 &&
    (caps[4] & 0x80) != 0;
