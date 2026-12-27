#include "TestHarness.h"

#include "FakeCamera.h"
#include "Fakes.h"
#include "Platform/CameraLifecycleDriver.h"
#include "Platform/CameraStatus.h"
#include "Platform/CoreLifecycleApi.h"
#include "Platform/DdcController.h"
#include "Platform/FrameAnalyzer.h"
#include "Platform/ICameraBackend.h"
#include "Platform/JsonCodec.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using telaviva::AnalysisStatus;
using telaviva::CameraFailure;
using telaviva::CameraFrame;
using telaviva::CameraInfo;
using telaviva::CameraLifecycleDriver;
using telaviva::CameraSensor;
using telaviva::CoreLifecycleApi;
using telaviva::FakeCamera;
using telaviva::FakeClock;
using telaviva::FakeScheduler;
using telaviva::FrameAnalysis;
using telaviva::ICoreSubmitter;
using telaviva::IFrameAnalyzer;
using telaviva::ILifecycleApi;
using telaviva::Snapshot;

namespace {

// Epoch milliseconds at the start of each test. The clock moves it with every advance.
constexpr uint64_t kEpochMs = 1781000000000ULL;
// Steady-clock seconds at the start of each test; keeps deadlines away from zero.
constexpr double kStartSteady = 100.0;

bool contains(const std::string& text, const std::string& needle)
{
    return text.find(needle) != std::string::npos;
}

class FakeAnalyzer final : public IFrameAnalyzer {
public:
    FrameAnalysis detect(const CameraFrame&, float minConfidence) override
    {
        ++detectCalls;
        minConfidences.push_back(minConfidence);
        if (duringDetect) {
            duringDetect();
        }
        return detectResult;
    }

    FrameAnalysis assessLight(const CameraFrame&) override
    {
        ++assessCalls;
        return assessResult;
    }

    void releaseIdle() override { ++releaseCalls; }

    FrameAnalysis detectResult{AnalysisStatus::Absent};
    FrameAnalysis assessResult{AnalysisStatus::UsableLight};
    int detectCalls = 0;
    int assessCalls = 0;
    int releaseCalls = 0;
    std::vector<float> minConfidences;  // minimum passed to each detect call, in order
    std::function<void()> duringDetect;  // when set, runs inside detect, as a snapshot arriving during analysis would
};

// Records every submitted command, in order.
class FakeSubmitter final : public ICoreSubmitter {
public:
    int submit(const std::string& json) override
    {
        messages.push_back(json);
        return 0;
    }

    std::vector<std::string> messages;
};

// Forwards every event to the real core and keeps the event text, so a test can check what the driver sent.
class RecordingLifecycle final : public ILifecycleApi {
public:
    std::string step(const std::string& eventJson) override
    {
        events.push_back(eventJson);
        return core.step(eventJson);
    }

    CoreLifecycleApi core;
    std::vector<std::string> events;
};

// Number of submitted messages with the given "type" that also contain needle.
int countCommands(const FakeSubmitter& submitter, const std::string& type, const std::string& needle = "")
{
    const std::string typeText = "\"type\":\"" + type + "\"";
    int count = 0;
    for (const std::string& message : submitter.messages) {
        if (contains(message, typeText) && contains(message, needle)) {
            ++count;
        }
    }
    return count;
}

int presenceCount(const FakeSubmitter& submitter)
{
    return countCommands(submitter, "presence_observation");
}

// The most recent presence_observation text, or an empty string when there is none.
std::string lastPresence(const FakeSubmitter& submitter)
{
    for (auto it = submitter.messages.rbegin(); it != submitter.messages.rend(); ++it) {
        if (contains(*it, "\"type\":\"presence_observation\"")) {
            return *it;
        }
    }
    return std::string();
}

// True when some presence_observation has this status. An empty cameraStatus means the
// camera_status key must be absent.
bool hasPresence(const FakeSubmitter& submitter, const std::string& status, const std::string& cameraStatus)
{
    for (const std::string& message : submitter.messages) {
        if (!contains(message, "\"type\":\"presence_observation\"") ||
            !contains(message, "\"status\":\"" + status + "\"")) {
            continue;
        }
        const bool hasCameraStatus = contains(message, "\"camera_status\":");
        if (cameraStatus.empty()) {
            if (!hasCameraStatus) {
                return true;
            }
        } else if (contains(message, "\"camera_status\":\"" + cameraStatus + "\"")) {
            return true;
        }
    }
    return false;
}

// The wire form of the captured_at_ms member, for the given epoch value.
std::string capturedAtField(uint64_t epochMs)
{
    return "\"captured_at_ms\":" + std::to_string(epochMs);
}

CameraInfo builtInCamera(const std::string& id)
{
    CameraInfo camera;
    camera.id = id;
    camera.name = L"Built-in camera";
    camera.builtIn = true;
    return camera;
}

CameraInfo externalCamera(const std::string& id)
{
    CameraInfo camera;
    camera.id = id;
    camera.name = L"USB camera";
    return camera;
}

// True when any submitted message contains needle. Used to show that no settings payload was sent.
bool anySubmittedContains(const FakeSubmitter& submitter, const std::string& needle)
{
    for (const std::string& message : submitter.messages) {
        if (contains(message, needle)) {
            return true;
        }
    }
    return false;
}

// A snapshot whose settings select cam-a. Only the camera fields the driver reads are set.
Snapshot snapshotFor(const std::string& mode, const std::string& captureMode, uint64_t generation,
                     std::optional<double> nextSampleMs, bool alwaysOn)
{
    Snapshot snapshot;
    snapshot.settings.selected_camera_id = std::string("cam-a");
    snapshot.settings.always_on_camera = alwaysOn;
    snapshot.camera.mode = mode;
    snapshot.camera.captureMode = captureMode;
    snapshot.camera.generation = generation;
    snapshot.camera.nextSampleInMs = nextSampleMs;
    return snapshot;
}

// The driver under test, wired to the fakes and to the real core lifecycle.
struct Rig {
    FakeCamera camera;
    FakeAnalyzer analyzer;
    FakeSubmitter submitter;
    RecordingLifecycle lifecycle;
    FakeClock clock;
    FakeScheduler scheduler;
    CameraLifecycleDriver driver;

    Rig() : driver(camera, analyzer, submitter, lifecycle, clock, scheduler)
    {
        clock.setSteadySeconds(kStartSteady);
        clock.setEpochMillis(kEpochMs);
        camera.setDevices({builtInCamera("cam-a")});
    }
};

// Moves the clock and the scheduler together, so each timer runs at its due clock time.
// Whole seconds keep the double clock exact at the 5 s boundaries.
void advanceSeconds(Rig& rig, int seconds)
{
    rig.clock.advance(static_cast<double>(seconds));
    rig.scheduler.advance(std::chrono::milliseconds(seconds * 1000));
}

// Delivers one frame stamped with the current steady clock, as a backend would.
void deliverFrame(Rig& rig)
{
    rig.camera.emitFrame(640, 480, 0x80, rig.clock.steadySeconds());
}

int openCount(const Rig& rig)
{
    return static_cast<int>(rig.camera.openCalls().size());
}

// True when the first open asked for about 2 fps, the retained-capture rate in contracts.md.
bool openedAtAboutTwoFps(const Rig& rig)
{
    if (rig.camera.openCalls().empty()) {
        return false;
    }
    const double fps = rig.camera.openCalls()[0].targetFps;
    return fps > 1.9 && fps < 2.1;
}

// Starts a single-frame face sample whose only frame is dark. The camera stays open in its settle window.
void startDarkFaceSample(Rig& rig)
{
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::InsufficientLight};
    deliverFrame(rig);
}

