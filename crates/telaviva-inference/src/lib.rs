use ndarray::Array4;
#[cfg(target_os = "macos")]
use ort::{
    execution_providers::{CoreMLExecutionProvider, ExecutionProvider},
    AsPointer,
};
// `as _` brings the trait methods (register, is_available, supported_by_platform) into scope
// without clashing with the CoreML import above.
#[cfg(feature = "directml")]
use ort::execution_providers::{DirectMLExecutionProvider, ExecutionProvider as _};
use ort::session::{
    builder::{GraphOptimizationLevel, SessionBuilder},
    Session,
};
use ort_sys as _;
use sha2::{Digest, Sha256};
use std::{
    ffi::{c_char, CStr},
    panic::{catch_unwind, AssertUnwindSafe},
    path::Path,
    ptr, slice,
    sync::{Mutex, OnceLock},
};

#[cfg(feature = "bench")]
pub mod bench;
mod retinaface;

#[derive(Debug, PartialEq, Clone, Copy)]
enum ModelFamily {
    YuNet,
    RetinaFace,
}

/// Per-model parameters: decoder family, square input size, BGR mean subtracted from each
/// channel (all zero means no subtraction), and the detection thresholds.
struct ModelSpec {
    family: ModelFamily,
    input: usize,
    mean_bgr: [f32; 3],
    confidence: f32,
    nms_iou: f32,
}

/// Known models keyed by lower-case SHA-256 digest of the model file.
static KNOWN_MODELS: &[(&str, ModelSpec)] = &[
    (
        "8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4",
        ModelSpec {
            family: ModelFamily::YuNet,
            input: INPUT,
            mean_bgr: [0.0, 0.0, 0.0],
            confidence: CONFIDENCE_THRESHOLD,
            nms_iou: NMS_IOU_THRESHOLD,
        },
    ),
    (
        "f4c83825f41dba8e17b522377f77cb7e2b69ec4df75168d4cb1b18dcaf03b54c",
        ModelSpec {
            family: ModelFamily::RetinaFace,
            input: INPUT,
            mean_bgr: [104.0, 117.0, 123.0],
            confidence: RETINAFACE_CONFIDENCE_THRESHOLD,
            nms_iou: RETINAFACE_NMS_IOU_THRESHOLD,
        },
    ),
];

/// Looks up a model by its SHA-256 digest, ignoring ASCII case.
fn known_model(sha256_hex: &str) -> Option<&'static ModelSpec> {
    KNOWN_MODELS
        .iter()
        .find(|(digest, _)| digest.eq_ignore_ascii_case(sha256_hex))
        .map(|(_, spec)| spec)
}

// The pinned YuNet 2023mar and RetinaFace MobileNet0.25 graphs both have static
// [1, 3, 640, 640] input dims.
const INPUT: usize = 640;
const CONFIDENCE_THRESHOLD: f32 = 0.8;
const NMS_IOU_THRESHOLD: f32 = 0.3;
// RetinaFace MobileNet0.25 operating point, chosen from the occlusion benchmark.
const RETINAFACE_CONFIDENCE_THRESHOLD: f32 = 0.5;
const RETINAFACE_NMS_IOU_THRESHOLD: f32 = 0.4;
// Lowest score the scored functions report; lower scores read as 0.
const SCORE_FLOOR: f32 = 0.05;
const MIN_MEAN_LUMA: f32 = 18.0;
// Infrared usability gate for Gray8 frames. Provisional until the Phase 0 spike tunes them.
const IR_MIN_MEAN: f32 = 12.0;
const IR_MAX_SATURATED_FRACTION: f32 = 0.30;
// Gray8 samples at or above this level count as saturated.
const IR_SATURATION_LEVEL: u8 = 250;
const MAX_DIMENSION: u32 = 8192;
const MAX_FRAME_BYTES: usize = 256 * 1024 * 1024;

#[repr(C)]
pub struct TvInferenceHandle {
    session: Mutex<Session>,
    selected_provider: i32,
    spec: &'static ModelSpec,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct TvInferenceResult {
    pub status: i32,
    pub confidence: f32,
}

const ABSENT: i32 = 0;
const PRESENT: i32 = 1;
const INSUFFICIENT_LIGHT: i32 = 2;
const UNAVAILABLE: i32 = 3;
const UNUSABLE: i32 = 4;
const SUCCESS: i32 = 0;
const INVALID_ARGUMENT: i32 = -1;
const RUNTIME_ERROR: i32 = -2;
const MODEL_ERROR: i32 = -3;
const PANIC_ERROR: i32 = -4;
const PROVIDER_CPU: i32 = 0;
const PROVIDER_COREML_CANDIDATE: i32 = 1;
const PROVIDER_DIRECTML_CANDIDATE: i32 = 2;

static RUNTIME_PATH: OnceLock<String> = OnceLock::new();
// Set only after the runtime was initialised successfully. Availability probes check it so they
// never call into an ONNX Runtime API that has not been loaded yet.
static RUNTIME_READY: OnceLock<()> = OnceLock::new();

/// Execution provider requested by the caller or used by a session. CPU is always available;
/// an accelerator that cannot be registered falls back to CPU and is reported as CPU.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum ProviderKind {
    Cpu,
    CoreMl,
    DirectMl,
}

impl ProviderKind {
    fn from_code(code: i32) -> Option<Self> {
        match code {
            PROVIDER_CPU => Some(Self::Cpu),
            PROVIDER_COREML_CANDIDATE => Some(Self::CoreMl),
            PROVIDER_DIRECTML_CANDIDATE => Some(Self::DirectMl),
            _ => None,
        }
    }

    fn code(self) -> i32 {
        match self {
            Self::Cpu => PROVIDER_CPU,
            Self::CoreMl => PROVIDER_COREML_CANDIDATE,
            Self::DirectMl => PROVIDER_DIRECTML_CANDIDATE,
        }
    }
}

#[derive(Clone, Copy, Debug)]
struct Box2d {
    x: f32,
    y: f32,
    w: f32,
    h: f32,
    score: f32,
}

/// Creates an inference session bound to the app-bundled runtime and pinned model.
///
/// # Safety
/// All pointers must be valid for reads/writes as appropriate and point to NUL-terminated UTF-8 paths.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_create(
    runtime_abs_path: *const c_char,
    model_abs_path: *const c_char,
    out_handle: *mut *mut TvInferenceHandle,
) -> i32 {
    tv_inference_create_with_provider(runtime_abs_path, model_abs_path, PROVIDER_CPU, out_handle)
}

/// Creates a session with an optional CoreML or DirectML provider candidate and CPU fallback.
/// The existing create function remains CPU-only; applications should request an accelerator
/// only for a device profile that has measured an energy benefit. A requested accelerator that
/// is unavailable or fails to register yields a CPU session and provider 0, never an error.
/// Equivalent to `tv_inference_create_with_provider_device` with device index 0.
///
/// # Safety
/// All pointers must be valid for reads/writes as appropriate and point to NUL-terminated UTF-8 paths.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_create_with_provider(
    runtime_abs_path: *const c_char,
    model_abs_path: *const c_char,
    provider: i32,
    out_handle: *mut *mut TvInferenceHandle,
) -> i32 {
    tv_inference_create_with_provider_device(
        runtime_abs_path,
        model_abs_path,
        provider,
        0,
        out_handle,
    )
}

/// Creates a session like `tv_inference_create_with_provider` with a provider-specific index:
/// CoreML uses 0 for ALL, 1 for CPUAndNeuralEngine, or 2 for CPUAndGPU; DirectML uses the DXGI
/// adapter index as seen by ONNX Runtime; CPU ignores the index. Unsupported CoreML indices return
/// invalid argument. If an accelerator cannot be registered, the call falls back to CPU and the
/// selected provider is 0.
///
/// # Safety
/// All pointers must be valid for reads/writes as appropriate and point to NUL-terminated UTF-8 paths.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_create_with_provider_device(
    runtime_abs_path: *const c_char,
    model_abs_path: *const c_char,
    provider: i32,
    device_index: u32,
    out_handle: *mut *mut TvInferenceHandle,
) -> i32 {
    catch_unwind(AssertUnwindSafe(|| unsafe {
        if runtime_abs_path.is_null() || model_abs_path.is_null() || out_handle.is_null() {
            return INVALID_ARGUMENT;
        }
        *out_handle = ptr::null_mut();
        let requested = match ProviderKind::from_code(provider) {
            Some(kind) => kind,
            None => return INVALID_ARGUMENT,
        };
        if requested == ProviderKind::CoreMl && coreml_compute_units(device_index).is_none() {
            return INVALID_ARGUMENT;
        }
        let runtime = match c_path(runtime_abs_path) {
            Some(path) => path,
            None => return INVALID_ARGUMENT,
        };
        let model = match c_path(model_abs_path) {
            Some(path) => path,
            None => return INVALID_ARGUMENT,
        };
        if !runtime.is_absolute() || !model.is_absolute() {
            return INVALID_ARGUMENT;
        }
        if !runtime.is_file() || !model.is_file() {
            return UNAVAILABLE;
        }
        // The file is opened and read once. The digest is computed over these exact bytes and
        // the session is built from the same buffer, so the file cannot change between the
        // check and the load.
        let model_bytes = match read_model_file(&model) {
            Ok(bytes) => bytes,
            Err(()) => return MODEL_ERROR,
        };
        let digest = sha256(&model_bytes);
        let spec = match known_model(&digest) {
            Some(spec) => spec,
            None => return MODEL_ERROR,
        };
        match create_with_bytes(&runtime, &model_bytes, requested, device_index, spec) {
            Ok(handle) => {
                *out_handle = handle;
                SUCCESS
            }
            Err(code) => code,
        }
    }))
    .unwrap_or(PANIC_ERROR)
}

