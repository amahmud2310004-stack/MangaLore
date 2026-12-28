package com.mangalore.app

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

data class ModelFileSpec(
    val relPath: String,
    val primaryUrl: String,
    val fallbackUrl: String? = null,
    val expectedMinBytes: Long = 1024L
)

data class ModelPackSpec(
    val id: String,
    val name: String,
    val description: String,
    val sizeLabel: String,
    val bundled: Boolean,
    val files: List<ModelFileSpec>,
    val altInstalledPaths: List<String> = emptyList()
)

data class DownloadState(
    @Volatile var status: String = "idle", // idle | downloading | error | done
    @Volatile var progress: Int = 0,
    @Volatile var downloadedMb: Double = 0.0,
    @Volatile var totalMb: Double = 0.0,
    @Volatile var message: String = "",
    val cancelFlag: AtomicBoolean = AtomicBoolean(false)
)

/**
 * In-App AI Model Manager:
 * - Bundles PP-OCRv5 Mobile (~12.6 MB) in APK for instant offline manga reading.
 * - Downloads or locally imports optional heavy packs (Kokoro-82M Anime Voices,
 *   WD-ViT-Tagger-v3 Gender/Scene, Japanese Katakana SFX OCR) with live progress & hot reload.
 */
class ModelManager(private val context: Context) {
    private val dataRoot = File(context.filesDir, "userdata")
    private val bundledRoot = AssetExtractor.assetRoot(context)
    private val executor = Executors.newCachedThreadPool()
    private val states = ConcurrentHashMap<String, DownloadState>()

    val packs: List<ModelPackSpec> = listOf(
        ModelPackSpec(
            id = "ocr_mobile",
            name = "PP-OCRv5 Mobile (English)",
            description = "Fast on-device manga text detection & speech-bubble OCR. Bundled inside the app.",
            sizeLabel = "12.6 MB",
            bundled = true,
            files = listOf(
                ModelFileSpec("models/ocr/ch_PP-OCRv5_det_mobile.onnx", ""),
                ModelFileSpec("models/ocr/en_PP-OCRv5_rec_mobile.onnx", "")
            )
        ),
        ModelPackSpec(
            id = "kokoro",
            name = "Kokoro-82M Anime Dub Voices",
            description = "30 blended neural anime-dub voices (Male & Female) running 100% offline. Upgrades from built-in Android TTS.",
            sizeLabel = "115 MB",
            bundled = false,
            files = listOf(
                ModelFileSpec(
                    relPath = "models/kokoro/kokoro-v1.0.int8.onnx",
                    primaryUrl = "https://github.com/thewh1teagle/kokoro-onnx/releases/download/model-files-v1.0/kokoro-v1.0.int8.onnx",
                    expectedMinBytes = 50_000_000L
                ),
                ModelFileSpec(
                    relPath = "models/kokoro/voices-v1.0.bin",
                    primaryUrl = "https://github.com/thewh1teagle/kokoro-onnx/releases/download/model-files-v1.0/voices-v1.0.bin",
                    expectedMinBytes = 10_000_000L
                )
            )
        ),
        ModelPackSpec(
            id = "jp_sfx",
            name = "Japanese Katakana SFX OCR",
            description = "Detects Japanese Katakana/Hiragana sound effects (e.g. ドゴォン → explosion) and separates them into SFX cues.",
            sizeLabel = "81 MB",
            bundled = false,
            files = listOf(
                ModelFileSpec(
                    relPath = "models/ocr/ch_PP-OCRv5_rec_server.onnx",
                    primaryUrl = "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.9.0/onnx/PP-OCRv5/rec/ch_PP-OCRv5_rec_server.onnx",
                    fallbackUrl = "https://huggingface.co/monkt/paddleocr-onnx/resolve/main/languages/chinese/rec.onnx",
                    expectedMinBytes = 40_000_000L
                )
            )
        ),
        ModelPackSpec(
            id = "wd_vit",
            name = "WD-ViT-Tagger-v3 Gender & Scene",
            description = "Inspects panel artwork to auto-match male/female voices, age group, 7 scene ambiences & visual action SFX. (Tip: you can also import your 93 MB model.int8.onnx from PC!)",
            sizeLabel = "361 MB (or 93 MB INT8 import)",
            bundled = false,
            files = listOf(
                ModelFileSpec(
                    relPath = "models/wd_vit_v3/selected_tags.csv",
                    primaryUrl = "https://huggingface.co/SmilingWolf/wd-vit-tagger-v3/resolve/main/selected_tags.csv",
                    expectedMinBytes = 100_000L
                ),
                ModelFileSpec(
                    relPath = "models/wd_vit_v3/model.onnx",
                    primaryUrl = "https://huggingface.co/SmilingWolf/wd-vit-tagger-v3/resolve/main/model.onnx",
                    expectedMinBytes = 50_000_000L
                )
            ),
            altInstalledPaths = listOf("models/wd_vit_v3/model.int8.onnx")
        )
    )

