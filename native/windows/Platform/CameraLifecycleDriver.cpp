#include "CameraLifecycleDriver.h"

#include "CameraSelection.h"
#include "CameraSensor.h"
#include "CameraStatus.h"
#include "FaceConfidence.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace telaviva {

namespace {

// Deadlines from the macOS shell: 5 s for the first frame and for the post-settle frame,
// a 5 s exposure settle, and 30 s before an unused detector is released.
constexpr std::chrono::milliseconds kWatchdog{5000};
constexpr std::chrono::milliseconds kSettle{5000};
constexpr std::chrono::milliseconds kDetectorIdle{30000};
// Software limit of analyzed frames for every session: a one-frame session may be retained after its
// first check, and the first frame always passes, so a single check is not slower.
constexpr double kSessionFps = 2.0;
// An unusable infrared frame inside this many seconds after the open is ignored: the illuminator may still be
// settling. The session stays open until a usable frame arrives or the acquisition window ends at open + 5 s.
constexpr double kInfraredUnusableGraceSeconds = 3.0;

// Work decided under the mutex and carried out after it is released. Cancel, close and open
// can re-enter the driver (a failed open reports through onFailure), so they never run locked.
struct Effects {
    std::vector<TimerId> cancel;
    bool close = false;
    uint64_t closeSession = 0;  // The session the close was decided for.
    bool releaseDetector = false;
    std::optional<std::string> openId;
    uint64_t openSession = 0;  // The session the open was decided for.
    double openFps = 0.0;
    CameraSensor openSensor = CameraSensor::Color;
};

void retire(TimerId& id, Effects& fx)
{
    if (id != kInvalidTimerId) {
        fx.cancel.push_back(id);
        id = kInvalidTimerId;
    }
}

std::string numberText(double value)
{
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return std::string(buffer, result.ptr);
}

// Raw text of one member of a core reply: the unquoted text of a string, or the literal token
// for true, false, null and numbers. Empty when the key is absent. Core replies are compact
// and fixed, so a plain search is enough.
std::string rawField(const std::string& text, const std::string& key)
{
    const std::string needle = "\"" + key + "\":";
    const std::size_t at = text.find(needle);
    if (at == std::string::npos) {
        return std::string();
    }
    const std::size_t start = at + needle.size();
    if (start < text.size() && text[start] == '"') {
        const std::size_t end = text.find('"', start + 1);
        return end == std::string::npos ? std::string() : text.substr(start + 1, end - start - 1);
    }
    const std::size_t end = text.find_first_of(",}", start);
    return end == std::string::npos ? std::string() : text.substr(start, end - start);
}

uint64_t uintField(const std::string& text, const std::string& key)
{
    return std::strtoull(rawField(text, key).c_str(), nullptr, 10);
}

double numberField(const std::string& text, const std::string& key)
{
    return std::strtod(rawField(text, key).c_str(), nullptr);
}

std::chrono::milliseconds millisFrom(double ms)
{
    return std::chrono::milliseconds(static_cast<long long>(std::llround(std::max(0.0, ms))));
}

std::string plainEvent(const char* type)
{
    return std::string("{\"type\":\"") + type + "\"}";
}

std::string timedEvent(const char* type, double now)
{
    return std::string("{\"type\":\"") + type + "\",\"now\":" + numberText(now) + "}";
}

std::string tokenEvent(uint64_t token)
{
    return "{\"type\":\"is_current_assessment\",\"token\":" + std::to_string(token) + "}";
}

std::string generationEvent(uint64_t generation)
{
    return "{\"type\":\"accepts_callback\",\"generation\":" + std::to_string(generation) + "}";
}

std::string reconcileEvent(const std::string& mode, const std::string& captureMode, uint64_t generation,
                           const std::string& cameraIds, bool alwaysOn, CameraSensor sensor)
{
    const std::string cameraField = cameraIds.empty() ? std::string("null") : jsonQuote(cameraIds);
    // Color is the default, so only an infrared session names its sensor.
    const std::string sensorField = sensor == CameraSensor::Infrared ? ",\"sensor\":\"infrared\"" : std::string();
    return "{\"type\":\"reconcile\",\"mode\":" + jsonQuote(mode) + ",\"capture_mode\":" + jsonQuote(captureMode) +
           ",\"generation\":" + std::to_string(generation) + ",\"camera_id\":" + cameraField +
           ",\"always_on\":" + (alwaysOn ? "true" : "false") + sensorField + "}";
}

const char* statusName(AnalysisStatus status)
{
    switch (status) {
    case AnalysisStatus::Absent:
        return "absent";
    case AnalysisStatus::Present:
        return "present";
    case AnalysisStatus::InsufficientLight:
        return "insufficient_light";
    case AnalysisStatus::UsableLight:
        return "usable_light";
    case AnalysisStatus::Unusable:
        return "unusable";
    case AnalysisStatus::Error:
        break;
    }
    return "unavailable";
}

// Only present and absent results carry the face confidence; insufficient light and errors never do.
std::optional<double> presenceConfidence(const FrameAnalysis& analysis)
{
    const bool presence = analysis.status == AnalysisStatus::Present || analysis.status == AnalysisStatus::Absent;
    if (!presence || !analysis.confidence) {
        return std::nullopt;
    }
    return static_cast<double>(*analysis.confidence);
}

}  // namespace

