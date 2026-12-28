# Keep JNI callbacks and WebView JavascriptInterface methods
-keep class com.mangalore.app.NativeEngine { *; }
-keep class com.mangalore.app.MainActivity$AndroidWebBridge { *; }
-keepattributes *Annotation*
-keepclassmembers class * {
    @android.webkit.JavascriptInterface <methods>;
}
