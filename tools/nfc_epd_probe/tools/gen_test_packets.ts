/**
 * 生成华为 3.98" 无源墨水屏的 D3 测试图数据包（C 头文件）。
 *
 * 复用 design/NFC-card-reader-main 里已验证的 LZO1X 压缩器与 2bpp 打包顺序，
 * 这样探针固件只需要"发送"，不必在设备上实现压缩/抖动。
 *
 * 运行（Node 22+，自带 TS 类型擦除）：
 *   node --experimental-strip-types gen_test_packets.ts
 */
import { readFileSync, writeFileSync } from 'node:fs'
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

/** normal = 正常 LZO1X；literal = 纯字面量流（不含任何匹配，任何解压器都能吃） */
const LZO_MODE = process.env.LZO ?? 'normal'

/** 只对前 n 列（图坐标）做中心向外交错，其余保持直通：用于找"挂掉"的置换比例阈值 */
function partialCenterOut(packed: Uint8Array, n: number) {
  const STRIDE = H / 4
  const out = new Uint8Array(packed.length)
  const target = new Int32Array(W).fill(-1)
  const isCenter = new Uint8Array(W)
  for (let p = 0; p < n; p++) {
    target[p] = p >= W / 2 ? 2 * (p - W / 2) : (W - 1) - 2 * p
    isCenter[p] = 1
  }
  const used = new Set<number>()
  for (let p = 0; p < n; p++) used.add(target[p])
  const restPos: number[] = []
  for (let q = W - 1; q >= 0; q--) if (!used.has(q)) restPos.push(q)
  let k = 0
  for (let p = n; p < W; p++) target[p] = restPos[k++]
  const seen = new Uint8Array(W)
  for (let p = 0; p < W; p++) {
    const t = target[p]
    if (t < 0 || t >= W || seen[t]) throw new Error(`partial remap 非双射：p=${p} t=${t}`)
    seen[t] = 1
    out.set(packed.subarray((W - 1 - p) * STRIDE, (W - p) * STRIDE), t * STRIDE)
  }
  return out
}

/** 三种不同内容，用来判断"屏挂掉"是跟排布有关还是跟画面内容有关： */
function codesStair() {
  const c = new Uint8Array(W * H)
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    let v = 1
    if (y < 40) v = 0
    if (y < 40 && x < 40) v = 3
    if (y < 40 && x >= W - 40) v = 2
    if (y >= H - 40) v = 2
    const band = Math.min(10, Math.floor(x / 50)), y0 = 100 + band * 50
    const x1 = band === 10 ? W : band * 50 + 50
    if (y >= y0 && y < y0 + 36 && x >= band * 50 + 4 && x < x1 - 4) v = 0
    c[y * W + x] = v
  }
  return c
}
function codesBars() {
  const c = new Uint8Array(W * H)
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    c[y * W + x] = Math.min(3, Math.floor((x * 4) / W))
  }
  return c
}
function codesCheck() {
  const c = new Uint8Array(W * H)
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    let v = ((((x >> 6) + (y >> 6)) & 1) === 0) ? 0 : 1
    if (x < 120 && y < 120) v = 0
    c[y * W + x] = v
  }
  return c
}

/** 几乎全白：只有一个 40x40 黑方块（用于判断触发点是否与画面内容有关） */
function codesDot() {
  const c = new Uint8Array(W * H).fill(1)
  for (let y = 364; y < 404; y++) for (let x = 256; x < 296; x++) c[y * W + x] = 0
  return c
}