// A suspended snapshot that carries the core's retry delay, as the core reports after busy.
Snapshot suspendedWithRetry(uint64_t generation, double retryMs)
{
    Snapshot snapshot = snapshotFor("suspended", "stopped", generation, std::nullopt, false);
    snapshot.camera.retryInMs = retryMs;
    return snapshot;
}

// Makes the driver report busy for generation 5, the way a camera that fails to start does.
void reportBusy(Rig& rig)
{
    CameraFailure startFailure;
    startFailure.startFailed = true;
    rig.camera.setOpenFailure(startFailure);
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
}

// A camera that has a paired infrared source, as the backend reports it.
CameraInfo pairedCamera(const std::string& id)
{
    CameraInfo camera = externalCamera(id);
    camera.hasInfraredPartner = true;
    return camera;
}

// A single-frame face snapshot on cam-a that asks for the infrared sensor.
Snapshot infraredSnapshot(uint64_t generation)
{
    Snapshot snapshot = snapshotFor("face", "single_frame", generation, 1000.0, false);
    snapshot.camera.sensor = CameraSensor::Infrared;
    return snapshot;
}

// Delivers one illuminated Gray8 frame, as an infrared session does.
void deliverInfraredFrame(Rig& rig)
{
    rig.camera.emitGray8Frame(640, 480, 0x80, rig.clock.steadySeconds());
}

// True when the open call at index asked for the given sensor.
bool openedWith(const Rig& rig, std::size_t index, CameraSensor sensor)
{
    const std::vector<CameraSensor>& sensors = rig.camera.openedSensors();
    return index < sensors.size() && sensors[index] == sensor;
}

// Number of infrared_status messages that carry the given status.
int infraredStatusCount(const FakeSubmitter& submitter, const std::string& status)
{
    return countCommands(submitter, "infrared_status", "\"status\":\"" + status + "\"");
}

// Number of reconcile events sent to the lifecycle that contain needle.
int reconcileCount(const RecordingLifecycle& lifecycle, const std::string& needle)
{
    int count = 0;
    for (const std::string& event : lifecycle.events) {
        if (contains(event, "\"type\":\"reconcile\"") && contains(event, needle)) {
            ++count;
        }
    }
    return count;
}

// Delivers an illuminated frame 1.1 s after the open, which is past the infrared warm-up window.
void deliverLitInfraredFrame(Rig& rig)
{
    rig.clock.advance(1.1);
    deliverInfraredFrame(rig);
}

// Number of lifecycle events sent that contain needle.
int eventCount(const RecordingLifecycle& lifecycle, const std::string& needle)
{
    int count = 0;
    for (const std::string& event : lifecycle.events) {
        if (contains(event, needle)) {
            ++count;
        }
    }
    return count;
}

// Polls done() every 1 ms until it returns true or the limit has passed, whichever comes first.
void waitFor(const std::function<bool()>& done, std::chrono::milliseconds limit)
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!done() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

}  // namespace

TEST(lifecycle_driver_single_frame_face_reports_present_and_closes)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    CHECK_EQ(openCount(rig), 0);

    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);
    if (openCount(rig) == 1) {
        CHECK_EQ(rig.camera.openCalls()[0].id, std::string("cam-a"));
    }

    const uint64_t reportedAt = rig.clock.epochMillis();
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(contains(lastPresence(rig.submitter), "\"camera_generation\":5"));
    CHECK(contains(lastPresence(rig.submitter), capturedAtField(reportedAt)));
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);
}

TEST(lifecycle_driver_face_absent_reports_absent_without_camera_status)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);

    CHECK(hasPresence(rig.submitter, "absent", ""));
    CHECK_EQ(presenceCount(rig.submitter), 1);
    // The no-face result holds the session open until the next snapshot ends the hold.
    CHECK(rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 0);
}

TEST(lifecycle_driver_single_frame_absent_holds_the_session_and_discards_the_next_frame)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "absent", ""));
    CHECK_EQ(eventCount(rig.lifecycle, "\"type\":\"hold_session\""), 1);
    CHECK(rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 0);

    // The held session discards the next frame, so it is not analyzed.
    rig.clock.advance(0.5);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(rig.camera.isOpen());
}

// The whole held sequence: the first no-face check, three more checks under continuous_return, a dimmed check,
// a face and then a single_frame snapshot. The camera opens once and closes once.
TEST(lifecycle_driver_held_absent_stays_open_through_continuous_checks_and_closes_on_single_frame)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK(rig.camera.isOpen());

    // Each continuous_return snapshot arms the next check 1000 ms later, and the same session serves it.
    for (int check = 0; check < 3; ++check) {
        rig.driver.onSnapshot(snapshotFor("face", "continuous_return", 5, 1000.0, false));
        advanceSeconds(rig, 1);
        deliverFrame(rig);
    }
    CHECK_EQ(presenceCount(rig.submitter), 4);
    CHECK_EQ(openCount(rig), 1);
    CHECK(rig.camera.isOpen());

    // The dimmed check reports insufficient light at once, and the session stays open.
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::InsufficientLight};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_return", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "insufficient_light", ""));
    CHECK(rig.camera.isOpen());

    // A face under continuous_return is reported and the session still stays open.
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_return", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(rig.camera.isOpen());

    // The single_frame snapshot ends the session: one open and one close in total.
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(openCount(rig), 1);
    CHECK_EQ(rig.camera.counters().close, 1);
}

// A single_frame snapshot ends a hold even when it is identical to the snapshot that started it. The next check is
// due after nextSampleInMs, so the camera opens again only then.
TEST(lifecycle_driver_identical_single_frame_snapshot_ends_the_hold_and_schedules_the_next_check)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK(rig.camera.isOpen());

    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);
    CHECK_EQ(openCount(rig), 1);

    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 2);
    deliverFrame(rig);
    CHECK_EQ(presenceCount(rig.submitter), 2);
    CHECK(rig.camera.isOpen());
}

// A dropped report: a continuous_return snapshot for generation 6 arrives while generation 5 is analyzed. The session
// goes on, but the lifecycle refuses the generation 5 result, so nothing is submitted and the session is not held.
// The camera closes.
TEST(lifecycle_driver_dropped_absent_report_does_not_hold_the_session)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    rig.analyzer.duringDetect = [&rig] {
        rig.driver.onSnapshot(snapshotFor("face", "continuous_return", 6, 1000.0, false));
    };
    deliverFrame(rig);

    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK_EQ(eventCount(rig.lifecycle, "\"type\":\"hold_session\""), 0);
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);
}

// The infrared sensor holds the same way: the lit no-face result is reported as infrared and the session stays open.
TEST(lifecycle_driver_infrared_absent_holds_the_session_and_discards_the_next_frame)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);
    deliverLitInfraredFrame(rig);   // t=102.1
    CHECK(hasPresence(rig.submitter, "absent", ""));
    CHECK(contains(lastPresence(rig.submitter), "\"sensor\":\"infrared\""));
    CHECK_EQ(eventCount(rig.lifecycle, "\"type\":\"hold_session\""), 1);
    CHECK(rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 0);

    // A lit frame inside the hold is discarded, so it is not analyzed.
    rig.clock.advance(0.5);
    deliverInfraredFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(rig.camera.isOpen());
}

