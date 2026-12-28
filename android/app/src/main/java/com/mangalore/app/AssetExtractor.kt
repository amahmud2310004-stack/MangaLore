package com.mangalore.app

import android.content.Context
import java.io.File
import java.io.FileOutputStream

/**
 * Unpacks bundled APK assets (UI, dictionaries, PP-OCRv5 Mobile models, sample page)
 * once per app version into filesDir/bundled so C++20 native code can mmap/read them directly.
 */
object AssetExtractor {
    private const val STAMP_VERSION = "mangalore_assets_v200_1"
    private val TOP_DIRS = listOf("ui", "assets", "models", "samples")

    fun assetRoot(context: Context): File = File(context.filesDir, "bundled")

    fun ensureExtracted(context: Context, onProgress: (String) -> Unit = {}): File {
        val root = assetRoot(context)
        val stamp = File(root, ".stamp")
        if (stamp.exists() && stamp.readText().trim() == STAMP_VERSION &&
            File(root, "ui/index.html").exists() &&
            File(root, "models/ocr/ch_PP-OCRv5_det_mobile.onnx").exists()
        ) {
            return root
        }

        root.mkdirs()
        for (dir in TOP_DIRS) {
            onProgress("Preparing $dir…")
            copyAssetTree(context, dir, File(root, dir))
        }
        stamp.writeText(STAMP_VERSION)
        return root
    }

    private fun copyAssetTree(context: Context, assetPath: String, dst: File) {
        val am = context.assets
        val children = am.list(assetPath) ?: emptyArray()
        if (children.isEmpty()) {
            // Leaf file
            dst.parentFile?.mkdirs()
            val tmp = File(dst.parentFile, "${dst.name}.tmp")
            am.open(assetPath).use { input ->
                FileOutputStream(tmp).use { output ->
                    input.copyTo(output, bufferSize = 64 * 1024)
                }
            }
            if (dst.exists()) dst.delete()
            tmp.renameTo(dst)
        } else {
            dst.mkdirs()
            for (child in children) {
                copyAssetTree(context, "$assetPath/$child", File(dst, child))
            }
        }
    }
}