struct CameraLifecycleDriver::Impl final : ICameraBackendCallbacks {
    Impl(ICameraBackend& camera, IFrameAnalyzer& analyzer, ICoreSubmitter& submitter, ILifecycleApi& lifecycle,
         IClock& clock, IScheduler& scheduler)
        : camera_(camera), analyzer_(analyzer), submitter_(submitter), lifecycle_(lifecycle), clock_(clock),
          scheduler_(scheduler)
    {
    }

    void onSnapshot(const Snapshot& snapshot)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_) {
            return;
        }
        Effects fx;
        const bool policyChanged = snapshot.camera.generation != generation_ || snapshot.camera.mode != mode_ ||
                                   snapshot.camera.captureMode != captureMode_;
        // A sensor that differs from the open or opening session's restarts it at once, so the core can flip the
        // sensor before the first color frame. It counts once: the snapshot must also differ from the previous
        // snapshot's sensor, so a session that stays on color for lack of a partner is not restarted by later snapshots.
        const bool sensorChanged =
            sampling_ && snapshot.camera.sensor != sessionSensor_ && snapshot.camera.sensor != sensor_;
        selectedCameraId_ = snapshot.settings.selected_camera_id;
        cameraHistory_ = snapshot.settings.camera_history;
        alwaysOn_ = snapshot.settings.always_on_camera;
        // Read by the next analysis only, so a change of the minimum does not restart or reopen the session.
        minConfidence_ = faceConfidenceFraction(snapshot.settings.face_confidence_percent);
        const std::string cameraIds = lifecycleCameraIdList({}, selectedCameraId_);
        const std::string reply = lifecycle_.step(reconcileEvent(snapshot.camera.mode, snapshot.camera.captureMode,
                                                                 snapshot.camera.generation, cameraIds, alwaysOn_,
                                                                 snapshot.camera.sensor));
        // A rejected reconcile leaves the lifecycle unchanged, so stopping is the safe answer.
        const bool stop = reply.empty() || rawField(reply, "value") == "true";

        // The lifecycle decides whether the open camera stops. Without a stop, a policy change
        // still drops the pending timers. A sensor change stops the session as well.
        if (stop || sensorChanged) {
            stopCapture(fx);
        } else if (policyChanged) {
            cancelPolicyTimers(fx);
        }
        mode_ = snapshot.camera.mode;
        captureMode_ = snapshot.camera.captureMode;
        generation_ = snapshot.camera.generation;
        sensor_ = snapshot.camera.sensor;
        armDetectorRelease(fx);
        // The core owns the retry schedule; the driver only obeys it. Same-generation snapshots keep the timer.
        if (policyChanged || !snapshot.camera.retryInMs) {
            retire(retryTimer_, fx);
            ++retryEpoch_;
        }
        if (snapshot.camera.retryInMs && (retryTimer_ == kInvalidTimerId || retryGeneration_ != generation_)) {
            scheduleRetry(millisFrom(*snapshot.camera.retryInMs));
        }
        if (!eligible()) {
            stopCapture(fx);
        } else if (sampleTimer_ == kInvalidTimerId && (continuous() ? !inferenceRequested_ : !sampling_)) {
            // After a sensor change the next sample is due at once, not after the snapshot's interval.
            scheduleSample(sensorChanged ? std::chrono::milliseconds(0)
                                         : millisFrom(snapshot.camera.nextSampleInMs.value_or(0.0)));
        }
        lock.unlock();
        flush(fx);
    }

    void onDevicesChanged() override
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_) {
            return;
        }
        Effects fx;
        if (sampling_) {
            // Any change of the chosen camera restarts the session, which also covers a higher-ranked join.
            const CameraChoice choice = chooseCamera(camera_.enumerate(), historyOf(), lidClosed_);
            if (!choice.effective || choice.effective->id != activeCameraId_) {
                stopCapture(fx);
                if (eligible()) {
                    scheduleSample(std::chrono::milliseconds(0));
                }
            }
        }
        // A busy or unavailable camera is re-sent as unknown, so a re-enumerated camera is not held back.
        resendUnknownStatusIfNeeded();
        lock.unlock();
        flush(fx);
    }

    void setLidClosed(bool closed)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_) {
            return;
        }
        const bool lidOpened = lidClosed_ && !closed;
        lidClosed_ = closed;
        Effects fx;
        if (sampling_) {
            // Same re-run as onDevicesChanged: the session stops when the chosen camera changes or is lost.
            const CameraChoice choice = chooseCamera(camera_.enumerate(), historyOf(), lidClosed_);
            if (!choice.effective || choice.effective->id != activeCameraId_) {
                stopCapture(fx);
                if (eligible()) {
                    // The next sample reports unavailable when no camera is left, as startCapture does.
                    scheduleSample(std::chrono::milliseconds(0));
                }
            }
        } else if (lidOpened && eligible() && sampleTimer_ == kInvalidTimerId &&
                   !(continuous() && inferenceRequested_)) {
            // The lid opened with no session: take the next sample at once on the remembered choice.
            scheduleSample(std::chrono::milliseconds(0));
        }
        lock.unlock();
        flush(fx);
    }

    void shutdown()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_) {
            return;
        }
        stopped_ = true;
        Effects fx;
        stopCapture(fx);
        retire(releaseTimer_, fx);
        ++releaseEpoch_;
        retire(retryTimer_, fx);
        ++retryEpoch_;
        fx.releaseDetector = true;
        lock.unlock();
        flush(fx);
    }

    void onFrame(const CameraFrame& frame) override
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_ || !sampling_ || (continuous() && !inferenceRequested_) ||
            frame.steadySeconds < sampleStartedAt_) {
            return;
        }
        const uint64_t session = session_;
        const bool infrared = frame.sensor == CameraSensor::Infrared;
        if (infrared && frame.steadySeconds < sessionOpenedAt_ + kInfraredWarmupSeconds) {
            // Warm-up: the frame is dropped before the lifecycle sees it. No acquired_frame or frame event is
            // sent, nothing is submitted, and the acquisition watchdog keeps running.
            return;
        }
        if (!receivedFirstFrame_) {
            receivedFirstFrame_ = true;
            lifecycle_.step(plainEvent("acquired_frame"));
        }
        const std::string decision = rawField(lifecycle_.step(timedEvent("frame", frame.steadySeconds)), "value");
        Effects fx;
        if (decision == "discard_warmup") {
            // The watchdog without a token only guards the first frame, so warmup ends it.
            if (!timeoutToken_) {
                retire(timeoutTimer_, fx);
                ++timeoutEpoch_;
            }
            lock.unlock();
            flush(fx);
            return;
        }
        if (decision != "assess_light" && decision != "assess_presence") {
            // assessment_expired: the post-settle deadline passed, so the frame is not analysed.
            stopCapture(fx);
            if (infrared) {
                // Infrared has no settle, so an expired deadline is unusable, as for the acquisition deadline.
                reportInfraredLocked(decision == "assessment_expired" ? InfraredStatus::Unusable
                                                                      : InfraredStatus::Error);
            } else if (decision == "assessment_expired") {
                reportLocked("unavailable", "busy");
            } else {
                reportLocked("unavailable", "error");
            }
            lock.unlock();
            flush(fx);
            return;
        }

        const bool light = decision == "assess_light";
        retire(timeoutTimer_, fx);
        timeoutToken_.reset();
        ++timeoutEpoch_;
        inferenceRequested_ = false;
        const bool keepOpen = keepSessionOpen();
        const float minConfidence = minConfidence_;
        lock.unlock();
        flush(fx);

        // Analysis runs without the mutex. The result is dropped if the session ended meanwhile.
        const FrameAnalysis analysis = light ? analyzer_.assessLight(frame) : analyzer_.detect(frame, minConfidence);

        lock.lock();
        if (stopped_ || !sampling_ || session != session_) {
            return;
        }
        Effects end;
        bool keep = keepOpen;
        if (infrared) {
            // Only present and absent are infrared presence results. Anything else is a non-result: it
            // reports infrared_status, closes the session and leaves presence and the camera status alone.
            if (analysis.status == AnalysisStatus::Present || analysis.status == AnalysisStatus::Absent) {
                const bool sent = reportLocked(statusName(analysis.status), nullptr, CameraSensor::Infrared,
                                               presenceConfidence(analysis));
                if (sent && analysis.status == AnalysisStatus::Absent && !keep) {
                    holdSession();
                    keep = true;
                }
            } else if (analysis.status == AnalysisStatus::Unusable &&
                       frame.steadySeconds < sessionOpenedAt_ + kInfraredUnusableGraceSeconds) {
                // An unusable frame early in the open is ignored: nothing is submitted and the session stays open for
                // the next frame. The acquisition window is armed again, so the session still ends at open + 5 s.
                keep = true;
                rearmInfraredAcquisition(end);
            } else {
                keep = false;
                reportInfraredLocked(analysis.status == AnalysisStatus::Unusable ? InfraredStatus::Unusable
                                                                                 : InfraredStatus::Error);
            }
        } else if (analysis.status == AnalysisStatus::Error || analysis.status == AnalysisStatus::Unusable) {
            // Unusable comes only from infrared frames, so a color frame that reports it is a color error.
            reportLocked("unavailable", "error");
        } else if (!light && analysis.status == AnalysisStatus::InsufficientLight &&
                   captureMode_ != "continuous_return" && startDarkSettle(end)) {
            // The settle reports the outcome later, so nothing is sent now.
            keep = true;
        } else {
            const bool sent = reportLocked(statusName(analysis.status), nullptr, CameraSensor::Color,
                                           presenceConfidence(analysis));
            if (sent && analysis.status == AnalysisStatus::Absent && !keep) {
                holdSession();
                keep = true;
            }
        }
        if (!keep) {
            stopCapture(end);
        }
        lock.unlock();
        flush(end);
    }

    void onFailure(const CameraFailure& failure) override
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_ || !sampling_) {
            return;
        }
        Effects fx;
        stopCapture(fx);
        if (failure.sensor == CameraSensor::Infrared) {
            // An infrared failure is a non-result: it never changes the camera status or the color retry.
            // The backend reports it here once, even when open() also returned false.
            reportInfraredLocked(classifyInfraredFailure(failure));
        } else {
            reportLocked("unavailable", cameraStatusString(classifyCameraFailure(failure)));
        }
        lock.unlock();
        flush(fx);
    }

