#include "pch.h"

#include "InfraredProbeRunner.h"

#include "Platform/CameraFormatSelection.h"
#include "Platform/CameraSelection.h"
#include "Platform/CameraStatus.h"
#include "Platform/ICameraBackend.h"
#include "Platform/InferenceHost.h"
#include "Platform/InfraredProbe.h"
#include "Platform/MediaCaptureBackend.h"
#include "Platform/SystemClock.h"

#include <telaviva_inference.h>

#include <winrt/Windows.Foundation.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace telaviva::host {

namespace {

using Clock = std::chrono::steady_clock;
using telaviva::camera_format_detail::equalsIgnoreAsciiCase;

// Model and runtime as the app ships them next to the executable (AppController.cpp).
constexpr wchar_t kFaceModelFile[] = L"face_detection_retinaface_mb025.onnx";
// The probe runs on CPU. This is the provider and device index InferenceHost uses for its CPU session.
constexpr uint32_t kCpuDeviceIndex = 0;
// The production usability gate for Gray8 frames (IR_MIN_MEAN and IR_MAX_SATURATED_FRACTION in the inference crate).
constexpr double kIrMinMean = 12.0;
constexpr double kIrMaxSaturatedFraction = 0.30;

// Full path of this executable, grown until it fits (AppController.cpp).
std::wstring executablePathText()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return {};
        }
        if (static_cast<std::size_t>(length) < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

bool isRegularFile(const std::filesystem::path& path)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

std::string toUtf8(std::wstring_view text)
{
    if (text.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::string yesNo(bool value)
{
    return value ? "yes" : "no";
}

// The text itself, or "none" for an empty value.
std::string orNone(const std::string& text)
{
    return text.empty() ? std::string("none") : text;
}

std::string fixed(double value, int digits)
{
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.*f", digits, value);
    return buffer;
}

std::string hexHresult(uint32_t value)
{
    char buffer[16];
    std::snprintf(buffer, sizeof buffer, "0x%08X", static_cast<unsigned int>(value));
    return buffer;
}

double millisecondsSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

const char* preprocessingName(ProbePreprocessing preprocessing)
{
    return preprocessing == ProbePreprocessing::Stretch ? "stretch" : "replicate";
}

// Owns the report file. Each call writes UTF-8 straight to the file, so a run that is stopped keeps the lines already
// written. The frame callback and the main thread both write, so the writes are serialised.
class ReportFile {
public:
    explicit ReportFile(HANDLE file) : file_(file) {}
    ~ReportFile()
    {
        CloseHandle(file_);
    }

    ReportFile(const ReportFile&) = delete;
    ReportFile& operator=(const ReportFile&) = delete;

    // Writes data as it is.
    void raw(const std::string& data)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        DWORD written = 0;
        const DWORD expected = static_cast<DWORD>(data.size());
        const BOOL ok = WriteFile(file_, data.data(), expected, &written, nullptr);
        if (!ok || written != expected) {
            ok_ = false;
        }
    }

    // Writes content and a newline.
    void line(const std::string& content)
    {
        raw(content + "\n");
    }

    bool ok() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return ok_;
    }

private:
    HANDLE file_;
    mutable std::mutex mutex_;
    bool ok_ = true;
};

// Index of the group whose color source has the id, or kNoCameraGroup.
std::size_t colorGroupOf(const std::vector<CameraGroupRecord>& groups, const std::string& colorDeviceId)
{
    for (std::size_t i = 0; i < groups.size(); ++i) {
        for (const CameraSourceRecord& source : groups[i].sources) {
            if (source.kind == CameraSourceKind::Color && !source.deviceId.empty() &&
                equalsIgnoreAsciiCase(source.deviceId, colorDeviceId)) {
                return i;
            }
        }
    }
    return kNoCameraGroup;
}

const char* kindName(CameraSourceKind kind)
{
    switch (kind) {
    case CameraSourceKind::Color:
        return "color";
    case CameraSourceKind::Infrared:
        return "infrared";
    case CameraSourceKind::Other:
        return "other";
    }
    return "other";
}

void writeFrameSources(ReportFile& report, const std::vector<CameraGroupRecord>& records, std::size_t referenceGroup)
{
    report.line("frame source groups: " + std::to_string(records.size()) +
                " (sameGroupAsReference: the group of the reference color camera, which is the first color camera with "
                "an infrared partner, or else the first color camera)");
    for (std::size_t i = 0; i < records.size(); ++i) {
        const CameraGroupRecord& record = records[i];
        report.line("group " + std::to_string(i) + " name=" + toUtf8(record.name) +
                    " id=" + record.id + " sources=" + std::to_string(record.sources.size()));
        for (const CameraSourceRecord& source : record.sources) {
            report.line("  source kind=" + std::string(kindName(source.kind)) + " shareable=" + yesNo(source.shareable) +
                        " panel=" + orNone(source.panel) + " builtIn=" + yesNo(source.builtIn) +
                        " container=" + orNone(source.containerId) + " device=" + orNone(source.deviceId) +
                        " sameGroupAsReference=" + yesNo(i == referenceGroup));
        }
    }
}

void writePairing(ReportFile& report, const std::vector<telaviva::CameraInfo>& cameras,
                  const std::vector<CameraGroupRecord>& records)
{
    report.line("pairing, one line per color camera listed by enumerate:");
    bool anyColor = false;
    for (const telaviva::CameraInfo& camera : cameras) {
        if (camera.infrared) {
            continue;
        }
        anyColor = true;
        const InfraredPairing pairing = explainInfraredPartner(records, camera.id);
        report.line("color id=" + camera.id + " name=" + toUtf8(camera.name) +
                    " hasInfraredPartner=" + yesNo(camera.hasInfraredPartner) +
                    " partner=" + (pairing.partner ? orNone(pairing.partner->sourceDeviceId) : std::string("none")) +
                    " reason=" + pairing.reason);
    }
    if (!anyColor) {
        report.line("no color camera listed");
    }
}

// The face detector the app builds (AppController.cpp), created on the CPU provider.
struct DetectorSetup {
    DetectorSetup()
    {
        const std::filesystem::path exeDir = std::filesystem::path(executablePathText()).parent_path();
        runtimePath = exeDir / L"onnxruntime.dll";
        modelPath = exeDir / L"models" / kFaceModelFile;
        handle = api.create(runtimePath.wstring(), modelPath.wstring(), TV_INFERENCE_PROVIDER_CPU, kCpuDeviceIndex);
    }

    ~DetectorSetup()
    {
        if (handle != nullptr) {
            api.destroy(handle);
        }
    }

    DetectorSetup(const DetectorSetup&) = delete;
    DetectorSetup& operator=(const DetectorSetup&) = delete;

    TvInferenceApi api;
    std::filesystem::path runtimePath;
    std::filesystem::path modelPath;
    void* handle = nullptr;
};

// The layout the detector reads: stride at least the width, and stride * height bytes present.
bool frameFits(const telaviva::CameraFrame& frame)
{
    if (frame.width <= 0 || frame.height <= 0 || frame.stride < frame.width) {
        return false;
    }
    const std::size_t needed = static_cast<std::size_t>(frame.stride) * static_cast<std::size_t>(frame.height);
    return frame.pixels.size() >= needed;
}

std::string describeFailure(const telaviva::CameraFailure& failure)
{
    const telaviva::InfraredStatus status = telaviva::classifyInfraredFailure(failure);
    return "hresult=" + hexHresult(failure.hresult) +
           " sensor=" + (failure.sensor == telaviva::CameraSensor::Infrared ? "infrared" : "color") +
           " devicePresent=" + yesNo(failure.devicePresent) +
           " deadlineExceeded=" + yesNo(failure.deadlineExceeded) +
           " startFailed=" + yesNo(failure.startFailed) +
           " conversionFailed=" + yesNo(failure.conversionFailed) +
           " inferenceFailed=" + yesNo(failure.inferenceFailed) +
           " notShareable=" + yesNo(failure.notShareable) +
           " noPartner=" + yesNo(failure.noPartner) +
           " noIlluminatedFrame=" + yesNo(failure.noIlluminatedFrame) +
           " classifiedInfraredStatus=" + telaviva::infraredStatusName(status);
}

// Receives the probe's frames and failures. Each frame is analysed in memory under mutex_, so the report lines and the
// summary stay in order. Pixel data is never written anywhere.
class ProbeSink final : public telaviva::ICameraBackendCallbacks {
public:
    ProbeSink(ReportFile& report, void* detector, ProbePreprocessing preprocessing)
        : report_(report), detector_(detector), preprocessing_(preprocessing), started_(Clock::now())
    {
    }

    void onFrame(const telaviva::CameraFrame& frame) override;
    void onFailure(const telaviva::CameraFailure& failure) override;
    void onDevicesChanged() override;

    // Called once open() has succeeded. Failures and device changes are reported from then on, and t_ms counts from here.
    void beginRun()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        reporting_ = true;
        started_ = Clock::now();
    }

    // The last failure the backend reported, which is the open failure when open() returned false.
    std::optional<telaviva::CameraFailure> lastFailure() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return lastFailure_;
    }

    std::size_t framesReceived() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return frames_;
    }

    telaviva::ProbeSummary summary() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return summary_;
    }

