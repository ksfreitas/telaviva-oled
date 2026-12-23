#![cfg(all(target_os = "macos", target_arch = "aarch64"))]

use std::{ffi::CString, path::PathBuf};
use telaviva_inference::{
    tv_inference_assess_light_bgra, tv_inference_coreml_available, tv_inference_create,
    tv_inference_create_with_provider, tv_inference_create_with_provider_device,
    tv_inference_destroy, tv_inference_detect_bgra, tv_inference_detect_bgra_scored,
    tv_inference_detect_gray8, tv_inference_detect_gray8_scored, tv_inference_selected_provider,
    TvInferenceHandle, TvInferenceResult,
};

#[test]
fn coreml_compute_units_match_cpu_fixture_and_report_latency_when_opted_in() {
    if std::env::var("TELAVIVA_RUN_COREML_PROBE").as_deref() != Ok("1") {
        return;
    }

    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..");
    let runtime_path = root.join("tools/inference/runtime/macos-arm64/libonnxruntime.dylib");
    let model_path = root.join("assets/model/face_detection_retinaface_mb025.onnx");
    let frame_path = std::env::var_os("TELAVIVA_COREML_PROBE_FRAME")
        .expect("set TELAVIVA_COREML_PROBE_FRAME to the generated TVSF BGRA fixture");
    let frame = std::fs::read(frame_path).expect("read the generated self-test frame");
    assert!(frame.starts_with(b"TVSF"), "fixture has the TVSF header");
    let width = u32::from_le_bytes(frame[4..8].try_into().unwrap());
    let height = u32::from_le_bytes(frame[8..12].try_into().unwrap());
    let stride = u32::from_le_bytes(frame[12..16].try_into().unwrap()) as usize;
    let pixels = &frame[16..];
    assert_eq!(width, 320);
    assert_eq!(height, 240);
    assert_eq!(stride, width as usize * 4);
    assert_eq!(pixels.len(), stride * height as usize);

    let runtime = CString::new(runtime_path.to_string_lossy().as_bytes()).unwrap();
    let model = CString::new(model_path.to_string_lossy().as_bytes()).unwrap();
    let mut result = TvInferenceResult {
        status: -99,
        confidence: -1.0,
    };

    let mut cpu: *mut TvInferenceHandle = std::ptr::null_mut();
    assert_eq!(
        unsafe { tv_inference_create(runtime.as_ptr(), model.as_ptr(), &mut cpu) },
        0
    );
    assert_eq!(unsafe { tv_inference_selected_provider(cpu) }, 0);
    let cpu_result = unsafe {
        tv_inference_detect_bgra(
            cpu,
            pixels.as_ptr(),
            pixels.len(),
            width,
            height,
            stride,
            &mut result,
        )
    };
    assert_eq!(
        cpu_result, 1,
        "the shared self-test fixture detects a face on CPU"
    );
    let cpu_confidence = result.confidence;
    let mut cpu_timings_ms = Vec::with_capacity(30);
    let mut cpu_first_ms = 0.0;
    for iteration in 0..30 {
        let started = std::time::Instant::now();
        let detected = unsafe {
            tv_inference_detect_bgra(
                cpu,
                pixels.as_ptr(),
                pixels.len(),
                width,
                height,
                stride,
                &mut result,
            )
        };
        let elapsed = started.elapsed().as_secs_f64() * 1000.0;
        if iteration == 0 {
            cpu_first_ms = elapsed;
        }
        cpu_timings_ms.push(elapsed);
        assert_eq!(detected, cpu_result);
        assert_eq!(detected, cpu_result);
        assert!((result.confidence - cpu_confidence).abs() <= f32::EPSILON);
    }
    cpu_timings_ms.sort_by(f64::total_cmp);
    eprintln!(
        "CPU: selected_provider=0, status={}, confidence={:.4}, first={:.2} ms, p50={:.2} ms, p95={:.2} ms, max={:.2} ms",
        result.status,
        result.confidence,
        cpu_first_ms,
        cpu_timings_ms[15],
        cpu_timings_ms[28],
        cpu_timings_ms[29],
    );
    assert_eq!(unsafe { tv_inference_coreml_available() }, 1);
    unsafe { tv_inference_destroy(cpu) };

    for (index, label) in [(0, "ALL"), (1, "CPUAndNeuralEngine"), (2, "CPUAndGPU")] {
        let mut handle: *mut TvInferenceHandle = std::ptr::null_mut();
        assert_eq!(
            unsafe {
                tv_inference_create_with_provider_device(
                    runtime.as_ptr(),
                    model.as_ptr(),
                    1,
                    index,
                    &mut handle,
                )
            },
            0,
            "create CoreML {label} session"
        );
        assert_eq!(unsafe { tv_inference_selected_provider(handle) }, 1);

        let mut timings_ms = Vec::with_capacity(30);
        let mut first_ms = 0.0;
        for iteration in 0..30 {
            let started = std::time::Instant::now();
            let detected = unsafe {
                tv_inference_detect_bgra(
                    handle,
                    pixels.as_ptr(),
                    pixels.len(),
                    width,
                    height,
                    stride,
                    &mut result,
                )
            };
            let elapsed = started.elapsed().as_secs_f64() * 1000.0;
            if iteration == 0 {
                first_ms = elapsed;
            }
            timings_ms.push(elapsed);
            assert_eq!(
                detected, cpu_result,
                "CoreML {label} agrees with CPU status"
            );
            assert!((result.confidence - cpu_confidence).abs() <= 0.05);
        }
        timings_ms.sort_by(f64::total_cmp);
        eprintln!(
            "CoreML {label}: selected_provider=1, status={}, confidence={:.4}, first={:.2} ms, p50={:.2} ms, p95={:.2} ms, max={:.2} ms",
            result.status,
            result.confidence,
            first_ms,
            timings_ms[15],
            timings_ms[28],
            timings_ms[29],
        );
        unsafe { tv_inference_destroy(handle) };
    }
}