// The hold lasts five seconds from the no-face result. With no snapshot in that time, the first frame at or after the
// end finds the hold expired: it closes the camera and reports busy for color.
TEST(lifecycle_driver_held_session_closes_on_the_first_frame_after_five_seconds_without_a_snapshot)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);   // held from t=101
    CHECK(rig.camera.isOpen());

    advanceSeconds(rig, 5);   // t=106, no snapshot in those 5 s
    deliverFrame(rig);
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);
    CHECK(hasPresence(rig.submitter, "unavailable", "busy"));
    CHECK_EQ(presenceCount(rig.submitter), 2);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
}

// Every open asks the backend for 2 fps, single-frame sessions included. Each open is checked, not only the first.
TEST(lifecycle_driver_every_open_asks_for_two_fps)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);   // single-frame open, closed by the present result

    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 6, 1000.0, false));
    advanceSeconds(rig, 1);   // second open, single-frame again
    deliverFrame(rig);

    rig.driver.onSnapshot(snapshotFor("face", "continuous_return", 7, 1000.0, false));
    advanceSeconds(rig, 1);   // third open, retained
    CHECK_EQ(openCount(rig), 3);
    for (const FakeCamera::OpenCall& call : rig.camera.openCalls()) {
        CHECK(call.targetFps == 2.0);
    }
}

TEST(lifecycle_driver_dark_single_frame_waits_five_seconds_then_reports_settled_frame)
{
    Rig rig;
    startDarkFaceSample(rig);
    // The first dark result starts a 5 s settle, so nothing is reported and the camera stays open.
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(rig.camera.isOpen());

    advanceSeconds(rig, 5);
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(!rig.camera.isOpen());
}

TEST(lifecycle_driver_dark_single_frame_still_dark_after_settle_reports_insufficient_light)
{
    Rig rig;
    startDarkFaceSample(rig);
    advanceSeconds(rig, 5);
    // The analyzer still reports insufficient light, and the settle allowance is spent.
    deliverFrame(rig);

    CHECK(hasPresence(rig.submitter, "insufficient_light", ""));
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(!rig.camera.isOpen());
}

TEST(lifecycle_driver_continuous_return_reports_insufficient_light_at_once)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("face", "continuous_return", 9, 1000.0, false));
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);
    CHECK(openedAtAboutTwoFps(rig));

    // Return capture skips the dark settle, so the dark result is reported immediately.
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::InsufficientLight};
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "insufficient_light", ""));
    CHECK(rig.camera.isOpen());
}

TEST(lifecycle_driver_light_only_discards_warmup_then_reports_usable_light)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("light_only", "single_frame", 2, 1000.0, false));
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);

    // A frame inside the five-second exposure settle is discarded before any assessment.
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.assessCalls, 0);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(rig.camera.isOpen());

    advanceSeconds(rig, 5);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.assessCalls, 1);
    CHECK_EQ(rig.analyzer.detectCalls, 0);
    CHECK(hasPresence(rig.submitter, "usable_light", ""));
    CHECK(!rig.camera.isOpen());
}

TEST(lifecycle_driver_access_denied_reports_unavailable_with_permission)
{
    Rig rig;
    CameraFailure denied;
    denied.hresult = 0x80070005u;
    rig.camera.setOpenFailure(denied);
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);

    CHECK(hasPresence(rig.submitter, "unavailable", "permission"));
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(!rig.camera.isOpen());
}

TEST(lifecycle_driver_missing_device_reports_unavailable_without_opening)
{
    Rig rig;
    rig.camera.setDevices({});
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);

    CHECK_EQ(openCount(rig), 0);
    CHECK(hasPresence(rig.submitter, "unavailable", "unavailable"));
}

TEST(lifecycle_driver_acquisition_deadline_reports_busy_and_closes)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);   // opened at t=101
    advanceSeconds(rig, 4);   // t=105, inside the 5 s watchdog
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(rig.camera.isOpen());

    advanceSeconds(rig, 1);   // t=106, the watchdog fires
    CHECK(hasPresence(rig.submitter, "unavailable", "busy"));
    CHECK(!rig.camera.isOpen());

    // The backend has stopped delivering, so a late frame is never assessed.
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 0);
}

TEST(lifecycle_driver_analyzer_error_reports_unavailable_with_error)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Error};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);

    CHECK(hasPresence(rig.submitter, "unavailable", "error"));
    CHECK(!rig.camera.isOpen());
}

TEST(lifecycle_driver_late_frame_after_post_settle_deadline_is_not_assessed)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("light_only", "single_frame", 2, 1000.0, false));
    advanceSeconds(rig, 1);   // t=101, opened
    deliverFrame(rig);        // warmup, inside the settle window
    advanceSeconds(rig, 5);   // t=106, settle ends; the post-settle deadline is t=111

    // The clock passes the deadline before the scheduler runs the watchdog, so the late
    // frame is what observes the expiry.
    rig.clock.advance(6.0);   // t=112
    deliverFrame(rig);

    CHECK_EQ(rig.analyzer.assessCalls, 0);
    CHECK(!hasPresence(rig.submitter, "usable_light", ""));
    CHECK(hasPresence(rig.submitter, "unavailable", "busy"));
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(!rig.camera.isOpen());
}

TEST(lifecycle_driver_generation_change_restarts_and_reports_the_new_generation)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);

    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 6, 1000.0, false));
    CHECK(!rig.camera.isOpen());

    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 2);
    deliverFrame(rig);
    CHECK(contains(lastPresence(rig.submitter), "\"camera_generation\":6"));
    CHECK_EQ(countCommands(rig.submitter, "presence_observation", "\"camera_generation\":5"), 0);
}

TEST(lifecycle_driver_always_on_keeps_camera_open_and_discards_frames_between_checks)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, true));
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);
    CHECK(openedAtAboutTwoFps(rig));

    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(rig.camera.isOpen());

    // Frames between checks reach the backend but are not analysed.
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);

    // The next snapshot arms the next check; the same session serves it.
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, true));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 2);
    CHECK_EQ(presenceCount(rig.submitter), 2);
    CHECK_EQ(openCount(rig), 1);
    CHECK_EQ(rig.camera.counters().close, 0);
    CHECK(rig.camera.isOpen());
}

// Keep awake asks for continuous monitoring while always_on_camera is saved as off.
TEST(lifecycle_driver_monitoring_without_always_on_keeps_the_camera_open)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, false));
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);
    CHECK(openedAtAboutTwoFps(rig));

    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(rig.camera.isOpen());

    // The next snapshot arms the next check; the same session serves it.
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 2);
    CHECK_EQ(presenceCount(rig.submitter), 2);
    CHECK_EQ(openCount(rig), 1);
    CHECK_EQ(rig.camera.counters().close, 0);
    CHECK(rig.camera.isOpen());
}

TEST(lifecycle_driver_monitoring_without_always_on_survives_low_light_recovery)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(presenceCount(rig.submitter), 1);

    // Low light moves the core to light_only with a new generation. The open session serves the light check.
    rig.driver.onSnapshot(snapshotFor("light_only", "continuous_monitoring", 4, 1000.0, false));
    advanceSeconds(rig, 1);
    advanceSeconds(rig, 5);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.assessCalls, 1);
    CHECK(hasPresence(rig.submitter, "usable_light", ""));

    // Light is back: the face check uses the same session.
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 2);
    CHECK_EQ(openCount(rig), 1);
    CHECK_EQ(rig.camera.counters().close, 0);
    CHECK(rig.camera.isOpen());
}