private:
    // The result of one detector call, for the report line.
    struct Detection {
        telaviva::ProbeStatus status = telaviva::ProbeStatus::Error;
        std::string name = "ERROR";
        std::string confidence = "n/a";
        double latencyMs = 0.0;
    };

    // Requires mutex_. Runs the detector on the frame, or on its stretched copy for the Stretch preprocessing.
    Detection detect(const telaviva::CameraFrame& frame);

    ReportFile& report_;
    void* detector_;
    ProbePreprocessing preprocessing_;
    Clock::time_point started_;
    mutable std::mutex mutex_;
    bool reporting_ = false;
    std::optional<telaviva::CameraFailure> lastFailure_;
    std::size_t frames_ = 0;
    telaviva::ProbeSummary summary_;
};

void ProbeSink::onFrame(const telaviva::CameraFrame& frame)
{
    std::lock_guard<std::mutex> lock(mutex_);
    ++frames_;
    const std::string prefix = "frame=" + std::to_string(frames_) + " t_ms=" + fixed(millisecondsSince(started_), 0) +
                               " size=" + std::to_string(frame.width) + "x" + std::to_string(frame.height) +
                               " stride=" + std::to_string(frame.stride);

    if (frame.layout != telaviva::PixelLayout::Gray8) {
        summary_.add(telaviva::ProbeStatus::Error);
        report_.line(prefix + " layout=not-gray8 status=ERROR detector=skipped");
        return;
    }
    if (!frameFits(frame)) {
        summary_.add(telaviva::ProbeStatus::Error);
        report_.line(prefix + " status=ERROR invalid-frame-layout detector=skipped");
        return;
    }

    // The usability figures describe the frame as the camera delivered it, before any preprocessing.
    const double mean = telaviva::meanOf(frame.pixels, frame.width, frame.height, frame.stride);
    const double saturated = telaviva::saturatedFraction(frame.pixels, frame.width, frame.height, frame.stride);
    const bool usable = mean >= kIrMinMean && saturated <= kIrMaxSaturatedFraction;

    const Detection detection = detect(frame);
    summary_.add(detection.status);
    report_.line(prefix + " mean=" + fixed(mean, 2) + " saturated=" + fixed(saturated, 4) +
                 " usable=" + yesNo(usable) + " preprocessing=" + preprocessingName(preprocessing_) +
                 " status=" + detection.name + " confidence=" + detection.confidence +
                 " detect_ms=" + fixed(detection.latencyMs, 1));
}