/// Reads the model file and builds the session for `spec`. For benchmark-only callers, which
/// pass a spec that was not looked up by digest; the production path hashes the bytes itself
/// and calls `create_with_bytes` directly.
#[cfg_attr(not(feature = "bench"), allow(dead_code))]
fn create_with_spec(
    runtime: &Path,
    model: &Path,
    requested: ProviderKind,
    device_index: u32,
    spec: &'static ModelSpec,
) -> Result<*mut TvInferenceHandle, i32> {
    let model_bytes = read_model_file(model).map_err(|()| MODEL_ERROR)?;
    create_with_bytes(runtime, &model_bytes, requested, device_index, spec)
}

/// Builds the session for `spec` from in-memory model bytes and boxes the handle. Returns the
/// status code on failure. The digest check is the caller's job and must cover these same
/// bytes.
fn create_with_bytes(
    runtime: &Path,
    model: &[u8],
    requested: ProviderKind,
    device_index: u32,
    spec: &'static ModelSpec,
) -> Result<*mut TvInferenceHandle, i32> {
    debug_assert_eq!(spec.input, INPUT);
    let runtime_text = runtime.to_string_lossy().into_owned();
    if let Some(existing) = RUNTIME_PATH.get() {
        if existing != &runtime_text {
            return Err(RUNTIME_ERROR);
        }
    } else {
        let _ = RUNTIME_PATH.set(runtime_text.clone());
    }
    if RUNTIME_PATH.get().map(String::as_str) != Some(runtime_text.as_str()) {
        return Err(RUNTIME_ERROR);
    }

    let init = ort::init_from(runtime_text)
        .with_name("TelaViva Face CPU")
        .commit();
    if init.is_err() {
        return Err(RUNTIME_ERROR);
    }
    let _ = RUNTIME_READY.set(());
    // DirectML registration is compiled only with the `directml` feature. Without it,
    // directml_is_available() is false and a DirectML request runs on CPU, reported as 0.
    let accelerator = match requested {
        ProviderKind::CoreMl if coreml_is_available() => Some(ProviderKind::CoreMl),
        ProviderKind::DirectMl if directml_is_available() => Some(ProviderKind::DirectMl),
        _ => None,
    };
    let mut selected_provider = PROVIDER_CPU;
    let session = match accelerator {
        Some(kind) => match create_session(model, Some(kind), device_index) {
            Ok(session) => {
                selected_provider = kind.code();
                Ok(session)
            }
            Err(_) => create_session(model, None, device_index),
        },
        None => create_session(model, None, device_index),
    };
    let session = match session {
        Ok(session) => session,
        Err(_) => return Err(MODEL_ERROR),
    };
    if !valid_model_io(&session, spec.family) {
        return Err(MODEL_ERROR);
    }
    Ok(Box::into_raw(Box::new(TvInferenceHandle {
        session: Mutex::new(session),
        selected_provider,
        spec,
    })))
}

/// Builds a session. Callers pass only an accelerator that was reported available, so any
/// other kind builds the CPU session. An error from attaching the accelerator makes the caller
/// retry on CPU. `device_index` is used only when the accelerator is DirectML.
fn create_session(
    model: &[u8],
    accelerator: Option<ProviderKind>,
    device_index: u32,
) -> ort::Result<Session> {
    let builder = Session::builder()?
        .with_intra_threads(1)?
        .with_inter_threads(1)?
        .with_intra_op_spinning(false)?
        .with_inter_op_spinning(false)?
        .with_optimization_level(GraphOptimizationLevel::Level3)?;
    let builder = match accelerator {
        None => builder,
        Some(kind) => attach_accelerator(builder, kind, device_index)?,
    };
    builder.commit_from_memory(model)
}

fn attach_accelerator(
    builder: SessionBuilder,
    kind: ProviderKind,
    device_index: u32,
) -> ort::Result<SessionBuilder> {
    match kind {
        #[cfg(target_os = "macos")]
        ProviderKind::CoreMl => register_coreml(builder, device_index),
        #[cfg(feature = "directml")]
        ProviderKind::DirectMl => register_directml(builder, device_index),
        _ => {
            // Providers unavailable in this target build stay on CPU; their index has no effect.
            let _ = device_index;
            Ok(builder)
        }
    }
}

/// Maps the public CoreML device index to ONNX Runtime's `MLComputeUnits` option.
fn coreml_compute_units(device_index: u32) -> Option<&'static str> {
    match device_index {
        0 => Some("ALL"),
        1 => Some("CPUAndNeuralEngine"),
        2 => Some("CPUAndGPU"),
        _ => None,
    }
}

/// Registers CoreML with an explicit compute-unit policy. A registration error is returned to
/// the caller so session creation retries on CPU and reports provider 0.
#[cfg(target_os = "macos")]
fn register_coreml(builder: SessionBuilder, device_index: u32) -> ort::Result<SessionBuilder> {
    use std::ffi::CString;

    let compute_units = coreml_compute_units(device_index)
        .ok_or_else(|| ort::Error::new("invalid CoreML compute-unit index"))?;
    let provider = CString::new("CoreML")?;
    let key = CString::new("MLComputeUnits")?;
    let value = CString::new(compute_units)?;
    let keys = [key.as_ptr()];
    let values = [value.as_ptr()];
    let api = ort::api();
    let append = api
        .SessionOptionsAppendExecutionProvider
        .ok_or_else(|| ort::Error::new("ONNX Runtime string provider API is unavailable"))?;
    let status = unsafe {
        append(
            builder.ptr() as *mut _,
            provider.as_ptr(),
            keys.as_ptr(),
            values.as_ptr(),
            keys.len(),
        )
    };
    if !status.is_null() {
        let message = unsafe {
            let raw = api.GetErrorMessage.expect("GetErrorMessage is available")(status);
            let message = CStr::from_ptr(raw).to_string_lossy().into_owned();
            api.ReleaseStatus.expect("ReleaseStatus is available")(status);
            message
        };
        return Err(ort::Error::new(message));
    }
    Ok(builder)
}

/// Registers DirectML on the adapter at `device_index`. `register` is used instead of
/// `with_execution_providers`: without `error_on_failure`, ort logs a failed registration and
/// continues on CPU, so the error would be lost and the session wrongly reported as DirectML.
/// An index the runtime rejects makes `register` fail, and the caller then retries on CPU.
/// The cast to i32 is lossless for every index a DXGI adapter list can contain; larger values
/// wrap to a negative id that the runtime rejects the same way.
#[cfg(feature = "directml")]
fn register_directml(
    mut builder: SessionBuilder,
    device_index: u32,
) -> ort::Result<SessionBuilder> {
    DirectMLExecutionProvider::default()
        .with_device_id(device_index as i32)
        .register(&mut builder)?;
    Ok(builder)
}

/// Whether this build can use DirectML on the loaded runtime. Requires the `directml` feature,
/// an initialised runtime, platform support, and a runtime that lists DmlExecutionProvider.
/// Any error reads as unavailable.
#[cfg(feature = "directml")]
fn directml_is_available() -> bool {
    if RUNTIME_READY.get().is_none() {
        return false;
    }
    let provider = DirectMLExecutionProvider::default();
    provider.supported_by_platform() && provider.is_available().unwrap_or(false)
}

#[cfg(not(feature = "directml"))]
fn directml_is_available() -> bool {
    false
}

/// Whether the loaded runtime advertises CoreML. Only macOS builds ask the runtime.
#[cfg(target_os = "macos")]
fn coreml_is_available() -> bool {
    CoreMLExecutionProvider::default()
        .is_available()
        .unwrap_or(false)
}

#[cfg(not(target_os = "macos"))]
fn coreml_is_available() -> bool {
    false
}

/// Assesses an owned BGRA frame and runs the pinned detector unless the frame is too dark.
///
/// # Safety
/// `handle` must be a live handle from `tv_inference_create`; `bytes` must address `len`
/// readable bytes; `out_result` must point to a writable result. The caller must not
/// destroy the handle during this call.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_detect_bgra(
    handle: *mut TvInferenceHandle,
    bytes: *const u8,
    len: usize,
    width: u32,
    height: u32,
    stride: usize,
    out_result: *mut TvInferenceResult,
) -> i32 {
    detect_frame(
        PixelLayout::Bgra8,
        handle,
        bytes,
        len,
        width,
        height,
        stride,
        None,
        out_result,
    )
}

/// Assesses an owned BGRA frame like `tv_inference_detect_bgra`, but takes the minimum confidence
/// from the caller and reports the highest face score even when it is below the model threshold.
/// `min_confidence` must be finite and within `SCORE_FLOOR..=1.0`; any other value returns
/// `INVALID_ARGUMENT` with confidence 0, and the model does not run.
///
/// # Safety
/// `handle` must be a live handle from `tv_inference_create`; `bytes` must address `len`
/// readable bytes; `out_result` must point to a writable result. The caller must not
/// destroy the handle during this call.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_detect_bgra_scored(
    handle: *mut TvInferenceHandle,
    bytes: *const u8,
    len: usize,
    width: u32,
    height: u32,
    stride: usize,
    min_confidence: f32,
    out_result: *mut TvInferenceResult,
) -> i32 {
    detect_frame(
        PixelLayout::Bgra8,
        handle,
        bytes,
        len,
        width,
        height,
        stride,
        Some(min_confidence),
        out_result,
    )
}

/// Assesses an owned Gray8 infrared frame and runs the pinned detector unless the frame is
/// unusable. Returns PRESENT or ABSENT, UNUSABLE when the frame is too dark or too saturated (the
/// model is not run, confidence is 0), or a negative error. `out_result->status` mirrors the
/// return value.
///
/// # Safety
/// `handle` must be a live handle from `tv_inference_create`; `bytes` must address `len`
/// readable bytes; `out_result` must point to a writable result. The caller must not
/// destroy the handle during this call.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_detect_gray8(
    handle: *mut TvInferenceHandle,
    bytes: *const u8,
    len: usize,
    width: u32,
    height: u32,
    stride: usize,
    out_result: *mut TvInferenceResult,
) -> i32 {
    detect_frame(
        PixelLayout::Gray8,
        handle,
        bytes,
        len,
        width,
        height,
        stride,
        None,
        out_result,
    )
}

