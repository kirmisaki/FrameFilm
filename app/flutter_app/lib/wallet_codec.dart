import 'dart:convert';
import 'dart:math';
import 'dart:typed_data';

/// NFC 卡包协议（0x63 ~ 0x69，仅 Ark n16r8）常量、报文构造与解析。
/// 协议参考：docs/blecmd/blecmd_protocol.md §4.20 与 tools/ForFilm/js/nfc-wallet.js。
const int walletChCardBegin = 0x63;
const int walletChCardData = 0x64;
const int walletChCardCommit = 0x65;
const int walletChWalletCtrl = 0x66;
const int walletChCoverBegin = 0x67;
const int walletChCoverData = 0x68;
const int walletChCoverCommit = 0x69;

/// 单包数据分片上限（与固件 BLE_NFC_CHUNK_MAX 一致）。
const int walletChunkSize = 180;

/// 封面固定 440×200 1-bit（每行 55 字节，MSB 在左，1 = 黑）。
const int walletCoverWidth = 440;
const int walletCoverHeight = 200;
const int walletCoverPayloadBytes = walletCoverWidth * walletCoverHeight ~/ 8;

const int walletKindNtag213 = 1;
const int walletKindNtag215 = 2;
const int walletKindNtag216 = 3;

/// 新建卡片可选类型（与 ForFilm 下拉框一致）。
const List<int> walletNtagKinds = [
  walletKindNtag213,
  walletKindNtag215,
  walletKindNtag216,
];

/// 卡包协议错误（消息可直接展示给用户）。
class WalletException implements Exception {
  const WalletException(this.message);
  final String message;
  @override
  String toString() => message;
}

/// 卡包列表中的一张卡（对应 0x66 LIST 记录）。
class WalletCard {
  WalletCard({
    required this.id,
    required this.kind,
    required this.uidLen,
    required this.sak,
    required this.atqa,
    required this.uid,
    required this.flags,
    required this.name,
  });
  final int id;
  final int kind;
  final int uidLen;
  final int sak;
  final Uint8List atqa;
  final Uint8List uid;
  final int flags;
  final String name;
}

/// 一页 LIST 回复的解析结果。
class WalletListPage {
  const WalletListPage({required this.count, required this.cards});
  final int count;
  final List<WalletCard> cards;
}

const List<String> _kindNames = [
  'M1 UID',
  'NTAG213',
  'NTAG215',
  'NTAG216',
  'M1 1K',
  'M1 2K',
  'M1 4K',
];

String walletKindName(int kind) =>
    kind >= 0 && kind < _kindNames.length ? _kindNames[kind] : 'KIND $kind';

const List<String> _statusNames = [
  'OK',
  'BUSY',
  'PARAM',
  'NO SD',
  'NOT FOUND',
  'NO MEM',
  'SAVE FAIL',
  'EMU FAIL',
];

String walletStatusText(int status) =>
    status >= 0 && status < _statusNames.length
        ? _statusNames[status]
        : 'ERR $status';

/// UID 按字节输出大写十六进制（只输出前 len 字节）。
String walletUidText(List<int> uid, int len) {
  final buffer = StringBuffer();
  final n = len < 0 ? 0 : (len > uid.length ? uid.length : len);
  for (var i = 0; i < n; i++) {
    final b = uid[i] & 0xFF;
    if (b < 16) buffer.write('0');
    buffer.write(b.toRadixString(16).toUpperCase());
  }
  return buffer.toString();
}

/// 生成随机 7 字节 NTAG UID（首字节固定 0x04）。
Uint8List walletRandomUid() {
  final random = Random();
  final uid = Uint8List(7);
  uid[0] = 0x04;
  for (var i = 1; i < 7; i++) {
    uid[i] = random.nextInt(256);
  }
  return uid;
}

/// 解析用户输入的十六进制 UID（忽略分隔符，要求恰好 len 字节）。
Uint8List walletHexToUid(String text, int len) {
  final clean = text.replaceAll(RegExp(r'[^0-9a-fA-F]'), '');
  if (clean.length != len * 2) {
    throw FormatException('UID 需要 ${len * 2} 位十六进制');
  }
  final out = Uint8List(len);
  for (var i = 0; i < len; i++) {
    out[i] = int.parse(clean.substring(i * 2, i * 2 + 2), radix: 16);
  }
  return out;
}

/// 标准 CRC32（IEEE 802.3，多项式 0xEDB88320），与固件一致。
int crc32(List<int> bytes) {
  var c = 0xFFFFFFFF;
  for (final value in bytes) {
    c ^= value & 0xFF;
    for (var j = 0; j < 8; j++) {
      c = (c & 1) != 0 ? ((c >>> 1) ^ 0xEDB88320) : (c >>> 1);
    }
  }
  return (c ^ 0xFFFFFFFF) & 0xFFFFFFFF;
}

Uint8List be16(int value) => Uint8List.fromList([
  (value >>> 8) & 0xFF,
  value & 0xFF,
]);

Uint8List be32(int value) => Uint8List.fromList([
  (value >>> 24) & 0xFF,
  (value >>> 16) & 0xFF,
  (value >>> 8) & 0xFF,
  value & 0xFF,
]);