TEST(lifecycle_driver_dark_monitoring_frame_settles_then_reports_present)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::InsufficientLight};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    // The first dark result starts a 5 s settle, so nothing is reported and the camera stays open.
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(rig.camera.isOpen());

    // The same snapshot during the settle starts no new check, and frames inside the settle are discarded.
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, false));
    advanceSeconds(rig, 1);
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);

    advanceSeconds(rig, 4);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 2);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(!hasPresence(rig.submitter, "insufficient_light", ""));
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK_EQ(openCount(rig), 1);
    CHECK_EQ(rig.camera.counters().close, 0);
    CHECK(rig.camera.isOpen());
}

TEST(lifecycle_driver_dark_monitoring_frame_still_dark_after_settle_reports_insufficient_light)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::InsufficientLight};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(presenceCount(rig.submitter), 0);

    advanceSeconds(rig, 5);
    // The analyzer still reports insufficient light, and the settle allowance is spent.
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "insufficient_light", ""));
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 0);
}

TEST(lifecycle_driver_dark_monitoring_frame_from_a_warm_camera_is_reported_at_once)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(presenceCount(rig.submitter), 1);

    // Exposure settled long ago in this session, so a dark frame means a dark room and needs no settle.
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, false));
    advanceSeconds(rig, 1);
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::InsufficientLight};
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "insufficient_light", ""));
    CHECK_EQ(presenceCount(rig.submitter), 2);
    CHECK_EQ(openCount(rig), 1);
    CHECK_EQ(rig.camera.counters().close, 0);
    CHECK(rig.camera.isOpen());
}

TEST(lifecycle_driver_generation_change_during_a_monitoring_settle_reports_only_the_new_generation)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::InsufficientLight};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(presenceCount(rig.submitter), 0);

    // The new generation drops the settle and takes its own check in the same session.
    advanceSeconds(rig, 2);
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 4, 1000.0, false));
    advanceSeconds(rig, 1);
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    deliverFrame(rig);
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(contains(lastPresence(rig.submitter), "\"status\":\"present\""));
    CHECK(contains(lastPresence(rig.submitter), "\"camera_generation\":4"));

    // The timers of the dropped settle do nothing.
    advanceSeconds(rig, 10);
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK_EQ(openCount(rig), 1);
    CHECK_EQ(rig.camera.counters().close, 0);
    CHECK(rig.camera.isOpen());
}

TEST(lifecycle_driver_disabled_mode_cancels_the_pending_sample)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    rig.driver.onSnapshot(snapshotFor("disabled", "stopped", 6, std::nullopt, false));
    advanceSeconds(rig, 3);

    CHECK_EQ(openCount(rig), 0);
    CHECK(!rig.camera.isOpen());
}

TEST(lifecycle_driver_suspended_closes_an_open_session_and_stops_its_timers)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, true));
    advanceSeconds(rig, 1);
    CHECK(rig.camera.isOpen());

    rig.driver.onSnapshot(snapshotFor("suspended", "stopped", 4, std::nullopt, true));
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);

    // The acquisition watchdog armed at open would report busy here, so no report proves it is cancelled.
    advanceSeconds(rig, 10);
    CHECK_EQ(openCount(rig), 1);
    deliverFrame(rig);
    CHECK_EQ(presenceCount(rig.submitter), 0);
}

TEST(lifecycle_driver_devices_changed_after_busy_sends_camera_status_unknown_once)
{
    Rig rig;
    CameraFailure startFailure;
    startFailure.startFailed = true;
    rig.camera.setOpenFailure(startFailure);
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    CHECK(hasPresence(rig.submitter, "unavailable", "busy"));

    rig.driver.onDevicesChanged();
    CHECK_EQ(countCommands(rig.submitter, "camera_status", "\"status\":\"unknown\",\"generation\":5"), 1);

    // The status is now unknown, so a second change sends nothing new.
    rig.driver.onDevicesChanged();
    CHECK_EQ(countCommands(rig.submitter, "camera_status", "\"status\":\"unknown\",\"generation\":5"), 1);
}

TEST(lifecycle_driver_devices_changed_after_ready_sends_nothing)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);

    rig.driver.onDevicesChanged();
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
}

TEST(lifecycle_driver_shutdown_closes_the_camera_and_stops_timers)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, true));
    advanceSeconds(rig, 1);
    CHECK(rig.camera.isOpen());

    rig.driver.shutdown();
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);

    // The watchdog and the sample timer must not fire after shutdown.
    advanceSeconds(rig, 10);
    CHECK_EQ(presenceCount(rig.submitter), 0);

    // Later snapshots are ignored, so the camera is not reopened.
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 4, 1000.0, false));
    advanceSeconds(rig, 2);
    CHECK_EQ(openCount(rig), 1);
}

TEST(lifecycle_driver_busy_retry_sends_camera_status_unknown_when_the_core_delay_elapses)
{
    Rig rig;
    reportBusy(rig);
    CHECK(hasPresence(rig.submitter, "unavailable", "busy"));

    rig.driver.onSnapshot(suspendedWithRetry(5, 30000.0));
    advanceSeconds(rig, 29);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);

    advanceSeconds(rig, 1);   // 30 s after the snapshot
    CHECK_EQ(countCommands(rig.submitter, "camera_status", "\"status\":\"unknown\",\"generation\":5"), 1);

    // The retry is one-shot.
    advanceSeconds(rig, 60);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 1);
}

TEST(lifecycle_driver_repeated_snapshot_does_not_postpone_the_busy_retry)
{
    Rig rig;
    reportBusy(rig);
    rig.driver.onSnapshot(suspendedWithRetry(5, 30000.0));
    advanceSeconds(rig, 20);
    rig.driver.onSnapshot(suspendedWithRetry(5, 30000.0));   // the same generation, 20 s later

    advanceSeconds(rig, 9);   // 29 s after the first snapshot
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
    advanceSeconds(rig, 1);   // 30 s after the first snapshot
    CHECK_EQ(countCommands(rig.submitter, "camera_status", "\"status\":\"unknown\",\"generation\":5"), 1);
}

TEST(lifecycle_driver_busy_retry_is_cancelled_when_the_core_reports_no_delay)
{
    Rig rig;
    reportBusy(rig);
    rig.driver.onSnapshot(suspendedWithRetry(5, 30000.0));
    advanceSeconds(rig, 10);
    rig.driver.onSnapshot(snapshotFor("suspended", "stopped", 5, std::nullopt, false));

    advanceSeconds(rig, 30);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
}

TEST(lifecycle_driver_shutdown_cancels_the_busy_retry)
{
    Rig rig;
    reportBusy(rig);
    rig.driver.onSnapshot(suspendedWithRetry(5, 30000.0));
    advanceSeconds(rig, 10);
    rig.driver.shutdown();

    advanceSeconds(rig, 30);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
}

TEST(lifecycle_driver_new_generation_rearms_the_busy_retry_from_that_snapshot)
{
    Rig rig;
    reportBusy(rig);
    rig.driver.onSnapshot(suspendedWithRetry(5, 30000.0));
    advanceSeconds(rig, 20);
    rig.driver.onSnapshot(suspendedWithRetry(6, 30000.0));   // new generation at t+20

    advanceSeconds(rig, 10);   // t+30, when the old generation's retry would have fired
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
    advanceSeconds(rig, 20);   // t+50, 30 s after the new snapshot
    CHECK_EQ(countCommands(rig.submitter, "camera_status", "\"status\":\"unknown\",\"generation\":6"), 1);
    CHECK_EQ(countCommands(rig.submitter, "camera_status", "\"generation\":5"), 0);
}