#[test]
fn bundled_runtime_executes_pinned_model_on_cpu() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..");
    let runtime = CString::new(
        root.join("tools/inference/runtime/macos-arm64/libonnxruntime.dylib")
            .to_string_lossy()
            .as_bytes(),
    )
    .unwrap();
    let model = CString::new(
        root.join("assets/model/face_detection_retinaface_mb025.onnx")
            .to_string_lossy()
            .as_bytes(),
    )
    .unwrap();
    let mut handle: *mut TvInferenceHandle = std::ptr::null_mut();
    assert_eq!(
        unsafe { tv_inference_create(runtime.as_ptr(), model.as_ptr(), &mut handle) },
        0
    );
    assert!(!handle.is_null());
    let coreml_available = unsafe { tv_inference_coreml_available() };
    assert!((0..=1).contains(&coreml_available));

    let dark = vec![0_u8; 320 * 320 * 4];
    assert_eq!(
        unsafe { tv_inference_assess_light_bgra(dark.as_ptr(), dark.len(), 320, 320, 320 * 4) },
        2
    );
    let mut result = TvInferenceResult {
        status: -99,
        confidence: -1.0,
    };
    assert_eq!(
        unsafe {
            tv_inference_detect_bgra(
                handle,
                dark.as_ptr(),
                dark.len(),
                0,
                320,
                320 * 4,
                &mut result,
            )
        },
        -1
    );
    assert_eq!(result.status, -1);
    assert_eq!(result.confidence, 0.0);
    assert_eq!(
        unsafe {
            tv_inference_detect_bgra(
                handle,
                dark.as_ptr(),
                dark.len(),
                320,
                320,
                320 * 4,
                &mut result,
            )
        },
        2
    );
    assert_eq!(result.status, 2);

    let mut neutral = vec![128_u8; 320 * 320 * 4];
    for alpha in neutral.iter_mut().skip(3).step_by(4) {
        *alpha = 255;
    }
    assert_eq!(
        unsafe {
            tv_inference_assess_light_bgra(neutral.as_ptr(), neutral.len(), 320, 320, 320 * 4)
        },
        0
    );
    assert_eq!(
        unsafe {
            tv_inference_detect_bgra(
                handle,
                neutral.as_ptr(),
                neutral.len(),
                320,
                320,
                320 * 4,
                &mut result,
            )
        },
        0
    );
    assert_eq!(result.status, 0);
    assert_eq!(result.confidence, 0.0);

    // A pinned, openly licensed portrait exercises the positive detector path with
    // the real ONNX graph and runtime. The fixture is a 320x320 PPM derived from
    // Wikimedia Commons' CC0 portrait documented alongside the fixture.
    let ppm = include_bytes!("fixtures/cc0-face.ppm");
    assert!(ppm.starts_with(b"P6\n320 320\n255\n"));
    let rgb = &ppm[b"P6\n320 320\n255\n".len()..];
    assert_eq!(rgb.len(), 320 * 320 * 3);
    let mut face = Vec::with_capacity(320 * 320 * 4);
    for pixel in rgb.chunks_exact(3) {
        face.extend_from_slice(&[pixel[2], pixel[1], pixel[0], 255]);
    }
    assert_eq!(
        unsafe {
            tv_inference_detect_bgra(
                handle,
                face.as_ptr(),
                face.len(),
                320,
                320,
                320 * 4,
                &mut result,
            )
        },
        1
    );
    assert_eq!(result.status, 1);
    assert!(result.confidence >= 0.5);
    unsafe { tv_inference_destroy(handle) };

    let mut candidate: *mut TvInferenceHandle = std::ptr::null_mut();
    assert_eq!(
        unsafe {
            tv_inference_create_with_provider(runtime.as_ptr(), model.as_ptr(), 1, &mut candidate)
        },
        0
    );
    let selected_provider = unsafe { tv_inference_selected_provider(candidate) };
    assert!((0..=1).contains(&selected_provider));
    println!(
        "CoreML available: {coreml_available}; selected provider candidate: {selected_provider}"
    );
    assert_eq!(
        unsafe {
            tv_inference_detect_bgra(
                candidate,
                neutral.as_ptr(),
                neutral.len(),
                320,
                320,
                320 * 4,
                &mut result,
            )
        },
        0
    );
    unsafe { tv_inference_destroy(candidate) };
}