/// Assesses a scored Gray8 infrared frame like `tv_inference_detect_gray8`, but takes the minimum
/// confidence from the caller and reports the highest face score even when it is below the model
/// threshold. `min_confidence` must be finite and within `SCORE_FLOOR..=1.0`; any other value
/// returns `INVALID_ARGUMENT` with confidence 0, and the model does not run.
///
/// # Safety
/// `handle` must be a live handle from `tv_inference_create`; `bytes` must address `len`
/// readable bytes; `out_result` must point to a writable result. The caller must not
/// destroy the handle during this call.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_detect_gray8_scored(
    handle: *mut TvInferenceHandle,
    bytes: *const u8,
    len: usize,
    width: u32,
    height: u32,
    stride: usize,
    min_confidence: f32,
    out_result: *mut TvInferenceResult,
) -> i32 {
    detect_frame(
        PixelLayout::Gray8,
        handle,
        bytes,
        len,
        width,
        height,
        stride,
        Some(min_confidence),
        out_result,
    )
}

/// Shared body of the four detect exports, which differ only in pixel layout and in whether a
/// minimum confidence is given. `None` keeps the model threshold as both the decoding floor and
/// the minimum for a present result. `Some` decodes at `SCORE_FLOOR` and compares the highest
/// score with the caller's minimum. Frame validation, the light or usability gate and
/// preprocessing follow `layout`.
///
/// # Safety
/// Same requirements as the exported detect functions.
#[allow(clippy::too_many_arguments)]
unsafe fn detect_frame(
    layout: PixelLayout,
    handle: *mut TvInferenceHandle,
    bytes: *const u8,
    len: usize,
    width: u32,
    height: u32,
    stride: usize,
    min_confidence: Option<f32>,
    out_result: *mut TvInferenceResult,
) -> i32 {
    let status = catch_unwind(AssertUnwindSafe(|| unsafe {
        if handle.is_null() || bytes.is_null() || out_result.is_null() {
            return INVALID_ARGUMENT;
        }
        *out_result = TvInferenceResult {
            status: RUNTIME_ERROR,
            confidence: 0.0,
        };
        let frame = match layout {
            PixelLayout::Bgra8 => validate_frame(len, width, height, stride),
            PixelLayout::Gray8 => validate_gray8(len, width, height, stride),
        };
        let required = match frame {
            Some(value) => value,
            None => {
                (*out_result).status = INVALID_ARGUMENT;
                return INVALID_ARGUMENT;
            }
        };
        if let Some(minimum) = min_confidence {
            if !minimum.is_finite() || !(SCORE_FLOOR..=1.0).contains(&minimum) {
                *out_result = TvInferenceResult {
                    status: INVALID_ARGUMENT,
                    confidence: 0.0,
                };
                return INVALID_ARGUMENT;
            }
        }
        let pixels = slice::from_raw_parts(bytes, required);
        // The light and usability checks run before the session lock, so a frame that will not be
        // detected never waits for a detection running on another thread.
        let early_status = match layout {
            PixelLayout::Bgra8 => {
                if mean_luma(pixels, width as usize, height as usize, stride) < MIN_MEAN_LUMA {
                    Some(INSUFFICIENT_LIGHT)
                } else {
                    None
                }
            }
            PixelLayout::Gray8 => {
                if infrared_usability(pixels, width as usize, height as usize, stride) {
                    None
                } else {
                    Some(UNUSABLE)
                }
            }
        };
        if let Some(status) = early_status {
            *out_result = TvInferenceResult {
                status,
                confidence: 0.0,
            };
            return status;
        }
        let session = &*handle;
        let spec = session.spec;
        let session = match session.session.lock() {
            Ok(session) => session,
            Err(_) => return RUNTIME_ERROR,
        };
        // The padding takes the model mean, so mean subtraction leaves it exactly zero.
        let preprocessed = match layout {
            PixelLayout::Bgra8 => preprocess_bgra_with_pad(
                pixels,
                width as usize,
                height as usize,
                stride,
                spec.mean_bgr,
            ),
            PixelLayout::Gray8 => preprocess_gray8_with_pad(
                pixels,
                width as usize,
                height as usize,
                stride,
                spec.mean_bgr,
            ),
        };
        let mut tensor = match preprocessed {
            Some(tensor) => tensor,
            None => return INVALID_ARGUMENT,
        };
        // Models without a mean skip this pass, so their tensors are unchanged.
        if spec.mean_bgr != [0.0; 3] {
            subtract_mean(&mut tensor, spec.mean_bgr);
        }
        let input_name = match session.inputs.first() {
            Some(input) => input.name.as_str(),
            None => return MODEL_ERROR,
        };
        let inputs = match ort::inputs![input_name => tensor] {
            Ok(inputs) => inputs,
            Err(_) => return RUNTIME_ERROR,
        };
        let outputs = match session.run(inputs) {
            Ok(outputs) => outputs,
            Err(_) => return RUNTIME_ERROR,
        };
        // Scored calls decode at the floor so a frame below the model threshold still reports its
        // highest score. Existing calls keep the model threshold as both floor and minimum.
        let floor_spec = ModelSpec {
            confidence: SCORE_FLOOR,
            ..*spec
        };
        let (decode_spec, minimum) = match min_confidence {
            Some(minimum) => (&floor_spec, minimum),
            None => (spec, spec.confidence),
        };
        let detections = match decode_outputs(&outputs, decode_spec) {
            Some(detections) => detections,
            None => return MODEL_ERROR,
        };
        let confidence = detections
            .iter()
            .map(|detection| detection.score)
            .fold(0.0_f32, f32::max);
        let status = if confidence >= minimum {
            PRESENT
        } else {
            ABSENT
        };
        *out_result = TvInferenceResult { status, confidence };
        status
    }))
    .unwrap_or(PANIC_ERROR);
    // Keep the out parameter consistent with the return code on every error path,
    // including a panic after the result was initialized.
    if status < 0 && !out_result.is_null() {
        unsafe {
            *out_result = TvInferenceResult {
                status,
                confidence: 0.0,
            };
        }
    }
    status
}

/// Destroys a handle returned by `tv_inference_create`.
///
/// # Safety
/// `handle` must be null or a live handle returned by `tv_inference_create`, and no
/// other call may be using the handle concurrently.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_destroy(handle: *mut TvInferenceHandle) {
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        if !handle.is_null() {
            drop(Box::from_raw(handle));
        }
    }));
}

/// Evaluates image illumination without loading or running the detector session.
///
/// # Safety
/// `bytes` must address `len` readable bytes.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_assess_light_bgra(
    bytes: *const u8,
    len: usize,
    width: u32,
    height: u32,
    stride: usize,
) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if bytes.is_null() {
            return INVALID_ARGUMENT;
        }
        let required = match validate_frame(len, width, height, stride) {
            Some(value) => value,
            None => return INVALID_ARGUMENT,
        };
        let pixels = slice::from_raw_parts(bytes, required);
        if mean_luma(pixels, width as usize, height as usize, stride) < MIN_MEAN_LUMA {
            INSUFFICIENT_LIGHT
        } else {
            SUCCESS
        }
    }))
    .unwrap_or(PANIC_ERROR)
}

/// Reports whether the currently loaded ONNX Runtime exposes CoreML on this device.
/// This is capability discovery only; the detector remains on CPU unless a separately
/// validated profile explicitly opts into CoreML.
///
/// # Safety
/// Call only after successful `tv_inference_create` initialized the runtime.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_coreml_available() -> i32 {
    catch_unwind(AssertUnwindSafe(coreml_probe)).unwrap_or(PANIC_ERROR)
}

#[cfg(target_os = "macos")]
fn coreml_probe() -> i32 {
    match CoreMLExecutionProvider::default().is_available() {
        Ok(true) => PRESENT,
        Ok(false) => ABSENT,
        Err(_) => RUNTIME_ERROR,
    }
}

// Other platforms have no CoreML; reporting unavailable keeps the export present everywhere.
#[cfg(not(target_os = "macos"))]
fn coreml_probe() -> i32 {
    ABSENT
}

/// Reports whether this build can register the DirectML execution provider on the loaded runtime.
/// It returns 0 in every build without the `directml` cargo feature (off by default), and 0 until
/// a `tv_inference_create` call has initialised the runtime. It never fails and does not need a
/// created detector.
///
/// # Safety
/// Reads no pointers. Safe to call at any time.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_directml_available() -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if directml_is_available() {
            PRESENT
        } else {
            ABSENT
        }
    }))
    .unwrap_or(ABSENT)
}

/// Reports the provider used when this session was built; CPU is 0, CoreML candidate is 1,
/// DirectML candidate is 2.
/// This indicates successful EP session registration, not that all model nodes run on CoreML.
///
/// # Safety
/// `handle` must be a live handle returned by a create function, and not concurrently destroyed.
#[no_mangle]
pub unsafe extern "C" fn tv_inference_selected_provider(handle: *const TvInferenceHandle) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if handle.is_null() {
            return INVALID_ARGUMENT;
        }
        (*handle).selected_provider
    }))
    .unwrap_or(PANIC_ERROR)
}

unsafe fn c_path(pointer: *const c_char) -> Option<std::path::PathBuf> {
    CStr::from_ptr(pointer)
        .to_str()
        .ok()
        .map(Path::new)
        .map(Path::to_path_buf)
}

fn valid_model_io(session: &Session, family: ModelFamily) -> bool {
    match family {
        ModelFamily::YuNet => valid_yunet_io(session),
        ModelFamily::RetinaFace => valid_retinaface_io(session),
    }
}

