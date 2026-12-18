package org.framefilm.ark

/**
 * 设备身份与屏幕参数（经典三机型 + 通行证版 Ark）。
 * 经典三机型屏幕不与机型绑定，收到 0x42 后由 applyPanel 覆盖。
 */
data class DeviceProfile(
    val kind: String,          // "ark" | "classic"
    val model: String,         // FRAMEFILM / FRAMEFILMPRO / FRAMEFILMMAX / FRAMEFILMARK
    val namePrefix: String,    // 广播名前缀（含 '-'）
    var screenWidth: Int,
    var screenHeight: Int,
    var pixelLayout: String,   // rotated / rotated-180 / row-major
    var colorCount: Int,
    var panelId: Int = 0,
) {
    val isArk: Boolean get() = kind == "ark"
    val maxSuffixBytes: Int get() = minOf(16, 29 - namePrefix.length)

    /** Dart 端逻辑画布：Ark 沿用 480×720 竖屏逻辑坐标，经典机型直接用面板尺寸。 */
    val canvasWidth: Int get() = if (isArk) 480 else screenWidth
    val canvasHeight: Int get() = if (isArk) 720 else screenHeight

    /** Dart 端像素排布：Ark 已有实现沿用 rotated 公式（480×720 → 720×480）。 */
    val dartPixelLayout: String get() = if (isArk) "rotated" else pixelLayout

    fun applyPanel(panelId: Int, width: Int, height: Int) {
        this.panelId = panelId
        if (width > 0 && height > 0) {
            screenWidth = width
            screenHeight = height
        }
        when (panelId) {
            0x01 -> { pixelLayout = "row-major"; colorCount = 6; screenWidth = 792; screenHeight = 528 }
            0x02 -> { pixelLayout = "rotated-180"; colorCount = 6; screenWidth = 720; screenHeight = 480 }
            0x03 -> { pixelLayout = "rotated"; colorCount = 6; screenWidth = 600; screenHeight = 400 }
            0x05 -> { pixelLayout = "row-major"; colorCount = 6; screenWidth = 1200; screenHeight = 1600 }
            0x07 -> { pixelLayout = "row-major"; colorCount = 6; screenWidth = 768; screenHeight = 552 }
            0x08 -> { pixelLayout = "row-major"; colorCount = 4; screenWidth = 768; screenHeight = 552 }
            else -> {}
        }
        // 通行证版固定 720×480 屏与 rotated-180；Dart 侧仍使用既有 480×720 rotated 映射。
        if (isArk) { colorCount = 6 }
    }

    companion object {
        fun fromName(name: String?): DeviceProfile {
            val upper = (name ?: "").uppercase()
            return when {
                upper.startsWith("FRAMEFILMMAX") ->
                    DeviceProfile("classic", "FRAMEFILMMAX", "FRAMEFILMMAX-", 1200, 1600, "row-major", 6)
                upper.startsWith("FRAMEFILMPRO") ->
                    DeviceProfile("classic", "FRAMEFILMPRO", "FRAMEFILMPRO-", 792, 528, "row-major", 6)
                upper.startsWith("FRAMEFILMARK") ->
                    DeviceProfile("ark", "FRAMEFILMARK", "FRAMEFILMARK-", 720, 480, "rotated-180", 6)
                else ->
                    DeviceProfile("classic", "FRAMEFILM", "FRAMEFILM-", 600, 400, "rotated", 6)
            }
        }

        fun isSupportedName(name: String?): Boolean {
            val upper = (name ?: "").uppercase()
            for (prefix in listOf("FRAMEFILMMAX", "FRAMEFILMPRO", "FRAMEFILMARK", "FRAMEFILM")) {
                if (upper == prefix || upper.startsWith("$prefix-")) return true
            }
            return false
        }
    }
}