    private fun isPackInstalled(spec: ModelPackSpec): Boolean {
        if (spec.id == "wd_vit") {
            val tagsOk = File(dataRoot, "models/wd_vit_v3/selected_tags.csv").exists() ||
                File(bundledRoot, "models/wd_vit_v3/selected_tags.csv").exists()
            val int8Ok = File(dataRoot, "models/wd_vit_v3/model.int8.onnx").let { it.exists() && it.length() > 10_000_000L }
            val fp32Ok = File(dataRoot, "models/wd_vit_v3/model.onnx").let { it.exists() && it.length() > 10_000_000L }
            return tagsOk && (int8Ok || fp32Ok)
        }
        return spec.files.all { f ->
            val userF = File(dataRoot, f.relPath)
            val bunF = File(bundledRoot, f.relPath)
            (userF.exists() && userF.length() >= f.expectedMinBytes) ||
                (bunF.exists() && bunF.length() >= f.expectedMinBytes)
        }
    }

    private fun packDiskMb(spec: ModelPackSpec): Double {
        var bytes = 0L
        for (f in spec.files) {
            val u = File(dataRoot, f.relPath)
            val b = File(bundledRoot, f.relPath)
            bytes += when {
                u.exists() -> u.length()
                b.exists() -> b.length()
                else -> 0L
            }
        }
        for (alt in spec.altInstalledPaths) {
            val u = File(dataRoot, alt)
            if (u.exists()) bytes += u.length()
        }
        return Math.round((bytes / (1024.0 * 1024.0)) * 10.0) / 10.0
    }

    fun getStatusJson(): String {
        val root = JSONObject()
        val arr = JSONArray()
        for (spec in packs) {
            val st = states[spec.id]
            val installed = isPackInstalled(spec)
            val obj = JSONObject().apply {
                put("id", spec.id)
                put("name", spec.name)
                put("description", spec.description)
                put("size_label", spec.sizeLabel)
                put("bundled", spec.bundled)
                put("installed", installed)
                put("disk_mb", packDiskMb(spec))
                put("status", st?.status ?: if (installed) "done" else "idle")
                put("progress", st?.progress ?: if (installed) 100 else 0)
                put("downloaded_mb", st?.downloadedMb ?: 0.0)
                put("total_mb", st?.totalMb ?: 0.0)
                put("message", st?.message ?: "")
            }
            arr.put(obj)
        }
        root.put("packs", arr)
        return root.toString()
    }

    fun startDownload(packId: String): Boolean {
        val spec = packs.find { it.id == packId } ?: return false
        if (spec.bundled) return false
        val st = states.computeIfAbsent(packId) { DownloadState() }
        if (st.status == "downloading") return true

        st.cancelFlag.set(false)
        st.status = "downloading"
        st.progress = 0
        st.downloadedMb = 0.0
        st.totalMb = 0.0
        st.message = "Connecting…"

        executor.execute {
            try {
                val totalFiles = spec.files.size
                for ((idx, fspec) in spec.files.withIndex()) {
                    if (st.cancelFlag.get()) throw InterruptedException("Cancelled")
                    val dst = File(dataRoot, fspec.relPath)
                    if (dst.exists() && dst.length() >= fspec.expectedMinBytes) continue
                    dst.parentFile?.mkdirs()

                    val ok = tryDownloadFile(fspec.primaryUrl, dst, st, idx, totalFiles) ||
                        (fspec.fallbackUrl != null && tryDownloadFile(fspec.fallbackUrl, dst, st, idx, totalFiles))
                    if (!ok) {
                        if (st.cancelFlag.get()) throw InterruptedException("Cancelled")
                        throw RuntimeException("Download failed for ${dst.name}")
                    }
                }
                st.status = "done"
                st.progress = 100
                st.message = "Installed & active"
                NativeEngine.reloadModels()
            } catch (e: InterruptedException) {
                st.status = "idle"
                st.progress = 0
                st.message = "Cancelled"
            } catch (e: Throwable) {
                st.status = "error"
                st.message = e.message ?: "Download failed"
            }
        }
        return true
    }

