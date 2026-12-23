# ADR 0042: Occlusion-robust face detection model

- Status: Accepted for macOS and Windows; hardware checks marked passed by the owner on 2026-10-31
- Date: 2026-10-29
- Feature: [Masked face detection and lock on absence](../specs/archived/masked-face-detection-and-lock-on-absence/spec.md)

## Context

YuNet accepts a face only at confidence 0.80. Faces behind a mask, or with a hand over the mouth or nose, often score below that and are reported absent. Dimming on absence then affects a present user, and the lock stage would lock their session. The owner wanted these faces to count as present while keeping CPU, memory and battery cost low. The literature had no numbers for YuNet on masks or hands over the face, so the choice was made by measurement.

A benchmark harness (`crates/telaviva-inference`, feature `bench`, example `occlusion_bench`) was built with 45 images from Wikimedia Commons, all CC0 or public domain: 29 with a face (8 masked, 11 hand or tissue at the mouth or nose, 10 plain, with glasses or tilted) and 16 face-free (a hand alone, a mask alone, objects, and a tarantula on a hand). The acceptance rule was fixed before the measurement (architecture.md, Decision 3).

YuNet at its production threshold 0.80 reaches 14/19 occluded recall, 10/10 unoccluded, 0/16 face-free false positives, with p50 41.7 ms and 28.9 MB after load. At 0.65 it reaches 16/19 with 0/16 false positives, and three masked faces stay missed at any threshold that keeps false positives at zero. RetinaFace MobileNet0.25 at 0.50 reaches 19/19 occluded, 10/10 unoccluded and 1/16 false positives (the tarantula, 0.994; every other face-free image scores 0.39 or less), with p50 62.4 ms and 4.1 MB more memory than YuNet. The full results are in [validation/model-decision.md](../specs/archived/masked-face-detection-and-lock-on-absence/validation/model-decision.md).

## Decision

Replace YuNet with RetinaFace MobileNet0.25 on macOS as the single production detector, and on Windows as well from the Windows port below. The model is `assets/model/face_detection_retinaface_mb025.onnx` (Axelera ONNX export, MIT, 1.7 MB, opset 17, input 640x640), prepared and verified by `tools/inference/prepare.py`, with SHA-256 `f4c83825f41dba8e17b522377f77cb7e2b69ec4df75168d4cb1b18dcaf03b54c`.

The inference crate recognises models by SHA-256 in a known-model table. Each row has its own decoder family, input size, mean (104, 117, 123), confidence threshold (0.50) and NMS IoU (0.4). The C ABI does not change, the light gate still runs first, and outputs are identified by their last dimension. YuNet stays in the table as the benchmark baseline. The threshold is not a user setting.

The decision does not meet the acceptance rule in full. It passes rules 1 and 2, fails rule 3 by one false positive, and fails rule 4 on latency by 2.4 ms (62.4 ms against the 60 ms cap). It is adopted as a recorded exception, under the owner's instruction to take the decisions, for three reasons. A missed face is the harmful error: it can dim or lock a present user, while a false presence only leaves the screen lit or the session unlocked. The extra cost is about 20 ms per sample, negligible at the 10 s default cadence and about 4 percentage points of one core at the 0.5 s return cadence. The failed rules are judgement values measured on a small set.

Rule 5 cannot be applied literally to RetinaFace, because no threshold on the grid gives zero face-free false positives. The operating point is therefore 0.50, the highest grid value at which occluded recall is maximal (19/19). The one-step margin of rule 5 would give 0.55 (18/19); the owner keeps 0.50.

## Alternatives

- Keep YuNet with a lower threshold: rejected. Zero false positives give at most 16/19 occluded recall (thresholds 0.60 to 0.70). Lower thresholds add face-free false positives (1/16 at 0.55, 2/16 at 0.30), and three masked faces stay missed at 0.65. Rule 5 selects 0.75 for YuNet, which reaches 15/19 and fails rule 1.
- BlazeFace as a second stage (O3): not built. It is needed only if no single model passed the rules (architecture.md, Decisions 1 and 6).
- SCRFD and YOLO-face (license), CenterFace, UltraFace and CAFACLite (weights license or accuracy): rejected in the design (architecture.md, Decision 1).
- A smaller or dynamic input export (480 or 320): kept as a future optimisation, to be evaluated only if latency fails on target hardware.

## Consequences