TEST(lifecycle_core_api_steps_the_real_core)
{
    CoreLifecycleApi api;
    const std::string reconciled = api.step(
        R"({"type":"reconcile","mode":"face","capture_mode":"single_frame","generation":1,"camera_id":"cam-a","always_on":false})");
    CHECK(contains(reconciled, "\"value\":false"));
    CHECK(contains(reconciled, "\"generation\":1"));
    CHECK(contains(reconciled, "\"camera_id\":\"cam-a\""));

    const std::string callback = api.step(R"({"type":"accepts_callback","generation":1})");
    CHECK(contains(callback, "\"value\":true"));
}

TEST(lifecycle_core_api_returns_empty_text_for_a_rejected_event)
{
    CoreLifecycleApi api;
    CHECK(api.step("{\"type\":\"explode\"}").empty());
    CHECK(api.step("not json").empty());
}

// Lid closed (FR-020): the built-in camera is the only one, so the session stops and nothing is left.
TEST(lifecycle_driver_lid_closed_stops_builtin_session_and_reports_unavailable)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    CHECK(rig.camera.isOpen());

    rig.driver.setLidClosed(true);
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);

    // The next sample finds no selectable camera and reports unavailable without opening.
    advanceSeconds(rig, 1);
    CHECK(hasPresence(rig.submitter, "unavailable", "unavailable"));
    CHECK_EQ(openCount(rig), 1);
    CHECK(!rig.camera.isOpen());
}

// Lid opened again: the sample is taken at once and opens the remembered built-in camera.
TEST(lifecycle_driver_lid_opened_restarts_on_the_remembered_choice)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);

    rig.driver.setLidClosed(true);
    advanceSeconds(rig, 1);
    CHECK(hasPresence(rig.submitter, "unavailable", "unavailable"));
    CHECK_EQ(openCount(rig), 1);

    rig.driver.setLidClosed(false);
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 2);
    if (openCount(rig) == 2) {
        CHECK_EQ(rig.camera.openCalls()[1].id, std::string("cam-a"));
    }
    CHECK(rig.camera.isOpen());
}

// Lid closed with history [built-in, USB]: the session moves to the USB camera. No settings payload is sent.
TEST(lifecycle_driver_lid_closed_moves_to_the_remembered_external_camera_without_a_payload)
{
    Rig rig;
    rig.camera.setDevices({builtInCamera("cam-a"), externalCamera("cam-b")});
    Snapshot snapshot = snapshotFor("face", "single_frame", 5, 1000.0, false);
    snapshot.settings.camera_history = {"cam-a", "cam-b"};
    rig.driver.onSnapshot(snapshot);
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);
    if (openCount(rig) == 1) {
        CHECK_EQ(rig.camera.openCalls()[0].id, std::string("cam-a"));
    }

    rig.driver.setLidClosed(true);
    CHECK(!rig.camera.isOpen());
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 2);
    if (openCount(rig) == 2) {
        CHECK_EQ(rig.camera.openCalls()[1].id, std::string("cam-b"));
    }

    // The driver only submits lifecycle reports, so no update_settings or selected_camera_id goes out.
    CHECK(!anySubmittedContains(rig.submitter, "update_settings"));
    CHECK(!anySubmittedContains(rig.submitter, "selected_camera_id"));
}

// T035: the infrared sensor the snapshot names is opened, reconciled and reported as infrared.
TEST(lifecycle_driver_infrared_snapshot_opens_the_infrared_sensor_and_names_it_to_the_lifecycle)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(infraredSnapshot(5));
    CHECK_EQ(reconcileCount(rig.lifecycle, "\"sensor\":\"infrared\""), 1);
    CHECK_EQ(openCount(rig), 0);

    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);
    CHECK(openedWith(rig, 0, CameraSensor::Infrared));
    CHECK(rig.camera.isOpen());
}

TEST(lifecycle_driver_infrared_frame_reports_presence_tagged_with_the_infrared_sensor)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);
    deliverLitInfraredFrame(rig);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(contains(lastPresence(rig.submitter), "\"sensor\":\"infrared\""));
    CHECK(!rig.camera.isOpen());

    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);
    deliverLitInfraredFrame(rig);
    CHECK(hasPresence(rig.submitter, "absent", ""));
    CHECK_EQ(presenceCount(rig.submitter), 2);
    CHECK(contains(lastPresence(rig.submitter), "\"sensor\":\"infrared\""));
}

TEST(lifecycle_driver_infrared_capability_is_reported_once_per_generation_and_when_it_changes)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};

    // The partner is known: the first sample of generation 5 reports available, once.
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(infraredStatusCount(rig.submitter, "available"), 1);
    CHECK_EQ(countCommands(rig.submitter, "infrared_status"), 1);

    // Same generation and same value: nothing new is sent.
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(countCommands(rig.submitter, "infrared_status"), 1);

    // The partner goes away: the value changes, so none is sent.
    rig.camera.setDevices({externalCamera("cam-a")});
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(infraredStatusCount(rig.submitter, "none"), 1);
    CHECK_EQ(countCommands(rig.submitter, "infrared_status"), 2);

    // A new generation sends the current value again, even though it did not change.
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 6, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(countCommands(rig.submitter, "infrared_status", "\"camera_generation\":6"), 1);
    CHECK_EQ(countCommands(rig.submitter, "infrared_status"), 3);

    // The partner returns in the same generation: the change is sent.
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 6, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(infraredStatusCount(rig.submitter, "available"), 2);
    CHECK_EQ(countCommands(rig.submitter, "infrared_status"), 4);
}

TEST(lifecycle_driver_infrared_unusable_frame_reports_unusable_closes_and_skips_presence)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Unusable};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);
    rig.clock.advance(3.5);   // t=104.5, open+3.5 s: past the 3 s grace, so the unusable result is final
    deliverInfraredFrame(rig);

    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
}

// An infrared error is a non-result too: no presence, no camera status. An infrared frame never
// yields insufficient light, so an analyzer that says so is treated as an error.
TEST(lifecycle_driver_infrared_error_and_insufficient_light_report_infrared_error_without_camera_status)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Error};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);
    deliverLitInfraredFrame(rig);
    CHECK_EQ(infraredStatusCount(rig.submitter, "error"), 1);
    CHECK(!rig.camera.isOpen());

    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::InsufficientLight};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);
    deliverLitInfraredFrame(rig);
    CHECK_EQ(infraredStatusCount(rig.submitter, "error"), 2);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
    CHECK(!rig.camera.isOpen());
}

// Decision 4: no illuminated frame before the acquisition deadline is unusable, never busy.
TEST(lifecycle_driver_infrared_deadline_without_a_frame_reports_unusable_not_busy)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);   // opened at t=101
    CHECK(openedWith(rig, 0, CameraSensor::Infrared));
    advanceSeconds(rig, 4);   // t=105, inside the 5 s watchdog
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 0);
    CHECK(rig.camera.isOpen());

    advanceSeconds(rig, 1);   // t=106, the watchdog fires
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
    CHECK(!rig.camera.isOpen());
}

