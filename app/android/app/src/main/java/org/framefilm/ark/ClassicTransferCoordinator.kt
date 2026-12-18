package org.framefilm.ark

import android.os.Handler
import android.os.Looper
import java.io.ByteArrayOutputStream
import java.io.File
import java.util.zip.Deflater
import kotlin.math.min

/**
 * 经典三机型（FRAMEFILM / FRAMEFILMPRO / FRAMEFILMMAX）的 BLE 文件传输：
 * 0x03 START → 0x00 NAME → 0x01 LEN(4B 大端，可选 zlib 标记 0x5A) → 0x02 DATA × N → 0x04 STOP。
 * 设备在 STOP 后保存并刷新屏幕；本协调器不做落盘回读（经典固件无只读目录证据）。
 */
class ClassicTransferCoordinator(
    private val ble: ArkBleController,
    private val file: File,
    private val fileName: String,
    private val listener: (TransferSnapshot) -> Unit,
    private val reconnect: () -> Unit,
) : TransferCoordinator {
    private val main = Handler(Looper.getMainLooper())
    private var total = file.length()
    private var wire: ByteArray? = null
    private var compressed = false
    private var sent = 0L
    private var active = false
    private var clean = true
    private var stopSent = false
    private var work: Runnable? = null
    private var budget: Runnable? = null

    override val needsConfirmation get() = false
    override val isActive get() = active
    override val expectsBleResume get() = false
    override val cleanupConfirmed get() = clean

    private fun emit(phase: String, message: String, retry: Boolean = false, success: Boolean = false) = listener(
        TransferSnapshot(
            phase, message, sent, total,
            canCancel = active && !stopSent, canRetry = retry && !stopSent,
            cleanupCompleted = clean && !active, success = success,
            transport = "ble",
        )
    )

    override fun start() {
        if (active) return
        val error = runCatching {
            require(ble.isReady) { "请先连接设备" }
            val nameBytes = fileName.toByteArray(Charsets.UTF_8)
            require(nameBytes.size in 1..180 && nameBytes.none { it == 0.toByte() } &&
                !fileName.contains('/') && !fileName.contains('\\')) { "文件名无效" }
            require(file.isFile && file.length() in 1L..0xffffffffL) { "film 文件不存在或大小无效" }
            require(fileName.toByteArray(Charsets.UTF_8).size + 1 <= payloadSize()) {
                "BLE MTU 不足，请重新连接"
            }
        }.exceptionOrNull()
        if (error != null) { emit("error", error.message ?: "无法发送文件"); return }
        active = true
        clean = false
        emit("preparing", "经典固件 BLE 直传：$fileName（$total 字节）")
        budget = Runnable { fail("发送超时，请保持 App 前台后重试") }
            .also { main.postDelayed(it, 30_000L + total * 200) }
        // 可选能力 0x59 bit17 = 支持 zlib 压缩 film
        ble.command(0x59, waitMs = 2_500L) { result ->
            if (!active) return@command
            val caps = result.getOrNull()
            val flags = if (caps != null && caps.size == 5 && caps[0] == 1.toByte()) {
                ((caps[1].toInt() and 255) shl 24) or ((caps[2].toInt() and 255) shl 16) or
                    ((caps[3].toInt() and 255) shl 8) or (caps[4].toInt() and 255)
            } else 0
            prepareWire((flags and 0x20000) != 0)
        }
    }

    private fun prepareWire(zlibSupported: Boolean) {
        val raw = runCatching { file.readBytes() }.getOrElse { fail("读取本地文件失败：${it.message}"); return }
        total = raw.size.toLong()
        if (zlibSupported) {
            val packed = runCatching { deflate(raw) }.getOrNull()
            if (packed != null && packed.size < raw.size) {
                wire = packed
                compressed = true
            }
        }
        if (wire == null) wire = raw
        total = wire!!.size.toLong()
        sent = 0
        sendHeader()
    }

    private fun deflate(data: ByteArray): ByteArray {
        val deflater = Deflater(Deflater.BEST_SPEED, false)
        try {
            deflater.setInput(data)
            deflater.finish()
            val out = ByteArrayOutputStream(data.size)
            val buffer = ByteArray(16384)
            while (!deflater.finished()) {
                val count = deflater.deflate(buffer)
                if (count <= 0) break
                out.write(buffer, 0, count)
            }
            return out.toByteArray()
        } finally {
            deflater.end()
        }
    }

    private fun sendHeader() {
        writePaced(0x03, byteArrayOf()) {
            writePaced(0x00, fileName.toByteArray(Charsets.UTF_8)) {
                val size = (wire?.size ?: 0).toLong()
                val len = byteArrayOf(
                    (size ushr 24).toByte(), (size ushr 16).toByte(),
                    (size ushr 8).toByte(), size.toByte(),
                )
                val payload = if (compressed) len + byteArrayOf(0x5A) else len
                writePaced(0x01, payload) { sendChunk() }
            }
        }
    }

    private fun sendChunk() {
        if (!active) return
        val data = wire ?: return
        if (sent >= data.size) {
            stopSent = true
            emit("verifying", "文件已发送，正在提交保存")
            writePaced(0x04, byteArrayOf()) {
                active = false
                clearWork()
                clean = true
                emit("done", "已发送到设备：$fileName（${data.size} 字节${if (compressed) "，zlib 压缩" else ""}）",
                    success = true)
            }
            return
        }
        val count = min(payloadSize(), data.size - sent.toInt())
        val chunk = data.copyOfRange(sent.toInt(), sent.toInt() + count)
        write(0x02, chunk) {
            sent += count
            emit("sending", "正在通过蓝牙发送 $fileName：$sent / ${data.size} 字节")
            schedule { sendChunk() }
        }
    }

    private fun payloadSize(): Int = min(192, ble.negotiatedMtu - 7).coerceAtLeast(1)

    private fun writePaced(channel: Int, data: ByteArray, done: () -> Unit) =
        write(channel, data) { schedule(50, done) }

    private fun write(channel: Int, data: ByteArray, done: () -> Unit) {
        if (!active) return
        ble.sendNoReply(channel, data) { result ->
            if (!active) return@sendNoReply
            if (result.isFailure) fail("BLE 发送失败：${result.exceptionOrNull()?.message}")
            else done()
        }
    }

    private fun schedule(delayMs: Long = 0, action: () -> Unit) {
        work?.let(main::removeCallbacks)
        work = Runnable { work = null; if (active) action() }.also { main.postDelayed(it, delayMs) }
    }

    private fun clearWork() {
        work?.let(main::removeCallbacks); work = null
        budget?.let(main::removeCallbacks); budget = null
    }

    private fun fail(message: String) {
        if (!active) return
        active = false
        clearWork()
        clean = false
        emit(if (stopSent) "unconfirmed" else "error",
            if (stopSent) "$message；提交可能已发生，请核对设备画面后重试" else message,
            retry = !stopSent)
        main.postDelayed({ reconnect() }, 1000)
    }

    override fun cancel() {
        if (!active) return
        if (!stopSent) {
            active = false
            clearWork()
            clean = true
            emit("cancelled", "已取消经典固件 BLE 传输")
        } else {
            fail("已取消，但提交可能已发生")
        }
    }

    override fun onBleDisconnected() { if (active) fail("蓝牙已断开") }
    override fun onBleReady() { }
    override fun confirmFirmware() { }
    override fun ensureSettled(callback: (Boolean, String) -> Unit) {
        if (!active && ble.isReady && !ble.isBusy) clean = true
        callback(clean && !active, if (clean && !active) "" else "请重连设备确认上一轮 BLE 传输已结束")
    }
}