The fixture set is small. It has 19 occluded faces, mostly 1918 archive and military photographs and no modern webcam frame, so every figure is indicative with wide intervals and must be re-checked with real webcam captures on hardware. Two masked faces sit near the thresholds: mask-03 (0.508) and mask-13 (0.621). A hairy or round object may be taken for a face, which is a false presence that leaves the screen lit.

RetinaFace is trained on WIDER FACE (CC BY-NC-ND), the same legal caveat as YuNet. The owner decides on it. On macOS, the model costs about 20 ms more CPU per sample and 4 MB more memory. On Windows the measured cost is about 7.5 ms more at p50 and 1.4 MB more memory. The macOS shell loads `face_detection_retinaface_mb025.onnx`. The Windows shell loads the same file (see the Windows port below).

## Windows port (2026-10-30)

Windows adopts the same RetinaFace MobileNet0.25 file, with SHA-256 `f4c83825f41dba8e17b522377f77cb7e2b69ec4df75168d4cb1b18dcaf03b54c`, and the same confidence threshold of 0.50, so recall results are the same on both platforms. The Windows package no longer contains the YuNet file or its license. YuNet stays in the known-model table as the benchmark baseline. The shell names the model file in one constant, `kModelFileName` in `native/windows/TelaViva/Host/AppController.cpp`.

Measured on an AMD Ryzen 7 9800X3D, CPU provider, release build, 100 runs:

| Model | p50 latency | p95 latency | RSS increase |
|---|---|---|---|
| RetinaFace MobileNet0.25 | 12.4 ms | 13.8 ms | 17.3 MB |
| YuNet (baseline) | 4.9 ms | 5.5 ms | 15.9 MB |

RetinaFace is 2.5 times slower at p50, inside the 3x and 60 ms limits of rule 4. Both models exceed the absolute 10 MB memory limit, so the memory rule is applied relative to YuNet: RetinaFace adds 1.4 MB more. With the DirectML runtime, the provider 2 was selected, and the CC0 portrait test frame was classified with status 1 and confidence 0.9999. The recall results are platform independent, because the model and preprocessing are the same.

Decision: Windows uses RetinaFace MobileNet0.25 at the 0.50 threshold, the same as macOS. The Windows latency is inside the rule 4 limits, so the macOS latency exception above does not apply to it. The memory comparison is the relative one described above.

## Windows loading and tests (2026-12-08)

Windows (2026-12-08): the Windows shell loads `face_detection_retinaface_mb025.onnx`. The packaging script checks its SHA-256 against `assets/model/manifest.toml`, and the installer and the CI check were updated. On a Windows 11 PC the Rust smoke tests pass: the CPU test in `ort_yunet_smoke_windows.rs` runs the RetinaFace model on the CPU, and `directml_provider_windows.rs` (built with `--features directml`, with `TV_TEST_DIRECTML_RUNTIME` set to the DirectML runtime) selects DirectML, provider 2, with fixture confidence 0.999938. The occlusion results above are a property of the model, measured on the macOS fixture set; the Windows run did not measure them again. YuNet stays only as the benchmark baseline. The Windows statements in the Decision (YuNet as the Windows detector until the port) and in this section (the Windows build keeps YuNet) are superseded. Pending: the hand check on Windows 11, and hardware validation of latency and memory (T030).

## Near-infrared input on Windows (2026-12-10)

Windows also passes near-infrared frames to the same RetinaFace model, through `tv_inference_detect_gray8`, as [ADR 0053](0053-infrared-presence-detection-on-windows.md) records. A usable single-channel frame has its gray value replicated into the three color planes, and it uses the same 0.50 threshold and NMS step. The dark-room rates on near-infrared frames are not measured yet (SC-001 and SC-002 are pending), and the occlusion results above do not cover infrared frames.

## Amendment 2026-12-23: the threshold is a user setting

[ADR 0055](0055-user-adjustable-face-confidence.md) makes the minimum confidence a user setting, from 30 % to 90 %, with 50 % as the default. This supersedes "The threshold is not a user setting" and "The C ABI does not change": two functions that take the minimum were added, and the existing ones keep 0.50. The model, the known-model table and the measurements above do not change, and the measurements apply to the default only.

Implementation details and validation evidence remain in [architecture.md](../specs/archived/masked-face-detection-and-lock-on-absence/architecture.md), [contracts.md](../specs/archived/masked-face-detection-and-lock-on-absence/contracts.md) and [validation/model-decision.md](../specs/archived/masked-face-detection-and-lock-on-absence/validation/model-decision.md).
