package com.mangalore.app

import android.annotation.SuppressLint
import android.app.Dialog
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.text.InputType
import android.util.TypedValue
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.Window
import android.view.inputmethod.EditorInfo
import android.webkit.CookieManager
import android.webkit.WebChromeClient
import android.webkit.WebResourceRequest
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.Button
import android.widget.EditText
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import android.widget.Toast
import java.io.ByteArrayOutputStream

/**
 * Built-in Manga Web Browser (replaces Win32 PrintWindow on Android):
 * Lets the user browse/login to MangaDex, MANGA Plus, WEBTOON, VIZ, or any manga site
 * and tap "Capture & Voice Page" to push the rendered viewport straight to the C++20 engine
 * with ZERO file downloads.
 */
class WebMangaBrowserDialog(
    context: Context,
    private val initialUrl: String,
    private val onCapturedJpeg: (jpegBytes: ByteArray, pageTitle: String) -> Unit
) : Dialog(context, android.R.style.Theme_Black_NoTitleBar_Fullscreen) {

    private lateinit var browserWebView: WebView
    private lateinit var urlEdit: EditText
    private lateinit var progressBar: ProgressBar
    private var currentTitle: String = "Web Manga"

    private fun dp(v: Int): Int =
        TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v.toFloat(), context.resources.displayMetrics).toInt()

    private fun roundedBg(fill: Int, stroke: Int = 0, radiusDp: Int = 10): GradientDrawable =
        GradientDrawable().apply {
            setColor(fill)
            cornerRadius = dp(radiusDp).toFloat()
            if (stroke != 0) setStroke(dp(1), stroke)
        }

    @SuppressLint("SetJavaScriptEnabled")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        requestWindowFeature(Window.FEATURE_NO_TITLE)
        window?.statusBarColor = Color.parseColor("#090D16")
        window?.navigationBarColor = Color.parseColor("#090D16")

        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Color.parseColor("#090D16"))
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
        }

        // Top toolbar: Close, Back, URL input, Go
        val topBar = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setBackgroundColor(Color.parseColor("#12182B"))
            setPadding(dp(8), dp(8), dp(8), dp(8))
        }

        fun navBtn(label: String, bg: Int = Color.parseColor("#1B233D"), fg: Int = Color.WHITE, onClick: () -> Unit): Button =
            Button(context).apply {
                text = label
                textSize = 13f
                isAllCaps = false
                setTextColor(fg)
                background = roundedBg(bg, Color.parseColor("#2E3A59"), 8)
                minWidth = 0
                minimumWidth = 0
                setPadding(dp(10), dp(6), dp(10), dp(6))
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    dp(38)
                ).apply { setMargins(dp(3), 0, dp(3), 0) }
                setOnClickListener { onClick() }
            }

        topBar.addView(navBtn("✕") { dismiss() })
        topBar.addView(navBtn("◀") { if (browserWebView.canGoBack()) browserWebView.goBack() })

        urlEdit = EditText(context).apply {
            hint = "Enter manga URL (MangaDex, MANGA Plus, Webtoon…)"
            setHintTextColor(Color.parseColor("#94A3B8"))
            setTextColor(Color.WHITE)
            textSize = 13f
            isSingleLine = true
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            imeOptions = EditorInfo.IME_ACTION_GO
            background = roundedBg(Color.parseColor("#090D16"), Color.parseColor("#2E3A59"), 8)
            setPadding(dp(10), dp(6), dp(10), dp(6))
            layoutParams = LinearLayout.LayoutParams(0, dp(38), 1f).apply {
                setMargins(dp(4), 0, dp(4), 0)
            }
            setOnEditorActionListener { _, actionId, event ->
                if (actionId == EditorInfo.IME_ACTION_GO || event?.keyCode == KeyEvent.KEYCODE_ENTER) {
                    navigateTo(text.toString())
                    true
                } else false
            }
        }
        topBar.addView(urlEdit)
        topBar.addView(navBtn("Go", Color.parseColor("#5EEAD4"), Color.parseColor("#090D16")) {
            navigateTo(urlEdit.text.toString())
        })
        root.addView(topBar)

        // Quick Manga Site Shortcuts strip
        val chipsScroll = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            setBackgroundColor(Color.parseColor("#12182B"))
            setPadding(dp(8), 0, dp(8), dp(6))
        }
        val chipsRow = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
        val presets = listOf(
            "MangaDex" to "https://mangadex.org/",
            "MANGA Plus" to "https://mangaplus.shueisha.co.jp/updates",
            "WEBTOON" to "https://www.webtoons.com/en/",
            "VIZ Shonen Jump" to "https://www.viz.com/shonenjump",
            "Reload ↻" to "__RELOAD__"
        )
        for ((name, target) in presets) {
            val chip = TextView(context).apply {
                text = name
                textSize = 11.5f
                setTextColor(Color.parseColor("#FDE047"))
                background = roundedBg(Color.parseColor("#1B233D"), Color.parseColor("#2E3A59"), 16)
                setPadding(dp(12), dp(5), dp(12), dp(5))
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { setMargins(dp(3), 0, dp(3), 0) }
                setOnClickListener {
                    if (target == "__RELOAD__") browserWebView.reload() else navigateTo(target)
                }
            }
            chipsRow.addView(chip)
        }
        chipsScroll.addView(chipsRow)
        root.addView(chipsScroll)

        progressBar = ProgressBar(context, null, android.R.attr.progressBarStyleHorizontal).apply {
            max = 100
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(3))
            visibility = View.GONE
        }
        root.addView(progressBar)

        // Embedded WebView (supports logins, cookies, JS-rendered manga readers!)
        browserWebView = WebView(context).apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f)
            setBackgroundColor(Color.parseColor("#090D16"))
            settings.javaScriptEnabled = true
            settings.domStorageEnabled = true
            settings.useWideViewPort = true
            settings.loadWithOverviewMode = true
            settings.builtInZoomControls = true
            settings.displayZoomControls = false
            CookieManager.getInstance().setAcceptThirdPartyCookies(this, true)
            webViewClient = object : WebViewClient() {
                override fun shouldOverrideUrlLoading(view: WebView?, request: WebResourceRequest?): Boolean = false
                override fun onPageFinished(view: WebView?, url: String?) {
                    if (!url.isNullOrBlank()) urlEdit.setText(url)
                    currentTitle = view?.title?.take(60) ?: "Web Manga"
                }
            }
            webChromeClient = object : WebChromeClient() {
                override fun onProgressChanged(view: WebView?, newProgress: Int) {
                    progressBar.progress = newProgress
                    progressBar.visibility = if (newProgress in 1..99) View.VISIBLE else View.GONE
                }
            }
        }
        root.addView(browserWebView)

        // Bottom Action Bar: Capture & Voice Page
        val bottomBar = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setBackgroundColor(Color.parseColor("#12182B"))
            setPadding(dp(12), dp(10), dp(12), dp(10))
        }
        val hintTv = TextView(context).apply {
            text = "Scroll to any manga page, then tap Capture & Voice"
            textSize = 11.5f
            setTextColor(Color.parseColor("#CBD5E1"))
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        val captureBtn = Button(context).apply {
            text = "🎙 Capture & Voice"
            textSize = 13f
            isAllCaps = false
            setTextColor(Color.WHITE)
            background = roundedBg(Color.parseColor("#C81038"), Color.parseColor("#FFFDF7"), 12)
            setPadding(dp(16), dp(10), dp(16), dp(10))
            setOnClickListener { captureViewportAndVoice() }
        }
        bottomBar.addView(hintTv)
        bottomBar.addView(captureBtn)
        root.addView(bottomBar)

        setContentView(root)
        val startUrl = initialUrl.ifBlank { "https://mangadex.org/" }
        urlEdit.setText(startUrl)
        browserWebView.loadUrl(startUrl)
    }

    private fun navigateTo(raw: String) {
        val trimmed = raw.trim()
        if (trimmed.isEmpty()) return
        val finalUrl = if (trimmed.startsWith("http://") || trimmed.startsWith("https://")) {
            trimmed
        } else {
            "https://$trimmed"
        }
        urlEdit.setText(finalUrl)
        browserWebView.loadUrl(finalUrl)
    }

    private fun captureViewportAndVoice() {
        val w = browserWebView.width
        val h = browserWebView.height
        if (w <= 0 || h <= 0) {
            Toast.makeText(context, "Page still loading…", Toast.LENGTH_SHORT).show()
            return
        }
        try {
            val bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
            val canvas = Canvas(bmp)
            canvas.drawColor(Color.WHITE)
            // Render visible scroll viewport directly
            canvas.translate(-browserWebView.scrollX.toFloat(), -browserWebView.scrollY.toFloat())
            browserWebView.draw(canvas)

            val baos = ByteArrayOutputStream()
            bmp.compress(Bitmap.CompressFormat.JPEG, 92, baos)
            bmp.recycle()
            val bytes = baos.toByteArray()
            val title = currentTitle
            dismiss()
            onCapturedJpeg(bytes, title)
        } catch (t: Throwable) {
            Toast.makeText(context, "Capture failed: ${t.message}", Toast.LENGTH_SHORT).show()
        }
    }

    override fun dismiss() {
        try { browserWebView.destroy() } catch (_: Throwable) {}
        super.dismiss()
    }
}
