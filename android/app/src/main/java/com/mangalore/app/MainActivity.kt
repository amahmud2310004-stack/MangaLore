package com.mangalore.app

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.graphics.Color
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.OpenableColumns
import android.util.Base64
import android.view.Gravity
import android.view.HapticFeedbackConstants
import android.view.View
import android.view.ViewGroup
import android.webkit.JavascriptInterface
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebResourceRequest
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.net.HttpURLConnection
import java.net.URL

class MainActivity : AppCompatActivity() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private lateinit var webView: WebView
    private lateinit var splashOverlay: LinearLayout
    private lateinit var splashStatus: TextView

    private var fileChooserCallback: ValueCallback<Array<Uri>>? = null
    private var pendingModelImportPackId: String? = null
    private var pendingExternalUri: Uri? = null
    private var webLoaded = false

    private val fileChooserLauncher = registerForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) { result ->
        val cb = fileChooserCallback
        fileChooserCallback = null
        if (cb == null) return@registerForActivityResult
        if (result.resultCode != Activity.RESULT_OK || result.data == null) {
            cb.onReceiveValue(null)
            return@registerForActivityResult
        }
        val data = result.data!!
        val uris = mutableListOf<Uri>()
        data.clipData?.let { clip ->
            for (i in 0 until clip.itemCount) {
                clip.getItemAt(i).uri?.let { uris.add(it) }
            }
        }
        if (uris.isEmpty()) {
            data.data?.let { uris.add(it) }
        }
        cb.onReceiveValue(if (uris.isEmpty()) null else uris.toTypedArray())
    }

    private val modelImportLauncher = registerForActivityResult(
        ActivityResultContracts.OpenMultipleDocuments()
    ) { uris ->
        val packId = pendingModelImportPackId ?: return@registerForActivityResult
        pendingModelImportPackId = null
        if (uris.isNullOrEmpty()) return@registerForActivityResult
        val app = application as MangaLoreApp
        scope.launch {
            Toast.makeText(this@MainActivity, "Importing model files…", Toast.LENGTH_SHORT).show()
            val (ok, msg) = withContext(Dispatchers.IO) { app.modelManager.importLocalFiles(packId, uris) }
            Toast.makeText(this@MainActivity, msg, Toast.LENGTH_LONG).show()
            if (ok) {
                evalJs("if (typeof refreshModelsAndHealth === 'function') refreshModelsAndHealth();")
            }
        }
    }

    private val notifPermLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { /* optional notification permission on Android 13+ */ }

    private val mediaControlReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context?, intent: Intent?) {
            when (intent?.getStringExtra(PlaybackService.EXTRA_CMD)) {
                "toggle" -> evalJs("if (typeof togglePlay === 'function') togglePlay();")
                "prev" -> evalJs("if (typeof stepLine === 'function') stepLine(-1);")
                "next" -> evalJs("if (typeof stepLine === 'function') stepLine(1);")
            }
        }
    }

    @SuppressLint("SetJavaScriptEnabled")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.statusBarColor = Color.parseColor("#090D16")
        window.navigationBarColor = Color.parseColor("#090D16")

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
                notifPermLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
            }
        }

        val root = FrameLayout(this).apply {
            setBackgroundColor(Color.parseColor("#090D16"))
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
        }

        // Respect system status/nav bar insets cleanly across notched phones
        ViewCompat.setOnApplyWindowInsetsListener(root) { view, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.ime())
            view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
            insets
        }

        webView = WebView(this).apply {
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
            setBackgroundColor(Color.parseColor("#090D16"))
            settings.apply {
                javaScriptEnabled = true
                domStorageEnabled = true
                databaseEnabled = true
                allowFileAccess = true
                allowContentAccess = true
                mediaPlaybackRequiresUserGesture = false
                cacheMode = WebSettings.LOAD_DEFAULT
                mixedContentMode = WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE
                setSupportZoom(false)
            }
            addJavascriptInterface(AndroidWebBridge(), "AndroidHost")
            webViewClient = object : WebViewClient() {
                override fun shouldOverrideUrlLoading(view: WebView?, request: WebResourceRequest?): Boolean {
                    val url = request?.url?.toString() ?: return false
                    if (url.startsWith("http://127.0.0.1:") || url.startsWith("http://localhost:")) {
                        return false
                    }
                    // Open external manga sites inside our Built-in Manga Web Browser!
                    if (url.startsWith("http://") || url.startsWith("https://")) {
                        openWebMangaBrowser(url)
                        return true
                    }
                    return false
                }

                override fun onPageFinished(view: WebView?, url: String?) {
                    webLoaded = true
                    splashOverlay.animate().alpha(0f).setDuration(220).withEndAction {
                        splashOverlay.visibility = View.GONE
                    }.start()
                    pendingExternalUri?.let { uri ->
                        pendingExternalUri = null
                        importAndOpenExternalUri(uri)
                    }
                }
            }
            webChromeClient = object : WebChromeClient() {
                override fun onShowFileChooser(
                    webView: WebView?,
                    filePathCallback: ValueCallback<Array<Uri>>?,
                    fileChooserParams: FileChooserParams?
                ): Boolean {
                    fileChooserCallback?.onReceiveValue(null)
                    fileChooserCallback = filePathCallback
                    val allowMultiple = fileChooserParams?.mode == FileChooserParams.MODE_OPEN_MULTIPLE
                    val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                        addCategory(Intent.CATEGORY_OPENABLE)
                        type = "*/*"
                        putExtra(Intent.EXTRA_ALLOW_MULTIPLE, allowMultiple)
                        putExtra(
                            Intent.EXTRA_MIME_TYPES,
                            arrayOf(
                                "application/pdf",
                                "application/zip",
                                "application/vnd.comicbook+zip",
                                "application/x-cbz",
                                "application/octet-stream",
                                "image/*"
                            )
                        )
                    }
                    try {
                        fileChooserLauncher.launch(intent)
                        return true
                    } catch (_: Throwable) {
                        fileChooserCallback = null
                        return false
                    }
                }
            }
        }
        root.addView(webView)

        // Sleek Native Startup Splash Overlay
        splashOverlay = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setBackgroundColor(Color.parseColor("#090D16"))
            setPadding(48, 48, 48, 48)
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
            addView(TextView(context).apply {
                text = "MANGALORE"
                textSize = 34f
                setTextColor(Color.parseColor("#F8FAFC"))
                letterSpacing = 0.08f
                gravity = Gravity.CENTER
            })
            addView(TextView(context).apply {
                text = "EMOTIONAL MANGA VOICE READER"
                textSize = 11f
                setTextColor(Color.parseColor("#FDE047"))
                letterSpacing = 0.14f
                gravity = Gravity.CENTER
                setPadding(0, 6, 0, 28)
            })
            addView(ProgressBar(context).apply {
                isIndeterminate = true
            })
            splashStatus = TextView(context).apply {
                text = "Starting C++20 Vision & Audio Engine…"
                textSize = 13f
                setTextColor(Color.parseColor("#CBD5E1"))
                gravity = Gravity.CENTER
                setPadding(0, 18, 0, 0)
            }
            addView(splashStatus)
        }
        root.addView(splashOverlay)
        setContentView(root)

        val filter = IntentFilter(PlaybackService.BROADCAST_CONTROL)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            registerReceiver(mediaControlReceiver, filter, RECEIVER_NOT_EXPORTED)
        } else {
            @Suppress("UnspecifiedRegisterReceiverFlag")
            registerReceiver(mediaControlReceiver, filter)
        }

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                // Ask UI if a mobile sheet/panel can close; otherwise move task to back so audio keeps playing!
                webView.evaluateJavascript("window.onAndroidBackPress ? window.onAndroidBackPress() : false") { res ->
                    if (res != "true") {
                        moveTaskToBack(true)
                    }
                }
            }
        })

        captureIntentUri(intent)
        bootNativeEngine()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        captureIntentUri(intent)
        if (webLoaded) {
            pendingExternalUri?.let { uri ->
                pendingExternalUri = null
                importAndOpenExternalUri(uri)
            }
        }
    }

    private fun captureIntentUri(intent: Intent?) {
        val uri = when (intent?.action) {
            Intent.ACTION_VIEW -> intent.data
            Intent.ACTION_SEND -> {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    intent.getParcelableExtra(Intent.EXTRA_STREAM, Uri::class.java)
                } else {
                    @Suppress("DEPRECATION")
                    intent.getParcelableExtra(Intent.EXTRA_STREAM)
                }
            }
            else -> null
        }
        if (uri != null) pendingExternalUri = uri
    }

    private fun bootNativeEngine() {
        scope.launch {
            try {
                val launchUrl = withContext(Dispatchers.IO) {
                    val assetRoot = AssetExtractor.ensureExtracted(this@MainActivity) { step ->
                        runOnUiThread { splashStatus.text = step }
                    }
                    runOnUiThread { splashStatus.text = "Booting native C++20 engine…" }
                    NativeEngine.start(this@MainActivity, assetRoot)
                }
                if (launchUrl.isBlank()) {
                    splashStatus.text = "Failed to initialize local engine."
                    return@launch
                }
                webView.loadUrl(launchUrl)
            } catch (t: Throwable) {
                splashStatus.text = "Startup error: ${t.message}"
            }
        }
    }

    private fun evalJs(script: String) {
        runOnUiThread {
            if (::webView.isInitialized) {
                webView.evaluateJavascript(script, null)
            }
        }
    }

    private fun openWebMangaBrowser(initialUrl: String) {
        runOnUiThread {
            val dlg = WebMangaBrowserDialog(this, initialUrl) { jpegBytes, pageTitle ->
                uploadCapturedJpegToEngine(jpegBytes, pageTitle)
            }
            dlg.show()
        }
    }

    private fun uploadCapturedJpegToEngine(jpegBytes: ByteArray, pageTitle: String) {
        scope.launch {
            Toast.makeText(this@MainActivity, "Detecting panels from web page…", Toast.LENGTH_SHORT).show()
            val pageJson = withContext(Dispatchers.IO) {
                postMultipartToEngine("/api/pages", "web_capture.jpg", "image/jpeg", jpegBytes)
            }
            if (pageJson != null) {
                val b64 = Base64.encodeToString(pageJson.toByteArray(Charsets.UTF_8), Base64.NO_WRAP)
                val safeTitle = JSONObject.quote(pageTitle)
                evalJs("if (typeof window.onAndroidCapturedPage === 'function') window.onAndroidCapturedPage('$b64', $safeTitle);")
            } else {
                Toast.makeText(this@MainActivity, "Could not process captured web page", Toast.LENGTH_SHORT).show()
            }
        }
    }

    private fun importAndOpenExternalUri(uri: Uri) {
        scope.launch {
            Toast.makeText(this@MainActivity, "Opening file in MangaLore…", Toast.LENGTH_SHORT).show()
            val result = withContext(Dispatchers.IO) {
                try {
                    val fname = queryFileName(uri) ?: "manga.cbz"
                    val lower = fname.lowercase()
                    val isBook = lower.endsWith(".cbz") || lower.endsWith(".pdf")
                    val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() } ?: return@withContext null
                    val endpoint = if (isBook) "/api/books" else "/api/pages"
                    val mime = if (lower.endsWith(".pdf")) "application/pdf"
                    else if (lower.endsWith(".cbz")) "application/zip"
                    else "image/jpeg"
                    val resp = postMultipartToEngine(endpoint, fname, mime, bytes) ?: return@withContext null
                    isBook to resp
                } catch (_: Throwable) {
                    null
                }
            }
            if (result != null) {
                val (isBook, jsonStr) = result
                val b64 = Base64.encodeToString(jsonStr.toByteArray(Charsets.UTF_8), Base64.NO_WRAP)
                evalJs("if (typeof window.onAndroidOpenedFile === 'function') window.onAndroidOpenedFile($isBook, '$b64');")
            } else {
                Toast.makeText(this@MainActivity, "Failed to open selected file", Toast.LENGTH_SHORT).show()
            }
        }
    }

    private fun postMultipartToEngine(endpoint: String, filename: String, mimeType: String, fileBytes: ByteArray): String? {
        val baseUrl = NativeEngine.baseUrl()
        val token = NativeEngine.sessionToken()
        if (baseUrl.isBlank()) return null
        val boundary = "----MangaLoreBoundary${System.currentTimeMillis()}"
        var conn: HttpURLConnection? = null
        return try {
            conn = (URL("$baseUrl$endpoint").openConnection() as HttpURLConnection).apply {
                requestMethod = "POST"
                doOutput = true
                connectTimeout = 15_000
                readTimeout = 120_000
                setRequestProperty("X-MangaLore-Token", token)
                setRequestProperty("Content-Type", "multipart/form-data; boundary=$boundary")
            }
            val bodyOut = ByteArrayOutputStream()
            DataOutputStream(bodyOut).use { dos ->
                dos.writeBytes("--$boundary\r\n")
                dos.writeBytes("Content-Disposition: form-data; name=\"file\"; filename=\"$filename\"\r\n")
                dos.writeBytes("Content-Type: $mimeType\r\n\r\n")
                dos.write(fileBytes)
                dos.writeBytes("\r\n--$boundary--\r\n")
            }
            val payload = bodyOut.toByteArray()
            conn.setFixedLengthStreamingMode(payload.size)
            conn.outputStream.use { it.write(payload) }
            if (conn.responseCode in 200..299) {
                conn.inputStream.bufferedReader(Charsets.UTF_8).use { it.readText() }
            } else null
        } catch (_: Throwable) {
            null
        } finally {
            conn?.disconnect()
        }
    }

    private fun queryFileName(uri: Uri): String? {
        contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
            if (c.moveToFirst()) return c.getString(0)
        }
        return uri.lastPathSegment
    }

    override fun onDestroy() {
        try { unregisterReceiver(mediaControlReceiver) } catch (_: Throwable) {}
        PlaybackService.update(this, false, "", "", "")
        scope.cancel()
        if (::webView.isInitialized) {
            webView.destroy()
        }
        super.onDestroy()
    }

    inner class AndroidWebBridge {
        @JavascriptInterface
        fun openWebBrowser(url: String) {
            openWebMangaBrowser(url)
        }

        @JavascriptInterface
        fun importModelFile(packId: String) {
            runOnUiThread {
                pendingModelImportPackId = packId
                modelImportLauncher.launch(arrayOf("*/*"))
            }
        }

        @JavascriptInterface
        fun updateMediaState(playing: Boolean, title: String, speaker: String, lineText: String) {
            PlaybackService.update(this@MainActivity, playing, title, speaker, lineText)
        }

        @JavascriptInterface
        fun hapticTick() {
            runOnUiThread {
                if (::webView.isInitialized) {
                    webView.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK)
                }
            }
        }

        @JavascriptInterface
        fun showToast(msg: String) {
            runOnUiThread { Toast.makeText(this@MainActivity, msg, Toast.LENGTH_SHORT).show() }
        }

        @JavascriptInterface
        fun getAppVersion(): String = "2.0.0-android"
    }
}
