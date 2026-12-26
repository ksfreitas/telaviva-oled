#pragma once
// Presence camera driver. It owns at most one capture session and turns the core's
// lifecycle decisions into camera, timer and presence_observation calls. It is a port of
// the macOS PresenceCamera shell (native/macos/TelaViva/PresenceCamera.swift) onto
// ICameraBackend, IFrameAnalyzer, IScheduler and ILifecycleApi. No windows.h here.
//
// Two clocks, kept apart on purpose:
//  - Lifecycle `now` values and frame times use IClock::steadySeconds() and
//    CameraFrame::steadySeconds: steady_clock seconds, as doubles. The core reads no clock.
//  - captured_at_ms in presence_observation is IClock::epochMillis(): Unix epoch
//    milliseconds from the system clock, because the core checks it against wall-clock time.
#include "CoreLifecycleApi.h"
#include "DdcController.h"
#include "ICameraBackend.h"
#include "IClock.h"
#include "FrameAnalyzer.h"
#include "JsonCodec.h"
#include "Scheduler.h"

#include <memory>

namespace telaviva {

class CameraLifecycleDriver {
public:
    // The driver holds references only. Every argument must outlive the driver.
    CameraLifecycleDriver(ICameraBackend& camera, IFrameAnalyzer& analyzer, ICoreSubmitter& submitter,
                          ILifecycleApi& lifecycle, IClock& clock, IScheduler& scheduler);
    // Stops the camera and cancels every timer the driver armed.
    ~CameraLifecycleDriver();

    CameraLifecycleDriver(const CameraLifecycleDriver&) = delete;
    CameraLifecycleDriver& operator=(const CameraLifecycleDriver&) = delete;

    // Reconciles the driver with one core snapshot.
    //  - camera.mode, camera.captureMode, camera.generation and camera.sensor go to the lifecycle `reconcile`
    //    event with settings.always_on_camera. A sensor change restarts the session through the lifecycle. The camera id list is lifecycleCameraIdList over
    //    settings.selected_camera_id, because the snapshot does not carry camera_history yet.
    //  - A sensor change that differs from the open or opening session's sensor stops that session and takes the next
    //    sample at once, not after camera.nextSampleInMs. A session is infrared only when the chosen camera has a partner.
    //  - If the lifecycle asks for a stop, or the mode, capture mode or generation changed, the
    //    camera closes and the sample, watchdog and settle timers are cancelled.
    //  - In face or light_only mode, one sample timer is armed after camera.nextSampleInMs
    //    (null counts as 0). Continuous capture arms it only when no check is in flight.
    //  - Outside face mode the analyzer is asked to release its detector after 30 s.
    //  - If camera.retryInMs is set, one retry is armed for the generation. When it elapses and the
    //    last reported status was busy or unavailable, camera_status "unknown" is submitted. A null
    //    retryInMs, a policy change or shutdown cancels it; other same-generation snapshots keep it.
    //  - settings.face_confidence_percent is the minimum for the next analysis. A change applies from the next frame and
    //    neither restarts nor reopens the camera.
    //  - Once the driver has shut down, later snapshots are ignored.
    void onSnapshot(const Snapshot& snapshot);

    // Called when a camera is added or removed.
    //  - If the active camera left, or a camera ranked above it in the selection joined, the
    //    session restarts and the next sample is taken at once.
    //  - If the last reported camera status was busy or unavailable, camera_status "unknown"
    //    is submitted with the current generation, so a re-enumerated camera is not held back.
    void onDevicesChanged();

    // Called when the lid opens or closes (FR-020). While closed, built-in cameras are not used.
    //  - The choice is re-run as onDevicesChanged does. If the effective camera changes or becomes none,
    //    the session stops and the next sample is taken at once; a missing camera is reported unavailable.
    //  - When the lid opens and no session is open, the next sample is taken at once.
    //  - Never sends a camera selection; the remembered choice is not changed.
    void setLidClosed(bool closed);

    // Closes the camera, cancels all timers and releases the analyzer. Later calls do nothing.
    void shutdown();

    // Presence observations, sent through the submitter as presence_observation:
    //  - Each sample reports with the generation it was started for, so a result never
    //    carries a newer or older generation than the sample that produced it.
    //  - The lifecycle `accepts_callback` check runs before every report. A result for a
    //    stale or disabled session is dropped.
    //  - camera_status is included only for the unavailable outcomes (permission,
    //    unavailable, busy, error). The core sets "ready" itself for the other outcomes.
    //  - present and absent carry the analyzer's confidence when it has one; other outcomes carry none.
    //  - Infrared (the session was opened on the infrared sensor): present and absent are
    //    presence_observation with sensor infrared. Unusable, error, a missed acquisition deadline and
    //    any infrared open or backend failure are infrared_status instead. They never reach presence or
    //    camera_status, and each one closes its session. The exception is an unusable frame in the first 3 s after
    //    an open: it is ignored, the session stays open, and the acquisition window still ends it at open + 5 s.
    //    Infrared frames in the first 0.8 s after an open (the illuminator is still dark) are dropped unanalysed,
    //    without a lifecycle event.
    //  - Capability: at each sample start, for the camera it opens, the driver reports infrared_status
    //    available or none once per generation, and again when the value changes.
    //
    // Lifecycle events and what the driver does with each:
    //  - reconcile (returns a stop flag): stop the camera when true, otherwise keep going.
    //  - begin_acquisition: called on each camera open. Arms a 5 s watchdog on the scheduler.
    //  - acquired_frame: called on the first frame of a session. Clears the acquisition deadline.
    //  - frame: the decision for each frame. discard_warmup drops it without analysis;
    //    assess_light calls the analyzer's assessLight; assess_presence calls detect;
    //    assessment_expired stops the camera and reports unavailable with busy.
    //  - begin_light_assessment: called at each light_only sample. Settles for 5 s, then
    //    arms a watchdog for the post-settle frame.
    //  - begin_dark_settle: called when a single_frame or continuous_monitoring face sample is
    //    insufficient_light. A continuous_return sample reports it at once.
    //    Only a camera that has just opened gets a settle; the camera stays open and
    //    frames are discarded until it ends. The next frame after the settle is final.
    //  - hold_session: sent after a submitted absent face result when the session would close. The camera stays
    //    open and frames are discarded until the next snapshot keeps or closes it; 5 s without one expires it.
    //  - timed_out: checked when the watchdog fires. A passed deadline stops the camera and
    //    reports unavailable with busy.
    //  - cancel_deadlines: called whenever the camera stops or the policy changes.
    //  - is_current_assessment: checked before a settle or watchdog callback acts.
    //  - accepts_callback: checked before every report.

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace telaviva
