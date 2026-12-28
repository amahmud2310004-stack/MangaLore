package com.mangalore.app

import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URL

object AndroidHttpBridge {
    private const val USER_AGENT = "MangaLoreAndroid/2.0 (Android; Mobile)"
    private const val MAX_BYTES = 32 * 1024 * 1024

    fun getBytes(urlStr: String, referer: String, outStatus: IntArray): ByteArray {
        var conn: HttpURLConnection? = null
        return try {
            val url = URL(urlStr)
            conn = (url.openConnection() as HttpURLConnection).apply {
                requestMethod = "GET"
                instanceFollowRedirects = true
                connectTimeout = 12_000
                readTimeout = 25_000
                setRequestProperty("User-Agent", USER_AGENT)
                setRequestProperty("Accept", "*/*")
                if (referer.isNotBlank()) {
                    setRequestProperty("Referer", referer)
                }
            }
            val code = conn.responseCode
            outStatus[0] = code
            val stream = if (code in 200..299) conn.inputStream else conn.errorStream
            if (stream == null) return ByteArray(0)
            stream.use { input ->
                val baos = ByteArrayOutputStream()
                val buf = ByteArray(16 * 1024)
                var total = 0
                while (true) {
                    val n = input.read(buf)
                    if (n <= 0) break
                    total += n
                    if (total > MAX_BYTES) break
                    baos.write(buf, 0, n)
                }
                baos.toByteArray()
            }
        } catch (_: Throwable) {
            outStatus[0] = 0
            ByteArray(0)
        } finally {
            conn?.disconnect()
        }
    }

    fun postJson(urlStr: String, jsonBody: String, outStatus: IntArray): String {
        var conn: HttpURLConnection? = null
        return try {
            val url = URL(urlStr)
            conn = (url.openConnection() as HttpURLConnection).apply {
                requestMethod = "POST"
                doOutput = true
                connectTimeout = 15_000
                readTimeout = 60_000
                setRequestProperty("User-Agent", USER_AGENT)
                setRequestProperty("Content-Type", "application/json; charset=utf-8")
            }
            val payload = jsonBody.toByteArray(Charsets.UTF_8)
            conn.setFixedLengthStreamingMode(payload.size)
            conn.outputStream.use { it.write(payload) }

            val code = conn.responseCode
            outStatus[0] = code
            val stream = if (code in 200..299) conn.inputStream else conn.errorStream
            stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() } ?: ""
        } catch (t: Throwable) {
            outStatus[0] = 0
            t.message ?: "network error"
        } finally {
            conn?.disconnect()
        }
    }
}
