#include <android/log.h>
#include <jni.h>

#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "engine_server.hpp"
#include "ort_runtime.hpp"
#include "paths.hpp"
#include "platform_hooks.hpp"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "MangaLoreNative", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "MangaLoreNative", __VA_ARGS__)

namespace {

JavaVM* g_jvm = nullptr;
jclass g_bridge_cls = nullptr;

jmethodID g_mid_http_get = nullptr;
jmethodID g_mid_http_post = nullptr;
jmethodID g_mid_pdf_count = nullptr;
jmethodID g_mid_pdf_render = nullptr;
jmethodID g_mid_tts_wav = nullptr;
jmethodID g_mid_models_json = nullptr;
jmethodID g_mid_model_download = nullptr;
jmethodID g_mid_model_cancel = nullptr;
jmethodID g_mid_model_delete = nullptr;

std::mutex g_engine_mu;
std::unique_ptr<koma::EngineServer> g_engine;

struct JniEnvScope {
    JNIEnv* env = nullptr;
    bool attached = false;

    JniEnvScope() {
        if (!g_jvm) return;
        jint st = g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (st == JNI_EDETACHED) {
            if (g_jvm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
                attached = true;
            }
        }
    }
    ~JniEnvScope() {
        if (attached && g_jvm) {
            g_jvm->DetachCurrentThread();
        }
    }
    explicit operator bool() const { return env != nullptr; }
};

std::string jstring_to_utf8(JNIEnv* env, jstring js) {
    if (!js) return {};
    const char* chars = env->GetStringUTFChars(js, nullptr);
    if (!chars) return {};
    std::string out(chars);
    env->ReleaseStringUTFChars(js, chars);
    return out;
}

void clear_exception(JNIEnv* env, const char* where) {
    if (env->ExceptionCheck()) {
        LOGE("JNI exception in %s", where);
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
}

void register_android_platform_hooks() {
    auto& hooks = koma::platform_hooks();

    hooks.http_get = [](const std::string& url, const std::string& referer, int* out_status) -> std::vector<uint8_t> {
        JniEnvScope sc;
        if (!sc || !g_bridge_cls || !g_mid_http_get) {
            if (out_status) *out_status = 0;
            return {};
        }
        JNIEnv* env = sc.env;
        jstring jurl = env->NewStringUTF(url.c_str());
        jstring jref = env->NewStringUTF(referer.c_str());
        jintArray jstatus = env->NewIntArray(1);
        jint zero = 0;
        env->SetIntArrayRegion(jstatus, 0, 1, &zero);

        auto jbytes = static_cast<jbyteArray>(
            env->CallStaticObjectMethod(g_bridge_cls, g_mid_http_get, jurl, jref, jstatus));
        clear_exception(env, "httpGet");

        jint code = 0;
        env->GetIntArrayRegion(jstatus, 0, 1, &code);
        if (out_status) *out_status = static_cast<int>(code);

        std::vector<uint8_t> out;
        if (jbytes) {
            jsize len = env->GetArrayLength(jbytes);
            if (len > 0) {
                out.resize(static_cast<size_t>(len));
                env->GetByteArrayRegion(jbytes, 0, len, reinterpret_cast<jbyte*>(out.data()));
            }
            env->DeleteLocalRef(jbytes);
        }
        env->DeleteLocalRef(jurl);
        env->DeleteLocalRef(jref);
        env->DeleteLocalRef(jstatus);
        return out;
    };

    hooks.http_post_json = [](const std::string& url, const std::string& json_body, int* out_status) -> std::string {
        JniEnvScope sc;
        if (!sc || !g_bridge_cls || !g_mid_http_post) {
            if (out_status) *out_status = 0;
            return {};
        }
        JNIEnv* env = sc.env;
        jstring jurl = env->NewStringUTF(url.c_str());
        jstring jbody = env->NewStringUTF(json_body.c_str());
        jintArray jstatus = env->NewIntArray(1);
        jint zero = 0;
        env->SetIntArrayRegion(jstatus, 0, 1, &zero);

        auto jresp = static_cast<jstring>(
            env->CallStaticObjectMethod(g_bridge_cls, g_mid_http_post, jurl, jbody, jstatus));
        clear_exception(env, "httpPostJson");

        jint code = 0;
        env->GetIntArrayRegion(jstatus, 0, 1, &code);
        if (out_status) *out_status = static_cast<int>(code);

        std::string resp = jstring_to_utf8(env, jresp);
        if (jresp) env->DeleteLocalRef(jresp);
        env->DeleteLocalRef(jurl);
        env->DeleteLocalRef(jbody);
        env->DeleteLocalRef(jstatus);
        return resp;
    };

    hooks.pdf_page_count = [](const std::string& pdf_path) -> int {
        JniEnvScope sc;
        if (!sc || !g_bridge_cls || !g_mid_pdf_count) return 0;
        JNIEnv* env = sc.env;
        jstring jpath = env->NewStringUTF(pdf_path.c_str());
        jint count = env->CallStaticIntMethod(g_bridge_cls, g_mid_pdf_count, jpath);
        clear_exception(env, "pdfPageCount");
        env->DeleteLocalRef(jpath);
        return static_cast<int>(count);
    };

    hooks.pdf_render_bgr = [](const std::string& pdf_path, int page_index, int* out_w, int* out_h) -> std::vector<uint8_t> {
        JniEnvScope sc;
        if (!sc || !g_bridge_cls || !g_mid_pdf_render) return {};
        JNIEnv* env = sc.env;
        jstring jpath = env->NewStringUTF(pdf_path.c_str());
        jintArray jdims = env->NewIntArray(2);
        jint zeros[2] = {0, 0};
        env->SetIntArrayRegion(jdims, 0, 2, zeros);

        auto jbytes = static_cast<jbyteArray>(
            env->CallStaticObjectMethod(g_bridge_cls, g_mid_pdf_render, jpath, static_cast<jint>(page_index), jdims));
        clear_exception(env, "pdfRenderBgr");

        jint dims[2] = {0, 0};
        env->GetIntArrayRegion(jdims, 0, 2, dims);
        if (out_w) *out_w = static_cast<int>(dims[0]);
        if (out_h) *out_h = static_cast<int>(dims[1]);

        std::vector<uint8_t> out;
        if (jbytes) {
            jsize len = env->GetArrayLength(jbytes);
            if (len > 0) {
                out.resize(static_cast<size_t>(len));
                env->GetByteArrayRegion(jbytes, 0, len, reinterpret_cast<jbyte*>(out.data()));
            }
            env->DeleteLocalRef(jbytes);
        }
        env->DeleteLocalRef(jpath);
        env->DeleteLocalRef(jdims);
        return out;
    };

    hooks.android_tts_to_wav = [](const std::string& text, const std::string& gender, const std::string& age_group,
                                  const std::string& emotion, double intensity, const std::string& out_wav_path) -> bool {
        JniEnvScope sc;
        if (!sc || !g_bridge_cls || !g_mid_tts_wav) return false;
        JNIEnv* env = sc.env;
        jstring jtxt = env->NewStringUTF(text.c_str());
        jstring jgen = env->NewStringUTF(gender.c_str());
        jstring jage = env->NewStringUTF(age_group.c_str());
        jstring jemo = env->NewStringUTF(emotion.c_str());
        jstring jout = env->NewStringUTF(out_wav_path.c_str());
        jboolean ok = env->CallStaticBooleanMethod(g_bridge_cls, g_mid_tts_wav, jtxt, jgen, jage, jemo,
                                                   static_cast<jdouble>(intensity), jout);
        clear_exception(env, "ttsToWav");
        env->DeleteLocalRef(jtxt);
        env->DeleteLocalRef(jgen);
        env->DeleteLocalRef(jage);
        env->DeleteLocalRef(jemo);
        env->DeleteLocalRef(jout);
        return ok == JNI_TRUE;
    };

    hooks.get_models_status_json = []() -> std::string {
        JniEnvScope sc;
        if (!sc || !g_bridge_cls || !g_mid_models_json) return "{}";
        JNIEnv* env = sc.env;
        auto jres = static_cast<jstring>(env->CallStaticObjectMethod(g_bridge_cls, g_mid_models_json));
        clear_exception(env, "getModelsStatusJson");
        std::string s = jstring_to_utf8(env, jres);
        if (jres) env->DeleteLocalRef(jres);
        return s.empty() ? "{}" : s;
    };

    hooks.start_model_download = [](const std::string& pack_id) -> bool {
        JniEnvScope sc;
        if (!sc || !g_bridge_cls || !g_mid_model_download) return false;
        JNIEnv* env = sc.env;
        jstring jp = env->NewStringUTF(pack_id.c_str());
        jboolean ok = env->CallStaticBooleanMethod(g_bridge_cls, g_mid_model_download, jp);
        clear_exception(env, "startModelDownload");
        env->DeleteLocalRef(jp);
        return ok == JNI_TRUE;
    };

    hooks.cancel_model_download = [](const std::string& pack_id) -> bool {
        JniEnvScope sc;
        if (!sc || !g_bridge_cls || !g_mid_model_cancel) return false;
        JNIEnv* env = sc.env;
        jstring jp = env->NewStringUTF(pack_id.c_str());
        jboolean ok = env->CallStaticBooleanMethod(g_bridge_cls, g_mid_model_cancel, jp);
        clear_exception(env, "cancelModelDownload");
        env->DeleteLocalRef(jp);
        return ok == JNI_TRUE;
    };

    hooks.delete_model_pack = [](const std::string& pack_id) -> bool {
        JniEnvScope sc;
        if (!sc || !g_bridge_cls || !g_mid_model_delete) return false;
        JNIEnv* env = sc.env;
        jstring jp = env->NewStringUTF(pack_id.c_str());
        jboolean ok = env->CallStaticBooleanMethod(g_bridge_cls, g_mid_model_delete, jp);
        clear_exception(env, "deleteModelPack");
        env->DeleteLocalRef(jp);
        return ok == JNI_TRUE;
    };
}

}  // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    g_jvm = vm;
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) {
        return JNI_ERR;
    }
    jclass local_cls = env->FindClass("com/mangalore/app/NativeEngine");
    if (!local_cls) {
        LOGE("Failed to locate com/mangalore/app/NativeEngine");
        return JNI_ERR;
    }
    g_bridge_cls = reinterpret_cast<jclass>(env->NewGlobalRef(local_cls));
    env->DeleteLocalRef(local_cls);

    g_mid_http_get = env->GetStaticMethodID(g_bridge_cls, "onHttpGet", "(Ljava/lang/String;Ljava/lang/String;[I)[B");
    g_mid_http_post = env->GetStaticMethodID(g_bridge_cls, "onHttpPostJson", "(Ljava/lang/String;Ljava/lang/String;[I)Ljava/lang/String;");
    g_mid_pdf_count = env->GetStaticMethodID(g_bridge_cls, "onPdfPageCount", "(Ljava/lang/String;)I");
    g_mid_pdf_render = env->GetStaticMethodID(g_bridge_cls, "onPdfRenderBgr", "(Ljava/lang/String;I[I)[B");
    g_mid_tts_wav = env->GetStaticMethodID(g_bridge_cls, "onTtsToWav",
                                           "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;DLjava/lang/String;)Z");
    g_mid_models_json = env->GetStaticMethodID(g_bridge_cls, "onGetModelsStatusJson", "()Ljava/lang/String;");
    g_mid_model_download = env->GetStaticMethodID(g_bridge_cls, "onStartModelDownload", "(Ljava/lang/String;)Z");
    g_mid_model_cancel = env->GetStaticMethodID(g_bridge_cls, "onCancelModelDownload", "(Ljava/lang/String;)Z");
    g_mid_model_delete = env->GetStaticMethodID(g_bridge_cls, "onDeleteModelPack", "(Ljava/lang/String;)Z");

    if (env->ExceptionCheck()) {
        LOGE("JNI_OnLoad failed resolving NativeEngine callbacks");
        env->ExceptionDescribe();
        env->ExceptionClear();
        return JNI_ERR;
    }

    register_android_platform_hooks();
    LOGI("MangaLore JNI_OnLoad ready");
    return JNI_VERSION_1_6;
}