ProbeSink::Detection ProbeSink::detect(const telaviva::CameraFrame& frame)
{
    Detection detection;
    if (detector_ == nullptr) {
        detection.name = "ERROR(no detector)";
        return detection;
    }

    // Stretch hands the detector a tight copy of the visible pixels. Replicate passes the frame as it is.
    std::vector<uint8_t> stretched;
    const uint8_t* bytes = frame.pixels.data();
    std::size_t length = static_cast<std::size_t>(frame.stride) * static_cast<std::size_t>(frame.height);
    int stride = frame.stride;
    if (preprocessing_ == ProbePreprocessing::Stretch) {
        stretched = telaviva::percentileStretch(frame.pixels, frame.width, frame.height, frame.stride);
        bytes = stretched.data();
        length = stretched.size();
        stride = frame.width;
    }

    // The raw C ABI, so the confidence in TvInferenceResult is kept. TvInferenceApi drops it.
    TvInferenceResult result{};
    const Clock::time_point started = Clock::now();
    const int32_t code = tv_inference_detect_gray8(static_cast<TvInferenceHandle*>(detector_), bytes, length,
                                                   static_cast<uint32_t>(frame.width),
                                                   static_cast<uint32_t>(frame.height), static_cast<size_t>(stride),
                                                   &result);
    detection.latencyMs = millisecondsSince(started);

    if (code == TV_INFERENCE_ABSENT || code == TV_INFERENCE_PRESENT) {
        const bool present = code == TV_INFERENCE_PRESENT;
        detection.status = present ? telaviva::ProbeStatus::Present : telaviva::ProbeStatus::Absent;
        detection.name = present ? "PRESENT" : "ABSENT";
        detection.confidence = fixed(result.confidence, 4);
    } else if (code == TV_INFERENCE_UNUSABLE) {
        detection.status = telaviva::ProbeStatus::Unusable;
        detection.name = "UNUSABLE";
    } else {
        detection.name = "ERROR(" + std::to_string(code) + ")";
    }
    return detection;
}

