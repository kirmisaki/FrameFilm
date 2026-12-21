// 喔Ink：用设备的 NFC 给华为 3.98" 无源四色墨水屏刷图
//
// 交互与主 Film（照片转换）页一致：上传 → 算法/强度/对比度/饱和度 → 预览（可拖动/缩放/旋转）
// → 发送。区别只有两点：画布固定 552x768，且调色板只有四色（黑/白/黄/红）。
//
// 这是"主机侧算、设备侧只转发"的方案：
//   画布 552x768 → 四色量化 → 2bpp 列优先反向打包
//   → 每 2000 字节 LZO1X 压缩 → 每 250 字节一个 7 字节 D3 包头
//   → 整块 blob 经 BLE 0x70~0x74 交给设备 → 设备用 NFC 直发屏幕
//
// 之所以把压缩与打包放在浏览器：设备端只需要"收整块数据 + 按 ISO-DEP 转发"，
// 不必在固件里实现 LZO 压缩器与图像量化，flash 与 RAM 都省。
(function (root) {
    'use strict';

    var W = 552;
    var H = 768;
    var BLOCK = 2000;      // D3 压缩分块（与参考实现一致，改了这个屏幕解不开）
    var CHUNK = 250;       // 应用层子包（固定值，标签按这个边界重组压缩流）
    var BLE_CHUNK = 176;   // 单次 BLE DATA 负载上限（4 字节偏移 + 176 ≤ 事件负载 191）

    var CH_BEGIN = 0x70;
    var CH_DATA = 0x71;
    var CH_COMMIT = 0x72;
    var CH_STATUS = 0x73;
    var CH_ABORT = 0x74;
    var CH_CAPABILITIES = 0x59;

    /* 设备端状态（与固件 app_woink 的定义一一对应） */
    var ST_SCAN = 0;
    var ST_DETECTED = 1;
    var ST_RECEIVING = 2;
    var ST_FLASHING = 3;
    var ST_DONE = 4;
    var ST_ERROR = 5;

    /* 华为四色屏调色板：色码即 2bpp 值（0 黑 / 1 白 / 2 黄 / 3 红） */
    var PALETTE = [
        { r: 0, g: 0, b: 0, code: 0 },
        { r: 255, g: 255, b: 255, code: 1 },
        { r: 245, g: 205, b: 0, code: 2 },
        { r: 200, g: 0, b: 0, code: 3 }
    ];
    var PALETTE_METRIC = new Float64Array([0, 0, 0, 255, 255, 255, 245, 205, 0, 200, 0, 0]);

    /* 误差扩散核：dx, dy, 权重 */
    var RULES = {
        floydSteinberg: [
            [1, 0, 7 / 16], [-1, 1, 3 / 16], [0, 1, 5 / 16], [1, 1, 1 / 16]
        ],
        atkinson: [
            [1, 0, 1 / 8], [2, 0, 1 / 8],
            [-1, 1, 1 / 8], [0, 1, 1 / 8], [1, 1, 1 / 8],
            [0, 2, 1 / 8]
        ],
        stucki: [
            [1, 0, 8 / 42], [2, 0, 4 / 42],
            [-2, 1, 2 / 42], [-1, 1, 4 / 42], [0, 1, 8 / 42], [1, 1, 4 / 42], [2, 1, 2 / 42],
            [-2, 2, 1 / 42], [-1, 2, 2 / 42], [0, 2, 4 / 42], [1, 2, 2 / 42], [2, 2, 1 / 42]
        ]
    };

    /* Bayer 4x4（0..15，按 16 归一化） */
    var BAYER4 = [
        0, 8, 2, 10,
        12, 4, 14, 6,
        3, 11, 1, 9,
        15, 7, 13, 5
    ];

    /* ================= LZO1X 压缩器 ================= */
    /* 移植自 design/NFC-card-reader-main/web/src/core/epd/lzo.ts（LZ👌 / MIT），
       只保留压缩：设备侧由屏幕固件解压，浏览器不需要解压路径。 */
    var HASH_SIZE = 0x4000;
    var MAX_DIST = 0xbfff;
    var MAX_MATCH_LEN = 0x800;
    var BUF_SIZE = MAX_DIST + MAX_MATCH_LEN;
    var UINT16_MAX = 0xffff;
    var M1_MAX_OFFSET = 0x0400;
    var M2_MAX_OFFSET = 0x0800;
    var M3_MAX_OFFSET = 0x4000;
    var M2_MIN_LEN = 3;
    var M2_MAX_LEN = 8;
    var M3_MAX_LEN = 33;
    var M4_MAX_LEN = 9;
    var M1_MARKER = 0x00;
    var M3_MARKER = 0x20;
    var M4_MARKER = 0x10;
    var MAX_MATCH_BY_LENGTH_LEN = 34;

    function lzoWorstSize(size) {
        return size + Math.floor(size / 16) + 64 + 3;
    }

    function LzoDict() {
        this.head = new Uint16Array(HASH_SIZE);
        this.chainSize = new Uint16Array(HASH_SIZE);
        this.chain = new Uint16Array(BUF_SIZE);
        this.bestLen = new Uint16Array(BUF_SIZE);
        this.head2 = new Uint16Array(1 << 16);
        this.buffer = new Uint8Array(BUF_SIZE + MAX_MATCH_LEN);
    }

    function LzoCompressor() {
        this.dict = new LzoDict();
        this.src = new Uint8Array(0);
        this.srcEnd = 0;
        this.inp = 0;
        this.windSize = 0;
        this.windBegin = 0;
        this.windEnd = 0;
        this.cycle1Countdown = 0;
        this.bufSize = 0;
        this.bufPointer = 0;
        this.lbOffset = 0;
        this.lbLength = 0;
        this.bestOffset = new Uint32Array(MAX_MATCH_BY_LENGTH_LEN);
    }

    LzoCompressor.prototype.compress = function (source) {
        var out = new Uint8Array(lzoWorstSize(source.length));
        var outLength = 0;
        var literalLength = 0;
        var literalPointer = 0;

        this.initState(source);
        literalPointer = this.inp;
        this.advance(false);

        while (this.bufSize > 0) {
            if (literalLength === 0) {
                literalPointer = this.bufPointer;
            }
            if (this.lbLength < 2 ||
                (this.lbLength === 2 &&
                    (this.lbOffset > M1_MAX_OFFSET || literalLength === 0 || literalLength >= 4)) ||
                (this.lbLength === 2 && outLength === 0) ||
                (outLength === 0 && literalLength === 0)) {
                this.lbLength = 0;
            } else if (this.lbLength === M2_MIN_LEN &&
                       this.lbOffset > M1_MAX_OFFSET + M2_MAX_OFFSET &&
                       literalLength >= 4) {
                this.lbLength = 0;
            }
            if (this.lbLength === 0) {
                literalLength += 1;
                this.advance(false);
                continue;
            }
            this.findBetterMatch();
            outLength = this.encodeLiteralRun(out, outLength, literalPointer, literalLength);
            outLength = this.encodeLookbackMatch(out, outLength, literalLength);
            literalLength = 0;
            this.advance(true);
        }

        outLength = this.encodeLiteralRun(out, outLength, literalPointer, literalLength);
        out[outLength++] = M4_MARKER | 1;
        out[outLength++] = 0;
        out[outLength++] = 0;
        return out.subarray(0, outLength);
    };

    LzoCompressor.prototype.initState = function (source) {
        this.dict.chainSize.fill(0);
        this.dict.head2.fill(UINT16_MAX);
        this.src = source;
        this.srcEnd = source.length;
        this.inp = 0;
        this.cycle1Countdown = MAX_DIST;
        this.windSize = Math.min(source.length, MAX_MATCH_LEN);
        this.windBegin = 0;
        this.windEnd = this.windSize;
        this.dict.buffer.set(source.subarray(0, this.windSize), 0);
        this.inp = this.windSize;
        if (this.windEnd === BUF_SIZE) {
            this.windEnd = 0;
        }
        if (this.windSize < 3) {
            this.dict.buffer.fill(0, this.windBegin + this.windSize, this.windBegin + this.windSize + 3);
        }
    };

    LzoCompressor.prototype.getByte = function () {
        var buffer = this.dict.buffer;
        if (this.inp >= this.srcEnd) {
            if (this.windSize > 0) {
                this.windSize -= 1;
            }
            buffer[this.windEnd] = 0;
            if (this.windEnd < MAX_MATCH_LEN) {
                buffer[BUF_SIZE + this.windEnd] = 0;
            }
        } else {
            buffer[this.windEnd] = this.src[this.inp];
            if (this.windEnd < MAX_MATCH_LEN) {
                buffer[BUF_SIZE + this.windEnd] = this.src[this.inp];
            }
            this.inp += 1;
        }
        this.windEnd += 1;
        if (this.windEnd === BUF_SIZE) {
            this.windEnd = 0;
        }
        this.windBegin += 1;
        if (this.windBegin === BUF_SIZE) {
            this.windBegin = 0;
        }
    };

    LzoCompressor.prototype.posToOffset = function (pos) {
        return this.windBegin > pos ? this.windBegin - pos : BUF_SIZE - (pos - this.windBegin);
    };

    LzoCompressor.prototype.makeKey3 = function (offset) {
        var data = this.dict.buffer;
        var a = data[offset];
        var b = data[offset + 1];
        var c = data[offset + 2];
        var mixed = ((((a << 5) ^ b) << 5) ^ c) >>> 0;
        return ((Math.imul(0x9f5f, mixed) >>> 0) >>> 5) & 0x3fff;
    };

    LzoCompressor.prototype.makeKey2 = function (offset) {
        var data = this.dict.buffer;
        return (data[offset] ^ (data[offset + 1] << 8)) >>> 0;
    };

    LzoCompressor.prototype.resetNextInputEntry = function () {
        if (this.cycle1Countdown === 0) {
            var key3 = this.makeKey3(this.windEnd);
            if (this.dict.chainSize[key3] > 0) {
                this.dict.chainSize[key3] -= 1;
            }
            var key2 = this.makeKey2(this.windEnd);
            if (this.dict.head2[key2] === this.windEnd) {
                this.dict.head2[key2] = UINT16_MAX;
            }
        } else {
            this.cycle1Countdown -= 1;
        }
    };

    LzoCompressor.prototype.advance = function (skip) {
        var dict = this.dict;
        var buffer = dict.buffer;
        var i;

        if (skip) {
            for (i = 0; i < this.lbLength - 1; i += 1) {
                this.resetNextInputEntry();
                var skipKey = this.makeKey3(this.windBegin);
                dict.chain[this.windBegin] = dict.chainSize[skipKey] === 0 ? UINT16_MAX : dict.head[skipKey];
                dict.head[skipKey] = this.windBegin;
                dict.bestLen[this.windBegin] = MAX_MATCH_LEN + 1;
                dict.chainSize[skipKey] += 1;
                dict.head2[this.makeKey2(this.windBegin)] = this.windBegin;
                this.getByte();
            }
        }

        var lbLength = 1;
        var lbOffset = 0;
        var lbPos = 0;
        var bestPos = new Uint32Array(MAX_MATCH_BY_LENGTH_LEN);

        var key3 = this.makeKey3(this.windBegin);
        var matchPos = dict.chainSize[key3] === 0 ? UINT16_MAX : dict.head[key3];
        dict.chain[this.windBegin] = matchPos;
        var matchCount = dict.chainSize[key3];
        dict.chainSize[key3] += 1;
        if (matchCount > MAX_MATCH_LEN) {
            matchCount = MAX_MATCH_LEN;
        }
        dict.head[key3] = this.windBegin;

        var bestChar = buffer[this.windBegin];
        var bestLength = lbLength;
        if (lbLength >= this.windSize) {
            if (this.windSize === 0) {
                bestChar = -1;
            }
            lbOffset = 0;
            dict.bestLen[this.windBegin] = MAX_MATCH_LEN + 1;
        } else {
            var key2 = this.makeKey2(this.windBegin);
            var head2Pos = dict.head2[key2];
            if (head2Pos !== UINT16_MAX) {
                if (bestPos[2] === 0) {
                    bestPos[2] = head2Pos + 1;
                }
                if (lbLength < 2) {
                    lbLength = 2;
                    lbPos = head2Pos;
                }
            }
            if (lbLength >= 2 && this.windSize >= 3) {
                var pos = matchPos;
                for (i = 0; i < matchCount; i += 1) {
                    var length = 0;
                    var limit = this.windSize;
                    while (length < limit && buffer[this.windBegin + length] === buffer[pos + length]) {
                        length += 1;
                    }
                    if (length < 2) {
                        pos = dict.chain[pos];
                        continue;
                    }
                    if (length < MAX_MATCH_BY_LENGTH_LEN && bestPos[length] === 0) {
                        bestPos[length] = pos + 1;
                    }
                    if (length > lbLength) {
                        lbLength = length;
                        lbPos = pos;
                        if (length === this.windSize || length > dict.bestLen[pos]) {
                            pos = dict.chain[pos];
                            break;
                        }
                    }
                    pos = dict.chain[pos];
                }
            }
            if (lbLength > bestLength) {
                lbOffset = this.posToOffset(lbPos);
            }
            dict.bestLen[this.windBegin] = lbLength;
            for (var index = 2; index < MAX_MATCH_BY_LENGTH_LEN; index += 1) {
                this.bestOffset[index] = bestPos[index] > 0 ? this.posToOffset(bestPos[index] - 1) : 0;
            }
        }

        this.resetNextInputEntry();
        dict.head2[this.makeKey2(this.windBegin)] = this.windBegin;
        this.getByte();

        if (bestChar < 0) {
            this.bufSize = 0;
            lbLength = 0;
        } else {
            this.bufSize = this.windSize + 1;
        }
        this.bufPointer = this.inp - this.bufSize;
        this.lbOffset = lbOffset;
        this.lbLength = lbLength;
    };

    LzoCompressor.prototype.findBetterMatch = function () {
        var bestOffset = this.bestOffset;
        var lbLength = this.lbLength;
        var lbOffset = this.lbOffset;
        if (lbLength <= M2_MIN_LEN || lbOffset <= M2_MAX_OFFSET) {
            return;
        }
        if (lbOffset > M2_MAX_OFFSET && lbLength >= M2_MIN_LEN + 1 && lbLength <= M2_MAX_LEN + 1 &&
            bestOffset[lbLength - 1] !== 0 && bestOffset[lbLength - 1] <= M2_MAX_OFFSET) {
            lbLength -= 1;
            lbOffset = bestOffset[lbLength];
        } else if (lbOffset > M3_MAX_OFFSET && lbLength >= M4_MAX_LEN + 1 && lbLength <= M2_MAX_LEN + 2 &&
                   bestOffset[lbLength - 2] !== 0 && bestOffset[lbLength] <= M2_MAX_OFFSET) {
            lbLength -= 2;
            lbOffset = bestOffset[lbLength];
        } else if (lbOffset > M3_MAX_OFFSET && lbLength >= M4_MAX_LEN + 1 && lbLength <= M3_MAX_LEN + 1 &&
                   bestOffset[lbLength - 1] !== 0 && bestOffset[lbLength - 2] <= M3_MAX_OFFSET) {
            lbLength -= 1;
            lbOffset = bestOffset[lbLength];
        }
        this.lbLength = lbLength;
        this.lbOffset = lbOffset;
    };

    LzoCompressor.prototype.encodeLiteralRun = function (out, outLength, literalPointer, literalLength) {
        var length = outLength;
        if (length === 0 && literalLength <= 238) {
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
        out.set(this.src.subarray(literalPointer, literalPointer + literalLength), length);
        return length + literalLength;
    };

    LzoCompressor.prototype.encodeLookbackMatch = function (out, outLength, lastLiteralLength) {
        var length = outLength;
        var lbLength = this.lbLength;
        var lbOffset = this.lbOffset;

        if (lbLength === 2) {
            lbOffset -= 1;
            out[length++] = M1_MARKER | ((lbOffset & 0x3) << 2);
            out[length++] = lbOffset >> 2;
        } else if (lbLength <= M2_MAX_LEN && lbOffset <= M2_MAX_OFFSET) {
            lbOffset -= 1;
            out[length++] = ((lbLength - 1) << 5) | ((lbOffset & 0x7) << 2);
            out[length++] = lbOffset >> 3;
        } else if (lbLength === M2_MIN_LEN && lbOffset <= M1_MAX_OFFSET + M2_MAX_OFFSET &&
                   lastLiteralLength >= 4) {
            lbOffset -= 1 + M2_MAX_OFFSET;
            out[length++] = M1_MARKER | ((lbOffset & 0x3) << 2);
            out[length++] = lbOffset >> 2;
        } else if (lbOffset <= M3_MAX_OFFSET) {
            lbOffset -= 1;
            if (lbLength <= M3_MAX_LEN) {
                out[length++] = M3_MARKER | (lbLength - 2);
            } else {
                lbLength -= M3_MAX_LEN;
                out[length++] = M3_MARKER;
                var rest = lbLength;
                while (rest > 255) {
                    out[length++] = 0;
                    rest -= 255;
                }
                out[length++] = rest;
            }
            out[length++] = (lbOffset << 2) & 0xff;
            out[length++] = (lbOffset >>> 6) & 0xff;
        } else {
            lbOffset -= 0x4000;
            if (lbLength <= M4_MAX_LEN) {
                out[length++] = M4_MARKER | ((lbOffset & 0x4000) >> 11) | (lbLength - 2);
            } else {
                lbLength -= M4_MAX_LEN;
                out[length++] = M4_MARKER | ((lbOffset & 0x4000) >> 11);
                var rest4 = lbLength;
                while (rest4 > 255) {
                    out[length++] = 0;
                    rest4 -= 255;
                }
                out[length++] = rest4;
            }
            out[length++] = (lbOffset << 2) & 0xff;
            out[length++] = (lbOffset >>> 6) & 0xff;
        }
        return length;
    };

    var lzo = new LzoCompressor();

    /* ================= 四色量化 ================= */

    function clamp8(value) {
        return value < 0 ? 0 : (value > 255 ? 255 : value);
    }

    /** 最近色（RGB 欧氏距离，与参考实现一致） */
    function nearestIndex(r, g, b, metric) {
        var best = 0;
        var bestDistance = Number.MAX_VALUE;
        for (var index = 0, offset = 0; offset < metric.length; index += 1, offset += 3) {
            var dr = r - metric[offset];
            var dg = g - metric[offset + 1];
            var db = b - metric[offset + 2];
            var distance = dr * dr + dg * dg + db * db;
            if (distance < bestDistance) {
                bestDistance = distance;
                best = index;
            }
        }
        return best;
    }

    /**
     * @brief 把 RGBA 像素量化成四色码（0..3）
     *
     * @param rgba   ImageData.data
     * @param algo   atkinsonEnhanced / floydSteinberg / atkinson / stucki / bayer / nearest
     * @param strength 抖动强度（1.0 = 原强度，0 = 等同最近色）
     */
    function quantize(rgba, algo, strength) {
        var codes = new Uint8Array(W * H);
        var metric = PALETTE_METRIC;
        var i;
        var x;
        var y;

        if (algo !== 'atkinsonEnhanced' && algo !== 'floydSteinberg' &&
            algo !== 'atkinson' && algo !== 'stucki') {
            if (algo === 'bayer' && strength > 0) {
                var amplitude = 64 * strength;
                for (y = 0; y < H; y += 1) {
                    for (x = 0; x < W; x += 1) {
                        var bo = (y * W + x);
                        var po = bo * 4;
                        var t = (BAYER4[(y & 3) * 4 + (x & 3)] / 16 - 0.5) * amplitude;
                        codes[bo] = nearestIndex(clamp8(rgba[po] + t), clamp8(rgba[po + 1] + t),
                                                  clamp8(rgba[po + 2] + t), metric);
                    }
                }
                return codes;
            }
            for (i = 0; i < W * H; i += 1) {
                codes[i] = nearestIndex(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2], metric);
            }
            return codes;
        }

        /* atkinsonEnhanced = 参考实现的整除误差扩散（1/8 权重 + x=0 左下回绕），
           与厂商 App 的固定向量逐位一致；其余核按连续误差扩散。 */
        var truncate = (algo === 'atkinsonEnhanced');
        var wrapLeft = truncate;
        var rule = (algo === 'atkinsonEnhanced' || algo === 'atkinson') ? RULES.atkinson : RULES[algo];
        var work = new Float32Array(W * H * 3);

        for (i = 0; i < W * H; i += 1) {
            work[i * 3] = rgba[i * 4];
            work[i * 3 + 1] = rgba[i * 4 + 1];
            work[i * 3 + 2] = rgba[i * 4 + 2];
        }

        for (y = 0; y < H; y += 1) {
            for (x = 0; x < W; x += 1) {
                var index = y * W + x;
                var offset = index * 3;
                var red = clamp8(work[offset]);
                var green = clamp8(work[offset + 1]);
                var blue = clamp8(work[offset + 2]);

                var choice = nearestIndex(red, green, blue, metric);
                codes[index] = choice;

                var entry = PALETTE[choice];
                var errorR = red - entry.r;
                var errorG = green - entry.g;
                var errorB = blue - entry.b;

                var truncR = 0;
                var truncG = 0;
                var truncB = 0;
                if (truncate) {
                    /* 整除扩散：权重固定 1/8，误差先量化到整数再发给每个邻居 */
                    truncR = Math.trunc(errorR * strength / 8);
                    truncG = Math.trunc(errorG * strength / 8);
                    truncB = Math.trunc(errorB * strength / 8);
                }

                for (var k = 0; k < rule.length; k += 1) {
                    var item = rule[k];
                    var nx = x + item[0];
                    var ny = y + item[1];
                    if (nx < 0) {
                        if (!wrapLeft) {
                            continue;
                        }
                        nx = W - 1;
                        ny = y;
                    }
                    if (nx >= W || ny < 0 || ny >= H) {
                        continue;
                    }
                    var target = (ny * W + nx) * 3;
                    var scaledR;
                    var scaledG;
                    var scaledB;
                    if (truncate) {
                        scaledR = truncR;
                        scaledG = truncG;
                        scaledB = truncB;
                    } else {
                        scaledR = errorR * strength * item[2];
                        scaledG = errorG * strength * item[2];
                        scaledB = errorB * strength * item[2];
                    }
                    work[target] += scaledR;
                    work[target + 1] += scaledG;
                    work[target + 2] += scaledB;
                }
            }
        }
        return codes;
    }

    /**
     * @brief 2bpp 打包（A1 屏体：直通排布）
     *
     * 每字节 4 像素，列优先：x 从宽-1 到 0，y 从高-1 到 0 每 4 行一字节，MSB 优先。
     * 与参考实现 qpoll_codec.pack_codes 一致；A0 屏体的差异不在这一步，见 mapPanelType()。
     */
    function packCodes(codes) {
        var packed = new Uint8Array((W * H) / 4);
        var offset = 0;

        for (var x = W - 1; x >= 0; x -= 1) {
            for (var y = H - 1; y >= 0; y -= 4) {
                var value = 0;

                for (var bit = 0; bit < 4; bit += 1) {
                    value |= codes[(y - bit) * W + x] << (6 - 2 * bit);
                }
                packed[offset++] = value;
            }
        }
        return packed;
    }

    /**
     * @brief 把打包结果的每一列做上下翻转（等价于先把图片上下翻转再打包）
     *
     * 打包格式：每列 stride=H/4 字节，字节按 y 从 H-1 递减、每字节装 y..y-3 四个像素（MSB 先）。
     * 所以"上下翻转"= 列内字节顺序取反 + 每个字节内 2bit 像素对位置取反。
     */
    function flipPackedY(packed) {
        var stride = H / 4;
        var out = new Uint8Array(packed.length);

        for (var col = 0; col < W; col += 1) {
            var base = col * stride;

            for (var i = 0; i < stride; i += 1) {
                var b = packed[base + i];

                out[base + stride - 1 - i] =
                    ((b & 3) << 6) | ((b & 12) << 2) | ((b & 48) >> 2) | ((b & 192) >> 6);
            }
        }
        return out;
    }

    /**
     * @brief A0 / A1 屏体的列映射
     *
     * 打包结果按"列"排布：共 W 列，每列 stride = H/4 字节。
     *   'a1'  直通（列顺序与打包一致，A1 屏）
     *   'a0'  上下翻转 + 中心向外交错：
     *         图第 p 列应落在第 t(p) 块，p < W/2 时 t = (W-1) - 2p，否则 t = 2(p - W/2)。
     *         （旧写法"前半→偶数位、后半反向→奇数位 + 左右半交换"是错的，已废弃）
     *
     * 该映射由 tools/nfc_epd_probe 实机标定：用这套排布 + 保持载波等 DE 空闲约 32s，
     * 屏可正确显示（实测拍立得图标居中、比例正确）。
     *
     * @param packed  packCodes() 的输出
     * @param variant 'a1' | 'a0'
     */
    function mapPanelType(packed, variant) {
        if (variant !== 'a0') {
            return packed;
        }

        var stride = H / 4;
        var flipped = flipPackedY(packed);
        var out = new Uint8Array(packed.length);

        for (var p = 0; p < W; p += 1) {
            var target = (p >= W / 2) ? (2 * (p - W / 2)) : ((W - 1) - 2 * p);

            out.set(flipped.subarray((W - 1 - p) * stride, (W - p) * stride), target * stride);
        }
        return out;
    }

    /** 预览：把量化结果按调色板画回画布（所见即所得） */
    function renderPreview(canvas, codes) {
        var ctx = canvas.getContext('2d');
        var image = ctx.createImageData(W, H);
        var data = image.data;
        for (var i = 0; i < codes.length; i += 1) {
            var entry = PALETTE[codes[i]];
            var o = i * 4;
            data[o] = entry.r;
            data[o + 1] = entry.g;
            data[o + 2] = entry.b;
            data[o + 3] = 255;
        }
        ctx.putImageData(image, 0, 0);
    }

    /* ================= D3 打包 ================= */

    function buildD3Packets(packed) {
        var parts = [];
        var total = 0;
        var blockIndex = 0;

        for (var start = 0; start < packed.length; start += BLOCK, blockIndex += 1) {
            var block = packed.subarray(start, Math.min(start + BLOCK, packed.length));
            var compressed = lzo.compress(block);
            var subIndex = 0;
            for (var i = 0; i < compressed.length; i += CHUNK, subIndex += 1) {
                var piece = compressed.subarray(i, Math.min(i + CHUNK, compressed.length));
                var last = (i + piece.length) === compressed.length;
                var packet = new Uint8Array(7 + piece.length);
                packet[0] = 0xf0;
                packet[1] = 0xd3;
                packet[2] = 0x00;
                packet[3] = last ? 1 : 0;
                packet[4] = piece.length + 2;
                packet[5] = blockIndex & 0xff;
                packet[6] = subIndex & 0xff;
                packet.set(piece, 7);
                parts.push(packet);
                total += packet.length;
            }
        }

        var blob = new Uint8Array(total);
        var offset = 0;
        for (var p = 0; p < parts.length; p += 1) {
            blob.set(parts[p], offset);
            offset += parts[p].length;
        }
        return blob;
    }

    var CRC_TABLE = (function () {
        var table = new Uint32Array(256);
        for (var n = 0; n < 256; n += 1) {
            var c = n;
            for (var k = 0; k < 8; k += 1) {
                c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
            }
            table[n] = c >>> 0;
        }
        return table;
    })();

    function crc32(bytes) {
        var c = 0xffffffff;
        for (var i = 0; i < bytes.length; i += 1) {
            c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
        }
        return (c ^ 0xffffffff) >>> 0;
    }

    /* ================= 页面状态 ================= */
    var m_img = null;         // 原始图片
    var m_rot = 0;            // 0 / 1（旋转 90°）
    var m_scale = 1;          // 绘制缩放
    var m_offX = 0;
    var m_offY = 0;
    var m_dragging = false;
    var m_dragStartX = 0;
    var m_dragStartY = 0;
    var m_dragBaseX = 0;
    var m_dragBaseY = 0;
    var m_pinchStart = 0;
    var m_pinching = false;
    var m_dither = true;
    var m_codes = null;       // 当前四色码（发送时用它打包）
    var m_busy = false;
    var m_caps = null;
    var m_renderTimer = 0;

    function $(id) {
        return document.getElementById(id);
    }

    function hasNfcCapability(caps) {
        return !!caps && caps.length === 5 && caps[0] === 1 && (caps[4] & 0x80) !== 0;
    }

    function connected() {
        return !!(root.ArkDevice && root.ArkDevice.connected());
    }

    /** 只有 NFC 版（n16r8）的 app 框架设备（Ark / Ink）才显示入口卡片 */
    function syncAvailability() {
        var tab = document.querySelector('.frame-tab[data-frame-tab="frame-woink"]');
        if (!tab) {
            return;
        }
        var ok = connected() && hasNfcCapability(m_caps);
        tab.style.display = ok ? '' : 'none';
        if (!ok) {
            var content = $('frame-woink');
            if (content && content.classList.contains('active')) {
                var back = $('frameDetailBack');
                if (back) {
                    back.click();
                }
            }
        }
    }

    function setCapabilities(caps) {
        m_caps = caps || null;
        syncAvailability();
    }

    function updateStatus(message, progress) {
        var status = $('woink-transfer-status');
        var bar = $('woink-transfer-progress-bar');
        var pct = $('woink-transfer-progress');
        /* 进度一定按整数显示：中间计算是浮点，直接拼进文案会出现 81.97322796548666% */
        var value = Math.round(Math.max(0, Math.min(100, progress || 0)));
        if (status) status.textContent = message;
        if (bar) bar.style.width = value + '%';
        if (pct) pct.textContent = value + '%';
    }

    function setDeviceText(text, isError) {
        var el = $('woink-device-state');
        if (!el) return;
        el.textContent = text;
        el.classList.toggle('is-error', !!isError);
    }

    function setControls(enabled) {
        var btn = $('woink-upload-btn');
        if (btn) btn.disabled = !enabled || !m_codes;
        var dl = $('woinkDownloadBtn');
        if (dl) dl.disabled = !m_codes;
    }

    function statusName(code) {
        return ['OK', 'BUSY', 'PARAM', 'ERR 3', 'NO SESSION', 'NO MEM'][code] || ('ERR ' + code);
    }

    /* 屏幕版本：两版屏的像素排布方向相反，默认 A1（当前验证可用的那版）。
       值存在模块变量里，发送时只读它 —— 不依赖下拉框此刻是否还在页面上。 */
    var VARIANT_KEY = 'woink.panelVariant';
    var m_variant = 'a1';

    function variantName(v) {
        return (v === 'a0') ? 'A0' : 'A1';
    }

    function applyVariant(v) {
        m_variant = (v === 'a0') ? 'a0' : 'a1';

        var hint = $('woinkVariantHint');
        if (hint) {
            var text = (m_variant === 'a0')
                ? '当前：A0 —— 上下翻转 + 中心向外交错（实机标定）'
                : '当前：A1 —— 直通排布';

            /* 已经量化出点阵时，把「按当前版本打包后的 CRC」显示出来：
               切换 A0/A1 这个值一定会变，可据此确认选项真的生效了 */
            if (m_codes) {
                var sum = crc32(mapPanelType(packCodes(m_codes), m_variant));
                text += ' · 点阵 CRC ' + ('0000000' + sum.toString(16).toUpperCase()).slice(-8);
            }
            hint.textContent = text;
        }
        try {
            localStorage.setItem(VARIANT_KEY, m_variant);
        } catch (error) { /* 隐私模式禁用存储时忽略 */ }
    }

    function currentVariant() {
        return m_variant;
    }

    function sleep(ms) {
        return new Promise(function (resolve) {
            setTimeout(resolve, ms);
        });
    }

    function u32(value) {
        return [(value >>> 24) & 0xff, (value >>> 16) & 0xff, (value >>> 8) & 0xff, value & 0xff];
    }

    /* ================= 渲染 / 量化 ================= */

    function fitImage(resetOffset) {
        if (!m_img) return;
        var effW = (m_rot === 1) ? H : W;
        var effH = (m_rot === 1) ? W : H;
        m_scale = Math.min(effW / m_img.width, effH / m_img.height);
        if (!isFinite(m_scale) || m_scale <= 0) m_scale = 1;
        if (resetOffset) {
            m_offX = 0;
            m_offY = 0;
        }
    }

    /** 把原图画进画布（居中 + 旋转 + 拖动偏移），与主 Film 页同一套几何 */
    function drawSource(canvas) {
        canvas.width = W;
        canvas.height = H;
        var ctx = canvas.getContext('2d', { willReadFrequently: true });

        ctx.clearRect(0, 0, W, H);
        ctx.save();

        var effW = W;
        var effH = H;
        if (m_rot === 1) {
            ctx.translate(0, H);
            ctx.rotate(-Math.PI / 2);
            effW = H;
            effH = W;
        }

        ctx.fillStyle = '#ffffff';
        ctx.fillRect(0, 0, effW, effH);

        var iw = m_img.width * m_scale;
        var ih = m_img.height * m_scale;
        var dx = (effW - iw) / 2 + m_offX;
        var dy = (effH - ih) / 2 + m_offY;

        ctx.imageSmoothingEnabled = true;
        ctx.imageSmoothingQuality = 'high';
        ctx.drawImage(m_img, 0, 0, m_img.width, m_img.height, dx, dy, iw, ih);
        ctx.restore();
    }

    /** 重绘 + 量化 + 预览（滑动条拖动时按 120ms 去抖） */
    function render(immediate) {
        if (!m_img) return;
        if (!immediate) {
            if (m_renderTimer) clearTimeout(m_renderTimer);
            m_renderTimer = setTimeout(function () {
                m_renderTimer = 0;
                render(true);
            }, 120);
            return;
        }

        var canvas = $('woink-canvas');
        if (!canvas) return;

        drawSource(canvas);
        var ctx = canvas.getContext('2d', { willReadFrequently: true });
        var imageData = ctx.getImageData(0, 0, W, H);

        var contrast = parseFloat($('woinkContrast').value);
        var saturation = parseFloat($('woinkSaturation').value);
        if (typeof root.adjustContrast === 'function') root.adjustContrast(imageData, contrast);
        if (typeof root.adjustSaturation === 'function') root.adjustSaturation(imageData, saturation);

        var algo = $('woinkDitherType').value;
        var strength = parseFloat($('woinkDitherStrength').value);
        m_codes = m_dither ? quantize(imageData.data, algo, strength)
                           : quantize(imageData.data, 'nearest', 0);
        renderPreview(canvas, m_codes);

        if (typeof root.updateCanvasScale === 'function') root.updateCanvasScale();
        setControls(!m_busy);
    }

    function loadFile(file) {
        if (!file) {
            return;
        }
        var reader = new FileReader();
        reader.onload = function (ev) {
            var img = new Image();
            img.onload = function () {
                m_img = img;
                m_rot = 0;
                fitImage(true);
                setDeviceText('图片已就绪，确认效果后点「发送到墨水屏」', false);
                updateStatus('准备传输...', 0);
                render(true);
            };
            img.onerror = function () {
                m_img = null;
                m_codes = null;
                setControls(true);
                showMessage('图片解析失败，请选择有效的图片文件', 'error');
            };
            img.src = ev.target.result;
        };
        reader.readAsDataURL(file);
    }

    function resetAll() {
        m_img = null;
        m_codes = null;
        m_rot = 0;
        m_scale = 1;
        m_offX = 0;
        m_offY = 0;
        m_dither = true;
        var toggle = $('woinkToggleDither');
        if (toggle) {
            toggle.textContent = '禁用抖动';
            toggle.classList.add('active');
        }
        var canvas = $('woink-canvas');
        if (canvas) {
            canvas.width = W;
            canvas.height = H;
            var ctx = canvas.getContext('2d');
            ctx.fillStyle = '#ffffff';
            ctx.fillRect(0, 0, W, H);
        }
        var input = $('woinkImageFile');
        if (input) input.value = '';
        setDeviceText('请先在设备上进入「喔Ink」，并把墨水屏贴在设备的 NFC 区域', false);
        updateStatus('准备传输...', 0);
        setControls(true);
        if (typeof root.updateCanvasScale === 'function') root.updateCanvasScale();
    }

    function rotate() {
        if (!m_img) return;
        m_rot = (m_rot + 1) % 2;
        fitImage(true);
        render(true);
    }

    function resetZoom() {
        if (!m_img) return;
        fitImage(true);
        render(true);
    }

    /* ---- 拖动 / 双指缩放（画布固定竖屏，不做 CSS 旋转） ---- */
    function dragOffset(deltaX, deltaY) {
        if (m_rot === 1) {
            m_offX = m_dragBaseX - deltaY;
            m_offY = m_dragBaseY + deltaX;
        } else {
            m_offX = m_dragBaseX + deltaX;
            m_offY = m_dragBaseY + deltaY;
        }
    }

    function bindCanvasInteraction() {
        var canvas = $('woink-canvas');
        if (!canvas) return;

        canvas.addEventListener('mousedown', function (e) {
            if (!m_img) return;
            m_dragging = true;
            m_dragStartX = e.clientX;
            m_dragStartY = e.clientY;
            m_dragBaseX = m_offX;
            m_dragBaseY = m_offY;
        });
        canvas.addEventListener('mousemove', function (e) {
            if (!m_dragging || !m_img) return;
            var rect = canvas.getBoundingClientRect();
            var k = rect.width > 0 ? (W / rect.width) : 1;
            dragOffset((e.clientX - m_dragStartX) * k, (e.clientY - m_dragStartY) * k);
            render(true);
        });
        canvas.addEventListener('mouseup', function () { m_dragging = false; });
        canvas.addEventListener('mouseleave', function () { m_dragging = false; });

        canvas.addEventListener('wheel', function (e) {
            if (!m_img) return;
            e.preventDefault();
            var rect = canvas.getBoundingClientRect();
            var factor = e.deltaY > 0 ? 0.9 : 1.1;
            var next = Math.max(0.05, Math.min(10, m_scale * factor));
            var px = (e.clientX - rect.left) / Math.max(1, rect.width);
            var py = (e.clientY - rect.top) / Math.max(1, rect.height);
            m_offX += px * (m_img.width * next - m_img.width * m_scale);
            m_offY += py * (m_img.height * next - m_img.height * m_scale);
            m_scale = next;
            render(true);
        }, { passive: false });

        canvas.addEventListener('touchstart', function (e) {
            if (!m_img) return;
            if (e.touches.length === 1) {
                m_dragging = true;
                m_dragStartX = e.touches[0].clientX;
                m_dragStartY = e.touches[0].clientY;
                m_dragBaseX = m_offX;
                m_dragBaseY = m_offY;
            } else if (e.touches.length === 2) {
                m_pinching = true;
                var t1 = e.touches[0];
                var t2 = e.touches[1];
                m_pinchStart = Math.sqrt(Math.pow(t2.clientX - t1.clientX, 2) +
                                         Math.pow(t2.clientY - t1.clientY, 2));
            }
            e.preventDefault();
        }, { passive: false });

        canvas.addEventListener('touchmove', function (e) {
            if (!m_img) return;
            var rect = canvas.getBoundingClientRect();
            var k = rect.width > 0 ? (W / rect.width) : 1;

            if (e.touches.length === 1 && m_dragging) {
                dragOffset((e.touches[0].clientX - m_dragStartX) * k,
                           (e.touches[0].clientY - m_dragStartY) * k);
                render(true);
            } else if (e.touches.length === 2 && m_pinching && m_pinchStart > 0) {
                var t1 = e.touches[0];
                var t2 = e.touches[1];
                var distance = Math.sqrt(Math.pow(t2.clientX - t1.clientX, 2) +
                                         Math.pow(t2.clientY - t1.clientY, 2));
                var factor = distance / m_pinchStart;
                var next = Math.max(0.05, Math.min(10, m_scale * factor));
                var cx = ((t1.clientX + t2.clientX) / 2 - rect.left) / Math.max(1, rect.width);
                var cy = ((t1.clientY + t2.clientY) / 2 - rect.top) / Math.max(1, rect.height);
                m_offX += cx * (m_img.width * next - m_img.width * m_scale);
                m_offY += cy * (m_img.height * next - m_img.height * m_scale);
                m_scale = next;
                m_pinchStart = distance;
                render(true);
            }
            e.preventDefault();
        }, { passive: false });

        canvas.addEventListener('touchend', function () {
            m_dragging = false;
            m_pinching = false;
        });
    }

    /* ================= BLE 上传 ================= */

    /** 轮询 0x73，直到屏幕被检测到（或失败） */
    async function waitDetected(ctx) {
        var deadline = Date.now() + 120000;
        while (Date.now() < deadline) {
            var st = await ctx.request(CH_STATUS, new Uint8Array(), 4000);
            var state = st && st.length >= 1 ? st[0] : 0;
            if (state >= ST_DETECTED && state !== ST_ERROR) {
                return;
            }
            if (state === ST_ERROR) {
                throw new Error('设备报告屏幕异常，请重新贴屏');
            }
            setDeviceText('等待设备检测墨水屏…（把屏幕贴在设备的 NFC 区域）', false);
            updateStatus('等待设备检测屏幕…', 0);
            await sleep(1500);
        }
        throw new Error('设备一直没有检测到墨水屏，请确认屏幕贴在 NFC 区域');
    }

    /** 轮询 0x73，直到刷屏结束 */
    async function pollFlashing(ctx) {
        var deadline = Date.now() + 180000;
        var idle = 0;
        while (Date.now() < deadline) {
            var st = await ctx.request(CH_STATUS, new Uint8Array(), 5000);
            if (!st || st.length < 3) {
                throw new Error('设备状态查询无响应');
            }
            var state = st[0];
            var progress = st[1];
            var error = st[2];
            if (state === ST_DONE) {
                updateStatus('刷新完成', 100);
                setDeviceText('墨水屏已刷新完成，可继续调整后再次发送', false);
                return;
            }
            if (state === ST_ERROR) {
                var reasons = ['', '屏幕不在线，请重新贴屏', '图片数据无效', '内存不足', '已取消',
                    '屏幕未应答，请重新贴屏'];
                throw new Error(reasons[error] || '刷屏失败');
            }
            if (state === ST_FLASHING) {
                idle = 0;
                updateStatus('正在刷新屏幕 ' + progress + '%', 90 + progress * 0.1);
                setDeviceText('正在刷新屏幕，请保持屏幕贴在 NFC 区域', false);
            } else if (state === ST_RECEIVING) {
                /* 设备可能正在重新检测屏幕（会话被释放后需要重新上电） */
                idle = 0;
                updateStatus('设备正在重新检测屏幕…', 90);
                setDeviceText('设备正在检测屏幕，请保持屏幕贴在 NFC 区域', false);
            } else {
                idle += 1;
                if (idle >= 6) {
                    throw new Error('设备已停止刷屏（屏幕可能被移开）');
                }
            }
            await sleep(1000);
        }
        throw new Error('刷屏超时，请重试');
    }

    async function startUpload() {
        if (m_busy) {
            return;
        }
        if (!connected()) {
            showMessage('请先连接设备', 'error');
            return;
        }
        if (!m_codes) {
            showMessage('请先上传图片', 'error');
            return;
        }
        /* 参数刚改过、预览还在去抖窗口里：先按最新参数重算一次，避免发出去的是旧图 */
        if (m_renderTimer) {
            clearTimeout(m_renderTimer);
            m_renderTimer = 0;
            render(true);
        }

        m_busy = true;
        setControls(false);
        var container = $('woink-transfer-container');
        if (container) container.style.display = 'block';
        var cancelBtn = $('woink-upload-cancel');
        if (cancelBtn) {
            cancelBtn.hidden = false;
            cancelBtn.disabled = false;
        }
        setDeviceText('正在准备刷屏数据…', false);

        try {
            /* 打包要跑 53 块 LZO，先让提示画出来再做（否则界面会僵住几百毫秒） */
            updateStatus('正在打包刷屏数据…', 0);
            await sleep(30);
            var variant = currentVariant();
            var packed = mapPanelType(packCodes(m_codes), variant);
            var blob = buildD3Packets(packed);
            var blobCrc = crc32(blob);
            setDeviceText('数据已打包（' + (blob.length / 1024).toFixed(1) + ' KB · ' +
                (variant === 'a0' ? 'A0' : 'A1') + '）', false);

            await root.ArkDevice.run('喔Ink 刷屏', async function (ctx) {
                var caps = await ctx.request(CH_CAPABILITIES, new Uint8Array(), 2500)
                    .catch(function () { return null; });
                if (!hasNfcCapability(caps)) {
                    throw new Error('此设备不是 NFC 版固件，不支持喔Ink');
                }
                setCapabilities(caps);

                await waitDetected(ctx);

                /* BEGIN：总长 + CRC */
                var begin = new Uint8Array(8);
                begin.set(u32(blob.length), 0);
                begin.set(u32(blobCrc), 4);
                var beginResp = await ctx.request(CH_BEGIN, begin, 8000);
                if (!beginResp || beginResp[0] !== 0) {
                    throw new Error('设备拒绝接收（' + statusName(beginResp ? beginResp[0] : -1) + '）');
                }

                /* DATA：按设备回显的偏移推进（丢包/被拒都会自动回到正确位置）。
                   偏移是 32 位：整图刷屏数据常在 40~110KB，16 位会在 64KB 处回绕。 */
                var cursor = 0;
                var guard = 0;
                setDeviceText('正在传输图片… · ' + variantName(variant) + ' · CRC ' +
                              ('0000000' + blobCrc.toString(16).toUpperCase()).slice(-8), false);
                while (cursor < blob.length) {
                    var end = Math.min(cursor + BLE_CHUNK, blob.length);
                    var payload = new Uint8Array(4 + (end - cursor));
                    payload[0] = (cursor >>> 24) & 0xff;
                    payload[1] = (cursor >>> 16) & 0xff;
                    payload[2] = (cursor >>> 8) & 0xff;
                    payload[3] = cursor & 0xff;
                    payload.set(blob.subarray(cursor, end), 4);

                    var resp = await ctx.request(CH_DATA, payload, 8000);
                    if (!resp || resp.length < 5) {
                        throw new Error('设备未确认数据包');
                    }
                    var received = (((resp[1] << 24) | (resp[2] << 16) | (resp[3] << 8) | resp[4]) >>> 0);
                    if (resp[0] !== 0) {
                        if (++guard > 20) {
                            throw new Error('设备持续拒收数据（' + statusName(resp[0]) + '）');
                        }
                    } else {
                        guard = 0;
                    }
                    if (received > blob.length) {
                        throw new Error('设备返回的偏移非法');
                    }
                    cursor = received;
                    updateStatus('传输中 ' + Math.round(cursor * 90 / blob.length) + '%',
                        cursor * 90 / blob.length);
                }

                /* COMMIT：设备开始刷屏 */
                var commit = await ctx.request(CH_COMMIT, new Uint8Array(), 8000);
                if (!commit || commit[0] !== 0) {
                    throw new Error('设备未受理刷屏（' + statusName(commit ? commit[0] : -1) + '）');
                }
                updateStatus('正在刷新屏幕…', 90);
                setDeviceText('正在刷新屏幕，请保持屏幕贴在 NFC 区域', false);
                await pollFlashing(ctx);
            });
            showMessage('墨水屏已刷新', 'success');
        } catch (error) {
            var cancelled = (error && error.message === '操作已取消');
            if (cancelled) {
                /* 用户主动取消：不算失败，也不弹错误提示 */
                updateStatus('已取消', 0);
                setDeviceText('已取消本次发送，可以重新点「发送到墨水屏」', false);
            } else {
                updateStatus('失败：' + error.message, 0);
                setDeviceText('刷屏失败：' + error.message, true);
                showMessage('刷屏失败: ' + error.message, 'error');
            }
            /* 无论取消还是异常，都让设备尽快释放会话，射频回到检测状态 */
            if (connected() && root.ArkDevice) {
                root.ArkDevice.run('喔Ink 取消', function (ctx) {
                    return ctx.request(CH_ABORT, new Uint8Array(), 3000).catch(function () {});
                }).catch(function () {});
            }
        } finally {
            m_busy = false;
            if (cancelBtn) cancelBtn.hidden = true;
            setControls(true);
        }
    }

    function downloadPreview() {
        var canvas = $('woink-canvas');
        if (!canvas || !m_codes) {
            return;
        }
        var a = document.createElement('a');
        a.href = canvas.toDataURL('image/png');
        a.download = 'woink_552x768.png';
        document.body.appendChild(a);
        a.click();
        document.body.removeChild(a);
    }

    /* ================= 初始化 ================= */
    function init() {
        var input = $('woinkImageFile');
        var uploadBtn = $('woink-upload-btn');
        if (!input || !uploadBtn) {
            return;
        }

        input.addEventListener('change', function (e) {
            var file = e.target.files && e.target.files[0];
            e.target.value = '';
            loadFile(file);
        });

        ['woinkDitherStrength', 'woinkContrast', 'woinkSaturation'].forEach(function (id) {
            var el = $(id);
            if (!el) return;
            el.addEventListener('input', function () {
                var label = $(id + 'Value');
                if (label) label.textContent = this.value;
                render(false);
            });
        });

        var ditherSelect = $('woinkDitherType');
        if (ditherSelect) {
            ditherSelect.addEventListener('change', function () {
                render(false);
            });
        }

        var variantSelect = $('woinkPanelVariant');
        if (variantSelect) {
            try {
                var saved = localStorage.getItem(VARIANT_KEY);
                if (saved === 'a0' || saved === 'a1' || saved === 'a0x') {
                    variantSelect.value = (saved === 'a0x') ? 'a0' : saved;
                }
            } catch (error) { /* 隐私模式禁用存储时忽略 */ }
            applyVariant(variantSelect.value);
            variantSelect.addEventListener('change', function () {
                applyVariant(this.value);
                if (!m_busy) {
                    setDeviceText('屏幕版本已切换为 ' + variantName(this.value) +
                                  '（刷出来上下颠倒就换另一版）', false);
                }
            });
        }

        var toggle = $('woinkToggleDither');
        if (toggle) {
            toggle.addEventListener('click', function () {
                m_dither = !m_dither;
                toggle.textContent = m_dither ? '禁用抖动' : '启用抖动';
                toggle.classList.toggle('active', m_dither);
                render(false);
            });
        }

        var rotateBtn = $('woinkRotateBtn');
        if (rotateBtn) rotateBtn.addEventListener('click', rotate);
        var resetBtn = $('woinkResetBtn');
        if (resetBtn) resetBtn.addEventListener('click', resetAll);
        var resetZoomBtn = $('woinkResetZoom');
        if (resetZoomBtn) resetZoomBtn.addEventListener('click', resetZoom);
        var downloadBtn = $('woinkDownloadBtn');
        if (downloadBtn) downloadBtn.addEventListener('click', downloadPreview);
        uploadBtn.addEventListener('click', startUpload);

        var cancelBtn = $('woink-upload-cancel');
        if (cancelBtn) {
            cancelBtn.addEventListener('click', function () {
                if (root.ArkDevice) root.ArkDevice.cancel();
            });
        }

        bindCanvasInteraction();

        document.addEventListener('ark-device-state', function () {
            syncAvailability();
            if (!connected()) {
                setDeviceText('设备未连接', true);
            } else if (!m_busy) {
                setDeviceText(m_codes ? '图片已就绪，确认效果后点「发送到墨水屏」'
                                      : '请先在设备上进入「喔Ink」，并把墨水屏贴在设备的 NFC 区域', false);
            }
        });

        syncAvailability();
    }

    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', init);
    } else {
        init();
    }

    root.WoInk = {
        setCapabilities: setCapabilities,
        syncAvailability: syncAvailability
    };
})(window);
