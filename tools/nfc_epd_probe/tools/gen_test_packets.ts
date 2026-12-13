/**
 * 生成华为 3.98" 无源墨水屏的 D3 测试图数据包（C 头文件）。
 *
 * 复用 design/NFC-card-reader-main 里已验证的 LZO1X 压缩器与 2bpp 打包顺序，
 * 这样探针固件只需要"发送"，不必在设备上实现压缩/抖动。
 *
 * 运行（Node 22+，自带 TS 类型擦除）：
 *   node --experimental-strip-types gen_test_packets.ts
 */
import { writeFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'

const here = dirname(fileURLToPath(import.meta.url))
const lzoPath = join(here, '../../../design/NFC-card-reader-main/web/src/core/epd/lzo.ts')
const { lzoCompress, lzoDecompress } = await import(pathToFileURL(lzoPath).href)

const W = 552
const H = 768
const BLOCK = 2000
const CHUNK = 250

const PATTERN = process.env.PATTERN ?? 'quad'

/** none / a0（列交错，偶数列进右半）/ a1ref（参考实现的交错，奇偶相反） */
const PANEL_MAP = process.env.PANEL_MAP ?? 'a0'

/** 1 = 发图前把整幅上下翻转（packCodes 的扫描方向决定内容会上下颠倒） */
const YFLIP = (process.env.YFLIP ?? '1') !== '0'

/** 4 色：0 黑 / 1 白 / 2 黄 / 3 红 */
function buildCodes() {
  const codes = new Uint8Array(W * H)
  const CELL = 24
  const MARK = 120
  for (let y = 0; y < H; y += 1) {
    for (let x = 0; x < W; x += 1) {
      let code
      if (PATTERN === 'quad') {
        /* 四角标定：左上黑 / 右上红 / 左下黄 / 右下留白。
           刷完对一眼颜色在哪个角，就能同时读出列映射对不对、以及上下有没有颠倒。 */
        code = 1
        if (x < MARK && y < MARK) code = 0
        if (x >= W - MARK && y < MARK) code = 3
        if (x < MARK && y >= H - MARK) code = 2
      } else if (PATTERN === 'calib2') {
        /* 奇偶列标定：中间区按列奇偶填黑/白（即 1px 竖条），上黑下黄两条粗横条定上下。
           A0 面板把数据列按奇偶交错送进左右两个半屏，所以刷完只会看到两种结果：
             · 左半屏纯黑、右半屏纯白  → 偶数下标进左半
             · 左半屏纯白、右半屏纯黑  → 偶数下标进右半
           （若看到的是细竖条，说明这块屏根本没做交错，是 A1 直通） */
        code = (x & 1) === 0 ? 0 : 1
        if (y < 80) code = 0
        if (y >= H - 80) code = 2
      } else if (PATTERN === 'stair') {
        /* 标定图：顶部黑条（左红块 / 右黄块）、底部黄条、中间 11 块由左上到右下的楼梯。
           刷完拍一张，就能读出屏的列顺序（镜像 / 半交换 / 交错 / 正常）。 */
        code = 1
        if (y < 40) code = 0
        if (y < 40 && x < 40) code = 3
        if (y < 40 && x >= W - 40) code = 2
        if (y >= H - 40) code = 2
        const band = Math.min(10, Math.floor(x / 50))
        const y0 = 100 + band * 50
        const x1 = band === 10 ? W : band * 50 + 50
        if (y >= y0 && y < y0 + 36 && x >= band * 50 + 4 && x < x1 - 4) code = 0
      } else if (PATTERN === 'checker') {
        code = ((Math.floor(x / CELL) + Math.floor(y / CELL)) & 1) ? 1 : 0
      } else {
        code = Math.min(3, Math.floor((x * 4) / W))
        if (y < 60 && x < 60) code = 0
        if (y >= H - 60 && x >= W - 60) code = 3
      }
      codes[y * W + x] = code
    }
  }
  return codes
}

/** 与 rf_platform/display/huawei.py 的 _pack_codes 完全一致：列优先、自下而上、每字节 4 像素。 */
function packCodes(codes) {
  const packed = new Uint8Array((W * H) / 4)
  let offset = 0
  for (let x = W - 1; x >= 0; x -= 1) {
    for (let y = H - 1; y >= 0; y -= 4) {
      let value = 0
      for (let bit = 0; bit < 4; bit += 1) {
        value |= codes[(y - bit) * W + x] << (6 - 2 * bit)
      }
      packed[offset] = value
      offset += 1
    }
  }
  return packed
}

/** A0 面板的列交错：数据按 1px 列交替送进左右两个半屏，其中一个半屏是反向的。
 *  a0   = 偶数下标的列进右半屏（本机实测）；a1ref = 参考实现的写法（奇偶相反，实测左右半屏反）。 */
function remapPanel(packed, mode) {
  if (mode === 'none') return packed
  const stride = H / 4
  const out = new Uint8Array(packed.length)
  for (let b = 0; b < W; b += 1) {
    const t = mode === 'a0'
      ? (b < W / 2 ? 2 * b + 1 : 2 * (W - 1) - 2 * b)
      : (b < W / 2 ? 2 * b : 2 * W - 1 - 2 * b)
    out.set(packed.subarray(b * stride, (b + 1) * stride), t * stride)
  }
  return out
}

function buildImage() {
  const codes = buildCodes()
  if (YFLIP) {
    for (let y = 0; y < H / 2; y += 1) {
      for (let x = 0; x < W; x += 1) {
        const a = y * W + x
        const b = (H - 1 - y) * W + x
        const tmp = codes[a]
        codes[a] = codes[b]
        codes[b] = tmp
      }
    }
  }
  return codes
}

const packed = remapPanel(packCodes(buildImage()), PANEL_MAP)
if (packed.length !== (W * H) / 4) throw new Error('packed size mismatch')

const packets = []
const lengths = []
let blockIndex = 0
for (let start = 0; start < packed.length; start += BLOCK, blockIndex += 1) {
  const block = packed.subarray(start, Math.min(start + BLOCK, packed.length))
  const compressed = lzoCompress(block)
  if (lzoDecompress(compressed, block.length).length !== block.length) {
    throw new Error(`LZO round-trip failed on block ${blockIndex}`)
  }
  let sub = 0
  for (let i = 0; i < compressed.length; i += CHUNK, sub += 1) {
    const piece = compressed.subarray(i, Math.min(i + CHUNK, compressed.length))
    const last = i + piece.length === compressed.length
    const header = [0xf0, 0xd3, 0x00, last ? 1 : 0, piece.length + 2, blockIndex, sub]
    packets.push(new Uint8Array([...header, ...piece]))
    lengths.push(header.length + piece.length)
  }
}

const blob = Buffer.concat(packets.map(p => Buffer.from(p)))
const offsets = []
let cursor = 0
for (const len of lengths) {
  offsets.push(cursor)
  cursor += len
}

const hex = (buf, perLine = 16) => {
  const lines = []
  for (let i = 0; i < buf.length; i += perLine) {
    const slice = buf.subarray(i, Math.min(i + perLine, buf.length))
    lines.push('    ' + Array.from(slice, b => '0x' + b.toString(16).padStart(2, '0')).join(', '))
  }
  return lines.join(',\n')
}

const out = `/* 自动生成：node --experimental-strip-types tools/gen_test_packets.ts
 * 552x768 四色测试图，${packets.length} 个 D3 包，共 ${blob.length} 字节
 * PATTERN=${PATTERN} PANEL_MAP=${PANEL_MAP} YFLIP=${YFLIP ? 1 : 0} */
#pragma once

#include <stdint.h>

#define EPD_TEST_PKT_COUNT ${packets.length}

static const uint8_t k_epd_test_blob[] = {
${hex(blob)}
};

static const uint16_t k_epd_test_off[] = {
${offsets.map(v => '    ' + v).join(',\n')}
};

static const uint16_t k_epd_test_len[] = {
${lengths.map(v => '    ' + v).join(',\n')}
};
`

writeFileSync(join(here, '../main/epd_test_image.h'), out)
console.log(`packets=${packets.length} blob=${blob.length} worst=${Math.max(...lengths)}`)
