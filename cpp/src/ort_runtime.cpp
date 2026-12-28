#include "ort_runtime.hpp"

#include <iostream>
#include <mutex>
#include <stdexcept>

#ifndef _WIN32
#include <dlfcn.h>
#endif

#include "paths.hpp"

namespace koma {

OrtSessionHandle::~OrtSessionHandle() {
    if (session && api) api->ReleaseSession(session);
}

OrtSessionHandle::OrtSessionHandle(OrtSessionHandle&& o) noexcept
    : session(o.session), api(o.api), input_names(std::move(o.input_names)), output_names(std::move(o.output_names)) {
    o.session = nullptr;
    o.api = nullptr;
}

OrtSessionHandle& OrtSessionHandle::operator=(OrtSessionHandle&& o) noexcept {
    if (this != &o) {
        if (session && api) api->ReleaseSession(session);
        session = o.session;
        api = o.api;
        input_names = std::move(o.input_names);
        output_names = std::move(o.output_names);
        o.session = nullptr;
        o.api = nullptr;
    }
    return *this;
}

OrtRuntime& OrtRuntime::instance() {
    static OrtRuntime rt;
    return rt;
}

OrtRuntime::~OrtRuntime() {
    if (api_) {
        if (mem_info_) api_->ReleaseMemoryInfo(mem_info_);
        if (env_) api_->ReleaseEnv(env_);
    }
    // Leave DLL loaded until process exit so static destructors never crash
}

void OrtRuntime::check(OrtStatus* st, const char* context) const {
    if (!st) return;
    std::string msg = api_ ? api_->GetErrorMessage(st) : "unknown ORT error";
    if (api_) api_->ReleaseStatus(st);
    throw std::runtime_error(std::string(context) + ": " + msg);
}

bool OrtRuntime::init(const std::string& dll_path) {
    static std::mutex mu;
    std::lock_guard<std::mutex> lk(mu);
    if (available()) return true;
    if (attempted_) return false;
    attempted_ = true;

    using GetApiBaseFn = const OrtApiBase*(ORT_API_CALL*)();
    GetApiBaseFn get_base = nullptr;
    fs::path resolved;

#ifdef _WIN32
    if (!dll_path.empty() && fs::exists(dll_path)) {
        resolved = dll_path;
    } else {
        resolved = find_resource({
            "onnxruntime.dll",
            "bin/onnxruntime.dll",
            "third_party/onnxruntime.dll",
            "backend/.venv/Lib/site-packages/onnxruntime/capi/onnxruntime.dll",
        });
    }

    HMODULE mod = nullptr;
    if (!resolved.empty()) {
        // Also add its parent directory to DLL search path so providers_shared loads cleanly
        SetDllDirectoryW(resolved.parent_path().c_str());
        mod = LoadLibraryW(resolved.c_str());
        SetDllDirectoryW(nullptr);
    }
    if (!mod) mod = LoadLibraryA("onnxruntime.dll");
    if (!mod) {
        std::cerr << "[ORT] Failed to load onnxruntime.dll\n";
        return false;
    }
    dll_ = reinterpret_cast<void*>(mod);
    get_base = reinterpret_cast<GetApiBaseFn>(GetProcAddress(mod, "OrtGetApiBase"));
#else
    void* mod = nullptr;
    if (!dll_path.empty()) mod = dlopen(dll_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod) mod = dlopen("libonnxruntime.so", RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        std::cerr << "[ORT] Failed to dlopen libonnxruntime.so: " << (dlerror() ? dlerror() : "unknown") << "\n";
        return false;
    }
    dll_ = mod;
    get_base = reinterpret_cast<GetApiBaseFn>(dlsym(mod, "OrtGetApiBase"));
#endif

    if (!get_base) {
        std::cerr << "[ORT] OrtGetApiBase symbol missing\n";
        return false;
    }
    const OrtApiBase* base = get_base();
    if (!base) return false;

    // Request ORT_API_VERSION (20), falling back to 17 if older runtime
    api_ = base->GetApi(ORT_API_VERSION);
    if (!api_) api_ = base->GetApi(17);
    if (!api_) {
        std::cerr << "[ORT] Compatible OrtApi version not found\n";
        return false;
    }

    try {
        check(api_->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "koma_voice", &env_), "CreateEnv");
        check(api_->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info_), "CreateCpuMemoryInfo");
    } catch (const std::exception& e) {
        std::cerr << "[ORT] Init error: " << e.what() << "\n";
        api_ = nullptr;
        return false;
    }
    std::cout << "[ORT] Loaded " << (resolved.empty() ? "onnxruntime" : resolved.string())
              << " (API " << base->GetVersionString() << ")\n";
    return true;
}