// The backend reports an infrared open failure through onFailure and also returns false. The driver
// acts on the callback once, so the reason is submitted once and the watchdog is cancelled.
TEST(lifecycle_driver_infrared_open_failure_reports_its_reason_once_and_no_presence_unavailable)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    CameraFailure startFailure;
    startFailure.startFailed = true;
    startFailure.sensor = CameraSensor::Infrared;
    rig.camera.setOpenFailure(startFailure);
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);

    CHECK_EQ(infraredStatusCount(rig.submitter, "busy"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
    CHECK(!rig.camera.isOpen());

    advanceSeconds(rig, 10);
    CHECK_EQ(infraredStatusCount(rig.submitter, "busy"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
}

// A sensor change is a different camera for the lifecycle: in continuous mode the session restarts on
// the new sensor through the same stop and reopen path as a camera change.
TEST(lifecycle_driver_sensor_change_in_continuous_mode_restarts_the_session_on_the_new_sensor)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "continuous_monitoring", 3, 1000.0, true));
    advanceSeconds(rig, 1);
    CHECK(openedWith(rig, 0, CameraSensor::Color));
    deliverFrame(rig);   // a color present result; the always-on session stays open
    CHECK(rig.camera.isOpen());

    Snapshot infrared = snapshotFor("face", "continuous_monitoring", 3, 1000.0, true);
    infrared.camera.sensor = CameraSensor::Infrared;
    rig.driver.onSnapshot(infrared);
    CHECK_EQ(reconcileCount(rig.lifecycle, "\"sensor\":\"infrared\""), 1);
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);

    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 2);
    CHECK(openedWith(rig, 1, CameraSensor::Infrared));
    CHECK(rig.camera.isOpen());
}

// T040: a camera without an infrared partner is only ever opened as color and reports none.
TEST(lifecycle_driver_color_only_camera_is_opened_as_color_and_reports_none_once)
{
    Rig rig;   // cam-a is built in and has no partner
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);

    CHECK_EQ(openCount(rig), 2);
    CHECK(openedWith(rig, 0, CameraSensor::Color));
    CHECK(openedWith(rig, 1, CameraSensor::Color));
    CHECK_EQ(infraredStatusCount(rig.submitter, "none"), 1);
    CHECK_EQ(countCommands(rig.submitter, "infrared_status"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 2);
    // Color messages keep their wire form: no sensor key in the reconcile events or the observations.
    CHECK_EQ(reconcileCount(rig.lifecycle, "\"sensor\""), 0);
    CHECK(!anySubmittedContains(rig.submitter, "\"sensor\""));
}

// T040: the dark-settle and light-only flows on a color-only camera are unchanged, and the none
// capability is sent once for each generation they run in.
TEST(lifecycle_driver_color_only_camera_keeps_dark_settle_and_light_only_flows)
{
    Rig rig;
    startDarkFaceSample(rig);
    advanceSeconds(rig, 5);
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(infraredStatusCount(rig.submitter, "none"), 1);

    rig.driver.onSnapshot(snapshotFor("light_only", "single_frame", 6, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);   // inside the exposure settle, so discarded
    CHECK_EQ(rig.analyzer.assessCalls, 0);
    advanceSeconds(rig, 5);
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "usable_light", ""));
    CHECK_EQ(infraredStatusCount(rig.submitter, "none"), 2);
    CHECK_EQ(openCount(rig), 2);
    CHECK(openedWith(rig, 0, CameraSensor::Color));
    CHECK(openedWith(rig, 1, CameraSensor::Color));
}

// T050: a permission failure of the infrared source is reported as permission. The next sample is the
// color fallback, and its result is an ordinary color observation with no sensor key.
TEST(lifecycle_driver_infrared_access_denied_reports_permission_then_the_color_sample_follows)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    CameraFailure denied;
    denied.hresult = 0x80070005u;
    denied.sensor = CameraSensor::Infrared;
    rig.camera.setOpenFailure(denied);
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);

    CHECK(openedWith(rig, 0, CameraSensor::Infrared));
    CHECK_EQ(infraredStatusCount(rig.submitter, "permission"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(!rig.camera.isOpen());

    // The core now asks for color. The color open succeeds, and its result is submitted with no sensor key.
    rig.camera.clearOpenFailure();
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 2);
    CHECK(openedWith(rig, 1, CameraSensor::Color));
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "absent", ""));
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(!contains(lastPresence(rig.submitter), "\"sensor\""));
    CHECK_EQ(infraredStatusCount(rig.submitter, "available"), 1);
}

TEST(lifecycle_driver_infrared_busy_hresult_reports_busy_without_camera_status)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    CameraFailure busy;
    busy.hresult = 0xC00D3704u;
    busy.sensor = CameraSensor::Infrared;
    rig.camera.setOpenFailure(busy);
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);

    CHECK_EQ(infraredStatusCount(rig.submitter, "busy"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
    CHECK(!rig.camera.isOpen());

    // The camera status is untouched, so a device change does not resend unknown.
    rig.driver.onDevicesChanged();
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
}

TEST(lifecycle_driver_infrared_not_shareable_source_reports_unsupported)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    CameraFailure notShareable;
    notShareable.notShareable = true;
    notShareable.sensor = CameraSensor::Infrared;
    rig.camera.setOpenFailure(notShareable);
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);

    CHECK_EQ(infraredStatusCount(rig.submitter, "unsupported"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(!rig.camera.isOpen());
}

// Warm-up: on the owner's camera the first infrared frame after open is dark, because the illuminator
// is not lit yet. A frame inside the warm-up window is dropped before the lifecycle sees it, so it is
// neither analysed nor reported, and the acquisition deadline keeps running.
TEST(lifecycle_driver_infrared_frame_inside_the_warmup_is_not_analysed_or_submitted)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Unusable};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);   // opened at t=101
    CHECK(openedWith(rig, 0, CameraSensor::Infrared));

    rig.clock.advance(0.05);  // the dark first frame, 50 ms after the open
    deliverInfraredFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 0);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 0);
    CHECK_EQ(infraredStatusCount(rig.submitter, "error"), 0);
    // The lifecycle was not told about the frame: no acquired_frame and no frame event.
    CHECK_EQ(eventCount(rig.lifecycle, "\"type\":\"acquired_frame\""), 0);
    CHECK_EQ(eventCount(rig.lifecycle, "\"type\":\"frame\""), 0);
    CHECK(rig.camera.isOpen());

    // The watchdog still fires 5 s after the open: no lit frame arrived, so the result is unusable.
    advanceSeconds(rig, 5);
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(!rig.camera.isOpen());
}

TEST(lifecycle_driver_infrared_frame_1_1_seconds_after_open_is_analysed_as_presence)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);   // opened at t=101

    rig.clock.advance(0.05);
    deliverInfraredFrame(rig);   // the dark warm-up frame, dropped
    rig.clock.advance(1.05);     // t=102.1, 1.1 s after the open
    deliverInfraredFrame(rig);

    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK_EQ(presenceCount(rig.submitter), 1);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(contains(lastPresence(rig.submitter), "\"sensor\":\"infrared\""));
    CHECK(!rig.camera.isOpen());
}

// Color has no warm-up: the first frame after the open is analysed at once.
TEST(lifecycle_driver_color_first_frame_is_analysed_immediately_after_open)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);   // opened at t=101

    rig.clock.advance(0.05);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK_EQ(eventCount(rig.lifecycle, "\"type\":\"acquired_frame\""), 1);
    CHECK(!rig.camera.isOpen());
}