fn valid_yunet_io(session: &Session) -> bool {
    if session.inputs.len() != 1 || session.inputs[0].name != "input" {
        return false;
    }
    let expected = [
        "cls_8", "cls_16", "cls_32", "obj_8", "obj_16", "obj_32", "bbox_8", "bbox_16", "bbox_32",
        "kps_8", "kps_16", "kps_32",
    ];
    expected
        .iter()
        .all(|name| session.outputs.iter().any(|output| output.name == *name))
}

/// Requires one `[1, 3, 640, 640]` input and three outputs shaped `[1, 16800, k]`, where `k` is
/// 4 (`loc`), 2 (`conf`) and 10 (landmarks), each present exactly once.
fn valid_retinaface_io(session: &Session) -> bool {
    let input_ok = session.inputs.len() == 1
        && session.inputs[0]
            .input_type
            .tensor_dimensions()
            .is_some_and(|dims| dims[..] == [1, 3, INPUT as i64, INPUT as i64]);
    if !input_ok || session.outputs.len() != 3 {
        return false;
    }
    // Slots for last dimensions 4, 2 and 10.
    let mut seen = [false; 3];
    for output in &session.outputs {
        let Some(dims) = output.output_type.tensor_dimensions() else {
            return false;
        };
        if dims.len() != 3 || dims[0] != 1 || dims[1] != retinaface::ANCHOR_COUNT as i64 {
            return false;
        }
        let slot = match dims[2] {
            4 => 0,
            2 => 1,
            10 => 2,
            _ => return false,
        };
        if seen[slot] {
            return false;
        }
        seen[slot] = true;
    }
    seen.iter().all(|&found| found)
}

fn validate_frame(len: usize, width: u32, height: u32, stride: usize) -> Option<usize> {
    if width == 0 || height == 0 || width > MAX_DIMENSION || height > MAX_DIMENSION {
        return None;
    }
    let row_bytes = (width as usize).checked_mul(4)?;
    if stride < row_bytes {
        return None;
    }
    let required = stride.checked_mul(height as usize)?;
    if required > MAX_FRAME_BYTES || len < required {
        return None;
    }
    Some(required)
}

/// Validates a top-down 8-bit single-channel frame. Applies the same dimension, stride and size
/// caps as `validate_frame`, with one byte per pixel. Returns the number of bytes addressed.
fn validate_gray8(len: usize, width: u32, height: u32, stride: usize) -> Option<usize> {
    if width == 0 || height == 0 || width > MAX_DIMENSION || height > MAX_DIMENSION {
        return None;
    }
    if stride < width as usize {
        return None;
    }
    let required = stride.checked_mul(height as usize)?;
    if required > MAX_FRAME_BYTES || len < required {
        return None;
    }
    Some(required)
}

fn mean_luma(bgra: &[u8], width: usize, height: usize, stride: usize) -> f32 {
    let sample_x = width.div_ceil(64).max(1);
    let sample_y = height.div_ceil(64).max(1);
    let mut total = 0.0_f64;
    let mut samples = 0_u64;
    for y in (0..height).step_by(sample_y) {
        for x in (0..width).step_by(sample_x) {
            let pixel = y * stride + x * 4;
            let b = bgra[pixel] as f64;
            let g = bgra[pixel + 1] as f64;
            let r = bgra[pixel + 2] as f64;
            total += 0.0722 * b + 0.7152 * g + 0.2126 * r;
            samples += 1;
        }
    }
    (total / samples.max(1) as f64) as f32
}

/// Whether a Gray8 frame is usable for infrared detection. It is usable when the sampled mean is
/// at least `IR_MIN_MEAN` and at most `IR_MAX_SATURATED_FRACTION` of the samples are at or above
/// `IR_SATURATION_LEVEL`. Samples lie on the same grid as `mean_luma`. The caller validates the
/// frame first.
fn infrared_usability(gray: &[u8], width: usize, height: usize, stride: usize) -> bool {
    let sample_x = width.div_ceil(64).max(1);
    let sample_y = height.div_ceil(64).max(1);
    let mut total = 0_u64;
    let mut saturated = 0_u64;
    let mut samples = 0_u64;
    for y in (0..height).step_by(sample_y) {
        for x in (0..width).step_by(sample_x) {
            let value = gray[y * stride + x];
            total += value as u64;
            if value >= IR_SATURATION_LEVEL {
                saturated += 1;
            }
            samples += 1;
        }
    }
    let samples = samples.max(1);
    let mean = (total as f64 / samples as f64) as f32;
    let saturated_fraction = saturated as f32 / samples as f32;
    mean >= IR_MIN_MEAN && saturated_fraction <= IR_MAX_SATURATED_FRACTION
}

/// Bilinear sample positions along one axis as (lower, upper, fraction), shared by rows and columns.
fn axis_samples(resized: usize, source: usize) -> Vec<(usize, usize, f32)> {
    (0..resized)
        .map(|index| {
            let position = ((index as f32 + 0.5) * source as f32 / resized as f32 - 0.5)
                .clamp(0.0, (source - 1) as f32);
            let lower = position.floor() as usize;
            let upper = (lower + 1).min(source - 1);
            (lower, upper, position - lower as f32)
        })
        .collect()
}

/// Letterboxes with zero padding. The unit tests use this form.
#[cfg(test)]
fn preprocess_bgra(bgra: &[u8], width: usize, height: usize, stride: usize) -> Option<Array4<f32>> {
    preprocess_bgra_with_pad(bgra, width, height, stride, [0.0; 3])
}

/// Pixel layouts the detector accepts. Both feed the same letterbox, resize and model session.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum PixelLayout {
    /// Four bytes per pixel, in B, G, R, A order.
    Bgra8,
    /// One byte per pixel, read for each of the B, G and R channels.
    Gray8,
}

impl PixelLayout {
    fn bytes_per_pixel(self) -> usize {
        match self {
            Self::Bgra8 => 4,
            Self::Gray8 => 1,
        }
    }

    /// Byte offset within a pixel of the B, G and R values.
    fn channel_offsets(self) -> [usize; 3] {
        match self {
            Self::Bgra8 => [0, 1, 2],
            Self::Gray8 => [0, 0, 0],
        }
    }
}

/// Letterboxes a BGRA frame into a 640x640 BGR NCHW tensor. The padding is filled with `pad_bgr`
/// per channel, so passing the model mean leaves padding at zero after mean subtraction.
fn preprocess_bgra_with_pad(
    bgra: &[u8],
    width: usize,
    height: usize,
    stride: usize,
    pad_bgr: [f32; 3],
) -> Option<Array4<f32>> {
    preprocess_with_pad(bgra, PixelLayout::Bgra8, width, height, stride, pad_bgr)
}

/// Letterboxes a Gray8 frame into the same 640x640 BGR NCHW tensor, replicating the gray value
/// into the B, G and R channels. Padding behaves as in `preprocess_bgra_with_pad`.
fn preprocess_gray8_with_pad(
    gray: &[u8],
    width: usize,
    height: usize,
    stride: usize,
    pad_bgr: [f32; 3],
) -> Option<Array4<f32>> {
    preprocess_with_pad(gray, PixelLayout::Gray8, width, height, stride, pad_bgr)
}

/// Letterboxes a frame of any `PixelLayout` into a 640x640 BGR NCHW tensor. One implementation
/// serves both layouts; only the bytes per pixel and the B, G and R offsets differ.
fn preprocess_with_pad(
    pixels: &[u8],
    layout: PixelLayout,
    width: usize,
    height: usize,
    stride: usize,
    pad_bgr: [f32; 3],
) -> Option<Array4<f32>> {
    let bytes_per_pixel = layout.bytes_per_pixel();
    let channel_offsets = layout.channel_offsets();
    let scale = (INPUT as f32 / width as f32).min(INPUT as f32 / height as f32);
    let resized_w = ((width as f32 * scale).round() as usize).clamp(1, INPUT);
    let resized_h = ((height as f32 * scale).round() as usize).clamp(1, INPUT);
    let pad_x = (INPUT - resized_w) / 2;
    let pad_y = (INPUT - resized_h) / 2;
    let mut data = vec![0.0_f32; 3 * INPUT * INPUT];
    // Zero padding is already in place; a non-zero pad is written plane by plane first.
    if pad_bgr != [0.0; 3] {
        for (channel, value) in pad_bgr.into_iter().enumerate() {
            data[channel * INPUT * INPUT..(channel + 1) * INPUT * INPUT].fill(value);
        }
    }
    if resized_w == width && resized_h == height {
        // Identity letterbox: each output pixel is exactly one source pixel.
        for y in 0..height {
            for x in 0..width {
                let src = y * stride + x * bytes_per_pixel;
                let dst = (y + pad_y) * INPUT + x + pad_x;
                for (channel, offset) in channel_offsets.into_iter().enumerate() {
                    data[channel * INPUT * INPUT + dst] = pixels[src + offset] as f32;
                }
            }
        }
    } else {
        let rows = axis_samples(resized_h, height);
        let columns = axis_samples(resized_w, width);
        for (y, &(y0, y1, fy)) in rows.iter().enumerate() {
            for (x, &(x0, x1, fx)) in columns.iter().enumerate() {
                let dst = (y + pad_y) * INPUT + x + pad_x;
                for (channel, offset) in channel_offsets.into_iter().enumerate() {
                    let p00 = pixels[y0 * stride + x0 * bytes_per_pixel + offset] as f32;
                    let p01 = pixels[y0 * stride + x1 * bytes_per_pixel + offset] as f32;
                    let p10 = pixels[y1 * stride + x0 * bytes_per_pixel + offset] as f32;
                    let p11 = pixels[y1 * stride + x1 * bytes_per_pixel + offset] as f32;
                    let top = p00 + (p01 - p00) * fx;
                    let bottom = p10 + (p11 - p10) * fx;
                    data[channel * INPUT * INPUT + dst] = top + (bottom - top) * fy;
                }
            }
        }
    }
    Array4::from_shape_vec((1, 3, INPUT, INPUT), data).ok()
}