#[test]
fn bundled_runtime_executes_pinned_model_on_cpu_gray8() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..");
    let runtime = CString::new(
        root.join("tools/inference/runtime/macos-arm64/libonnxruntime.dylib")
            .to_string_lossy()
            .as_bytes(),
    )
    .unwrap();
    let model = CString::new(
        root.join("assets/model/face_detection_retinaface_mb025.onnx")
            .to_string_lossy()
            .as_bytes(),
    )
    .unwrap();
    let mut handle: *mut TvInferenceHandle = std::ptr::null_mut();
    assert_eq!(
        unsafe { tv_inference_create(runtime.as_ptr(), model.as_ptr(), &mut handle) },
        0
    );
    assert!(!handle.is_null());
    let mut result = TvInferenceResult {
        status: -99,
        confidence: -1.0,
    };

    // An all-zero Gray8 frame is too dark: the model is not run and the status is UNUSABLE (4).
    let zero = vec![0_u8; 320 * 320];
    let status = unsafe {
        tv_inference_detect_gray8(
            handle,
            zero.as_ptr(),
            zero.len(),
            320,
            320,
            320,
            &mut result,
        )
    };
    assert_eq!(status, 4);
    assert_eq!(result.status, 4);
    println!(
        "Gray8 zero: status={}, confidence={:.4}",
        result.status, result.confidence
    );

    // A uniform mid-gray frame is sufficiently lit and contains no face: ABSENT (0).
    let flat = vec![128_u8; 320 * 320];
    let status = unsafe {
        tv_inference_detect_gray8(
            handle,
            flat.as_ptr(),
            flat.len(),
            320,
            320,
            320,
            &mut result,
        )
    };
    assert_eq!(status, 0);
    assert_eq!(result.status, 0);
    println!(
        "Gray8 flat: status={}, confidence={:.4}",
        result.status, result.confidence
    );

    // The same portrait as the BGRA case, converted to Gray8 with BT.709 luma
    // (Y = 0.2126 R + 0.7152 G + 0.0722 B, rounded).
    let ppm = include_bytes!("fixtures/cc0-face.ppm");
    assert!(ppm.starts_with(b"P6\n320 320\n255\n"));
    let rgb = &ppm[b"P6\n320 320\n255\n".len()..];
    assert_eq!(rgb.len(), 320 * 320 * 3);
    let face: Vec<u8> = rgb
        .chunks_exact(3)
        .map(|pixel| {
            let luma = 0.2126 * f64::from(pixel[0])
                + 0.7152 * f64::from(pixel[1])
                + 0.0722 * f64::from(pixel[2]);
            luma.round() as u8
        })
        .collect();
    assert_eq!(face.len(), 320 * 320);
    let status = unsafe {
        tv_inference_detect_gray8(
            handle,
            face.as_ptr(),
            face.len(),
            320,
            320,
            320,
            &mut result,
        )
    };
    assert_eq!(status, 1);
    assert_eq!(result.status, 1);
    println!(
        "Gray8 face: status={}, confidence={:.4}",
        result.status, result.confidence
    );
    unsafe { tv_inference_destroy(handle) };
}

