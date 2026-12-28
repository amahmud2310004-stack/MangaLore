package com.mangalore.app

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.pdf.PdfRenderer
import android.os.ParcelFileDescriptor
import java.io.File
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/** Uses Android's built-in PdfRenderer (zero extra native PDFium binary bloat). */
object AndroidPdfBridge {
    private val lock = Any()

    fun getPageCount(pdfPath: String): Int = synchronized(lock) {
        val file = File(pdfPath)
        if (!file.exists()) return 0
        var pfd: ParcelFileDescriptor? = null
        var renderer: PdfRenderer? = null
        return try {
            pfd = ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
            renderer = PdfRenderer(pfd)
            renderer.pageCount
        } catch (_: Throwable) {
            0
        } finally {
            try { renderer?.close() } catch (_: Throwable) {}
            try { pfd?.close() } catch (_: Throwable) {}
        }
    }

    /** Renders pageIndex onto crisp white background and returns tightly packed BGR bytes + [w, h]. */
    fun renderPageBgr(pdfPath: String, pageIndex: Int, outDims: IntArray): ByteArray = synchronized(lock) {
        val file = File(pdfPath)
        if (!file.exists()) return ByteArray(0)
        var pfd: ParcelFileDescriptor? = null
        var renderer: PdfRenderer? = null
        var page: PdfRenderer.Page? = null
        var bmp: Bitmap? = null
        return try {
            pfd = ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
            renderer = PdfRenderer(pfd)
            if (pageIndex < 0 || pageIndex >= renderer.pageCount) return ByteArray(0)
            page = renderer.openPage(pageIndex)

            val pw = max(1, page.width).toDouble()
            val ph = max(1, page.height).toDouble()
            val scale = min(3.0, max(1.0, 1800.0 / max(pw, ph)))
            val w = max(1, (pw * scale).roundToInt())
            val h = max(1, (ph * scale).roundToInt())

            bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
            val canvas = Canvas(bmp)
            canvas.drawColor(Color.WHITE)
            page.render(bmp, null, null, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY)

            val pixels = IntArray(w * h)
            bmp.getPixels(pixels, 0, w, 0, 0, w, h)
            val bgr = ByteArray(w * h * 3)
            var j = 0
            for (px in pixels) {
                bgr[j++] = (px and 0xFF).toByte()          // B
                bgr[j++] = ((px shr 8) and 0xFF).toByte()  // G
                bgr[j++] = ((px shr 16) and 0xFF).toByte() // R
            }
            outDims[0] = w
            outDims[1] = h
            bgr
        } catch (_: Throwable) {
            outDims[0] = 0
            outDims[1] = 0
            ByteArray(0)
        } finally {
            try { bmp?.recycle() } catch (_: Throwable) {}
            try { page?.close() } catch (_: Throwable) {}
            try { renderer?.close() } catch (_: Throwable) {}
            try { pfd?.close() } catch (_: Throwable) {}
        }
    }
}