/// Subtracts a per-channel BGR mean from an NCHW tensor. Called only for models with a non-zero mean.
fn subtract_mean(tensor: &mut Array4<f32>, mean_bgr: [f32; 3]) {
    for (channel, mean) in mean_bgr.into_iter().enumerate() {
        tensor
            .index_axis_mut(ndarray::Axis(1), channel)
            .mapv_inplace(|value| value - mean);
    }
}

// Output names indexed by position in [8, 16, 32].
const CLS_OUTPUTS: [&str; 3] = ["cls_8", "cls_16", "cls_32"];
const OBJ_OUTPUTS: [&str; 3] = ["obj_8", "obj_16", "obj_32"];
const BBOX_OUTPUTS: [&str; 3] = ["bbox_8", "bbox_16", "bbox_32"];

/// Decodes the model outputs with the decoder for the spec's family.
fn decode_outputs(
    outputs: &ort::session::SessionOutputs<'_, '_>,
    spec: &ModelSpec,
) -> Option<Vec<Box2d>> {
    match spec.family {
        ModelFamily::YuNet => decode_yunet_outputs(outputs, spec),
        ModelFamily::RetinaFace => decode_retinaface_outputs(outputs, spec),
    }
}

/// Decodes RetinaFace outputs. Output names are not reliable, so each tensor is classified by its
/// last dimension: 4 is `loc`, 2 is `conf`, and 10 (landmarks) is ignored. Returns None when an
/// output is missing or a needed tensor is not contiguous with the expected length.
fn decode_retinaface_outputs(
    outputs: &ort::session::SessionOutputs<'_, '_>,
    spec: &ModelSpec,
) -> Option<Vec<Box2d>> {
    let mut loc_name = None;
    let mut conf_name = None;
    for name in outputs.keys() {
        let dimensions = outputs.get(name)?.dtype().tensor_dimensions()?;
        match *dimensions.last()? {
            4 if loc_name.is_none() => loc_name = Some(name),
            2 if conf_name.is_none() => conf_name = Some(name),
            10 => {}
            _ => return None,
        }
    }
    let loc_view = outputs.get(loc_name?)?.try_extract_tensor::<f32>().ok()?;
    let conf_view = outputs.get(conf_name?)?.try_extract_tensor::<f32>().ok()?;
    let loc = loc_view.as_slice()?;
    let conf = conf_view.as_slice()?;
    if loc.len() != retinaface::ANCHOR_COUNT * 4 || conf.len() != retinaface::ANCHOR_COUNT * 2 {
        return None;
    }
    Some(retinaface::decode_retinaface(
        loc,
        conf,
        spec.confidence,
        spec.nms_iou,
    ))
}

fn decode_yunet_outputs(
    outputs: &ort::session::SessionOutputs<'_, '_>,
    spec: &ModelSpec,
) -> Option<Vec<Box2d>> {
    let mut detections = Vec::new();
    for (level, stride) in [8_usize, 16, 32].into_iter().enumerate() {
        let side = INPUT / stride;
        let count = side * side;
        let cls_view = outputs
            .get(CLS_OUTPUTS[level])?
            .try_extract_tensor::<f32>()
            .ok()?;
        let obj_view = outputs
            .get(OBJ_OUTPUTS[level])?
            .try_extract_tensor::<f32>()
            .ok()?;
        let bbox_view = outputs
            .get(BBOX_OUTPUTS[level])?
            .try_extract_tensor::<f32>()
            .ok()?;
        let cls = cls_view.as_slice()?;
        let obj = obj_view.as_slice()?;
        let bbox = bbox_view.as_slice()?;
        if cls.len() != count || obj.len() != count || bbox.len() != count * 4 {
            return None;
        }
        for index in 0..count {
            let score = (cls[index].clamp(0.0, 1.0) * obj[index].clamp(0.0, 1.0)).sqrt();
            if !score.is_finite() || score < spec.confidence {
                continue;
            }
            let row = index / side;
            let column = index % side;
            if let Some(detection) = decode_candidate(
                stride,
                row,
                column,
                score,
                [
                    bbox[index * 4],
                    bbox[index * 4 + 1],
                    bbox[index * 4 + 2],
                    bbox[index * 4 + 3],
                ],
            ) {
                detections.push(detection);
            }
        }
    }
    Some(non_maximum_suppression_with_threshold(
        detections,
        spec.nms_iou,
    ))
}

fn decode_candidate(
    stride: usize,
    row: usize,
    column: usize,
    score: f32,
    bbox: [f32; 4],
) -> Option<Box2d> {
    let scale = stride as f32;
    let cx = (column as f32 + bbox[0]) * scale;
    let cy = (row as f32 + bbox[1]) * scale;
    let w = bbox[2].exp() * scale;
    let h = bbox[3].exp() * scale;
    if ![cx, cy, w, h, score].iter().all(|value| value.is_finite()) || w <= 0.0 || h <= 0.0 {
        return None;
    }
    Some(Box2d {
        x: cx - w / 2.0,
        y: cy - h / 2.0,
        w,
        h,
        score,
    })
}

#[cfg(test)]
fn non_maximum_suppression(boxes: Vec<Box2d>) -> Vec<Box2d> {
    non_maximum_suppression_with_threshold(boxes, NMS_IOU_THRESHOLD)
}

fn non_maximum_suppression_with_threshold(mut boxes: Vec<Box2d>, nms_iou: f32) -> Vec<Box2d> {
    boxes.sort_by(|left, right| right.score.total_cmp(&left.score));
    boxes.truncate(5000);
    let mut kept: Vec<Box2d> = Vec::new();
    'candidate: for candidate in boxes {
        for accepted in &kept {
            if iou(candidate, *accepted) > nms_iou {
                continue 'candidate;
            }
        }
        kept.push(candidate);
        if kept.len() == 5000 {
            break;
        }
    }
    kept
}

fn iou(a: Box2d, b: Box2d) -> f32 {
    let left = a.x.max(b.x);
    let top = a.y.max(b.y);
    let right = (a.x + a.w).min(b.x + b.w);
    let bottom = (a.y + a.h).min(b.y + b.h);
    let intersection = (right - left).max(0.0) * (bottom - top).max(0.0);
    intersection / (a.w * a.h + b.w * b.h - intersection).max(f32::EPSILON)
}

/// Reads the whole model file in one open, up to 16 MiB. Callers hash and load these bytes.
fn read_model_file(path: &Path) -> Result<Vec<u8>, ()> {
    use std::io::Read;
    let file = std::fs::File::open(path).map_err(|_| ())?;
    let size = file.metadata().map_err(|_| ())?.len();
    if size == 0 || size > 16 * 1024 * 1024 {
        return Err(());
    }
    let mut data = Vec::with_capacity(size as usize);
    file.take(size).read_to_end(&mut data).map_err(|_| ())?;
    if data.len() as u64 != size {
        return Err(());
    }
    Ok(data)
}

fn sha256(input: &[u8]) -> String {
    Sha256::digest(input)
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect()
}