private:
    ICameraBackend& camera_;
    IFrameAnalyzer& analyzer_;
    ICoreSubmitter& submitter_;
    ILifecycleApi& lifecycle_;
    IClock& clock_;
    IScheduler& scheduler_;

    // Held across camera_.open(); never taken while mutex_ is held.
    std::mutex openMutex_;
    // The session of the newest open handed to the camera. Read by closes without any lock.
    std::atomic<uint64_t> newestOpen_{0};

    // Every field below is guarded by mutex_. Timer and camera callbacks compare the session,
    // generation and epoch they captured, so a callback that outlived its session does nothing.
    std::mutex mutex_;
    bool stopped_ = false;
    std::string mode_ = "disabled";
    std::string captureMode_ = "single_frame";
    uint64_t generation_ = 0;
    bool alwaysOn_ = false;
    // The face confidence minimum as a fraction, from the latest snapshot. The default applies until the first one.
    float minConfidence_ = faceConfidenceFraction(kFaceConfidenceDefaultPercent);
    std::optional<std::string> selectedCameraId_;
    std::vector<std::string> cameraHistory_;  // settings.camera_history, most recent first.
    bool lidClosed_ = false;  // The lid is closed; built-in cameras are not used (FR-020).
    bool sampling_ = false;  // The camera is open for the current session.
    CameraSensor sensor_ = CameraSensor::Color;  // The sensor the snapshot asks for the next sample.
    CameraSensor sessionSensor_ = CameraSensor::Color;  // The sensor the open session was started on.
    double sessionOpenedAt_ = 0.0;  // Steady seconds of the latest open; the infrared warm-up counts from it.
    bool infraredReported_ = false;  // A capability report has been sent since the driver started.
    std::string infraredReportedStatus_;  // The value of the last capability report: available or none.
    uint64_t infraredReportedGeneration_ = 0;  // The generation of the last capability report.
    uint64_t session_ = 0;
    std::string activeCameraId_;
    bool inferenceRequested_ = false;
    bool receivedFirstFrame_ = false;
    uint64_t sampleGeneration_ = 0;
    double sampleStartedAt_ = 0.0;
    std::optional<uint64_t> timeoutToken_;
    TimerId sampleTimer_ = kInvalidTimerId;
    TimerId timeoutTimer_ = kInvalidTimerId;
    TimerId settleTimer_ = kInvalidTimerId;
    TimerId releaseTimer_ = kInvalidTimerId;
    TimerId retryTimer_ = kInvalidTimerId;
    uint64_t sampleEpoch_ = 0;
    uint64_t timeoutEpoch_ = 0;
    uint64_t releaseEpoch_ = 0;
    uint64_t retryEpoch_ = 0;
    uint64_t retryGeneration_ = 0;  // The generation the pending retry was armed for.
    std::string lastCameraStatus_ = "ready";

    bool eligible() const { return mode_ == "face" || mode_ == "light_only"; }

    bool continuous() const
    {
        return captureMode_ == "continuous_return" || captureMode_ == "continuous_monitoring";
    }

    // Both continuous modes hold the session. The core reports continuous_monitoring only for always-on, so the
    // always_on_camera setting is not checked here.
    bool keepSessionOpen() const { return continuous(); }

    // Under the mutex. The full camera history of the latest snapshot; the selected id alone when it is empty.
    std::vector<std::string> historyOf() const
    {
        if (!cameraHistory_.empty()) {
            return cameraHistory_;
        }
        std::vector<std::string> history;
        if (selectedCameraId_) {
            history.push_back(*selectedCameraId_);
        }
        return history;
    }

    // Runs with the mutex released.
    void flush(Effects& fx)
    {
        for (const TimerId id : fx.cancel) {
            scheduler_.cancel(id);
        }
        // A close that lost the race to a newer open is skipped: that open already ended the older session.
        if (fx.close && newestOpen_.load() <= fx.closeSession) {
            camera_.close();
            // The check and the close are two steps. A newer open that started in between may have lost its stream to
            // this close, so its session is started again. A lock around both would deadlock: close() waits for frame
            // delivery, and delivery closes through here.
            const uint64_t newest = newestOpen_.load();
            if (newest > fx.closeSession) {
                restartSession(newest);
            }
        }
        if (fx.releaseDetector) {
            analyzer_.releaseIdle();
        }
        if (fx.openId) {
            openCamera(fx);
        }
    }

    // Runs with mutex_ released. Camera effects are decided under mutex_ and run here on whichever thread decided
    // them (pool timers, the core snapshot thread, frame delivery), so a close can run before the open it was meant
    // for. Opens run one at a time, and an open whose session has ended is skipped or closed again. Without this a
    // stream stays on, unknown to the driver, until the app exits.
    void openCamera(const Effects& fx)
    {
        // Only timer threads open, so frame delivery never waits on this mutex.
        std::lock_guard<std::mutex> order(openMutex_);
        if (!isCurrentSession(fx.openSession)) {
            return;
        }
        newestOpen_.store(fx.openSession);
        camera_.open(*fx.openId, fx.openFps, fx.openSensor, *this);
        // open() discards close requests made before it started, so a close that overtook it is repeated here.
        if (!isCurrentSession(fx.openSession)) {
            camera_.close();
        }
    }

    bool isCurrentSession(uint64_t session)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return !stopped_ && sampling_ && session_ == session;
    }

    // Runs with mutex_ released. Ends the session and takes its sample again at once, as a device change does.
    void restartSession(uint64_t session)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_ || !sampling_ || session_ != session) {
            return;
        }
        Effects fx;
        stopCapture(fx);
        if (eligible()) {
            scheduleSample(std::chrono::milliseconds(0));
        }
        lock.unlock();
        flush(fx);
    }

    // Under the mutex. Sends the result only when the lifecycle accepts the sample's generation.
    // The sensor is named only for infrared, so color observations keep their wire form.
    // Returns false when the lifecycle does not accept the generation (nothing is submitted), and true after
    // submitter_.submit.
    bool reportLocked(const char* status, const char* cameraStatus, CameraSensor sensor = CameraSensor::Color,
                      std::optional<double> confidence = std::nullopt)
    {
        const std::string reply = lifecycle_.step(generationEvent(sampleGeneration_));
        if (rawField(reply, "value") != "true") {
            return false;
        }
        lastCameraStatus_ = cameraStatus != nullptr ? cameraStatus : "ready";
        std::optional<std::string> field;
        if (cameraStatus != nullptr) {
            field = cameraStatus;
        }
        submitter_.submit(
            buildPresenceObservation(status, clock_.epochMillis(), sampleGeneration_, field, sensor, confidence));
        return true;
    }

    // Under the mutex. Reports one infrared attempt as infrared_status. It is a non-result: presence, the
    // camera status and the camera retry are left alone. Sent only when the lifecycle accepts the sample's generation.
    void reportInfraredLocked(InfraredStatus status)
    {
        const std::string reply = lifecycle_.step(generationEvent(sampleGeneration_));
        if (rawField(reply, "value") != "true") {
            return;
        }
        submitter_.submit(buildInfraredStatus(infraredStatusName(status), clock_.epochMillis(), sampleGeneration_));
    }

    // Under the mutex. Reports whether the selected camera has an infrared partner: once per generation, and
    // again when the value changes. It is not a sample result, so the lifecycle generation check does not apply.
    void reportInfraredCapability(const CameraInfo& camera)
    {
        const std::string status = camera.hasInfraredPartner ? "available" : "none";
        if (infraredReported_ && infraredReportedGeneration_ == generation_ && infraredReportedStatus_ == status) {
            return;
        }
        infraredReported_ = true;
        infraredReportedGeneration_ = generation_;
        infraredReportedStatus_ = status;
        submitter_.submit(buildInfraredStatus(status, clock_.epochMillis(), generation_));
    }

    // Under the mutex. Sends unknown only when busy or unavailable was the last status reported.
    void resendUnknownStatusIfNeeded()
    {
        if (lastCameraStatus_ == "busy" || lastCameraStatus_ == "unavailable") {
            lastCameraStatus_ = "unknown";
            submitter_.submit(buildCameraStatus("unknown", generation_));
        }
    }

    void cancelPolicyTimers(Effects& fx)
    {
        retire(sampleTimer_, fx);
        ++sampleEpoch_;
        retire(settleTimer_, fx);
        retire(timeoutTimer_, fx);
        ++timeoutEpoch_;
        timeoutToken_.reset();
        inferenceRequested_ = false;
        lifecycle_.step(plainEvent("cancel_deadlines"));
    }

    void stopCapture(Effects& fx)
    {
        cancelPolicyTimers(fx);
        if (sampling_) {
            fx.close = true;
            fx.closeSession = session_;
        }
        sampling_ = false;
        ++session_;
        activeCameraId_.clear();
        receivedFirstFrame_ = false;
    }

    // Under the mutex. Restarts the detector release after every non-face snapshot.
    void armDetectorRelease(Effects& fx)
    {
        retire(releaseTimer_, fx);
        ++releaseEpoch_;
        if (mode_ == "face") {
            return;
        }
        const uint64_t epoch = releaseEpoch_;
        releaseTimer_ = scheduler_.scheduleOnce(kDetectorIdle, toleranceFor(kDetectorIdle),
                                                [this, epoch] { onDetectorIdle(epoch); });
    }

    void onDetectorIdle(uint64_t epoch)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_ || epoch != releaseEpoch_ || mode_ == "face") {
            return;
        }
        releaseTimer_ = kInvalidTimerId;
        Effects fx;
        fx.releaseDetector = true;
        lock.unlock();
        flush(fx);
    }

    // Under the mutex. Arms the core's retry for the current generation.
    void scheduleRetry(std::chrono::milliseconds delay)
    {
        ++retryEpoch_;
        const uint64_t epoch = retryEpoch_;
        const uint64_t generation = generation_;
        retryGeneration_ = generation;
        retryTimer_ = scheduler_.scheduleOnce(delay, toleranceFor(delay),
                                              [this, epoch, generation] { onRetryTimer(epoch, generation); });
    }

    // The retry delay elapsed: asks the core to probe the camera again, as a device change does.
    void onRetryTimer(uint64_t epoch, uint64_t generation)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_ || epoch != retryEpoch_ || generation != generation_) {
            return;
        }
        retryTimer_ = kInvalidTimerId;
        resendUnknownStatusIfNeeded();
    }

    void scheduleSample(std::chrono::milliseconds delay)
    {
        ++sampleEpoch_;
        const uint64_t epoch = sampleEpoch_;
        const uint64_t generation = generation_;
        sampleTimer_ = scheduler_.scheduleOnce(delay, toleranceFor(delay),
                                               [this, epoch, generation] { onSampleTimer(epoch, generation); });
    }

    void onSampleTimer(uint64_t epoch, uint64_t generation)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_ || epoch != sampleEpoch_ || generation != generation_) {
            return;
        }
        sampleTimer_ = kInvalidTimerId;
        Effects fx;
        requestSample(fx);
        lock.unlock();
        flush(fx);
    }

    void requestSample(Effects& fx)
    {
        if (!eligible()) {
            return;
        }
        sampleStartedAt_ = clock_.steadySeconds();
        sampleGeneration_ = generation_;
        if (continuous()) {
            inferenceRequested_ = true;
            if (sampling_ && mode_ != "light_only") {
                armCaptureTimeout(std::nullopt, fx);
            }
        }
        if (mode_ == "light_only") {
            startCapture(fx);
            if (!sampling_) {
                return;
            }
            const std::string reply = lifecycle_.step(timedEvent("begin_light_assessment", clock_.steadySeconds()));
            retire(settleTimer_, fx);
            scheduleSettle(kSettle, uintField(reply, "assessment_token"));
            return;
        }
        startCapture(fx);
    }

    void startCapture(Effects& fx)
    {
        if (sampling_) {
            return;
        }
        // Enumerated on every sample, so a reconnected camera is used without a settings change.
        const CameraChoice choice = chooseCamera(camera_.enumerate(), historyOf(), lidClosed_);
        if (!choice.effective) {
            reportLocked("unavailable", "unavailable");
            return;
        }
        reportInfraredCapability(*choice.effective);
        sampling_ = true;
        ++session_;
        activeCameraId_ = choice.effective->id;
        // Infrared only when the snapshot asks for it and the camera chosen for this session has an infrared partner.
        const bool infraredSession = sensor_ == CameraSensor::Infrared && choice.effective->hasInfraredPartner;
        sessionSensor_ = infraredSession ? CameraSensor::Infrared : CameraSensor::Color;
        sessionOpenedAt_ = clock_.steadySeconds();
        receivedFirstFrame_ = false;
        if (continuous()) {
            inferenceRequested_ = true;
        }
        lifecycle_.step(timedEvent("begin_acquisition", clock_.steadySeconds()));
        armCaptureTimeout(std::nullopt, fx);
        fx.openId = activeCameraId_;
        fx.openFps = kSessionFps;
        fx.openSensor = sessionSensor_;
        fx.openSession = session_;
    }

    void armCaptureTimeout(std::optional<uint64_t> token, Effects& fx, std::chrono::milliseconds delay = kWatchdog)
    {
        retire(timeoutTimer_, fx);
        timeoutToken_ = token;
        ++timeoutEpoch_;
        const uint64_t epoch = timeoutEpoch_;
        const uint64_t session = session_;
        const uint64_t generation = generation_;
        timeoutTimer_ = scheduler_.scheduleOnce(delay, toleranceFor(delay), [this, epoch, session, generation, token] {
            onCaptureTimeout(epoch, session, generation, token);
        });
    }

    // Under the mutex. Re-arms the acquisition window of the open session after an ignored unusable infrared frame.
    // The window still runs from the open, so the lifecycle deadline and the watchdog both end at open + 5 s. The
    // open time itself is not changed.
    void rearmInfraredAcquisition(Effects& fx)
    {
        // No usable frame has arrived yet, so the watchdog must still find the first frame pending.
        receivedFirstFrame_ = false;
        if (continuous()) {
            // The check is still pending, so the frames that follow are analysed as its result.
            inferenceRequested_ = true;
        }
        lifecycle_.step(timedEvent("begin_acquisition", sessionOpenedAt_));
        const double leftMs =
            (sessionOpenedAt_ - clock_.steadySeconds()) * 1000.0 + static_cast<double>(kWatchdog.count());
        armCaptureTimeout(std::nullopt, fx, millisFrom(leftMs));
    }

    void onCaptureTimeout(uint64_t epoch, uint64_t session, uint64_t generation, std::optional<uint64_t> token)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_ || !sampling_ || session != session_ || generation != generation_ || epoch != timeoutEpoch_) {
            return;
        }
        timeoutTimer_ = kInvalidTimerId;
        Effects fx;
        if (mode_ == "light_only" || token) {
            if (token && rawField(lifecycle_.step(tokenEvent(*token)), "value") != "true") {
                return;
            }
            if (rawField(lifecycle_.step(timedEvent("timed_out", clock_.steadySeconds())), "value") != "true") {
                return;
            }
        } else {
            const bool stillWaiting = continuous() ? inferenceRequested_ : !receivedFirstFrame_;
            if (!stillWaiting) {
                return;
            }
        }
        stopCapture(fx);
        if (sessionSensor_ == CameraSensor::Infrared) {
            // No illuminated frame before the deadline is an unusable infrared result, never a camera busy.
            CameraFailure deadline;
            deadline.sensor = CameraSensor::Infrared;
            deadline.deadlineExceeded = true;
            deadline.noIlluminatedFrame = true;
            reportInfraredLocked(classifyInfraredFailure(deadline));
        } else {
            reportLocked("unavailable", "busy");
        }
        lock.unlock();
        flush(fx);
    }

    // Under the mutex. Keeps a one-frame session open while the core decides about a no-face result: the next
    // snapshot keeps or closes it, and the lifecycle expires the hold after 5 s without one (ADR 0057).
    void holdSession() { lifecycle_.step(timedEvent("hold_session", clock_.steadySeconds())); }

    // Under the mutex. Starts the dark settle of a single-frame or monitoring face sample. The core grants it only to
    // a camera that has just opened.
    bool startDarkSettle(Effects& fx)
    {
        const double now = clock_.steadySeconds();
        const std::string reply = lifecycle_.step(timedEvent("begin_dark_settle", now));
        if (rawField(reply, "value") != "true") {
            return false;
        }
        if (continuous()) {
            // The check is still pending, so the settled frame is analysed as its result.
            inferenceRequested_ = true;
        }
        retire(settleTimer_, fx);
        const double untilSeconds = numberField(reply, "settling_until");
        scheduleSettle(millisFrom((untilSeconds - now) * 1000.0), uintField(reply, "assessment_token"));
        return true;
    }

    void scheduleSettle(std::chrono::milliseconds delay, uint64_t token)
    {
        const uint64_t session = session_;
        const uint64_t generation = generation_;
        settleTimer_ = scheduler_.scheduleOnce(delay, toleranceFor(delay), [this, session, generation, token] {
            onSettle(session, generation, token);
        });
    }

    // Ends a light settle or a dark settle, then arms the post-settle watchdog for the token.
    void onSettle(uint64_t session, uint64_t generation, uint64_t token)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopped_ || !sampling_ || session != session_ || generation != generation_ || !eligible()) {
            return;
        }
        const std::string reply = lifecycle_.step(tokenEvent(token));
        if (rawField(reply, "value") != "true") {
            return;
        }
        if (mode_ == "light_only" && rawField(reply, "acquisition_pending") != "false") {
            return;
        }
        settleTimer_ = kInvalidTimerId;
        Effects fx;
        armCaptureTimeout(token, fx);
        lock.unlock();
        flush(fx);
    }
};

CameraLifecycleDriver::CameraLifecycleDriver(ICameraBackend& camera, IFrameAnalyzer& analyzer,
                                             ICoreSubmitter& submitter, ILifecycleApi& lifecycle, IClock& clock,
                                             IScheduler& scheduler)
    : impl_(std::make_unique<Impl>(camera, analyzer, submitter, lifecycle, clock, scheduler))
{
}

CameraLifecycleDriver::~CameraLifecycleDriver()
{
    impl_->shutdown();
}

void CameraLifecycleDriver::onSnapshot(const Snapshot& snapshot)
{
    impl_->onSnapshot(snapshot);
}

void CameraLifecycleDriver::onDevicesChanged()
{
    impl_->onDevicesChanged();
}

void CameraLifecycleDriver::setLidClosed(bool closed)
{
    impl_->setLidClosed(closed);
}

void CameraLifecycleDriver::shutdown()
{
    impl_->shutdown();
}

}  // namespace telaviva
