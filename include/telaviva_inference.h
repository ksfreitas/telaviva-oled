#ifndef TELAVIVA_INFERENCE_H
#define TELAVIVA_INFERENCE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct TvInferenceHandle TvInferenceHandle;

typedef struct TvInferenceResult {
    int32_t status;
    float confidence;
} TvInferenceResult;

enum {
    TV_INFERENCE_ABSENT = 0,
    TV_INFERENCE_PRESENT = 1,
    TV_INFERENCE_INSUFFICIENT_LIGHT = 2,
    TV_INFERENCE_UNAVAILABLE = 3,
    TV_INFERENCE_UNUSABLE = 4,
    TV_INFERENCE_ERROR_INVALID_ARGUMENT = -1,
    TV_INFERENCE_ERROR_RUNTIME = -2,
    TV_INFERENCE_ERROR_MODEL = -3,
    TV_INFERENCE_ERROR_PANIC = -4
};

enum {
    TV_INFERENCE_PROVIDER_CPU = 0,
    TV_INFERENCE_PROVIDER_COREML_CANDIDATE = 1,
    TV_INFERENCE_PROVIDER_DIRECTML_CANDIDATE = 2
    /* 3 is reserved for a future NPU provider and is not accepted yet. */
};

/* Paths must be absolute paths to app-bundled files. Runtime is initialized once.
 * Returns 0 on success; -1 invalid argument (null or non-UTF-8 path, or a relative path);
 * 3 unavailable (runtime or model file missing); -2 runtime error (runtime path differs from
 * the one already loaded, or the runtime fails to initialize); -3 model error (unreadable model,
 * checksum mismatch, or a session that fails to build or validate); -4 panic. */
int32_t tv_inference_create(const char *runtime_abs_path,
                            const char *model_abs_path,
                            TvInferenceHandle **out_handle);

/* Explicitly requests CPU, CoreML candidate or DirectML candidate. An unavailable or failing
 * accelerator (including CoreML on a non-macOS build) falls back to CPU and is not an error.
 * The app should request an accelerator only for a device profile with measured energy benefit;
 * tv_inference_selected_provider reports what actually ran. */
int32_t tv_inference_create_with_provider(const char *runtime_abs_path,
                                          const char *model_abs_path,
                                          int32_t provider,
                                          TvInferenceHandle **out_handle);

/* Same as tv_inference_create_with_provider, plus a provider-specific device index. For provider 1
 * (CoreML, macOS), device_index selects MLComputeUnits: 0 = ALL, 1 = CPUAndNeuralEngine, 2 =
 * CPUAndGPU. Any other CoreML index returns -1. For provider 2 (DirectML, Windows), device_index is
 * an index into the DXGI adapter enumeration order (IDXGIFactory1::EnumAdapters1) as seen by ONNX
 * Runtime; the shell passes the index of the selected adapter. The index is
 * ignored for provider 0 (CPU). If ONNX Runtime cannot register the requested accelerator, the
 * call falls back to CPU and returns 0; tv_inference_selected_provider then reports 0. The DirectML
 * index-to-adapter mapping is to be confirmed against the DXGI adapter order by the shell (see
 * specs/archived/windows-version/validation/measurements.md), not assumed. */
int32_t tv_inference_create_with_provider_device(const char *runtime_abs_path,
                                                 const char *model_abs_path,
                                                 int32_t provider,
                                                 uint32_t device_index,
                                                 TvInferenceHandle **out_handle);

/* Input is a top-down BGRA8 frame. Returns the result status: 0 absent, 1 present,
 * 2 insufficient light; negative values are errors (-1 invalid argument, -2 runtime,
 * -3 model, -4 panic). Never returns 3 (unavailable); only the create functions do.
 * No frame data is retained or logged. */
int32_t tv_inference_detect_bgra(TvInferenceHandle *handle,
                                 const uint8_t *bytes,
                                 size_t len,
                                 uint32_t width,
                                 uint32_t height,
                                 size_t stride,
                                 TvInferenceResult *out_result);

/* Same as tv_inference_detect_bgra, with a caller-supplied minimum confidence. The frame rules,
 * statuses and errors are those of tv_inference_detect_bgra. min_confidence must be finite and
 * from 0.05 to 1; any other value returns -1 and the model does not run. confidence is the
 * highest face score in the frame whether or not it reaches min_confidence; it is 0 when the
 * highest score is below 0.05, and for status 2 (insufficient light) and errors. Status is 1
 * (present) when confidence >= min_confidence, otherwise 0. */
int32_t tv_inference_detect_bgra_scored(TvInferenceHandle *handle,
                                        const uint8_t *bytes,
                                        size_t len,
                                        uint32_t width,
                                        uint32_t height,
                                        size_t stride,
                                        float min_confidence,
                                        TvInferenceResult *out_result);

/* Input is a top-down single-channel 8-bit (gray8) frame with stride >= width. Returns the
 * result status: 0 absent, 1 present, 4 unusable; negative values are errors (-1 invalid
 * argument, -2 runtime, -3 model, -4 panic). Never returns 2 (insufficient light) or 3
 * (unavailable); only the create functions return 3. Status 4 is returned when the frame is
 * too dark or too saturated, and the model is not run. out_result->status mirrors the return
 * value. No frame data is retained or logged. */
int32_t tv_inference_detect_gray8(TvInferenceHandle *handle,
                                  const uint8_t *bytes,
                                  size_t len,
                                  uint32_t width,
                                  uint32_t height,
                                  size_t stride,
                                  TvInferenceResult *out_result);

/* Same as tv_inference_detect_gray8, with a caller-supplied minimum confidence. The frame rules,
 * statuses and errors are those of tv_inference_detect_gray8. min_confidence must be finite and
 * from 0.05 to 1; any other value returns -1 and the model does not run. confidence is the
 * highest face score in the frame whether or not it reaches min_confidence; it is 0 when the
 * highest score is below 0.05, and for status 4 (unusable) and errors. Status is 1 (present)
 * when confidence >= min_confidence, otherwise 0. */
int32_t tv_inference_detect_gray8_scored(TvInferenceHandle *handle,
                                         const uint8_t *bytes,
                                         size_t len,
                                         uint32_t width,
                                         uint32_t height,
                                         size_t stride,
                                         float min_confidence,
                                         TvInferenceResult *out_result);

/* Quality-only sample for low-light recovery. Does not create or run an inference session.
 * Returns 0 when sufficiently illuminated, 2 when insufficient, or a negative error. */
int32_t tv_inference_assess_light_bgra(const uint8_t *bytes,
                                       size_t len,
                                       uint32_t width,
                                       uint32_t height,
                                       size_t stride);

/* After successful create, reports whether the loaded runtime advertises CoreML:
 * 1 available, 0 unavailable, negative error. Capability discovery only; CPU remains selected. */
int32_t tv_inference_coreml_available(void);

/* After successful create, reports whether this build can register DirectML on the loaded runtime:
 * 1 available, 0 unavailable (always 0 in builds without DirectML registration). Never an error;
 * does not need a created detector. */
int32_t tv_inference_directml_available(void);

/* Returns CPU (0), CoreML (1) or DirectML (2) for the provider successfully attached to the
 * session; CoreML or DirectML may still delegate unsupported model operators to CPU. */
int32_t tv_inference_selected_provider(const TvInferenceHandle *handle);

void tv_inference_destroy(TvInferenceHandle *handle);

#ifdef __cplusplus
}
#endif
#endif
