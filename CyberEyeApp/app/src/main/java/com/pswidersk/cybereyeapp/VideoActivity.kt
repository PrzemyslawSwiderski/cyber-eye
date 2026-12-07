package com.pswidersk.cybereyeapp

import android.content.ContentValues
import android.content.pm.ActivityInfo
import android.graphics.Bitmap
import android.graphics.SurfaceTexture
import android.os.Bundle
import android.provider.MediaStore
import android.view.Surface
import android.view.TextureView
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.viewinterop.AndroidView
import com.pswidersk.cybereyeapp.h264.H264Decoder
import com.pswidersk.cybereyeapp.ui.screens.VideoScreen
import com.pswidersk.cybereyeapp.ui.theme.CyberEyeAppTheme
import java.io.OutputStream
import java.time.LocalDateTime.now
import java.time.format.DateTimeFormatter

class VideoActivity : ComponentActivity() {

    private val viewModel: VideoViewModel by viewModels()
    private var h264Decoder: H264Decoder? = null
    private var textureView: TextureView? = null
    private var decoderSurface: Surface? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE
        enableEdgeToEdge()

        setContent {
            CyberEyeAppTheme {
                val reloadKey by remember { AppState.shouldReloadVideo }
                val flipVideo by remember { AppState.flipVideo }

                Box(modifier = Modifier.fillMaxSize()) {
                    key(reloadKey) {
                        AndroidView(
                            factory = { ctx ->
                                TextureView(ctx).apply {
                                    textureView = this
                                    surfaceTextureListener =
                                        object : TextureView.SurfaceTextureListener {
                                            override fun onSurfaceTextureAvailable(
                                                surfaceTexture: SurfaceTexture,
                                                width: Int,
                                                height: Int
                                            ) {
                                                if (h264Decoder != null) return
                                                val surface = Surface(surfaceTexture)
                                                decoderSurface = surface
                                                val decoder = H264Decoder(
                                                    surface,
                                                    this@VideoActivity,
                                                    recordingEnabled = AppState
                                                        .recordVideoAutomatically.value
                                                )
                                                h264Decoder = decoder
                                                viewModel.startVideo(decoder)
                                            }

                                            override fun onSurfaceTextureDestroyed(
                                                surfaceTexture: SurfaceTexture
                                            ): Boolean {
                                                viewModel.stopVideo()
                                                h264Decoder?.release()
                                                h264Decoder = null
                                                decoderSurface?.release()
                                                decoderSurface = null
                                                textureView = null
                                                return true
                                            }

                                            override fun onSurfaceTextureSizeChanged(
                                                surface: SurfaceTexture,
                                                width: Int,
                                                height: Int
                                            ) {
                                            }

                                            override fun onSurfaceTextureUpdated(
                                                surface: SurfaceTexture
                                            ) {
                                            }
                                        }
                                }
                            },
                            update = { view ->
                                val scale = if (flipVideo) -1f else 1f
                                view.scaleX = scale
                                view.scaleY = scale
                            },
                            modifier = Modifier.fillMaxSize()
                        )
                    }
                    VideoScreen(onScreenshot = ::takeScreenshot)
                }
            }
        }
    }

    fun takeScreenshot() {
        val tv = textureView ?: run {
            Toast.makeText(this, "Surface not ready", Toast.LENGTH_SHORT).show()
            return
        }

        val bitmap = tv.bitmap ?: run {
            Toast.makeText(this, "Video not ready", Toast.LENGTH_SHORT).show()
            return
        }
        saveBitmapToGallery(bitmap)
    }

    private fun saveBitmapToGallery(bitmap: Bitmap) {
        val dateTime = now().format(DateTimeFormatter.ofPattern("yyyy-MM-dd'T'HH-mm-ss"))
        val filename = "CyberEye_$dateTime.png"

        val contentValues = ContentValues().apply {
            put(MediaStore.Images.Media.DISPLAY_NAME, filename)
            put(MediaStore.Images.Media.MIME_TYPE, "image/png")
            put(MediaStore.Images.Media.RELATIVE_PATH, "Pictures/CyberEye")
            put(MediaStore.Images.Media.IS_PENDING, 1)
        }

        val resolver = contentResolver
        val uri = resolver.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, contentValues)

        if (uri == null) {
            runOnUiThread {
                Toast.makeText(this, "Failed to create image file", Toast.LENGTH_SHORT).show()
            }
            return
        }

        try {
            val stream: OutputStream = resolver.openOutputStream(uri)!!
            bitmap.compress(Bitmap.CompressFormat.PNG, 100, stream)
            stream.flush()
            stream.close()

            contentValues.clear()
            contentValues.put(MediaStore.Images.Media.IS_PENDING, 0)
            resolver.update(uri, contentValues, null, null)

            runOnUiThread {
                Toast.makeText(this, "Screenshot saved to Pictures/CyberEye", Toast.LENGTH_SHORT)
                    .show()
            }
        } catch (e: Exception) {
            resolver.delete(uri, null, null)
            runOnUiThread {
                Toast.makeText(this, "Failed to save screenshot: ${e.message}", Toast.LENGTH_SHORT)
                    .show()
            }
        }
    }
}