#[test]
fn scored_detection_matches_the_existing_functions_and_reports_the_score() {
    let root = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..");
    let runtime_path = root.join("tools/inference/runtime/macos-arm64/libonnxruntime.dylib");
    if !runtime_path.exists() {
        // CI sets TELAVIVA_REQUIRE_RUNTIME so that a missing runtime fails instead of skipping.
        if std::env::var_os("TELAVIVA_REQUIRE_RUNTIME").is_some_and(|value| !value.is_empty()) {
            panic!(
                "TELAVIVA_REQUIRE_RUNTIME is set but the ONNX Runtime is missing at {}; \
                 run tools/inference/fetch-macos-runtime.sh first",
                runtime_path.display()
            );
        }
        println!("skipped: {} does not exist", runtime_path.display());
        return;
    }
    let runtime = CString::new(runtime_path.to_string_lossy().as_bytes()).unwrap();
    let model = CString::new(
        root.join("assets/model/face_detection_retinaface_mb025.onnx")
            .to_string_lossy()
            .as_bytes(),
    )
    .unwrap();
    let mut handle: *mut TvInferenceHandle = std::ptr::null_mut();
    assert_eq!(
        unsafe { tv_inference_create(runtime.as_ptr(), model.as_ptr(), &mut handle) },
        0
    );
    assert!(!handle.is_null());

    let fixtures = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("tests/fixtures/occlusion");
    let mut paths: Vec<PathBuf> = std::fs::read_dir(&fixtures)
        .expect("read occlusion fixtures")
        .map(|entry| entry.expect("read occlusion fixture entry").path())
        .filter(|path| path.extension().is_some_and(|ext| ext == "jpg"))
        .collect();
    paths.sort();
    assert!(
        paths.len() >= 40,
        "expected at least 40 occlusion fixtures, found {}",
        paths.len()
    );

    let mut round_trips = 0;
    for path in &paths {
        let name = path.file_name().unwrap().to_string_lossy();
        let (width, height, bgra) = decode_bgra(path);
        let (plain_status, plain) = detect_bgra(handle, &bgra, width, height);
        let (scored_status, scored) = detect_bgra_scored(handle, &bgra, width, height, 0.5);
        assert_eq!(scored_status, plain_status, "{name}: return value");
        assert_eq!(scored.status, plain.status, "{name}: status");
        // A minimum equal to the reported score still counts as present. Scores below the 0.05
        // floor are not valid minimums, so those frames are skipped here.
        if scored.confidence >= 0.05 {
            let (at_score, at_score_result) =
                detect_bgra_scored(handle, &bgra, width, height, scored.confidence);
            assert_eq!(at_score, 1, "{name}: present at its own score");
            assert_eq!(at_score_result.status, 1, "{name}: status at its own score");
            round_trips += 1;
        }
    }
    assert!(
        round_trips > 0,
        "at least one fixture reports a score above the floor"
    );

    // Unoccluded faces must stay present even at the stricter 0.70 minimum.
    let unoccluded = [
        "plain-01.jpg",
        "plain-02.jpg",
        "plain-03.jpg",
        "glasses-01.jpg",
        "glasses-02.jpg",
        "glasses-03.jpg",
        "glasses-04.jpg",
        "tilt-01.jpg",
        "tilt-02.jpg",
        "tilt-03.jpg",
    ];
    for name in unoccluded {
        let (width, height, bgra) = decode_bgra(&fixtures.join(name));
        let (status, found) = detect_bgra_scored(handle, &bgra, width, height, 0.70);
        assert_eq!(status, 1, "{name} is present at 0.70");
        assert_eq!(found.status, 1, "{name} status at 0.70");
    }

    // The score sits between the two minimums, so the same frame flips with the threshold.
    let (width, height, bgra) = decode_bgra(&fixtures.join("mask-13.jpg"));
    let (at_060, found_060) = detect_bgra_scored(handle, &bgra, width, height, 0.60);
    let (at_065, found_065) = detect_bgra_scored(handle, &bgra, width, height, 0.65);
    assert_eq!(at_060, 1, "mask-13 is present at 0.60");
    assert_eq!(at_065, 0, "mask-13 is absent at 0.65");
    assert_eq!(
        found_060.confidence, found_065.confidence,
        "the reported score does not depend on the minimum"
    );
    assert!(
        found_060.confidence > 0.60 && found_060.confidence < 0.65,
        "mask-13 confidence {} is outside (0.60, 0.65)",
        found_060.confidence
    );

    // The same portrait as the BGRA case, converted to Gray8 with BT.709 luma
    // (Y = 0.2126 R + 0.7152 G + 0.0722 B, rounded).
    let ppm = include_bytes!("fixtures/cc0-face.ppm");
    assert!(ppm.starts_with(b"P6\n320 320\n255\n"));
    let rgb = &ppm[b"P6\n320 320\n255\n".len()..];
    assert_eq!(rgb.len(), 320 * 320 * 3);
    let face: Vec<u8> = rgb
        .chunks_exact(3)
        .map(|pixel| {
            let luma = 0.2126 * f64::from(pixel[0])
                + 0.7152 * f64::from(pixel[1])
                + 0.0722 * f64::from(pixel[2]);
            luma.round() as u8
        })
        .collect();
    assert_eq!(face.len(), 320 * 320);
    let mut gray_result = TvInferenceResult {
        status: -99,
        confidence: -1.0,
    };
    let status = unsafe {
        tv_inference_detect_gray8_scored(
            handle,
            face.as_ptr(),
            face.len(),
            320,
            320,
            320,
            0.5,
            &mut gray_result,
        )
    };
    assert_eq!(status, 1);
    assert_eq!(gray_result.status, 1);
    assert!(gray_result.confidence >= 0.5);
    // A minimum equal to the reported score still counts as present.
    let (at_score, at_score_result) =
        detect_gray8_scored(handle, &face, 320, 320, gray_result.confidence);
    assert_eq!(at_score, 1, "gray8 face is present at its own score");
    assert_eq!(at_score_result.status, 1);
    // A minimum just above the reported score is absent, and the score is still reported.
    let above = gray_result.confidence + 0.01;
    if above <= 1.0 {
        let (above_status, above_result) = detect_gray8_scored(handle, &face, 320, 320, above);
        assert_eq!(above_status, 0, "gray8 face is absent just above its score");
        assert_eq!(above_result.status, 0);
        assert_eq!(above_result.confidence, gray_result.confidence);
    }
    unsafe { tv_inference_destroy(handle) };
}