void ProbeSink::onFailure(const telaviva::CameraFailure& failure)
{
    std::lock_guard<std::mutex> lock(mutex_);
    lastFailure_ = failure;
    if (reporting_) {
        report_.line("failure during run: " + describeFailure(failure));
    }
}

void ProbeSink::onDevicesChanged()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (reporting_) {
        report_.line("devices changed during run");
    }
}

// Sleeps on the steady clock until the duration has passed. Frames keep arriving on the backend's own thread.
void waitFor(int seconds)
{
    const Clock::time_point deadline = Clock::now() + std::chrono::seconds(seconds);
    while (Clock::now() < deadline) {
        std::this_thread::sleep_until(deadline);
    }
}

// The probe body. Returns 0 when every line was written, 4 when a write failed.
int probe(ReportFile& report, int seconds, ProbePreprocessing preprocessing)
{
    report.line("telaviva infrared probe. Diagnostic only: prints numbers, never frames or pixel data, no upload, "
                "never drives the illuminator.");
    report.line("seconds=" + std::to_string(seconds) + " preprocessing=" + preprocessingName(preprocessing) +
                " sampling=about 1 per second, detector on CPU");

    // The detector is created first, so a missing runtime or model shows at the top of the report.
    DetectorSetup detector;
    report.line("detector: runtime=" + toUtf8(detector.runtimePath.wstring()) +
                " exists=" + yesNo(isRegularFile(detector.runtimePath)) +
                " model=" + toUtf8(detector.modelPath.wstring()) +
                " exists=" + yesNo(isRegularFile(detector.modelPath)) +
                " provider=cpu create=" + (detector.handle != nullptr ? "ok" : "failed"));

    // Declared in this order, so the backend is destroyed first and the sink and detector outlive its callbacks.
    ProbeSink sink(report, detector.handle, preprocessing);
    telaviva::SystemClock clock;
    telaviva::MediaCaptureBackend backend(clock);

    // The group records and the camera list come from the backend, so the report shows what production uses.
    const std::vector<CameraGroupRecord> records = backend.groupRecords();
    const std::vector<telaviva::CameraInfo> cameras = backend.enumerate();

    // The camera the probe opens is the first color camera with an infrared partner.
    const telaviva::CameraInfo* partnered = nullptr;
    const telaviva::CameraInfo* firstColor = nullptr;
    for (const telaviva::CameraInfo& camera : cameras) {
        if (camera.infrared) {
            continue;
        }
        if (firstColor == nullptr) {
            firstColor = &camera;
        }
        if (partnered == nullptr && camera.hasInfraredPartner) {
            partnered = &camera;
        }
    }
    const telaviva::CameraInfo* reference = partnered != nullptr ? partnered : firstColor;
    const std::size_t referenceGroup = reference != nullptr ? colorGroupOf(records, reference->id) : kNoCameraGroup;

    writeFrameSources(report, records, referenceGroup);
    writePairing(report, cameras, records);
    report.line("infrared formats of the partner: not exposed by MediaCaptureBackend, so not listed; the delivered "
                "size is in each frame line");

    if (partnered == nullptr) {
        report.line("open: skipped, no color camera has an infrared partner");
    } else {
        report.line("open: cameraId=" + partnered->id + " sensor=infrared targetFps=1.0");
        const bool opened = backend.open(partnered->id, 1.0, telaviva::CameraSensor::Infrared, sink);
        if (!opened) {
            const std::optional<telaviva::CameraFailure> failure = sink.lastFailure();
            report.line("open: FAILED " + (failure ? describeFailure(*failure) : std::string("no failure reported")));
        } else {
            sink.beginRun();
            report.line("open: ok");
            waitFor(seconds);
            backend.close();
        }
    }

    report.line("frames received: " + std::to_string(sink.framesReceived()) +
                " (the backend drops unilluminated frames before the probe, so their count is not reported)");
    report.line("summary:");
    report.raw(sink.summary().toText());
    report.line("probe finished; no frame or pixel data was written");
    return report.ok() ? 0 : 4;
}

}  // namespace

int runProbeInfrared(const std::wstring& outFile, int seconds, ProbePreprocessing preprocessing)
{
    const HANDLE file = CreateFileW(outFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                    nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return 4;
    }
    ReportFile report(file);
    try {
        return probe(report, seconds, preprocessing);
    } catch (const winrt::hresult_error& error) {
        report.line("exception: winrt hresult=" + hexHresult(static_cast<uint32_t>(error.code())) +
                    " message=" + winrt::to_string(error.message()));
    } catch (const std::exception& error) {
        report.line(std::string("exception: ") + error.what());
    } catch (...) {
        report.line("exception: unknown");
    }
    return 5;
}

}  // namespace telaviva::host
