#!/usr/bin/env python3
"""FrameFilm Ink 皮肤专属图标生成器（160x160 1bpp，与屏幕 1:1）

Ink 主菜单的 10 个 app 图标由设计稿手绘（圆角粗线稿，黑/白两色）。本脚本把
高分辨率线稿裁切、等比缩进 160x160 槽位并二值化成 1bpp 位图，生成：

  tools/ui-assets/png/ink/ui_ink_icon_<app>.png   160x160 预览（1bit）
  firmware/frame_film_ark/components/film_ui/inc/ui_ink_defaults.h
  firmware/frame_film_ark/components/film_ui/src/ui_ink_defaults.c

源图在 tools/ui-assets/png/ink_src/ink_icon_<app>.png（设计稿按图标切好的
灰度 PNG，白底黑线，任意分辨率）。换图只需替换对应源图后重跑本脚本。

**只服务 Ink 皮肤**：Ark（经典单色）仍用 ui_defaults.{h,c} 里原有的一套 80x80，
ui_assets.c 按 CONFIG_FILM_UI_INK 选 .def 与槽位尺寸（Ink=160，Ark=80）；
本脚本不碰 ui_defaults 与 assets/app 的 SD 资源（SD 覆盖槽位名不变，
Ink 目录下 icon.bin 需按 160x160 FFUI 容器放置）。

为什么不用抖动：
  1bpp 单色屏画线稿，边缘抗锯齿灰阶若做误差扩散（FS/Atkinson/Bayer 等），
  覆盖不住 1px 的边界像素会被摊成零散网点；菜单又按 2x 最近邻放大，1 个网点
  变 2x2 物理像素，看起来就是"毛边"。所以这里不做任何抖动：先色阶清理去掉
  JPEG 灰噪，再用 BOX 面积平均求每像素墨量、以固定门限二值化——线条实心、
  边缘干净。槽位取 160x160（菜单 1:1 显示、不再放大 2 倍），曲线才有足够采样。

处理要点：
  - 色阶清理：<40 压成纯黑、>215 拉成纯白，灰阶只留在真实轮廓的抗锯齿过渡；
  - 内容包围盒（暗像素）占槽位最大边 144px（四周各留 8px），保持设计稿比例；
  - 缩小时用 BOX（面积平均）得到每像素墨量，>=120 出墨（略偏粗，小字/细线更实）；
  - 1bpp 与 ui_defaults 同一约定：1=黑 0=白，MSB 在左，每行 20 字节。

用法（仓库根目录）：
    python tools/ui-assets/gen_ink_icons.py
    python tools/ui-assets/gen_ink_icons.py --check   # 只校验生成物是否最新
"""

import argparse
import io
import sys
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from gen_ui_assets import pack_1bpp  # noqa: E402  (与 ui_defaults 共用打包约定)

ROOT = Path(__file__).resolve().parents[2]
SRC_DIR = ROOT / "tools/ui-assets/png/ink_src"
OUT_PNG = ROOT / "tools/ui-assets/png/ink"
OUT_INC = ROOT / "firmware/frame_film_ark/components/film_ui/inc"
OUT_SRC = ROOT / "firmware/frame_film_ark/components/film_ui/src"

ICON = 160
FIT = 144         # 内容包围盒最长边（槽位 160，四周各留 8px）
THRESHOLD = 120   # 二值化门限（墨量覆盖率 120/255 ≈ 47%）
BLACK_PT = 40     # 色阶清理：<= 此值压成纯黑
WHITE_PT = 215    # 色阶清理：>= 此值拉成纯白

# 顺序与 ui_icon_id_t / ui_defaults.h 一致。
ITEMS = [
    ("image",     "图片 / 相册叠图"),
    ("pass",      "通行证 / 工牌"),
    ("wallet",    "卡包 / 钱包"),
    ("template",  "模板 / 排版格"),
    ("clock",     "时钟 / 闹钟"),
    ("animation", "动图 / 魔法棒"),
    ("settings",  "设置 / 齿轮"),
    ("tamago",    "宠物 / 小猫"),
    ("woink",     "喔Ink / 相机闪光"),
    ("gb",        "游戏 / 掌机"),
]

SYM_FMT = "ui_ink_icon_%s"


