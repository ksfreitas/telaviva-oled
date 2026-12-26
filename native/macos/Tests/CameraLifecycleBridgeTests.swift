import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("CameraLifecycleBridgeTests: \(message)") }
}

@main
private struct CameraLifecycleBridgeTests {
    static func main() {
        acquisitionWarmupAndAssessmentThroughTheCore()
        staleCallbackIsRejected()
        monitoringWithoutAlwaysOnKeepsTheSession()
        rejectedEventFaultsTheLifecycle()
        tenThousandStepsComplete()
        heldSessionIsKeptOrStoppedByTheNextSnapshot()
        heldSessionExpiresWithoutASnapshot()
        shellDecisionsForAHeldSession()
        print("Camera lifecycle bridge tests passed")
    }

    /// Reconciles to face mode, acquires a frame, discards warm-up frames inside the settle window and assesses
    /// the first frame after it.
    private static func acquisitionWarmupAndAssessmentThroughTheCore() {
        let lifecycle = CameraLifecycle()
        expect(!lifecycle.eligible && !lifecycle.shouldKeepSession, "a new lifecycle must not be eligible")
        expect(!lifecycle.reconcile(mode: "face", captureMode: "continuous_monitoring", generation: 1,
                                    cameraID: "camera-a", alwaysOn: true), "the first reconcile must not require a stop")
        expect(lifecycle.eligible && lifecycle.shouldKeepSession, "always-on face mode must keep the session")
        expect(lifecycle.mode == "face" && lifecycle.cameraID == "camera-a" && lifecycle.generation == 1,
               "reconcile must cache the snapshot fields")

        lifecycle.beginAcquisition(now: 0)
        expect(lifecycle.acquisitionPending && lifecycle.acquisitionDeadline == 5,
               "acquisition must arm a five-second deadline")

        lifecycle.beginLightAssessment(now: 0)
        let token = lifecycle.assessmentToken
        expect(lifecycle.settlingUntil == 5 && lifecycle.assessmentDeadline == 10,
               "an assessment must settle for five seconds and then wait five more")
        expect(lifecycle.isCurrentAssessment(token), "the latest assessment token must be current")
        expect(lifecycle.frame(at: 4.9) == .discardWarmup, "a frame during the settle window must be discarded")

        lifecycle.acquiredFrame()
        expect(lifecycle.frame(at: 5) == .assessPresence, "the first post-settle frame must be assessed for a face")
        expect(!lifecycle.acquisitionPending && lifecycle.settlingUntil == nil && lifecycle.assessmentDeadline == nil,
               "an assessed frame must clear the settle window and the deadlines")
        expect(!lifecycle.isCurrentAssessment(token), "a completed assessment must not stay current")

        lifecycle.beginLightAssessment(now: 20)
        let pendingToken = lifecycle.assessmentToken
        lifecycle.cancelDeadlines()
        expect(!lifecycle.isCurrentAssessment(pendingToken) && lifecycle.settlingUntil == nil,
               "cancelDeadlines must cancel a pending assessment")
    }

    /// A callback from an earlier generation, or one that arrives after the camera is disabled, is rejected.
    private static func staleCallbackIsRejected() {
        let lifecycle = CameraLifecycle()
        _ = lifecycle.reconcile(mode: "face", captureMode: "continuous_monitoring", generation: 1,
                                cameraID: "camera-a", alwaysOn: true)
        expect(!lifecycle.reconcile(mode: "light_only", captureMode: "continuous_monitoring", generation: 2,
                                    cameraID: "camera-a", alwaysOn: true),
               "a generation change on the same camera must keep the session")
        expect(!lifecycle.acceptsCallback(generation: 1), "a callback from the previous generation must be stale")
        expect(lifecycle.acceptsCallback(generation: 2), "a callback from the current generation must be accepted")
        _ = lifecycle.reconcile(mode: "disabled", captureMode: "single_frame", generation: 3,
                                cameraID: "camera-a", alwaysOn: false)
        expect(!lifecycle.acceptsCallback(generation: 2), "callbacks must be rejected once the camera is disabled")
    }

