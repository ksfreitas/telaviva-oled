# Spike: infrared presence on the Lenovo Performance Camera (17ef:4839)

## Question 1

Can an unpackaged app read the infrared source in shared read-only mode (MediaCapture SharedReadOnly, MediaFrameSourceKind.Infrared, IsShareable)?

### Answer

Yes.

### Evidence

Probe run on the owner's machine (`--probe-infrared`, 20 s, room lit, 1 fps target): the infrared source opened in shared read-only mode from an unpackaged app and delivered frames (19 frames in 20 s).

### Date

2026-12-09

## Question 2

Which pixel format does the infrared source deliver, and is IsIlluminated metadata present?

### Answer

Partly. The frames are 640x480 and single channel after conversion (stride 640). The native media subtype and the IsIlluminated metadata remain unknown.

### Evidence

Probe run, room lit, 20 s: the frames are 640x480, single channel after conversion, stride 640. The probe does not expose the native media subtype or whether IsIlluminated metadata is present, and the backend drops unilluminated frames silently, so both stay unknown.

### Date

2026-12-09

## Question 3

Does the illuminator turn on for a non-Windows-Hello reader (shared read-only)?

### Answer

Yes, apparently. After the first frame, the frames are lit.

### Evidence

After the first frame, mean luma is 23 to 43 and saturated pixels are 0 to 1%. The first frame, 53 ms after opening, was dark (mean 10.7, below the usability bound of 12), so the illuminator needs a warm-up. Production now discards infrared frames in the first 0.8 s after opening (`kInfraredWarmupSeconds`).

### Date

2026-12-09

## Question 4

Detection rates in a dark room with the 'replicate' preprocessing and with the 'stretch' (2nd-98th percentile linear stretch) preprocessing, against SC-001 (>=95% present over 600 samples seated) and SC-002 (>=99% no face over 600 samples empty chair).

### Answer

Partly, lit room only: replicate preprocessing gave PRESENT in 18 of 19 samples (94.7%). The dark-room rates and the stretch option are not measured yet.

### Evidence

Probe run, room lit, 20 s, `replicate`, detector on CPU: 18 of 19 samples PRESENT, confidence 0.9994 to 0.9999, 12 ms per frame on CPU. The one non-present sample was the dark first frame (UNUSABLE). Not measured yet: 600 samples seated and 600 samples with an empty chair in a dark room, and the `stretch` option.

### Date

2026-12-09

## Question 5

Do Windows Hello face sign-in and a video call (color camera) still work while the probe runs?

### Answer

_pending_ (owner to run)

### Evidence

_pending_ (owner to run)

### Date

_pending_

## Tuned constants

| Constant | Provisional | Measured | Final |
| --- | --- | --- | --- |
| IR_MIN_MEAN | 12 | lit room only, provisional values kept | _pending_ |
| IR_MAX_SATURATED_FRACTION | 0.30 | lit room only, provisional values kept | _pending_ |
| preprocessing | replicate | lit room only, provisional values kept | _pending_ |

**Gate decision**: Q1 and Q3 pass; Q5 and the dark-room accuracy are pending the owner. Production code was built in the meantime with the provisional constants (IR_MIN_MEAN 12, IR_MAX_SATURATED_FRACTION 0.30, preprocessing replicate), which stay provisional.

Continue only if questions 1, 3 and 5 pass and one preprocessing option meets SC-001 and SC-002; otherwise stop and ask the owner (exclusive control with InfraredTorchControl, or an infrared-trained detector with a new ADR and license check).