/// Decodes an occlusion fixture into top-down BGRA rows with a stride of `width * 4`.
fn decode_bgra(path: &std::path::Path) -> (u32, u32, Vec<u8>) {
    let rgba = image::open(path)
        .unwrap_or_else(|err| panic!("decode {}: {err}", path.display()))
        .to_rgba8();
    let (width, height) = rgba.dimensions();
    // The image crate yields RGBA rows top-down; the detector takes BGRA.
    let bgra: Vec<u8> = rgba
        .pixels()
        .flat_map(|pixel| [pixel[2], pixel[1], pixel[0], pixel[3]])
        .collect();
    (width, height, bgra)
}

fn detect_bgra(
    handle: *mut TvInferenceHandle,
    bgra: &[u8],
    width: u32,
    height: u32,
) -> (i32, TvInferenceResult) {
    let mut result = TvInferenceResult {
        status: -99,
        confidence: -1.0,
    };
    let status = unsafe {
        tv_inference_detect_bgra(
            handle,
            bgra.as_ptr(),
            bgra.len(),
            width,
            height,
            width as usize * 4,
            &mut result,
        )
    };
    (status, result)
}

fn detect_bgra_scored(
    handle: *mut TvInferenceHandle,
    bgra: &[u8],
    width: u32,
    height: u32,
    min_confidence: f32,
) -> (i32, TvInferenceResult) {
    let mut result = TvInferenceResult {
        status: -99,
        confidence: -1.0,
    };
    let status = unsafe {
        tv_inference_detect_bgra_scored(
            handle,
            bgra.as_ptr(),
            bgra.len(),
            width,
            height,
            width as usize * 4,
            min_confidence,
            &mut result,
        )
    };
    (status, result)
}

fn detect_gray8_scored(
    handle: *mut TvInferenceHandle,
    gray: &[u8],
    width: u32,
    height: u32,
    min_confidence: f32,
) -> (i32, TvInferenceResult) {
    let mut result = TvInferenceResult {
        status: -99,
        confidence: -1.0,
    };
    let status = unsafe {
        tv_inference_detect_gray8_scored(
            handle,
            gray.as_ptr(),
            gray.len(),
            width,
            height,
            width as usize,
            min_confidence,
            &mut result,
        )
    };
    (status, result)
}