    /// Keep awake uses continuous monitoring while always-on is off. The session must survive the move to light checks
    /// and back, and a dark face frame must get one settle window.
    private static func monitoringWithoutAlwaysOnKeepsTheSession() {
        let lifecycle = CameraLifecycle()
        expect(!lifecycle.reconcile(mode: "face", captureMode: "continuous_monitoring", generation: 1,
                                    cameraID: "camera-a", alwaysOn: false), "the first reconcile must not require a stop")
        expect(lifecycle.shouldKeepSession, "monitoring must keep the session without always-on")
        expect(!lifecycle.reconcile(mode: "light_only", captureMode: "continuous_monitoring", generation: 2,
                                    cameraID: "camera-a", alwaysOn: false), "light checks must reuse the session")
        expect(!lifecycle.reconcile(mode: "face", captureMode: "continuous_monitoring", generation: 3,
                                    cameraID: "camera-a", alwaysOn: false), "face checks must reuse the session")

        lifecycle.beginAcquisition(now: 0)
        lifecycle.acquiredFrame()
        expect(lifecycle.frame(at: 1) == .assessPresence, "the first face frame must be assessed")
        expect(lifecycle.beginDarkSettle(now: 1), "a dark monitoring frame must start a settle")
        expect(lifecycle.frame(at: 5.9) == .discardWarmup, "a frame during the dark settle must be discarded")
        expect(lifecycle.frame(at: 6) == .assessPresence, "the frame at the settle deadline must be assessed")
        expect(!lifecycle.beginDarkSettle(now: 6), "a dark frame after the settle must be final")
    }

    /// The core rejects an event above its 64 KiB cap. The failed call must stop the camera without crashing, and
    /// the wrapper must stay stopped for later calls.
    private static func rejectedEventFaultsTheLifecycle() {
        let lifecycle = CameraLifecycle()
        expect(!lifecycle.reconcile(mode: "face", captureMode: "continuous_monitoring", generation: 1,
                                    cameraID: "camera-a", alwaysOn: true), "the setup reconcile must not require a stop")
        let oversizedID = String(repeating: "c", count: 70_000)
        expect(lifecycle.reconcile(mode: "face", captureMode: "continuous_monitoring", generation: 2,
                                   cameraID: oversizedID, alwaysOn: true), "a rejected reconcile must stop the session")
        expect(!lifecycle.eligible && !lifecycle.shouldKeepSession && lifecycle.settlingUntil == nil,
               "a faulted lifecycle must report no session")
        expect(!lifecycle.acceptsCallback(generation: 2), "a faulted lifecycle must reject every callback")
        expect(lifecycle.frame(at: 0) == .assessmentExpired, "a faulted lifecycle must not assess frames")
        expect(lifecycle.timedOut(at: 0), "a faulted lifecycle must report a timeout so the caller stops")
        expect(lifecycle.reconcile(mode: "face", captureMode: "continuous_monitoring", generation: 3,
                                   cameraID: "camera-a", alwaysOn: true), "a faulted lifecycle must keep requesting a stop")
    }

    /// Cheap steps keep returning results across many calls, so every returned buffer is released on its path.
    private static func tenThousandStepsComplete() {
        let lifecycle = CameraLifecycle()
        _ = lifecycle.reconcile(mode: "face", captureMode: "continuous_monitoring", generation: 1,
                                cameraID: "camera-a", alwaysOn: true)
        var accepted = 0
        for _ in 0..<10_000 {
            if lifecycle.acceptsCallback(generation: 1) { accepted += 1 }
        }
        expect(accepted == 10_000, "every one of 10,000 steps must return a result")
    }