// F-A03: an infrared snapshot on a camera without an infrared partner opens the camera on color. The capability
// is reported as none, and no unsupported status is sent for the missing source.
TEST(lifecycle_driver_infrared_snapshot_without_a_partner_opens_color_and_reports_none)
{
    Rig rig;   // cam-a is built in and has no infrared partner
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);
    CHECK_EQ(openCount(rig), 1);
    CHECK(openedWith(rig, 0, CameraSensor::Color));
    CHECK_EQ(infraredStatusCount(rig.submitter, "none"), 1);
    CHECK_EQ(infraredStatusCount(rig.submitter, "unsupported"), 0);

    // The color frame is an ordinary color observation with no sensor key.
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "absent", ""));
    CHECK(!anySubmittedContains(rig.submitter, "\"sensor\""));
}

// F-A01: the core flips the sensor to infrared while the color session is still opening. The color session is
// closed and the next sample is due at once, not after the 1000 ms the snapshot names.
TEST(lifecycle_driver_sensor_change_before_the_first_color_frame_restarts_at_once_on_infrared)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);   // the color session opens at t=101; its first frame has not arrived
    CHECK_EQ(openCount(rig), 1);
    CHECK(openedWith(rig, 0, CameraSensor::Color));
    CHECK_EQ(infraredStatusCount(rig.submitter, "available"), 1);

    rig.driver.onSnapshot(infraredSnapshot(5));
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);
    CHECK_EQ(openCount(rig), 1);

    // No time passes: a zero-delay sample is already due.
    rig.scheduler.advance(std::chrono::milliseconds(0));
    CHECK_EQ(openCount(rig), 2);
    CHECK(openedWith(rig, 1, CameraSensor::Infrared));
    CHECK(rig.camera.isOpen());
    CHECK_EQ(reconcileCount(rig.lifecycle, "\"sensor\":\"infrared\""), 1);
    // The capability was already reported for this generation, so the restart sends nothing new.
    CHECK_EQ(infraredStatusCount(rig.submitter, "available"), 1);
}

// F-A01: after an infrared restart back to color, a color frame stamped before the restarted sample started belongs
// to the stopped session and is not analysed. Color has no warm-up, so the sample-start check is the guard here.
TEST(lifecycle_driver_color_frame_stamped_before_the_restarted_sample_is_ignored)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);   // the infrared session opens at t=101
    CHECK(openedWith(rig, 0, CameraSensor::Infrared));

    // The core flips back to color; the restarted color sample starts at t=101.
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    rig.scheduler.advance(std::chrono::milliseconds(0));
    CHECK(openedWith(rig, 1, CameraSensor::Color));

    rig.camera.emitFrame(640, 480, 0x80, 100.5);   // stamped at t=100.5, before the restarted sample
    CHECK_EQ(rig.analyzer.detectCalls, 0);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(rig.camera.isOpen());
}

// F-A02: an unusable infrared frame inside the 3 s grace is ignored. Nothing is submitted, the session stays open,
// and the next usable frame is analysed as usual.
TEST(lifecycle_driver_infrared_unusable_inside_the_grace_is_ignored_and_a_usable_frame_follows)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Unusable};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);   // opened at t=101

    rig.clock.advance(0.9);   // t=101.9, inside the grace
    deliverInfraredFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 0);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    // Only the capability report sent at the open is on the wire.
    CHECK_EQ(countCommands(rig.submitter, "infrared_status"), 1);
    CHECK(rig.camera.isOpen());

    rig.clock.advance(0.3);   // t=102.2, a usable frame
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    deliverInfraredFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 2);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(contains(lastPresence(rig.submitter), "\"sensor\":\"infrared\""));
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 0);
    CHECK(!rig.camera.isOpen());
}

// F-A02: an unusable infrared frame after the grace is final: it reports unusable and closes the session.
TEST(lifecycle_driver_infrared_unusable_after_the_grace_reports_unusable_and_closes)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Unusable};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);   // opened at t=101

    rig.clock.advance(0.9);   // t=101.9, inside the grace: ignored
    deliverInfraredFrame(rig);
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 0);

    rig.clock.advance(2.6);   // t=104.5, open+3.5 s: past the grace
    deliverInfraredFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 2);
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
    CHECK(!rig.camera.isOpen());
    CHECK_EQ(rig.camera.counters().close, 1);
}

// F-A02: an ignored unusable frame re-arms the acquisition window from the open time, so a session that never gets
// a usable frame still ends with infrared_status unusable at open + 5 s.
TEST(lifecycle_driver_infrared_unusable_inside_the_grace_still_ends_the_session_at_open_plus_5_seconds)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Unusable};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);   // opened at t=101; the scheduler is at 1000 ms

    rig.clock.advance(0.9);   // t=101.9, ignored; the watchdog is re-armed to fire at t=106 (scheduler 5100 ms)
    deliverInfraredFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);

    // open + 4.9 s: still open.
    rig.clock.advance(4.0);   // t=105.9
    rig.scheduler.advance(std::chrono::milliseconds(4000));
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 0);
    CHECK(rig.camera.isOpen());

    // open + 5 s: the watchdog fires and the result is unusable.
    rig.clock.advance(0.1);   // t=106.0
    rig.scheduler.advance(std::chrono::milliseconds(100));
    CHECK_EQ(infraredStatusCount(rig.submitter, "unusable"), 1);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK_EQ(countCommands(rig.submitter, "camera_status"), 0);
    CHECK(!rig.camera.isOpen());
}

// F-B12: an infrared frame 0.79 s after the open is still inside the warm-up window and is discarded.
TEST(lifecycle_driver_infrared_frame_at_0_79_seconds_after_open_is_discarded)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);   // opened at t=101

    rig.clock.advance(0.79);
    deliverInfraredFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 0);
    CHECK_EQ(eventCount(rig.lifecycle, "\"type\":\"frame\""), 0);
    CHECK_EQ(presenceCount(rig.submitter), 0);
    CHECK(rig.camera.isOpen());
}

// F-B12: an infrared frame 0.81 s after the open is past the warm-up window and is analysed.
TEST(lifecycle_driver_infrared_frame_at_0_81_seconds_after_open_is_analysed)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);   // opened at t=101

    rig.clock.advance(0.81);
    deliverInfraredFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(!rig.camera.isOpen());
}

// The minimum confidence is the snapshot's face_confidence_percent over 100. 25 and 75 are exact in float.
TEST(lifecycle_driver_color_frame_passes_the_snapshot_minimum_to_the_analyzer)
{
    Rig rig;
    Snapshot snapshot = snapshotFor("face", "single_frame", 5, 1000.0, false);
    snapshot.settings.face_confidence_percent = 25.0;
    rig.driver.onSnapshot(snapshot);
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK(rig.analyzer.minConfidences.size() == 1 && rig.analyzer.minConfidences[0] == 0.25f);
}

TEST(lifecycle_driver_infrared_frame_passes_the_snapshot_minimum_to_the_analyzer)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent};
    Snapshot snapshot = infraredSnapshot(5);
    snapshot.settings.face_confidence_percent = 75.0;
    rig.driver.onSnapshot(snapshot);
    advanceSeconds(rig, 1);
    deliverLitInfraredFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 1);
    CHECK(rig.analyzer.minConfidences.size() == 1 && rig.analyzer.minConfidences[0] == 0.75f);
}