std::unique_ptr<OrtSessionHandle> OrtRuntime::create_session(const std::string& model_path, int intra_threads,
                                                             bool light_opt, bool enable_arena) {
    if (!available() && !init()) return nullptr;
    if (!fs::exists(model_path)) return nullptr;

    OrtSessionOptions* opts = nullptr;
    check(api_->CreateSessionOptions(&opts), "CreateSessionOptions");
    struct OptGuard {
        const OrtApi* a;
        OrtSessionOptions* o;
        ~OptGuard() { if (o) a->ReleaseSessionOptions(o); }
    } og{api_, opts};

    check(api_->SetIntraOpNumThreads(opts, std::max(1, intra_threads)), "SetIntraOpNumThreads");
    check(api_->SetInterOpNumThreads(opts, 1), "SetInterOpNumThreads");
    // Potato-PC optimization: fuse ops for fast CPU inference while disabling persistent
    // arena hoarding on large vision/OCR graphs (tiny TTS graphs keep arena for 2x speed).
    check(api_->SetSessionGraphOptimizationLevel(opts, light_opt ? ORT_ENABLE_BASIC : ORT_ENABLE_ALL),
          "SetSessionGraphOptimizationLevel");
    if (enable_arena) {
        check(api_->EnableCpuMemArena(opts), "EnableCpuMemArena");
        check(api_->EnableMemPattern(opts), "EnableMemPattern");
    } else {
        check(api_->DisableCpuMemArena(opts), "DisableCpuMemArena");
        check(api_->DisableMemPattern(opts), "DisableMemPattern");
    }

    auto handle = std::make_unique<OrtSessionHandle>();
    handle->api = api_;
#ifdef _WIN32
    std::wstring wpath = utf8_to_wide(model_path);
    check(api_->CreateSession(env_, wpath.c_str(), opts, &handle->session), "CreateSession");
#else
    check(api_->CreateSession(env_, model_path.c_str(), opts, &handle->session), "CreateSession");
#endif

    OrtAllocator* alloc = nullptr;
    check(api_->GetAllocatorWithDefaultOptions(&alloc), "GetAllocator");

    size_t n_in = 0, n_out = 0;
    check(api_->SessionGetInputCount(handle->session, &n_in), "SessionGetInputCount");
    check(api_->SessionGetOutputCount(handle->session, &n_out), "SessionGetOutputCount");
    for (size_t i = 0; i < n_in; ++i) {
        char* name = nullptr;
        check(api_->SessionGetInputName(handle->session, i, alloc, &name), "SessionGetInputName");
        handle->input_names.emplace_back(name);
        alloc->Free(alloc, name);
    }
    for (size_t i = 0; i < n_out; ++i) {
        char* name = nullptr;
        check(api_->SessionGetOutputName(handle->session, i, alloc, &name), "SessionGetOutputName");
        handle->output_names.emplace_back(name);
        alloc->Free(alloc, name);
    }
    return handle;
}

OrtValue* OrtRuntime::make_f32_tensor(float* data, size_t count, const std::vector<int64_t>& shape) const {
    OrtValue* val = nullptr;
    check(api_->CreateTensorWithDataAsOrtValue(mem_info_, data, count * sizeof(float), shape.data(), shape.size(),
                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &val),
          "CreateF32Tensor");
    return val;
}

OrtValue* OrtRuntime::make_i64_tensor(int64_t* data, size_t count, const std::vector<int64_t>& shape) const {
    OrtValue* val = nullptr;
    check(api_->CreateTensorWithDataAsOrtValue(mem_info_, data, count * sizeof(int64_t), shape.data(), shape.size(),
                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &val),
          "CreateI64Tensor");
    return val;
}

std::vector<int64_t> OrtRuntime::tensor_shape(const OrtValue* val) const {
    OrtTensorTypeAndShapeInfo* info = nullptr;
    check(api_->GetTensorTypeAndShape(val, &info), "GetTensorTypeAndShape");
    size_t ndims = 0;
    check(api_->GetDimensionsCount(info, &ndims), "GetDimensionsCount");
    std::vector<int64_t> dims(ndims, 0);
    check(api_->GetDimensions(info, dims.data(), ndims), "GetDimensions");
    api_->ReleaseTensorTypeAndShapeInfo(info);
    return dims;
}

}  // namespace koma