JNIEXPORT jstring JNICALL Java_com_mangalore_app_NativeEngine_nativeStartEngine(
    JNIEnv* env, jclass, jstring jDataRoot, jstring jAssetRoot, jstring jNativeLibDir) {
    std::lock_guard<std::mutex> lk(g_engine_mu);
    if (g_engine && g_engine->running()) {
        return env->NewStringUTF(g_engine->launch_url().c_str());
    }

    std::string data_root = jstring_to_utf8(env, jDataRoot);
    std::string asset_root = jstring_to_utf8(env, jAssetRoot);
    std::string native_lib_dir = jstring_to_utf8(env, jNativeLibDir);

    // Data root searched first so user-downloaded/imported models override or extend bundled APK assets!
    koma::set_resource_roots({koma::fs::path(data_root), koma::fs::path(asset_root)});

    // Pre-initialize ONNX Runtime from exact APK nativeLibraryDir path
    if (!native_lib_dir.empty()) {
        koma::OrtRuntime::instance().init(native_lib_dir + "/libonnxruntime.so");
    }

    koma::EngineConfig cfg = koma::build_default_engine_config(koma::fs::path(data_root),
                                                               /*require_token=*/true,
                                                               /*is_mobile=*/true);
    cfg.port = 0;  // ephemeral loopback port

    g_engine = std::make_unique<koma::EngineServer>();
    if (!g_engine->start(cfg)) {
        LOGE("Failed to start MangaLore native EngineServer");
        g_engine.reset();
        return env->NewStringUTF("");
    }
    LOGI("MangaLore native engine started at %s", g_engine->base_url().c_str());
    return env->NewStringUTF(g_engine->launch_url().c_str());
}

JNIEXPORT jstring JNICALL Java_com_mangalore_app_NativeEngine_nativeGetBaseUrl(JNIEnv* env, jclass) {
    std::lock_guard<std::mutex> lk(g_engine_mu);
    if (!g_engine || !g_engine->running()) return env->NewStringUTF("");
    return env->NewStringUTF(g_engine->base_url().c_str());
}

JNIEXPORT jstring JNICALL Java_com_mangalore_app_NativeEngine_nativeGetSessionToken(JNIEnv* env, jclass) {
    std::lock_guard<std::mutex> lk(g_engine_mu);
    if (!g_engine || !g_engine->running()) return env->NewStringUTF("");
    return env->NewStringUTF(g_engine->session_token().c_str());
}

JNIEXPORT void JNICALL Java_com_mangalore_app_NativeEngine_nativeReloadModels(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lk(g_engine_mu);
    if (g_engine && g_engine->running()) {
        g_engine->reload_models();
    }
}

JNIEXPORT void JNICALL Java_com_mangalore_app_NativeEngine_nativeStopEngine(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lk(g_engine_mu);
    if (g_engine) {
        g_engine->stop();
        g_engine.reset();
        LOGI("MangaLore native engine stopped");
    }
}

}  // extern "C"