// An infrared presence result carries the analyzer's confidence, and the observation names the infrared sensor.
TEST(lifecycle_driver_infrared_presence_reports_confidence_with_the_sensor)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present, 0.75f};
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);
    deliverLitInfraredFrame(rig);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(contains(lastPresence(rig.submitter), "\"sensor\":\"infrared\""));
    CHECK(contains(lastPresence(rig.submitter), "\"confidence\":0.75"));
}

// A new minimum applies to the next frame of an open session, and the camera is neither closed nor reopened.
TEST(lifecycle_driver_changed_minimum_applies_to_the_next_frame_without_reopening_the_camera)
{
    Rig rig;
    Snapshot first = snapshotFor("face", "continuous_monitoring", 3, 1000.0, true);
    first.settings.face_confidence_percent = 25.0;
    rig.driver.onSnapshot(first);
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK(rig.analyzer.minConfidences.size() == 1 && rig.analyzer.minConfidences[0] == 0.25f);

    // Same generation and policy, so the session stays open and the next check uses the new minimum.
    // The core keeps the generation when only the minimum changes; the core test
    // face_confidence_change_keeps_generation_and_reading guarantees that this snapshot may keep generation 3.
    Snapshot second = snapshotFor("face", "continuous_monitoring", 3, 1000.0, true);
    second.settings.face_confidence_percent = 75.0;
    rig.driver.onSnapshot(second);
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK_EQ(rig.analyzer.detectCalls, 2);
    CHECK(rig.analyzer.minConfidences.size() == 2 && rig.analyzer.minConfidences[1] == 0.75f);
    CHECK_EQ(openCount(rig), 1);
    CHECK_EQ(rig.camera.counters().close, 0);
    CHECK(rig.camera.isOpen());
}

// Without a value in the snapshot the minimum is the 50 percent default, which is 0.5.
TEST(lifecycle_driver_minimum_is_half_when_the_snapshot_sets_no_value)
{
    Rig rig;
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK(rig.analyzer.minConfidences.size() == 1 && rig.analyzer.minConfidences[0] == 0.5f);
}

// The analyzer's confidence is reported with present and absent results.
TEST(lifecycle_driver_confidence_is_reported_with_present_and_absent)
{
    Rig rig;
    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Present, 0.75f};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "present", ""));
    CHECK(contains(lastPresence(rig.submitter), "\"confidence\":0.75"));

    rig.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Absent, 0.25f};
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 6, 1000.0, false));
    advanceSeconds(rig, 1);
    deliverFrame(rig);
    CHECK(hasPresence(rig.submitter, "absent", ""));
    CHECK(contains(lastPresence(rig.submitter), "\"confidence\":0.25"));
}

// Insufficient light and errors carry no confidence, even when the analyzer sets one.
TEST(lifecycle_driver_confidence_is_not_reported_for_insufficient_light_or_errors)
{
    Rig dark;
    dark.analyzer.detectResult = FrameAnalysis{AnalysisStatus::InsufficientLight, 0.75f};
    dark.driver.onSnapshot(snapshotFor("face", "continuous_return", 9, 1000.0, false));
    advanceSeconds(dark, 1);
    deliverFrame(dark);
    CHECK(hasPresence(dark.submitter, "insufficient_light", ""));
    CHECK(!contains(lastPresence(dark.submitter), "\"confidence\""));

    Rig failed;
    failed.analyzer.detectResult = FrameAnalysis{AnalysisStatus::Error, 0.75f};
    failed.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(failed, 1);
    deliverFrame(failed);
    CHECK(hasPresence(failed.submitter, "unavailable", "error"));
    CHECK(!contains(lastPresence(failed.submitter), "\"confidence\""));
}

// A close that overtakes an open leaves the camera closed. The open is held in its hook while a snapshot turns the
// camera off, so the close runs before the open marks the camera open. The camera must still end closed.
TEST(lifecycle_driver_close_that_overtakes_an_open_leaves_the_camera_closed)
{
    Rig rig;
    rig.camera.setOpenHook([&rig] {
        rig.driver.onSnapshot(snapshotFor("disabled", "stopped", 6, std::nullopt, false));
    });
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);

    CHECK_EQ(openCount(rig), 1);
    CHECK(!rig.camera.isOpen());
}

// Two opens never run at once. The color open is held in its hook while the core flips the sensor to infrared. The
// driver closes the color session and makes the infrared sample due at once. That sample runs on a second thread, so
// its open reaches the camera while the color open is still starting. Only one stream may be open at the end.
TEST(lifecycle_driver_never_opens_two_streams_at_once)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    std::thread second;
    rig.camera.setOpenHook([&rig, &second] {
        rig.driver.onSnapshot(infraredSnapshot(5));
        // The infrared sample is the only timer due now. Taking it out means this thread's advance does not run it
        // again after the hook returns. The second thread uses the scheduler only before the first wait below ends.
        const std::vector<std::function<void()>> due = rig.scheduler.takeDueCallbacks();
        const int scheduledBefore = rig.scheduler.scheduledCount();
        second = std::thread([due] {
            for (const std::function<void()>& fn : due) {
                fn();
            }
        });
        // The second thread arms its capture watchdog just before it opens, and leaves the scheduler alone after that.
        waitFor([&] { return rig.scheduler.scheduledCount() > scheduledBefore; }, std::chrono::seconds(10));
        // Opens that were not serialized would start now and overlap this one.
        waitFor([&] { return rig.camera.maxConcurrentOpens() > 1; }, std::chrono::milliseconds(100));
    });
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    if (second.joinable()) {
        second.join();
    }

    CHECK_EQ(rig.camera.maxConcurrentOpens(), 1);
    CHECK_EQ(openCount(rig), 2);
    CHECK(openedWith(rig, 0, CameraSensor::Color));
    CHECK(openedWith(rig, 1, CameraSensor::Infrared));
    CHECK(rig.camera.isOpen());
    CHECK(rig.camera.activeSensor() == CameraSensor::Infrared);
}

// A close decided before a newer open, and run after it, is skipped: that open already ended the older session.
TEST(lifecycle_driver_skips_a_close_that_a_newer_open_has_passed)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    // The sensor flip stops the color session and makes the infrared sample due. The sample runs while the stop
    // is still cancelling its timers, so its open passes the close.
    rig.scheduler.setCancelHook([&rig] {
        for (const std::function<void()>& fn : rig.scheduler.takeDueCallbacks()) {
            fn();
        }
    });
    rig.driver.onSnapshot(infraredSnapshot(5));

    CHECK_EQ(openCount(rig), 2);
    CHECK_EQ(rig.camera.counters().close, 0);
    CHECK(rig.camera.isOpen());
    CHECK(rig.camera.activeSensor() == CameraSensor::Infrared);
}

// A close that was already under way when a newer open started can end that newer stream. The driver notices and
// takes the sample again.
TEST(lifecycle_driver_restarts_a_session_that_a_late_close_ended)
{
    Rig rig;
    rig.camera.setDevices({pairedCamera("cam-a")});
    rig.driver.onSnapshot(snapshotFor("face", "single_frame", 5, 1000.0, false));
    advanceSeconds(rig, 1);
    rig.camera.setCloseHook([&rig] {
        for (const std::function<void()>& fn : rig.scheduler.takeDueCallbacks()) {
            fn();
        }
    });
    rig.driver.onSnapshot(infraredSnapshot(5));
    advanceSeconds(rig, 1);

    CHECK_EQ(openCount(rig), 3);
    CHECK(rig.camera.isOpen());
    CHECK(rig.camera.activeSensor() == CameraSensor::Infrared);
}