#[cfg(test)]
mod header_contract_tests;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn maps_coreml_device_indices_to_compute_units() {
        assert_eq!(coreml_compute_units(0), Some("ALL"));
        assert_eq!(coreml_compute_units(1), Some("CPUAndNeuralEngine"));
        assert_eq!(coreml_compute_units(2), Some("CPUAndGPU"));
        assert_eq!(coreml_compute_units(3), None);
        assert_eq!(coreml_compute_units(u32::MAX), None);
    }

    #[test]
    fn coreml_provider_rejects_invalid_compute_unit_index() {
        let runtime = std::ffi::CString::new("/tmp/nonexistent-onnxruntime.dylib").unwrap();
        let model = std::ffi::CString::new("/tmp/nonexistent-model.onnx").unwrap();
        let mut handle = ptr::null_mut();
        let result = unsafe {
            tv_inference_create_with_provider_device(
                runtime.as_ptr(),
                model.as_ptr(),
                PROVIDER_COREML_CANDIDATE,
                3,
                &mut handle,
            )
        };
        assert_eq!(result, INVALID_ARGUMENT);
        assert!(handle.is_null());
    }

    #[test]
    fn validates_frame_lengths_dimensions_stride_and_caps() {
        assert_eq!(validate_frame(32, 2, 2, 8), Some(16));
        assert_eq!(validate_frame(15, 2, 2, 8), None);
        assert_eq!(validate_frame(16, 2, 2, 7), None);
        assert_eq!(validate_frame(16, 0, 2, 8), None);
        assert_eq!(
            validate_frame(usize::MAX, MAX_DIMENSION + 1, 2, usize::MAX),
            None
        );
    }

    #[test]
    fn decodes_yunet_grid_predictions_and_applies_nms() {
        let decoded =
            decode_candidate(8, 2, 3, 0.81, [0.25, 0.5, 2.0_f32.ln(), 4.0_f32.ln()]).unwrap();
        assert!((decoded.x - 18.0).abs() < 1e-5);
        assert!((decoded.y - 4.0).abs() < 1e-5);
        assert!((decoded.w - 16.0).abs() < 1e-5);
        assert!((decoded.h - 32.0).abs() < 1e-5);
        assert_eq!(decoded.score, 0.81);
        let mut detections = vec![
            Box2d {
                x: 10.0,
                y: 10.0,
                w: 40.0,
                h: 40.0,
                score: 0.95,
            },
            Box2d {
                x: 11.0,
                y: 11.0,
                w: 40.0,
                h: 40.0,
                score: 0.90,
            },
            Box2d {
                x: 100.0,
                y: 100.0,
                w: 20.0,
                h: 20.0,
                score: 0.85,
            },
        ];
        detections.sort_by(|a, b| b.score.total_cmp(&a.score));
        let kept = non_maximum_suppression(detections);
        assert_eq!(kept.len(), 2);
        assert_eq!(kept[0].score, 0.95);
        assert_eq!(kept[1].score, 0.85);
        assert!((iou(kept[0], kept[1]) - 0.0).abs() < f32::EPSILON);
    }

    #[test]
    fn preprocesses_bgra_to_bgr_nchw_and_letterboxes() {
        let pixels = [10_u8, 20, 30, 255, 10, 20, 30, 255];
        let tensor = preprocess_bgra(&pixels, 2, 1, 8).unwrap();
        assert_eq!(tensor.shape(), &[1, 3, 640, 640]);
        let blue_plane = tensor.slice(ndarray::s![0, 0, 160, 100]);
        let red_plane = tensor.slice(ndarray::s![0, 2, 160, 100]);
        assert!((red_plane[()] - 30.0).abs() < 1e-6);
        assert!((blue_plane[()] - 10.0).abs() < 1e-6);
        assert_eq!(tensor[[0, 0, 0, 0]], 0.0);
    }

    #[test]
    fn production_mean_padding_and_subtraction_leave_the_padding_at_zero() {
        // Same path as inference: pad with the model mean, then subtract the mean.
        let mean = known_model("f4c83825f41dba8e17b522377f77cb7e2b69ec4df75168d4cb1b18dcaf03b54c")
            .expect("pinned RetinaFace digest must be known")
            .mean_bgr;
        assert_eq!(mean, [104.0, 117.0, 123.0]);
        let pixels = [10_u8, 20, 30, 255, 10, 20, 30, 255];
        let mut tensor = preprocess_bgra_with_pad(&pixels, 2, 1, 8, mean).unwrap();
        // Before the subtraction the padding holds the mean and the frame holds the pixels.
        assert_eq!(tensor[[0, 0, 0, 0]], 104.0);
        assert_eq!(tensor[[0, 1, 0, 0]], 117.0);
        assert_eq!(tensor[[0, 2, 0, 0]], 123.0);
        assert_eq!(tensor[[0, 0, 160, 100]], 10.0);
        subtract_mean(&mut tensor, mean);
        // Padding corners and rows outside the letterboxed frame are exactly zero.
        for channel in 0..3 {
            assert_eq!(tensor[[0, channel, 0, 0]], 0.0);
            assert_eq!(tensor[[0, channel, 639, 639]], 0.0);
            assert_eq!(tensor[[0, channel, 100, 100]], 0.0);
        }
        // Frame pixels become pixel minus mean, per BGR channel.
        assert_eq!(tensor[[0, 0, 160, 100]], 10.0 - 104.0);
        assert_eq!(tensor[[0, 1, 160, 100]], 20.0 - 117.0);
        assert_eq!(tensor[[0, 2, 160, 100]], 30.0 - 123.0);
    }

    #[test]
    fn non_maximum_suppression_keeps_at_most_5000_highest_scored_boxes() {
        // 5100 disjoint boxes with strictly decreasing scores; none suppresses another.
        let boxes: Vec<Box2d> = (0..5100)
            .map(|index| Box2d {
                x: (index % 100) as f32 * 2.0,
                y: (index / 100) as f32 * 2.0,
                w: 1.0,
                h: 1.0,
                score: 1.0 - index as f32 * 1e-4,
            })
            .collect();
        let lowest_kept = boxes[4999].score;
        let highest_dropped = boxes[5000].score;
        let kept = non_maximum_suppression_with_threshold(boxes, 0.4);
        assert_eq!(kept.len(), 5000);
        assert_eq!(kept[0].score, 1.0);
        assert_eq!(kept[4999].score, lowest_kept);
        assert!(kept
            .iter()
            .all(|detection| detection.score > highest_dropped));
    }

    #[test]
    fn read_model_file_returns_the_bytes_that_were_hashed() {
        let path = std::env::temp_dir().join(format!("tv-model-read-{}.bin", std::process::id()));
        std::fs::write(&path, b"abc").unwrap();
        let bytes = read_model_file(&path);
        let _ = std::fs::remove_file(&path);
        let bytes = bytes.expect("a small file is read");
        assert_eq!(bytes, b"abc");
        assert_eq!(
            sha256(&bytes),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
    }

    #[test]
    fn read_model_file_rejects_missing_and_empty_files() {
        let missing = std::env::temp_dir().join("tv-model-read-does-not-exist.bin");
        assert!(read_model_file(&missing).is_err());
        let empty = std::env::temp_dir().join(format!("tv-model-empty-{}.bin", std::process::id()));
        std::fs::write(&empty, b"").unwrap();
        let result = read_model_file(&empty);
        let _ = std::fs::remove_file(&empty);
        assert!(result.is_err());
    }

    /// Verbatim copy of the pre-optimization per-pixel letterbox, used as the oracle.
    fn preprocess_reference(
        bgra: &[u8],
        width: usize,
        height: usize,
        stride: usize,
    ) -> Option<Array4<f32>> {
        let scale = (INPUT as f32 / width as f32).min(INPUT as f32 / height as f32);
        let resized_w = ((width as f32 * scale).round() as usize).clamp(1, INPUT);
        let resized_h = ((height as f32 * scale).round() as usize).clamp(1, INPUT);
        let pad_x = (INPUT - resized_w) / 2;
        let pad_y = (INPUT - resized_h) / 2;
        let mut data = vec![0.0_f32; 3 * INPUT * INPUT];
        for y in 0..resized_h {
            let source_y = ((y as f32 + 0.5) * height as f32 / resized_h as f32 - 0.5)
                .clamp(0.0, (height - 1) as f32);
            let y0 = source_y.floor() as usize;
            let y1 = (y0 + 1).min(height - 1);
            let fy = source_y - y0 as f32;
            for x in 0..resized_w {
                let source_x = ((x as f32 + 0.5) * width as f32 / resized_w as f32 - 0.5)
                    .clamp(0.0, (width - 1) as f32);
                let x0 = source_x.floor() as usize;
                let x1 = (x0 + 1).min(width - 1);
                let fx = source_x - x0 as f32;
                let dst = (y + pad_y) * INPUT + x + pad_x;
                for (channel, bgra_index) in [0, 1, 2].into_iter().enumerate() {
                    let p00 = bgra[y0 * stride + x0 * 4 + bgra_index] as f32;
                    let p01 = bgra[y0 * stride + x1 * 4 + bgra_index] as f32;
                    let p10 = bgra[y1 * stride + x0 * 4 + bgra_index] as f32;
                    let p11 = bgra[y1 * stride + x1 * 4 + bgra_index] as f32;
                    let top = p00 + (p01 - p00) * fx;
                    let bottom = p10 + (p11 - p10) * fx;
                    data[channel * INPUT * INPUT + dst] = top + (bottom - top) * fy;
                }
            }
        }
        Array4::from_shape_vec((1, 3, INPUT, INPUT), data).ok()
    }

    fn lcg_bytes(len: usize, seed: u32) -> Vec<u8> {
        let mut state = seed;
        (0..len)
            .map(|_| {
                state = state.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                (state >> 24) as u8
            })
            .collect()
    }

    fn assert_matches_reference(bgra: &[u8], width: usize, height: usize, stride: usize) {
        let actual = preprocess_bgra(bgra, width, height, stride).unwrap();
        let expected = preprocess_reference(bgra, width, height, stride).unwrap();
        assert_eq!(actual.shape(), expected.shape());
        assert_eq!(actual.as_slice().unwrap(), expected.as_slice().unwrap());
    }

    #[test]
    fn preprocess_matches_reference_for_640x480_with_row_padding() {
        let bgra = lcg_bytes(2576 * 480, 1);
        assert_matches_reference(&bgra, 640, 480, 2576);
    }

    #[test]
    fn preprocess_matches_reference_for_1280x720_downscale() {
        let bgra = lcg_bytes(5120 * 720, 2);
        assert_matches_reference(&bgra, 1280, 720, 5120);
    }

    #[test]
    fn preprocess_matches_reference_for_2x1_frame() {
        let bgra = lcg_bytes(8, 3);
        assert_matches_reference(&bgra, 2, 1, 8);
    }

    #[test]
    fn preprocess_matches_reference_for_320x240_upscale() {
        let bgra = lcg_bytes(1280 * 240, 4);
        assert_matches_reference(&bgra, 320, 240, 1280);
    }

    #[test]
    fn preprocess_640x480_keeps_letterbox_padding_and_maps_first_pixel() {
        let bgra = lcg_bytes(2576 * 480, 1);
        let tensor = preprocess_bgra(&bgra, 640, 480, 2576).unwrap();
        for channel in 0..3 {
            for row in (0..80).chain(560..640) {
                for column in 0..640 {
                    assert_eq!(tensor[[0, channel, row, column]], 0.0);
                }
            }
        }
        assert_eq!(tensor[[0, 0, 80, 0]], bgra[0] as f32);
    }

    #[test]
    fn output_names_are_distinct_and_match_model_layout() {
        let mut names: Vec<&str> = CLS_OUTPUTS
            .iter()
            .chain(OBJ_OUTPUTS.iter())
            .chain(BBOX_OUTPUTS.iter())
            .copied()
            .collect();
        assert_eq!(CLS_OUTPUTS, ["cls_8", "cls_16", "cls_32"]);
        assert_eq!(OBJ_OUTPUTS, ["obj_8", "obj_16", "obj_32"]);
        assert_eq!(BBOX_OUTPUTS, ["bbox_8", "bbox_16", "bbox_32"]);
        names.sort_unstable();
        names.dedup();
        assert_eq!(names.len(), 9);
    }

    #[test]
    fn sha256_matches_known_vector() {
        assert_eq!(
            sha256(b"abc"),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
    }

    #[test]
    fn known_model_resolves_the_pinned_yunet_digest() {
        let digest = "8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4";
        let spec = known_model(digest).expect("pinned YuNet digest must be known");
        assert_eq!(spec.family, ModelFamily::YuNet);
        assert_eq!(spec.input, 640);
        assert_eq!(spec.mean_bgr, [0.0, 0.0, 0.0]);
        assert_eq!(spec.confidence, 0.8);
        assert_eq!(spec.nms_iou, 0.3);
    }

    #[test]
    fn known_model_resolves_the_retinaface_digest() {
        let digest = "f4c83825f41dba8e17b522377f77cb7e2b69ec4df75168d4cb1b18dcaf03b54c";
        let spec = known_model(digest).expect("pinned RetinaFace digest must be known");
        assert_eq!(spec.family, ModelFamily::RetinaFace);
        assert_eq!(spec.input, 640);
        assert_eq!(spec.mean_bgr, [104.0, 117.0, 123.0]);
        assert_eq!(spec.confidence, 0.5);
        assert_eq!(spec.nms_iou, 0.4);
    }

    #[test]
    fn known_model_rejects_unknown_digest() {
        let other = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
        assert!(known_model(other).is_none());
        assert!(known_model("").is_none());
    }

    #[test]
    fn known_model_digest_match_is_case_insensitive() {
        // Upper-case form of the pinned YuNet digest.
        let digest = "8F2383E4DD3CFBB4553EA8718107FC0423210DC964F9F4280604804ED2552FA4";
        assert!(known_model(digest).is_some());
    }

    #[test]
    fn validates_gray8_lengths_dimensions_stride_and_caps() {
        assert_eq!(validate_gray8(6, 2, 2, 3), Some(6));
        assert_eq!(
            validate_gray8(8192 * 8192, 8192, 8192, 8192),
            Some(8192 * 8192)
        );
        // Short buffer and stride below the width.
        assert_eq!(validate_gray8(5, 2, 2, 3), None);
        assert_eq!(validate_gray8(6, 2, 2, 1), None);
        // Zero size and dimensions over the 8192 cap.
        assert_eq!(validate_gray8(usize::MAX, 0, 2, 2), None);
        assert_eq!(validate_gray8(usize::MAX, 2, 0, 2), None);
        assert_eq!(
            validate_gray8(usize::MAX, MAX_DIMENSION + 1, 2, usize::MAX),
            None
        );
        assert_eq!(validate_gray8(usize::MAX, 2, MAX_DIMENSION + 1, 2), None);
        // 40000 * 8192 bytes is over the 256 MiB frame cap.
        assert_eq!(validate_gray8(usize::MAX, 8192, 8192, 40_000), None);
        assert_eq!(validate_gray8(usize::MAX, 2, 2, usize::MAX), None);
    }

    /// Non-null stand-in for a live handle. The argument checks return before the handle is read,
    /// so these tests need neither a model nor the runtime.
    fn unread_handle() -> *mut TvInferenceHandle {
        ptr::NonNull::<TvInferenceHandle>::dangling().as_ptr()
    }

    #[test]
    fn detect_gray8_rejects_null_handle_bytes_and_out_result() {
        let gray = [0_u8; 16];
        let handle = unread_handle();
        let bytes = gray.as_ptr();
        let mut result = TvInferenceResult {
            status: -99,
            confidence: -1.0,
        };
        let no_handle = ptr::null_mut();
        let status = unsafe {
            tv_inference_detect_gray8(no_handle, bytes, gray.len(), 4, 4, 4, &mut result)
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        let no_bytes = ptr::null();
        let status = unsafe {
            tv_inference_detect_gray8(handle, no_bytes, gray.len(), 4, 4, 4, &mut result)
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        // A null out_result cannot be written, so only the return code is checked.
        let no_out = ptr::null_mut();
        let status =
            unsafe { tv_inference_detect_gray8(handle, bytes, gray.len(), 4, 4, 4, no_out) };
        assert_eq!(status, INVALID_ARGUMENT);
    }

    #[test]
    fn detect_gray8_rejects_zero_width_short_stride_and_short_length() {
        let gray = [0_u8; 16];
        let handle = unread_handle();
        let bytes = gray.as_ptr();
        let mut result = TvInferenceResult {
            status: -99,
            confidence: -1.0,
        };
        // Zero width.
        let status =
            unsafe { tv_inference_detect_gray8(handle, bytes, gray.len(), 0, 4, 4, &mut result) };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        // Stride 3 is below the width of 4.
        let status =
            unsafe { tv_inference_detect_gray8(handle, bytes, gray.len(), 4, 4, 3, &mut result) };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        // A 4x4 frame with stride 4 needs 16 bytes, so a length of 15 is short.
        let status = unsafe { tv_inference_detect_gray8(handle, bytes, 15, 4, 4, 4, &mut result) };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
    }

    #[test]
    fn detect_bgra_scored_rejects_null_handle_bytes_and_out_result() {
        let bgra = [0_u8; 64];
        let handle = unread_handle();
        let bytes = bgra.as_ptr();
        let mut result = TvInferenceResult {
            status: -99,
            confidence: -1.0,
        };
        let no_handle = ptr::null_mut();
        let status = unsafe {
            tv_inference_detect_bgra_scored(
                no_handle,
                bytes,
                bgra.len(),
                4,
                4,
                16,
                0.5,
                &mut result,
            )
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        let no_bytes = ptr::null();
        let status = unsafe {
            tv_inference_detect_bgra_scored(
                handle,
                no_bytes,
                bgra.len(),
                4,
                4,
                16,
                0.5,
                &mut result,
            )
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        // A null out_result cannot be written, so only the return code is checked.
        let no_out = ptr::null_mut();
        let status = unsafe {
            tv_inference_detect_bgra_scored(handle, bytes, bgra.len(), 4, 4, 16, 0.5, no_out)
        };
        assert_eq!(status, INVALID_ARGUMENT);
    }

    #[test]
    fn detect_bgra_scored_rejects_zero_width_short_stride_and_short_length() {
        let bgra = [0_u8; 64];
        let handle = unread_handle();
        let bytes = bgra.as_ptr();
        let mut result = TvInferenceResult {
            status: -99,
            confidence: -1.0,
        };
        // Zero width.
        let status = unsafe {
            tv_inference_detect_bgra_scored(handle, bytes, bgra.len(), 0, 4, 16, 0.5, &mut result)
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        // Stride 15 is below the 16-byte row of four BGRA pixels.
        let status = unsafe {
            tv_inference_detect_bgra_scored(handle, bytes, bgra.len(), 4, 4, 15, 0.5, &mut result)
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        // A 4x4 frame with stride 16 needs 64 bytes, so a length of 63 is short.
        let status = unsafe {
            tv_inference_detect_bgra_scored(handle, bytes, 63, 4, 4, 16, 0.5, &mut result)
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
    }

    #[test]
    fn detect_bgra_scored_rejects_invalid_min_confidence() {
        let bgra = [0_u8; 64];
        let handle = unread_handle();
        let bytes = bgra.as_ptr();
        // The all-zero frame would be reported as dark, so a rejection here shows the
        // confidence range is checked before the light test.
        for min_confidence in [f32::NAN, f32::INFINITY, f32::NEG_INFINITY, 0.0, 0.04, 1.01] {
            let mut result = TvInferenceResult {
                status: -99,
                confidence: -1.0,
            };
            let status = unsafe {
                tv_inference_detect_bgra_scored(
                    handle,
                    bytes,
                    bgra.len(),
                    4,
                    4,
                    16,
                    min_confidence,
                    &mut result,
                )
            };
            assert_eq!(status, INVALID_ARGUMENT, "min_confidence {min_confidence}");
            assert_eq!(result.status, INVALID_ARGUMENT);
            assert_eq!(result.confidence, 0.0);
        }
    }

    #[test]
    fn detect_bgra_scored_reports_dark_frame_as_insufficient_light() {
        // All-zero pixels have zero mean luma, so the detector never runs and the fake handle
        // is not read.
        let bgra = [0_u8; 64];
        let handle = unread_handle();
        let bytes = bgra.as_ptr();
        let mut result = TvInferenceResult {
            status: -99,
            confidence: -1.0,
        };
        let status = unsafe {
            tv_inference_detect_bgra_scored(handle, bytes, bgra.len(), 4, 4, 16, 0.5, &mut result)
        };
        assert_eq!(status, INSUFFICIENT_LIGHT);
        assert_eq!(result.status, INSUFFICIENT_LIGHT);
        assert_eq!(result.confidence, 0.0);
    }

    #[test]
    fn detect_bgra_scored_accepts_floor_and_ceiling_minimums() {
        // The all-zero frame is reported as dark before the model runs, so an accepted minimum
        // returns INSUFFICIENT_LIGHT rather than INVALID_ARGUMENT.
        let bgra = [0_u8; 64];
        let handle = unread_handle();
        let bytes = bgra.as_ptr();
        for min_confidence in [0.05, 1.0] {
            let mut result = TvInferenceResult {
                status: -99,
                confidence: -1.0,
            };
            let status = unsafe {
                tv_inference_detect_bgra_scored(
                    handle,
                    bytes,
                    bgra.len(),
                    4,
                    4,
                    16,
                    min_confidence,
                    &mut result,
                )
            };
            assert_eq!(
                status, INSUFFICIENT_LIGHT,
                "min_confidence {min_confidence}"
            );
            assert_eq!(result.status, INSUFFICIENT_LIGHT);
            assert_eq!(result.confidence, 0.0);
        }
    }

    #[test]
    fn detect_gray8_scored_rejects_null_handle_bytes_and_out_result() {
        let gray = [0_u8; 16];
        let handle = unread_handle();
        let bytes = gray.as_ptr();
        let mut result = TvInferenceResult {
            status: -99,
            confidence: -1.0,
        };
        let no_handle = ptr::null_mut();
        let status = unsafe {
            tv_inference_detect_gray8_scored(
                no_handle,
                bytes,
                gray.len(),
                4,
                4,
                4,
                0.5,
                &mut result,
            )
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        let no_bytes = ptr::null();
        let status = unsafe {
            tv_inference_detect_gray8_scored(
                handle,
                no_bytes,
                gray.len(),
                4,
                4,
                4,
                0.5,
                &mut result,
            )
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        // A null out_result cannot be written, so only the return code is checked.
        let no_out = ptr::null_mut();
        let status = unsafe {
            tv_inference_detect_gray8_scored(handle, bytes, gray.len(), 4, 4, 4, 0.5, no_out)
        };
        assert_eq!(status, INVALID_ARGUMENT);
    }

    #[test]
    fn detect_gray8_scored_rejects_zero_width_short_stride_and_short_length() {
        let gray = [0_u8; 16];
        let handle = unread_handle();
        let bytes = gray.as_ptr();
        let mut result = TvInferenceResult {
            status: -99,
            confidence: -1.0,
        };
        // Zero width.
        let status = unsafe {
            tv_inference_detect_gray8_scored(handle, bytes, gray.len(), 0, 4, 4, 0.5, &mut result)
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        // Stride 3 is below the width of 4.
        let status = unsafe {
            tv_inference_detect_gray8_scored(handle, bytes, gray.len(), 4, 4, 3, 0.5, &mut result)
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
        // A 4x4 frame with stride 4 needs 16 bytes, so a length of 15 is short.
        let status = unsafe {
            tv_inference_detect_gray8_scored(handle, bytes, 15, 4, 4, 4, 0.5, &mut result)
        };
        assert_eq!(status, INVALID_ARGUMENT);
        assert_eq!(result.status, INVALID_ARGUMENT);
        assert_eq!(result.confidence, 0.0);
    }

    #[test]
    fn detect_gray8_scored_rejects_invalid_min_confidence() {
        let gray = [0_u8; 16];
        let handle = unread_handle();
        let bytes = gray.as_ptr();
        // The all-zero frame would be unusable, so a rejection here shows the confidence range
        // is checked before the usability test.
        for min_confidence in [f32::NAN, f32::INFINITY, f32::NEG_INFINITY, 0.0, 0.04, 1.01] {
            let mut result = TvInferenceResult {
                status: -99,
                confidence: -1.0,
            };
            let status = unsafe {
                tv_inference_detect_gray8_scored(
                    handle,
                    bytes,
                    gray.len(),
                    4,
                    4,
                    4,
                    min_confidence,
                    &mut result,
                )
            };
            assert_eq!(status, INVALID_ARGUMENT, "min_confidence {min_confidence}");
            assert_eq!(result.status, INVALID_ARGUMENT);
            assert_eq!(result.confidence, 0.0);
        }
    }

    #[test]
    fn detect_gray8_scored_reports_unusable_frame() {
        // All-zero samples have zero mean, below IR_MIN_MEAN, so the detector never runs and
        // the fake handle is not read.
        let gray = [0_u8; 16];
        let handle = unread_handle();
        let bytes = gray.as_ptr();
        let mut result = TvInferenceResult {
            status: -99,
            confidence: -1.0,
        };
        let status = unsafe {
            tv_inference_detect_gray8_scored(handle, bytes, gray.len(), 4, 4, 4, 0.5, &mut result)
        };
        assert_eq!(status, UNUSABLE);
        assert_eq!(result.status, UNUSABLE);
        assert_eq!(result.confidence, 0.0);
    }

    #[test]
    fn detect_gray8_scored_accepts_floor_and_ceiling_minimums() {
        // The all-zero frame is unusable before the model runs, so an accepted minimum
        // returns UNUSABLE rather than INVALID_ARGUMENT.
        let gray = [0_u8; 16];
        let handle = unread_handle();
        let bytes = gray.as_ptr();
        for min_confidence in [0.05, 1.0] {
            let mut result = TvInferenceResult {
                status: -99,
                confidence: -1.0,
            };
            let status = unsafe {
                tv_inference_detect_gray8_scored(
                    handle,
                    bytes,
                    gray.len(),
                    4,
                    4,
                    4,
                    min_confidence,
                    &mut result,
                )
            };
            assert_eq!(status, UNUSABLE, "min_confidence {min_confidence}");
            assert_eq!(result.status, UNUSABLE);
            assert_eq!(result.confidence, 0.0);
        }
    }

    /// Builds a 10x10 Gray8 frame, which samples every pixel, whose 100 samples sum to `sum`. The
    /// remainder is spread one unit per sample from the start, so the sampled mean is `sum / 100`.
    fn gray_frame_with_sum(sum: u32) -> [u8; 100] {
        let mut frame = [(sum / 100) as u8; 100];
        for value in frame.iter_mut().take((sum % 100) as usize) {
            *value += 1;
        }
        frame
    }

    /// Builds a 10x10 Gray8 frame with `count` saturated samples and the rest at 100.
    fn gray_frame_with_saturated(count: usize) -> [u8; 100] {
        let mut frame = [100_u8; 100];
        frame[..count].fill(IR_SATURATION_LEVEL);
        frame
    }

    #[test]
    fn infrared_usability_rejects_dark_frames() {
        // The 10x10 frame samples every pixel, so its mean is `sum / 100`. The minimum mean is
        // IR_MIN_MEAN rounded onto that 0.01 grid.
        let minimum_sum = (f64::from(IR_MIN_MEAN) * 100.0).round() as u32;
        assert!(!infrared_usability(&[0_u8; 100], 10, 10, 10));
        // Just below the minimum mean is unusable.
        assert!(!infrared_usability(
            &gray_frame_with_sum(minimum_sum - 1),
            10,
            10,
            10
        ));
        // The minimum mean itself, and one step above it, are usable.
        assert!(infrared_usability(
            &gray_frame_with_sum(minimum_sum),
            10,
            10,
            10
        ));
        assert!(infrared_usability(
            &gray_frame_with_sum(minimum_sum + 1),
            10,
            10,
            10
        ));
        assert!(infrared_usability(&[128_u8; 100], 10, 10, 10));
    }

    #[test]
    fn infrared_usability_limits_the_saturated_fraction() {
        // Saturated samples are counted over the 100-sample frame, so the limit is
        // IR_MAX_SATURATED_FRACTION rounded to whole samples.
        let max_saturated = (f64::from(IR_MAX_SATURATED_FRACTION) * 100.0).round() as usize;
        // One level below the saturation level is not saturated.
        assert!(infrared_usability(
            &[IR_SATURATION_LEVEL - 1; 100],
            10,
            10,
            10
        ));
        // Exactly the limit is usable.
        assert!(infrared_usability(
            &gray_frame_with_saturated(max_saturated),
            10,
            10,
            10
        ));
        // One sample over the limit is unusable.
        assert!(!infrared_usability(
            &gray_frame_with_saturated(max_saturated + 1),
            10,
            10,
            10
        ));
        assert!(!infrared_usability(&[u8::MAX; 100], 10, 10, 10));
    }

    #[test]
    fn infrared_usability_ignores_bytes_past_the_width() {
        // Stride 16 for 10-pixel rows: the six bytes after each row are not samples.
        let mut padded = [255_u8; 160];
        for row in padded.chunks_mut(16) {
            row[..10].fill(100);
        }
        assert!(infrared_usability(&padded, 10, 10, 16));
    }

    /// Builds a Gray8 frame and its BGRA twin, which holds the same gray values replicated into
    /// B, G and R with alpha 255. Each buffer has its own stride, and the bytes past each row's
    /// width are random, so a layout that read the padding would change the tensor.
    fn gray_frame_and_bgra_twin(
        width: usize,
        height: usize,
        gray_stride: usize,
        bgra_stride: usize,
    ) -> (Vec<u8>, Vec<u8>) {
        let gray = lcg_bytes(gray_stride * height, 5);
        let mut bgra = lcg_bytes(bgra_stride * height, 6);
        for y in 0..height {
            for x in 0..width {
                let value = gray[y * gray_stride + x];
                let pixel = y * bgra_stride + x * 4;
                bgra[pixel..pixel + 4].copy_from_slice(&[value, value, value, 255]);
            }
        }
        (gray, bgra)
    }

    fn assert_gray8_matches_bgra(
        width: usize,
        height: usize,
        gray_stride: usize,
        bgra_stride: usize,
    ) {
        let (gray, bgra) = gray_frame_and_bgra_twin(width, height, gray_stride, bgra_stride);
        let mean = known_model("f4c83825f41dba8e17b522377f77cb7e2b69ec4df75168d4cb1b18dcaf03b54c")
            .expect("pinned RetinaFace digest must be known")
            .mean_bgr;
        let mut from_gray =
            preprocess_gray8_with_pad(&gray, width, height, gray_stride, mean).unwrap();
        let mut from_bgra =
            preprocess_bgra_with_pad(&bgra, width, height, bgra_stride, mean).unwrap();
        // Detection order: letterbox with the mean as padding, then subtract the mean.
        subtract_mean(&mut from_gray, mean);
        subtract_mean(&mut from_bgra, mean);
        assert_eq!(from_gray.shape(), from_bgra.shape());
        assert_eq!(from_gray.as_slice().unwrap(), from_bgra.as_slice().unwrap());
    }

    #[test]
    fn gray8_preprocess_matches_bgra_for_640x480() {
        assert_gray8_matches_bgra(640, 480, 640, 640 * 4);
    }

    #[test]
    fn gray8_preprocess_matches_bgra_for_1280x720_downscale() {
        assert_gray8_matches_bgra(1280, 720, 1280, 1280 * 4);
    }

    #[test]
    fn gray8_preprocess_matches_bgra_for_2x1_frame() {
        assert_gray8_matches_bgra(2, 1, 2, 2 * 4);
    }

    #[test]
    fn gray8_preprocess_matches_bgra_for_320x240_upscale() {
        assert_gray8_matches_bgra(320, 240, 320, 320 * 4);
    }

    #[test]
    fn gray8_preprocess_matches_bgra_with_stride_larger_than_width() {
        // 100x50 takes the resize path and 640x480 the identity path; both strides are padded.
        assert_gray8_matches_bgra(100, 50, 131, 420);
        assert_gray8_matches_bgra(640, 480, 700, 2600);
    }
}
