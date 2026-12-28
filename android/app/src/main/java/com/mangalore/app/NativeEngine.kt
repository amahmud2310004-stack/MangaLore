package com.mangalore.app

import android.content.Context
import java.io.File

/**
 * JNI bridge to MangaLore's cross-platform C++20 engine (`libmangalore_engine.so`).
 * Static `@JvmStatic` callbacks are invoked directly from native C++ PlatformHooks.
 */
object NativeEngine {
    init {
        System.loadLibrary("mangalore_engine")
    }

    @Volatile private var modelManager: ModelManager? = null

    fun attachModelManager(mm: ModelManager) {
        modelManager = mm
    }

    fun start(context: Context, assetRoot: File): String {
        val dataRoot = File(context.filesDir, "userdata")
        dataRoot.mkdirs()
        val nativeLibDir = context.applicationInfo.nativeLibraryDir ?: ""
        return nativeStartEngine(dataRoot.absolutePath, assetRoot.absolutePath, nativeLibDir)
    }

    fun baseUrl(): String = nativeGetBaseUrl()
    fun sessionToken(): String = nativeGetSessionToken()
    fun reloadModels() = nativeReloadModels()
    fun stop() = nativeStopEngine()

    @JvmStatic
    private external fun nativeStartEngine(dataRoot: String, assetRoot: String, nativeLibDir: String): String

    @JvmStatic
    private external fun nativeGetBaseUrl(): String

    @JvmStatic
    private external fun nativeGetSessionToken(): String

    @JvmStatic
    private external fun nativeReloadModels()

    @JvmStatic
    private external fun nativeStopEngine()

    // -------------------- JNI Callbacks invoked by C++ PlatformHooks --------------------
    @JvmStatic
    fun onHttpGet(url: String, referer: String, outStatus: IntArray): ByteArray =
        AndroidHttpBridge.getBytes(url, referer, outStatus)

    @JvmStatic
    fun onHttpPostJson(url: String, jsonBody: String, outStatus: IntArray): String =
        AndroidHttpBridge.postJson(url, jsonBody, outStatus)

    @JvmStatic
    fun onPdfPageCount(pdfPath: String): Int =
        AndroidPdfBridge.getPageCount(pdfPath)

    @JvmStatic
    fun onPdfRenderBgr(pdfPath: String, pageIndex: Int, outDims: IntArray): ByteArray =
        AndroidPdfBridge.renderPageBgr(pdfPath, pageIndex, outDims)

    @JvmStatic
    fun onTtsToWav(
        text: String,
        gender: String,
        ageGroup: String,
        emotion: String,
        intensity: Double,
        outWavPath: String
    ): Boolean = AndroidTtsBridge.synthesizeToWav(text, gender, ageGroup, emotion, intensity, outWavPath)

    @JvmStatic
    fun onGetModelsStatusJson(): String = modelManager?.getStatusJson() ?: """{"packs":[]}"""

    @JvmStatic
    fun onStartModelDownload(packId: String): Boolean = modelManager?.startDownload(packId) ?: false

    @JvmStatic
    fun onCancelModelDownload(packId: String): Boolean = modelManager?.cancelDownload(packId) ?: false

    @JvmStatic
    fun onDeleteModelPack(packId: String): Boolean = modelManager?.deletePack(packId) ?: false
}