/// 解析 0x66 LIST 回复的一页（rsp[0] 已由调用方校验为 0）。
/// 固件一帧最多 192 字节，卡片多 / 名字长时会分页，靠 start 参数翻页。
WalletListPage parseWalletListPage(Uint8List rsp) {
  if (rsp.length < 5) return const WalletListPage(count: 0, cards: []);
  final n = rsp[4];
  var pos = 5;
  final cards = <WalletCard>[];
  for (var i = 0; i < n; i++) {
    // 记录固定头 15 字节：id(1)+kind(1)+uidLen(1)+sak(1)+atqa(2)+uid(7)+flags(1)+nameLen(1)
    if (pos + 15 > rsp.length) break;
    final id = rsp[pos++];
    final kind = rsp[pos++];
    final uidLen = rsp[pos++];
    final sak = rsp[pos++];
    final atqa = Uint8List.sublistView(rsp, pos, pos + 2);
    pos += 2;
    final uid = Uint8List.sublistView(rsp, pos, pos + 7);
    pos += 7;
    final flags = rsp[pos++];
    var nameLen = rsp[pos++];
    if (pos + nameLen > rsp.length) nameLen = rsp.length - pos;
    // 固件里 name 是 UTF-8 字节，必须整体解码（中文占多字节）。
    final name = utf8.decode(
      Uint8List.sublistView(rsp, pos, pos + nameLen),
      allowMalformed: true,
    );
    pos += nameLen;
    cards.add(
      WalletCard(
        id: id,
        kind: kind,
        uidLen: uidLen,
        sak: sak,
        atqa: atqa,
        uid: uid,
        flags: flags,
        name: name,
      ),
    );
  }
  return WalletListPage(count: n, cards: cards);
}

/// 构造 0x63 CARD_BEGIN：kind, mode=1(仅 UID), uidLen=7, sak=0, atqa=0x0044,
/// uid(7), nameLen, name, total(2 BE), crc32(4 BE)。
Uint8List buildCardBeginPayload({
  required int kind,
  required Uint8List uid,
  required Uint8List nameBytes,
  required Uint8List content,
}) {
  if (uid.length != 7) throw const FormatException('UID 必须为 7 字节');
  if (nameBytes.length > 23) throw const FormatException('名称最多 23 字节');
  final crc = crc32(content);
  final out = BytesBuilder(copy: false);
  out.add(Uint8List.fromList([kind & 0xFF, 1, 7, 0x00, 0x44, 0x00]));
  out.add(uid);
  out.addByte(nameBytes.length & 0xFF);
  out.add(nameBytes);
  out.add(be16(content.length));
  out.add(be32(crc));
  return out.toBytes();
}

/// 构造 0x64 / 0x68 数据分片帧：offset(2 BE) + chunk(≤180)。
Uint8List buildDataFrame(int offset, Uint8List chunk) {
  if (chunk.length > walletChunkSize) {
    throw ArgumentError('分片不能超过 $walletChunkSize 字节');
  }
  final out = Uint8List(2 + chunk.length);
  out[0] = (offset >>> 8) & 0xFF;
  out[1] = offset & 0xFF;
  out.setRange(2, out.length, chunk);
  return out;
}

/// 构造 0x67 COVER_BEGIN（12 字节）：id, fmt=1(1bpp), w=440, h=200, total=11000, crc32。
Uint8List buildCoverBeginPayload(int cardId, int crc) {
  final out = Uint8List(12);
  out[0] = cardId & 0xFF;
  out[1] = 1;
  out.setRange(2, 4, be16(walletCoverWidth));
  out.setRange(4, 6, be16(walletCoverHeight));
  out.setRange(6, 8, be16(walletCoverPayloadBytes));
  out.setRange(8, 12, be32(crc));
  return out;
}

/// 构造 0x66 RENAME（op=0x05）：id, len, name(UTF-8)。
Uint8List buildRenamePayload(int id, Uint8List nameBytes) {
  if (nameBytes.isEmpty || nameBytes.length > 23) {
    throw const FormatException('名称最多 23 字节');
  }
  final out = Uint8List(3 + nameBytes.length);
  out[0] = 0x05;
  out[1] = id & 0xFF;
  out[2] = nameBytes.length;
  out.setRange(3, out.length, nameBytes);
  return out;
}

const List<List<int>> _bayer4 = [
  [0, 8, 2, 10],
  [12, 4, 14, 6],
  [3, 11, 1, 9],
  [15, 7, 13, 5],
];

/// 1-bit 量化结果：payload 为 440×200 位图，previewRgba 为 1:1 预览像素。
class CoverQuantizeResult {
  const CoverQuantizeResult({
    required this.payload,
    required this.previewRgba,
  });
  final Uint8List payload;
  final Uint8List previewRgba;
}

/// 把 440×200 RGBA 按阈值（可选 Bayer 4×4 抖动）量化成 1bpp。
/// 与 nfc-wallet.js 的 coverRender 保持完全一致的亮度公式与位序（MSB 在左）。
CoverQuantizeResult quantizeCoverRgba(
  Uint8List rgba, {
  required int threshold,
  required bool dither,
}) {
  if (rgba.length < walletCoverWidth * walletCoverHeight * 4) {
    throw ArgumentError('封面 RGBA 数据长度不足');
  }
  final payload = Uint8List(walletCoverPayloadBytes);
  final preview = Uint8List(walletCoverWidth * walletCoverHeight * 4);
  for (var y = 0; y < walletCoverHeight; y++) {
    final row = _bayer4[y & 3];
    for (var x = 0; x < walletCoverWidth; x++) {
      final i = y * walletCoverWidth + x;
      final o = i * 4;
      var lum = 0.299 * rgba[o] + 0.587 * rgba[o + 1] + 0.114 * rgba[o + 2];
      if (dither) lum += (row[x & 3] - 8) * 8;
      final black = lum < threshold;
      final v = black ? 0 : 255;
      preview[o] = v;
      preview[o + 1] = v;
      preview[o + 2] = v;
      preview[o + 3] = 255;
      if (black) payload[i >> 3] |= 0x80 >> (i & 7);
    }
  }
  return CoverQuantizeResult(payload: payload, previewRgba: preview);
}
