#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../third_party/onnxruntime_c_api.h"

namespace koma {

struct OrtSessionHandle {
    OrtSession* session = nullptr;
    const OrtApi* api = nullptr;
    std::vector<std::string> input_names;
    std::vector<std::string> output_names;

    OrtSessionHandle() = default;
    ~OrtSessionHandle();
    OrtSessionHandle(const OrtSessionHandle&) = delete;
    OrtSessionHandle& operator=(const OrtSessionHandle&) = delete;
    OrtSessionHandle(OrtSessionHandle&& o) noexcept;
    OrtSessionHandle& operator=(OrtSessionHandle&& o) noexcept;

    explicit operator bool() const { return session != nullptr && api != nullptr; }
};

/** Singleton dynamic loader for onnxruntime.dll (zero compile-time import lib needed). */
class OrtRuntime {
public:
    static OrtRuntime& instance();

    bool init(const std::string& dll_path = "");
    bool available() const { return api_ != nullptr && env_ != nullptr; }
    const OrtApi* api() const { return api_; }
    OrtMemoryInfo* mem_info() const { return mem_info_; }

    /** Create an optimized CPU inference session with specified thread count. */
    std::unique_ptr<OrtSessionHandle> create_session(const std::string& model_path, int intra_threads = 4,
                                                     bool light_opt = false, bool enable_arena = false);

    /** Helper: check OrtStatus*, throw std::runtime_error on failure, release status. */
    void check(OrtStatus* st, const char* context = "ORT") const;

    /** Helper: create float32 tensor wrapping caller-owned buffer. */
    OrtValue* make_f32_tensor(float* data, size_t count, const std::vector<int64_t>& shape) const;

    /** Helper: create int64 tensor wrapping caller-owned buffer. */
    OrtValue* make_i64_tensor(int64_t* data, size_t count, const std::vector<int64_t>& shape) const;

    /** Helper: inspect output tensor shape. */
    std::vector<int64_t> tensor_shape(const OrtValue* val) const;

private:
    OrtRuntime() = default;
    ~OrtRuntime();

    void* dll_ = nullptr;
    const OrtApi* api_ = nullptr;
    OrtEnv* env_ = nullptr;
    OrtMemoryInfo* mem_info_ = nullptr;
    bool attempted_ = false;
};

}  // namespace koma