/** 4 色：0 黑 / 1 白 / 2 黄 / 3 红 */
function buildCodes() {
  const codes = new Uint8Array(W * H)

  const CELL = 24
  const MARK = 120
  for (let y = 0; y < H; y += 1) {
    for (let x = 0; x < W; x += 1) {
      let code
      if (PATTERN === 'bw') {
        /* 黑白测试图：64px 棋盘 + 左上角 120px 纯黑块（不对称，能看出列交错有没有生效）。
           不含红/黄，用来把「颜色量化」这个变量彻底排除。 */
        code = ((((x >> 6) + (y >> 6)) & 1) === 0) ? 0 : 1
        if (x < MARK && y < MARK) code = 0
      } else if (PATTERN === 'calib3') {
        /* 标定图 v3 = 楼梯图 + 顶栏换成「奇偶竖条（黑/黄）」。
           楼梯图已知能刷，所以整幅严格满足「每一列都有非白像素」（顶栏 + 底栏各铺满全宽），
           避免四角图那种「中间几百列从上到下全白」的退化列——四角图刷不出来的最可能原因。
           读法：
             · 顶栏出现 1px 细黑黄相间  → 列交错正确（奇偶分配对了）
             · 顶栏变成「左半纯黑、右半纯黄」 → 奇偶反了，把 A0 公式的 2b+1 / 1102-2b 对调
             · 楼梯是一条自左上到右下的单斜线 → 交错正确；出现对称「Λ」双斜线 → 交错没生效
             · 黑条在照片顶部、黄条在底部 → 上下方向正确 */
        code = 1
        if (y < 60) code = (x & 1) ? 2 : 0
        if (y >= H - 60) code = 2
        const band = Math.min(10, Math.floor(x / 50))
        const y0 = 120 + band * 50
        const x1 = band === 10 ? W : band * 50 + 50
        if (y >= y0 && y < y0 + 36 && x >= band * 50 + 4 && x < x1 - 4) code = 0
      } else if (PATTERN === 'quad' || PATTERN === 'quadnoise') {
        /* 四角标定：左上黑 / 右上红 / 左下黄 / 右下留白。
           刷完对一眼颜色在哪个角，就能同时读出列映射对不对、以及上下有没有颠倒。
           quadnoise 版把背景填成伪随机网点：四角仍纯色可读，但整幅不再"几乎全白"
           （quad 版压缩后只有 1789 字节，屏收下 D4 后不启动电泳，怀疑与大片纯色有关）。 */
        code = 1
        if (PATTERN === 'quadnoise') {
          /* 2x2 网点：背景不再是纯白，但压缩率仍远高于照片，
             保证每包不超过 CHUNK（不触发 ISO-DEP 链接传输，先只验证"纯白"这一个变量） */
          let h = (Math.imul(x >> 1, 0x9e3779b1) ^ Math.imul(y >> 1, 0x85ebca77)) >>> 0
          h = (h ^ (h >>> 13)) >>> 0
          h = Math.imul(h, 0xc2b2ae35) >>> 0
          code = ((h ^ (h >>> 16)) & 1) === 0 ? 0 : 1
        }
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
 *  a0   = 偶数下标的列进右半屏（本机实测）；a1ref = 参考实现的写法（奇偶相反）。
 *  half = 只把左右两半整体对调，不做交错（用来判断"任何置换都不行"还是"只有交错不行"）。 */
function remapPanel(packed, mode) {
  if (mode === 'none') return packed
  const stride = H / 4
  const out = new Uint8Array(packed.length)
  for (let b = 0; b < W; b += 1) {
    let t
    if (mode === 'half') {
      t = b < W / 2 ? b + W / 2 : b - W / 2
    } else if (mode === 'swap01') {
      t = b === 0 ? 1 : (b === 1 ? 0 : b)
    } else if (mode === 'a0') {
      t = b < W / 2 ? 2 * b + 1 : 2 * (W - 1) - 2 * b
    } else {
      t = b < W / 2 ? 2 * b : 2 * W - 1 - 2 * b
    }
    out.set(packed.subarray(b * stride, (b + 1) * stride), t * stride)
  }
  return out
}

function flipY(codes) {
  for (let y = 0; y < H / 2; y += 1) {
    for (let x = 0; x < W; x += 1) {
      const a = y * W + x
      const b = (H - 1 - y) * W + x
      const tmp = codes[a]
      codes[a] = codes[b]
      codes[b] = tmp
    }
  }
  return codes
}

/* 两个上下方向各打一份，用来分离"映射对不对"和"上下颠倒" */
const codesPlain = buildCodes()
const codesFlipped = flipY(Uint8Array.from(codesPlain))
const packedPlain = packCodes(codesPlain)
const packedFlipped = packCodes(codesFlipped)
if (packedPlain.length !== (W * H) / 4) throw new Error('packed size mismatch')

/** 纯字面量 LZO1X 流（与参考实现 qpoll_codec.literal_lzo 一致）：
 *  头 1~8 字节描述字面量长度，接原始数据，最后 0x11 00 00 结束标记。 */
function lzoLiteral(raw) {
  const out = []
  if (raw.length <= 238) {
    out.push(17 + raw.length)
  } else {
    out.push(0)
    let rest = raw.length - 18
    while (rest > 255) {
      out.push(0)
      rest -= 255
    }
    out.push(rest)
  }
  for (const b of raw) out.push(b)
  out.push(0x11, 0x00, 0x00)
  return Uint8Array.from(out)
}

/** 把 2bpp 点阵切成 D3 包：每 BLOCK 字节一块 LZO，每 CHUNK 字节一个子包。 */
function makeBlob(data) {
  const chunkSize = LZO_MODE === 'literal' ? 240 : CHUNK
  const compress = LZO_MODE === 'literal' ? lzoLiteral : lzoCompress
  const packets = []
  const lengths = []
  let blockIndex = 0

  for (let start = 0; start < data.length; start += BLOCK, blockIndex += 1) {
    const block = data.subarray(start, Math.min(start + BLOCK, data.length))
    const compressed = compress(block)
    if (LZO_MODE !== 'literal' && lzoDecompress(compressed, block.length).length !== block.length) {
      throw new Error(`LZO round-trip failed on block ${blockIndex}`)
    }
    let sub = 0
    for (let i = 0; i < compressed.length; i += chunkSize, sub += 1) {
      const piece = compressed.subarray(i, Math.min(i + chunkSize, compressed.length))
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
  return { count: packets.length, lengths, offsets, blob }
}

/* 同一张图出两份：a = 带列交错（PANEL_MAP），b = 直通。
   探针每轮交替发一份，一次烧录就能看出「不刷新」到底是图的问题还是映射的问题。 */
/** 按"每 G 列一组"的交错粒度求逆映射。
 *
 *  物理模型 M_G：数据流每 G 列为一组，组号 k 交替送进左右两个半屏——
 *    偶数 k → 左半屏第 (k/2)*G .. 列（正序）
 *    奇数 k → 右半屏，从最右边往回排（反序）
 *  G=1 时退化为我们之前用的 a0 公式（已核对一致）。
 *  每组列数必须是偶数，否则左右半屏组数不等，G ∈ {1,2,3,4,6,...}（552/G 为偶数）。 */
function granularityMap(G) {
  const phys = new Int32Array(W) /* 数据块下标 -> 物理列 */
  for (let b = 0; b < W; b += 1) {
    const k = Math.floor(b / G)
    const r = b % G
    phys[b] = (k % 2 === 0)
      ? Math.floor(k / 2) * G + r
      : (W - 1) - Math.floor(k / 2) * G - r
  }
  /* 求逆：图像列 p 要放进哪个数据块 */
  const inv = new Int32Array(W)
  for (let b = 0; b < W; b += 1) inv[phys[b]] = b
  return inv
}

/** 按粒度 G 重排：图像列 p 的数据块（W-1-p）搬到 inv[p]。 */
function remapGranularity(packed, G) {
  const stride = H / 4
  const inv = granularityMap(G)
  const out = new Uint8Array(packed.length)
  for (let p = 0; p < W; p += 1) {
    out.set(packed.subarray((W - 1 - p) * stride, (W - p) * stride), inv[p] * stride)
  }
  return out
}

/* A = 交错 + 已翻转上下（这是"理论正确"的组合，屏上应是一条自左上到右下的斜线）
   B = 直通 + 已翻转上下（对照组）
   C = 交错 + 未翻转（就是之前那些"不对"的画面，拿来对比确认差异只在上下） */
/** 从实测照片反推出的 A0 排布（"中心向两侧"交错）。
 *
 *  屏端实测：奇数数据块 b → 物理列 (551-b)/2（左半屏，从中心往左）
 *            偶数数据块 b → 物理列 276 + b/2（右半屏，从中心往右）
 *  它的逆：图像列 p 要放进数据块
 *            p >= 276 → t = 2*(p-276)
 *            p <  276 → t = 551 - 2*p
 *
 *  依据（楼梯图直通+上下翻转那张照片）：原图右端黄色块(x=512..551) 出现在顶部正中
 *  40px 宽；原图左端红色块(x=0..39) 出现在顶部左右两角各 20px；楼梯两臂在顶部张开
 *  到左右角、底部收敛到中央。 */
function remapCenterOut(packed) {
  const stride = H / 4
  const out = new Uint8Array(packed.length)
  for (let p = 0; p < W; p += 1) {
    const t = p >= W / 2 ? 2 * (p - W / 2) : (W - 1) - 2 * p
    out.set(packed.subarray((W - 1 - p) * stride, (W - p) * stride), t * stride)
  }
  return out
}

/** "中心向外"交错的通用版本：每 G 列一组，组号 k 交替从中心往两侧铺。
 *  偶数组 k → 右半屏 276 + (k/2)*G + r
 *  奇数组 k → 左半屏 551 - (k/2)*G - r
 *  G=1 退化为 remapCenterOut（已由照片验证的模型）；G>1 是"粗粒度"版本，
 *  照片分辨不出粒度，只能靠实测哪一个既刷得出来、画面又正确。 */
function remapCenterGranularity(packed, G) {
  const stride = H / 4
  const phys = new Int32Array(W)
  for (let b = 0; b < W; b += 1) {
    const k = Math.floor(b / G)
    const r = b % G
    /* 偶数 k：右半屏从中心往右（276,277,...）
       奇数 k：左半屏从中心往左（275,274,...）
       注意左半屏必须从 W/2-1 起算，不能写成 W-1，否则两半撞进同一段区间、
       另一半的列没人写、剩下的字节全是 0x00 —— 屏上就会是一条整高的黑带。 */
    phys[b] = (k % 2 === 0)
      ? (W / 2 + Math.floor(k / 2) * G + r)
      : ((W / 2 - 1) - Math.floor(k / 2) * G - r)
  }
  const inv = new Int32Array(W).fill(-1)
  for (let b = 0; b < W; b += 1) inv[phys[b]] = b
  for (let p = 0; p < W; p += 1) {
    if (inv[p] < 0) throw new Error(`粒度 G=${G} 映射不是双射：物理列 ${p} 没人写`)
  }

  const out = new Uint8Array(packed.length)
  for (let p = 0; p < W; p += 1) {
    out.set(packed.subarray((W - 1 - p) * stride, (W - p) * stride), inv[p] * stride)
  }
  return out
}

/** 中心向外的**另一种奇偶**（B 版）。
 *  屏端模型 B：偶数块 b → 275 - b/2（左半屏，中心往左）；奇数块 b → 276 + (b-1)/2（右半屏）。
 *  它和 A 版在"直通照片"上完全等价（楼梯块同时含奇偶列，两臂位置一样），只能用逆映射区分。
 *  逆：p <= 275 → t = 550 - 2p；p >= 276 → t = 2*(p-276) + 1。 */
function remapCenterOutB(packed) {
  const stride = H / 4
  const out = new Uint8Array(packed.length)
  const seen = new Uint8Array(W)
  for (let p = 0; p < W; p += 1) {
    const t = p <= W / 2 - 1 ? (W - 2) - 2 * p : 2 * (p - W / 2) + 1
    if (t < 0 || t >= W || seen[t]) throw new Error(`中心向外 B 版映射非双射（p=${p}, t=${t}）`)
    seen[t] = 1
    out.set(packed.subarray((W - 1 - p) * stride, (W - p) * stride), t * stride)
  }
  return out
}

/** 从 552x768 的 RGB raw（由 PowerShell 从 PNG/JPG 合成）读出四色码。
 *  DITHER=1 时用 Atkinson 误差扩散（照片用），否则最近邻（图标/线稿用）。 */
function codesFromRaw(path: string) {
  const raw = readFileSync(path)
  if (raw.length !== W * H * 3) throw new Error(`raw 尺寸不符：${raw.length}`)
  const pal = [[0, 0, 0], [255, 255, 255], [245, 205, 0], [200, 0, 0]]
  const c = new Uint8Array(W * H)

  if (process.env.DITHER !== '1') {
    for (let i = 0; i < W * H; i++) {
      const r = raw[i * 3], g = raw[i * 3 + 1], b = raw[i * 3 + 2]
      let best = 1, bestD = Infinity
      for (let k = 0; k < 4; k++) {
        const dr = r - pal[k][0], dg = g - pal[k][1], db = b - pal[k][2]
        const d = dr * dr * 2 + dg * dg * 4 + db * db * 3
        if (d < bestD) { bestD = d; best = k }
      }
      c[i] = best
    }
    return c
  }

  /* Atkinson：6 个邻居各分 1/8 误差 */
  const err = new Float32Array(W * H * 3)
  const NEI = [[1, 0], [2, 0], [-1, 1], [0, 1], [1, 1], [0, 2]]
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    const i = y * W + x, o = i * 3
    const r = Math.max(0, Math.min(255, raw[o] + err[o]))
    const g = Math.max(0, Math.min(255, raw[o + 1] + err[o + 1]))
    const b = Math.max(0, Math.min(255, raw[o + 2] + err[o + 2]))
    let best = 1, bestD = Infinity
    for (let k = 0; k < 4; k++) {
      const dr = r - pal[k][0], dg = g - pal[k][1], db = b - pal[k][2]
      const d = dr * dr * 2 + dg * dg * 4 + db * db * 3
      if (d < bestD) { bestD = d; best = k }
    }
    c[i] = best
    const er = (r - pal[best][0]) / 8, eg = (g - pal[best][1]) / 8, eb = (b - pal[best][2]) / 8
    for (const [dx, dy] of NEI) {
      const nx = x + dx, ny = y + dy
      if (nx < 0 || nx >= W || ny >= H) continue
      const no = (ny * W + nx) * 3
      err[no] += er; err[no + 1] += eg; err[no + 2] += eb
    }
  }
  return c
}

const packedStair = packCodes(flipY(codesStair()))
const iconRaw = process.env.ICON_RAW
const packedIcon = iconRaw ? packCodes(flipY(codesFromRaw(iconRaw))) : packedStair
const variantA = makeBlob(remapCenterOut(packedIcon))
const variantB = makeBlob(remapPanel(packedIcon, 'none'))
const variantC = makeBlob(partialCenterOut(packedIcon, 240))

const hex = (buf, perLine = 16) => {
  const lines = []
  for (let i = 0; i < buf.length; i += perLine) {
    const slice = buf.subarray(i, Math.min(i + perLine, buf.length))
    lines.push('    ' + Array.from(slice, b => '0x' + b.toString(16).padStart(2, '0')).join(', '))
  }
  return lines.join(',\n')
}

const emit = (key, v, map) => `
/* 变体 ${key}：PANEL_MAP=${map}，${v.count} 个 D3 包，共 ${v.blob.length} 字节 */
#define EPD_PKT_COUNT_${key.toUpperCase()} ${v.count}

static const uint8_t k_epd_blob_${key}[] = {
${hex(v.blob)}
};

static const uint32_t k_epd_off_${key}[] = {
${v.offsets.map(o => '    ' + o).join(',\n')}
};

static const uint16_t k_epd_len_${key}[] = {
${v.lengths.map(o => '    ' + o).join(',\n')}
};
`

const out = `/* 自动生成：node --experimental-strip-types tools/gen_test_packets.ts
 * 552x768 测试图，PATTERN=${PATTERN} YFLIP=${YFLIP ? 1 : 0}，三个映射/内容变体 */
#pragma once

#include <stdint.h>
${emit('a', variantA, '阶梯排布 240 列')}${emit('b', variantB, '阶梯排布 360 列')}${emit('c', variantC, '阶梯排布 480 列')}`

writeFileSync(join(here, '../main/epd_test_image.h'), out)
console.log(`A(中心A): packets=${variantA.count} blob=${variantA.blob.length}`)
console.log(`B(直通): packets=${variantB.count} blob=${variantB.blob.length}`)
console.log(`C(纯白): packets=${variantC.count} blob=${variantC.blob.length}`)