    /// A hold opened after a no-face result keeps a one-frame session until the next snapshot. A retained snapshot
    /// keeps the session, and a one-frame snapshot stops it.
    private static func heldSessionIsKeptOrStoppedByTheNextSnapshot() {
        let retained = CameraLifecycle()
        _ = retained.reconcile(mode: "face", captureMode: "single_frame", generation: 1,
                               cameraID: "camera-a", alwaysOn: false)
        retained.holdSession(now: 0)
        expect(retained.frame(at: 1) == .discardWarmup, "a held session must discard frames until the next snapshot")
        expect(!retained.reconcile(mode: "face", captureMode: "continuous_return", generation: 1,
                                   cameraID: "camera-a", alwaysOn: false),
               "a retained snapshot must keep the held session")

        let oneFrame = CameraLifecycle()
        _ = oneFrame.reconcile(mode: "face", captureMode: "single_frame", generation: 1,
                               cameraID: "camera-a", alwaysOn: false)
        oneFrame.holdSession(now: 0)
        expect(oneFrame.frame(at: 1) == .discardWarmup, "a held session must discard frames until the next snapshot")
        expect(oneFrame.reconcile(mode: "face", captureMode: "single_frame", generation: 1,
                                  cameraID: "camera-a", alwaysOn: false),
               "a one-frame snapshot must stop the held session")
    }

    /// A hold that no snapshot ends expires after five seconds.
    private static func heldSessionExpiresWithoutASnapshot() {
        let lifecycle = CameraLifecycle()
        _ = lifecycle.reconcile(mode: "face", captureMode: "single_frame", generation: 1,
                                cameraID: "camera-a", alwaysOn: false)
        lifecycle.holdSession(now: 0)
        expect(lifecycle.frame(at: 4.9) == .discardWarmup, "a hold must last five seconds")
        expect(lifecycle.frame(at: 6) == .assessmentExpired, "a hold without a snapshot must expire")
    }

    /// The shell's decisions for a held session: whether a no-face result holds the session, and whether a
    /// running session gets the frame-rate cap when it becomes retained.
    private static func shellDecisionsForAHeldSession() {
        expect(CameraLifecycle.shouldHold(submitted: true, status: "absent", keepSessionOpen: false),
               "an absent submitted result must hold the session")
        expect(!CameraLifecycle.shouldHold(submitted: false, status: "absent", keepSessionOpen: false),
               "an unsubmitted result must not hold the session")
        expect(!CameraLifecycle.shouldHold(submitted: true, status: "present", keepSessionOpen: false),
               "a present result must not hold the session")
        expect(!CameraLifecycle.shouldHold(submitted: true, status: "absent", keepSessionOpen: true),
               "a session kept open must not be held again")
        expect(CameraLifecycle.needsRateCap(previousCaptureMode: "single_frame", nextCaptureMode: "continuous_return",
                                            stopped: false, sampling: true),
               "a running session that becomes continuous_return must be capped")
        expect(CameraLifecycle.needsRateCap(previousCaptureMode: "single_frame",
                                            nextCaptureMode: "continuous_monitoring",
                                            stopped: false, sampling: true),
               "a running session that becomes continuous_monitoring must be capped")
        expect(!CameraLifecycle.needsRateCap(previousCaptureMode: "single_frame", nextCaptureMode: "continuous_return",
                                             stopped: true, sampling: true),
               "a stopped session must not be capped")
        expect(!CameraLifecycle.needsRateCap(previousCaptureMode: "single_frame", nextCaptureMode: "continuous_return",
                                             stopped: false, sampling: false),
               "a session that is not sampling must not be capped")
        expect(!CameraLifecycle.needsRateCap(previousCaptureMode: "continuous_return",
                                             nextCaptureMode: "continuous_monitoring",
                                             stopped: false, sampling: true),
               "a session already retained must not be capped again")
        expect(!CameraLifecycle.needsRateCap(previousCaptureMode: "single_frame", nextCaptureMode: "single_frame",
                                             stopped: false, sampling: true),
               "a session that stays one-frame must not be capped")
    }
}