def render_icon(name: str) -> Image.Image:
    """源线稿 -> 160x160 1bit（PIL '1'：1=白 0=黑，打包时整体取反成 1=黑）。"""
    src = SRC_DIR / ("ink_icon_%s.png" % name)
    if not src.is_file():
        raise SystemExit("缺少源图：%s" % src)

    grey = Image.open(src).convert("L")
    # 色阶清理：裁掉 JPEG 灰边/噪点，灰阶只保留在真实轮廓上
    grey = grey.point(lambda v: 0 if v <= BLACK_PT else
                       (255 if v >= WHITE_PT else
                        round((v - BLACK_PT) * 255.0 / (WHITE_PT - BLACK_PT))))
    bbox = grey.point(lambda v: 255 if v < 128 else 0).getbbox()
    if bbox is None:
        raise SystemExit("源图没有暗像素：%s" % src)
    grey = grey.crop(bbox)

    bw, bh = grey.size
    scale = FIT / max(bw, bh)
    nw = max(1, int(round(bw * scale)))
    nh = max(1, int(round(bh * scale)))
    small = grey.resize((nw, nh), Image.BOX)   # 面积平均 = 每像素墨量

    canvas = Image.new("L", (ICON, ICON), 255)
    canvas.paste(small, ((ICON - nw) // 2, (ICON - nh) // 2))

    # 硬门限二值化，不做抖动：输出边缘实心无网点
    bits = canvas.point(lambda v: 255 if v >= THRESHOLD else 0).convert("1")
    if bits.size != (ICON, ICON):
        raise SystemExit("%s 尺寸异常 %s" % (src.name, bits.size))
    return bits


def build() -> dict:
    """返回 {路径: 内容字节}（PNG 位图 + 两个 C 文件）。"""
    payloads = []
    for name, desc in ITEMS:
        img = render_icon(name)
        payloads.append((name, desc, pack_1bpp(img), img))

    files = {}

    for name, desc, payload, img in payloads:
        buf = io.BytesIO()
        img.save(buf, format="PNG")
        files[OUT_PNG / ("ui_ink_icon_%s.png" % name)] = buf.getvalue()

    hdr = [
        "#ifndef __UI_INK_DEFAULTS_H__",
        "#define __UI_INK_DEFAULTS_H__",
        "",
        "/* 由 tools/ui-assets/gen_ink_icons.py 生成，请勿手改。",
        " * Ink 皮肤专属内置图标：%dx%d 1bpp 原始位图（1=黑 0=白，MSB 在左），" % (ICON, ICON),
        " * SD 卡上没有可用 %dx%d icon.bin 或校验失败时由 ui_assets 回退使用。" % (ICON, ICON),
        " * 仅 CONFIG_FILM_UI_INK 构建引用；Ark 皮肤用 ui_defaults.{h,c}（80x80）。 */",
        "",
        "#include <stdint.h>",
        "",
    ]
    for name, desc, payload, _ in payloads:
        hdr += [
            "/* %s：%s */" % (SYM_FMT % name, desc),
            "extern const uint8_t %s[%d];" % (SYM_FMT % name, len(payload)),
            "",
        ]
    hdr += ["#endif /* __UI_INK_DEFAULTS_H__ */", ""]
    files[OUT_INC / "ui_ink_defaults.h"] = "\n".join(hdr).encode("utf-8")

    src = [
        "/* 由 tools/ui-assets/gen_ink_icons.py 生成，请勿手改。 */",
        '#include "ui_ink_defaults.h"',
        "",
    ]
    for name, desc, payload, _ in payloads:
        src += [
            "/* %s：%s（%d B） */" % (SYM_FMT % name, desc, len(payload)),
            "const uint8_t %s[%d] = {" % (SYM_FMT % name, len(payload)),
        ]
        for i in range(0, len(payload), 16):
            src.append("    " + ", ".join("0x%02X" % b for b in payload[i:i + 16]) + ",")
        src += ["};", ""]
    files[OUT_SRC / "ui_ink_defaults.c"] = "\n".join(src).encode("utf-8")

    return files


def main():
    parser = argparse.ArgumentParser(description="生成 Ink 皮肤专属 %dx%d 图标与 ui_ink_defaults.{h,c}" % (ICON, ICON))
    parser.add_argument("--check", action="store_true", help="只校验磁盘上的生成物是否最新")
    args = parser.parse_args()

    files = build()
    stale = []
    for path, data in files.items():
        if args.check:
            cur = path.read_bytes() if path.is_file() else None
            if cur != data:
                stale.append(path)
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)

    if args.check:
        if stale:
            for p in stale:
                print("过期：%s" % p.relative_to(ROOT))
            raise SystemExit(1)
        print("OK：%d 个生成物均最新" % len(files))
    else:
        print("已生成 %d 个文件：" % len(files))
        print("  -> %s" % (OUT_PNG / "ui_ink_icon_*.png").relative_to(ROOT))
        print("  -> %s" % (OUT_INC / "ui_ink_defaults.h").relative_to(ROOT))
        print("  -> %s" % (OUT_SRC / "ui_ink_defaults.c").relative_to(ROOT))


if __name__ == "__main__":
    main()
