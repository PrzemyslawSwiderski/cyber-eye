package com.pswidersk.cybereyeapp.h264

import android.content.ContentValues
import android.content.Context
import android.media.MediaCodec
import android.media.MediaFormat
import android.net.Uri
import android.os.Environment
import android.os.ParcelFileDescriptor
import android.provider.MediaStore
import android.util.Log
import android.view.Surface
import com.pswidersk.cybereyeapp.TAG
import java.io.FileOutputStream
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference

private const val DEFAULT_WIDTH = 1280
private const val DEFAULT_HEIGHT = 720

class H264Decoder(
    surface: Surface,
    private val context: Context,
    private val recordingEnabled: Boolean = false
) {

    private val codecRef = AtomicReference(createCodec(surface))
    private val nalQueue = LinkedBlockingQueue<ByteArray>(60)
    private val startCode = byteArrayOf(0x00, 0x00, 0x00, 0x01)

    @Volatile
    private var isRunning = true

    @Volatile
    private var waitingForIdr = true

    private var lastSps: ByteArray? = null
    private var lastPps: ByteArray? = null

    private var parcelFd: ParcelFileDescriptor? = null
    private var outputStream: FileOutputStream? = null
    private var pendingUri: Uri? = null

    private val inputThread = Thread { feedInput() }.apply { name = "H264-input" }
    private val outputThread = Thread { drainOutput() }.apply { name = "H264-output" }

    init {
        if (recordingEnabled) setupRecording()
        inputThread.start()
        outputThread.start()
    }

    private fun setupRecording() {
        val dateTime =
            LocalDateTime.now().format(DateTimeFormatter.ofPattern("yyyy-MM-dd'T'HH-mm-ss"))
        val filename = "CyberEye_$dateTime.h264"

        val contentValues = ContentValues().apply {
            put(MediaStore.Video.Media.DISPLAY_NAME, filename)
            put(MediaStore.Video.Media.MIME_TYPE, "video/mp4")
            put(MediaStore.Video.Media.RELATIVE_PATH, Environment.DIRECTORY_MOVIES + "/CyberEye")
            put(MediaStore.Video.Media.IS_PENDING, 1)
        }

        val resolver = context.contentResolver
        val uri = resolver.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, contentValues)

        if (uri != null) {
            pendingUri = uri
            val pfd = resolver.openFileDescriptor(uri, "rw")
            if (pfd != null) {
                parcelFd = pfd
                outputStream = FileOutputStream(pfd.fileDescriptor)
                Log.i(TAG, "Recording started: Movies/CyberEye/$filename")
            } else {
                Log.e(TAG, "Failed to open file descriptor for recording")
            }
        } else {
            Log.e(TAG, "Failed to create MediaStore entry for recording")
        }
    }

    private fun finalizeRecording() {
        try {
            outputStream?.flush()
            outputStream?.close()
        } catch (_: Exception) {
        }
        try {
            parcelFd?.close()
        } catch (_: Exception) {
        }

        pendingUri?.let { uri ->
            val contentValues = ContentValues().apply {
                put(MediaStore.Video.Media.IS_PENDING, 0)
            }
            try {
                context.contentResolver.update(uri, contentValues, null, null)
                Log.i(TAG, "Recording saved to Movies/CyberEye")
            } catch (e: Exception) {
                Log.e(TAG, "Failed to finalize recording", e)
            }
        }
    }

    private fun createCodec(surface: Surface): MediaCodec {
        val format = MediaFormat.createVideoFormat(
            MediaFormat.MIMETYPE_VIDEO_AVC,
            DEFAULT_WIDTH, DEFAULT_HEIGHT
        )
        format.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 512 * 1024)
        format.setInteger(MediaFormat.KEY_PRIORITY, 0)
        format.setInteger(MediaFormat.KEY_LOW_LATENCY, 1)

        val codec = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
        codec.configure(format, surface, null, 0)
        codec.start()
        return codec
    }

    fun decode(nalUnit: ByteArray) {
        val type = nalUnit[0].toInt() and 0x1F
        if (type !in setOf(1, 5, 6, 7, 8, 9)) return
        if (!nalQueue.offer(nalUnit)) {
            Log.w(TAG, "NAL queue full, dropping type=$type")
            nalQueue.clear()
        }
    }

    fun release() {
        isRunning = false
        nalQueue.clear()
        inputThread.interrupt()
        outputThread.interrupt()
        releaseCodec(codecRef.getAndSet(null))
        finalizeRecording()
    }

    private fun releaseCodec(codec: MediaCodec?) {
        codec ?: return
        try {
            codec.stop()
        } catch (_: Exception) {
        }
        try {
            codec.release()
        } catch (_: Exception) {
        }
    }

    private fun feedInput() {
        while (isRunning) {
            try {
                val nalUnit = nalQueue.poll(50, TimeUnit.MILLISECONDS) ?: continue
                val type = nalUnit[0].toInt() and 0x1F

                when (type) {
                    7 -> {
                        lastSps = nalUnit
                    }

                    8 -> {
                        lastPps = nalUnit
                    }

                    5 -> {
                        if (waitingForIdr) {
                            Log.i(TAG, "IDR received, resyncing codec")
                            lastSps?.let { feedToCodec(it, MediaCodec.BUFFER_FLAG_CODEC_CONFIG) }
                            lastPps?.let { feedToCodec(it, MediaCodec.BUFFER_FLAG_CODEC_CONFIG) }
                            waitingForIdr = false
                        }

                        lastSps?.let { writeNalToFile(it) }
                        lastPps?.let { writeNalToFile(it) }

                        feedToCodec(nalUnit, 0)
                        writeNalToFile(nalUnit)
                    }

                    else -> {
                        if (!waitingForIdr) {
                            feedToCodec(nalUnit, 0)
                            writeNalToFile(nalUnit)
                        }
                    }
                }
            } catch (e: Exception) {
                if (isRunning) Log.e(TAG, "feedInput error", e)
            }
        }
    }

    private fun feedToCodec(nalUnit: ByteArray, flags: Int) {
        val codec = codecRef.get() ?: return
        try {
            val index = codec.dequeueInputBuffer(10000)
            if (index < 0) {
                if (index == MediaCodec.INFO_TRY_AGAIN_LATER) return
                Log.w(TAG, "dequeueInputBuffer returned $index, triggering resync")
                triggerResync()
                return
            }

            val buf = codec.getInputBuffer(index) ?: return
            buf.clear()
            buf.put(startCode)
            buf.put(nalUnit)
            codec.queueInputBuffer(
                index, 0, startCode.size + nalUnit.size,
                System.nanoTime() / 1000, flags
            )
        } catch (_: IllegalStateException) {
            if (isRunning) {
                Log.w(TAG, "Codec not accepting input, triggering resync")
                triggerResync()
            }
        } catch (e: Exception) {
            if (isRunning) Log.e(TAG, "feedToCodec error", e)
        }
    }

    private fun writeNalToFile(nalUnit: ByteArray) {
        val stream = outputStream ?: return
        try {
            stream.write(startCode)
            stream.write(nalUnit)
        } catch (e: Exception) {
            Log.e(TAG, "Failed to write NAL to file", e)
        }
    }

    private fun triggerResync() {
        if (!isRunning) return
        waitingForIdr = true
        nalQueue.clear()
        try {
            codecRef.get()?.flush()
        } catch (_: Exception) {
        }
    }

    private fun drainOutput() {
        val info = MediaCodec.BufferInfo()
        while (isRunning) {
            try {
                val codec = codecRef.get() ?: return
                val outIndex = codec.dequeueOutputBuffer(info, 10000)
                when {
                    outIndex >= 0 -> codec.releaseOutputBuffer(outIndex, true)
                    outIndex == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                        Log.d(TAG, "Format changed: ${codec.outputFormat}")
                    }
                }
            } catch (e: Exception) {
                if (isRunning) Log.e(TAG, "drainOutput error", e)
            }
        }
    }
}