    private fun tryDownloadFile(
        urlStr: String,
        dst: File,
        st: DownloadState,
        fileIndex: Int,
        totalFiles: Int
    ): Boolean {
        var conn: HttpURLConnection? = null
        val tmp = File(dst.parentFile, "${dst.name}.part")
        return try {
            var currentUrl = urlStr
            var redirects = 0
            while (redirects < 6) {
                conn = (URL(currentUrl).openConnection() as HttpURLConnection).apply {
                    requestMethod = "GET"
                    instanceFollowRedirects = false
                    connectTimeout = 15_000
                    readTimeout = 30_000
                    setRequestProperty("User-Agent", "MangaLoreAndroid/2.0")
                }
                val code = conn.responseCode
                if (code in 300..399) {
                    val loc = conn.getHeaderField("Location") ?: return false
                    conn.disconnect()
                    currentUrl = URL(URL(currentUrl), loc).toString()
                    redirects++
                } else if (code in 200..299) {
                    break
                } else {
                    return false
                }
            }
            val activeConn = conn ?: return false
            val totalBytes = activeConn.contentLengthLong
            if (totalBytes > 0) st.totalMb = Math.round((totalBytes / (1024.0 * 1024.0)) * 10.0) / 10.0
            st.message = "Downloading ${dst.name} (${fileIndex + 1}/$totalFiles)…"

            activeConn.inputStream.use { input ->
                FileOutputStream(tmp).use { output ->
                    val buf = ByteArray(64 * 1024)
                    var done = 0L
                    while (true) {
                        if (st.cancelFlag.get()) {
                            tmp.delete()
                            return false
                        }
                        val n = input.read(buf)
                        if (n <= 0) break
                        output.write(buf, 0, n)
                        done += n
                        st.downloadedMb = Math.round((done / (1024.0 * 1024.0)) * 10.0) / 10.0
                        if (totalBytes > 0) {
                            val filePct = (done.toDouble() / totalBytes.toDouble())
                            st.progress = (((fileIndex + filePct) / totalFiles) * 100.0).toInt().coerceIn(0, 99)
                        }
                    }
                }
            }
            if (dst.exists()) dst.delete()
            tmp.renameTo(dst)
        } catch (_: Throwable) {
            tmp.delete()
            false
        } finally {
            conn?.disconnect()
        }
    }

    fun cancelDownload(packId: String): Boolean {
        val st = states[packId] ?: return false
        st.cancelFlag.set(true)
        st.status = "idle"
        st.message = "Cancelled"
        return true
    }

    fun deletePack(packId: String): Boolean {
        val spec = packs.find { it.id == packId } ?: return false
        if (spec.bundled) return false
        cancelDownload(packId)
        for (f in spec.files) {
            File(dataRoot, f.relPath).delete()
            File(dataRoot, "${f.relPath}.part").delete()
        }
        for (alt in spec.altInstalledPaths) {
            File(dataRoot, alt).delete()
        }
        states.remove(packId)
        return true
    }

    /** Import local model files from Android storage (e.g. copied from PC dist/MangaLore/models/). */
    fun importLocalFiles(packId: String, uris: List<Uri>): Pair<Boolean, String> {
        if (uris.isEmpty()) return false to "No file selected"
        var imported = 0
        for (uri in uris) {
            val name = queryDisplayName(uri)?.lowercase() ?: continue
            val targetRel = when {
                name.contains("kokoro") && name.endsWith(".onnx") -> "models/kokoro/kokoro-v1.0.int8.onnx"
                name.contains("voices") && name.endsWith(".bin") -> "models/kokoro/voices-v1.0.bin"
                name.contains("selected_tags") && name.endsWith(".csv") -> "models/wd_vit_v3/selected_tags.csv"
                (packId == "wd_vit" || name.contains("int8")) && name.endsWith(".onnx") && !name.contains("kokoro") && !name.contains("ocr") ->
                    if (name.contains("int8")) "models/wd_vit_v3/model.int8.onnx" else "models/wd_vit_v3/model.onnx"
                (packId == "jp_sfx" || name.contains("rec_server") || name.contains("ch_pp")) && name.endsWith(".onnx") ->
                    "models/ocr/ch_PP-OCRv5_rec_server.onnx"
                else -> when (packId) {
                    "kokoro" -> if (name.endsWith(".bin")) "models/kokoro/voices-v1.0.bin" else "models/kokoro/kokoro-v1.0.int8.onnx"
                    "wd_vit" -> if (name.endsWith(".csv")) "models/wd_vit_v3/selected_tags.csv" else "models/wd_vit_v3/model.int8.onnx"
                    "jp_sfx" -> "models/ocr/ch_PP-OCRv5_rec_server.onnx"
                    else -> null
                }
            } ?: continue

            val dst = File(dataRoot, targetRel)
            dst.parentFile?.mkdirs()
            val tmp = File(dst.parentFile, "${dst.name}.tmp")
            try {
                context.contentResolver.openInputStream(uri)?.use { input ->
                    FileOutputStream(tmp).use { output -> input.copyTo(output, 64 * 1024) }
                } ?: continue
                if (dst.exists()) dst.delete()
                tmp.renameTo(dst)
                imported++
            } catch (_: Throwable) {
                tmp.delete()
            }
        }
        if (imported > 0) {
            NativeEngine.reloadModels()
            return true to "Imported $imported model file(s)"
        }
        return false to "Could not match selected file(s) to $packId"
    }

    private fun queryDisplayName(uri: Uri): String? {
        context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
            if (c.moveToFirst()) return c.getString(0)
        }
        return uri.lastPathSegment
    }
}
