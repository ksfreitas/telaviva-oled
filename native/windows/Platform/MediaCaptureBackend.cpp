#include "MediaCaptureBackend.h"

#include "CameraFormatSelection.h"
#include "CameraStatus.h"
#include "GrayConversion.h"

#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Capture.h>
#include <winrt/Windows.Media.Capture.Frames.h>
#include <winrt/Windows.Media.MediaProperties.h>
#include <winrt/Windows.Storage.Streams.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace WDE = winrt::Windows::Devices::Enumeration;
namespace WGI = winrt::Windows::Graphics::Imaging;
namespace WMC = winrt::Windows::Media::Capture;
namespace WMCF = winrt::Windows::Media::Capture::Frames;
namespace WMP = winrt::Windows::Media::MediaProperties;
namespace WSS = winrt::Windows::Storage::Streams;

namespace telaviva {

namespace {

// Runs cleanup when the scope ends, including when a WinRT call throws.
template <typename Fn>
struct ScopeExit {
    Fn fn;
    ~ScopeExit() { fn(); }
};

// True while this thread runs a callback under deliveryMutex. close() checks it so that
// it never waits for StopAsync from inside FrameArrived.
thread_local bool tInDelivery = false;

// Sets tInDelivery for one callback and restores the previous value, even if the callback throws.
struct DeliveryFlagScope {
    DeliveryFlagScope() : previous(tInDelivery) { tInDelivery = true; }
    ~DeliveryFlagScope() { tInDelivery = previous; }
    DeliveryFlagScope(const DeliveryFlagScope&) = delete;
    DeliveryFlagScope& operator=(const DeliveryFlagScope&) = delete;

    bool previous;
};

// Shared with the WinRT event handlers. Handlers hold weak_ptr and lock it per event,
// so a late event after close() finds no session and does nothing.
struct Session {
    Session(const IClock& clockRef, ICameraBackendCallbacks& callbacksRef, double fps, std::string id,
            CameraSensor sensorKind)
        : clock(clockRef), callbacks(callbacksRef), targetFps(fps), cameraId(std::move(id)), sensor(sensorKind)
    {
    }

    const IClock& clock;
    ICameraBackendCallbacks& callbacks;
    const double targetFps;
    const std::string cameraId;
    const CameraSensor sensor;  // the sensor this session was opened on; Infrared filters and copies as Gray8

    // Serialises callbacks and guards lastRetainedSeconds. Recursive so that close()
    // can be called from inside onFrame on the same thread.
    std::recursive_mutex deliveryMutex;
    std::atomic<bool> alive{true};
    std::atomic<bool> devicePresent{true};
    std::atomic<bool> watcherReady{false};  // false while the watcher reports its initial Added burst
    double lastRetainedSeconds = negativeInfinitySeconds();
    // Steady time when startCapture began. Infrared frames before openedSeconds + kInfraredWarmupSeconds are dropped.
    double openedSeconds = 0;

    WMC::MediaCapture capture{nullptr};
    WMCF::MediaFrameReader reader{nullptr};
    WDE::DeviceWatcher watcher{nullptr};
    winrt::event_token captureFailedToken{};
    winrt::event_token frameArrivedToken{};
    winrt::event_token watcherAddedToken{};
    winrt::event_token watcherRemovedToken{};
    winrt::event_token watcherUpdatedToken{};
    winrt::event_token watcherCompletedToken{};
};

// Every callback goes through here, so none runs after alive is cleared.
template <typename Fn>
void withDelivery(Session& s, Fn&& fn)
{
    std::lock_guard<std::recursive_mutex> lock(s.deliveryMutex);
    if (s.alive.load()) {
        DeliveryFlagScope inDelivery;
        fn();
    }
}

template <typename Fn>
void bestEffort(Fn&& fn)
{
    try {
        fn();
    } catch (const winrt::hresult_error&) {
        // Teardown is best effort; the WinRT objects are released with the session.
    }
}

void notifyDevicesChanged(const std::weak_ptr<Session>& weak)
{
    if (const std::shared_ptr<Session> s = weak.lock()) {
        if (s->watcherReady.load()) {
            withDelivery(*s, [&] { s->callbacks.onDevicesChanged(); });
        }
    }
}

std::wstring wideText(const winrt::hstring& text)
{
    return std::wstring(text.c_str(), text.size());
}

bool isBuiltInDevice(const WDE::DeviceInformation& device)
{
    if (!device) {
        return false;
    }
    const WDE::EnclosureLocation location = device.EnclosureLocation();
    if (!location) {
        return false;
    }
    const WDE::Panel panel = location.Panel();
    return panel == WDE::Panel::Front || panel == WDE::Panel::Back;
}

bool isBuiltInPanel(const WMCF::MediaFrameSourceInfo& info)
{
    return isBuiltInDevice(info.DeviceInformation());
}

// VideoCapture devices as the Camera app lists them. Empty on failure, so the caller falls back to groups.
std::vector<CameraDeviceRecord> readVideoCaptureDevices()
{
    std::vector<CameraDeviceRecord> devices;
    try {
        for (const WDE::DeviceInformation& device : WDE::DeviceInformation::FindAllAsync(WDE::DeviceClass::VideoCapture).get()) {
            CameraDeviceRecord record;
            record.id = winrt::to_string(device.Id());
            record.name = wideText(device.Name());
            record.builtIn = isBuiltInDevice(device);
            devices.push_back(std::move(record));
        }
    } catch (const winrt::hresult_error&) {
        devices.clear();
    }
    return devices;
}

// Frame source groups, empty on failure. Index i of the result matches the group records built from it.
std::vector<WMCF::MediaFrameSourceGroup> readFrameSourceGroups()
{
    std::vector<WMCF::MediaFrameSourceGroup> groups;
    try {
        for (const WMCF::MediaFrameSourceGroup& group : WMCF::MediaFrameSourceGroup::FindAllAsync().get()) {
            groups.push_back(group);
        }
    } catch (const winrt::hresult_error&) {
        groups.clear();
    }
    return groups;
}

// Reads one enrichment fact. A WinRT failure returns the default, so enumeration never breaks on it.
template <typename T, typename Fn>
T readOr(T fallback, Fn&& read)
{
    try {
        return read();
    } catch (const winrt::hresult_error&) {
        return fallback;
    }
}

// Lowercase text of a GUID without braces, the form normalizeContainerId produces. The all-zero GUID means
// "no container" and comes back empty. The computer's own container is kept, because findInfraredPartner
// needs to see it.
std::string guidText(const winrt::guid& value)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string text;
    text.reserve(36);
    const auto appendHex = [&text](uint64_t number, int digits) {
        for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) {
            text.push_back(kHex[(number >> shift) & 0xFu]);
        }
    };
    appendHex(value.Data1, 8);
    text.push_back('-');
    appendHex(value.Data2, 4);
    text.push_back('-');
    appendHex(value.Data3, 4);
    text.push_back('-');
    appendHex(value.Data4[0], 2);
    appendHex(value.Data4[1], 2);
    text.push_back('-');
    for (int i = 2; i < 8; ++i) {
        appendHex(value.Data4[i], 2);
    }
    if (text == "00000000-0000-0000-0000-000000000000") {
        return {};
    }
    return text;
}

// System.Devices.ContainerId of a device as lowercase text without braces, empty when the device has none. The
// property comes from the device's own DeviceInformation, or from a fresh query when that omits it. Throws
// hresult_error on WinRT failure, so callers read it through readOr.
std::string containerIdOf(const WDE::DeviceInformation& device)
{
    if (!device) {
        return {};
    }
    const winrt::hstring key = L"System.Devices.ContainerId";
    WDE::DeviceInformation withContainer = device;
    if (!device.Properties().HasKey(key)) {
        // The query uses the DeviceInformation id, the same id the device list and the watcher use.
        withContainer = WDE::DeviceInformation::CreateFromIdAsync(device.Id(),
                                                                  winrt::single_threaded_vector<winrt::hstring>({key}))
                            .get();
        if (!withContainer) {
            return {};
        }
    }
    if (!withContainer.Properties().HasKey(key)) {
        return {};
    }
    const winrt::Windows::Foundation::IInspectable value = withContainer.Properties().Lookup(key);
    if (!value) {
        return {};
    }
    return guidText(winrt::unbox_value<winrt::guid>(value));
}

// Enclosure panel of a device as the lowercase name CameraSourceRecord.panel uses. Empty when unknown.
std::string panelOf(const WDE::DeviceInformation& device)
{
    if (!device) {
        return {};
    }
    const WDE::EnclosureLocation location = device.EnclosureLocation();
    if (!location) {
        return {};
    }
    switch (location.Panel()) {
    case WDE::Panel::Front:
        return "front";
    case WDE::Panel::Back:
        return "back";
    case WDE::Panel::Top:
        return "top";
    case WDE::Panel::Bottom:
        return "bottom";
    case WDE::Panel::Left:
        return "left";
    case WDE::Panel::Right:
        return "right";
    default:
        return {};
    }
}

// DeviceInformation id of a frame source, empty when it has none. The same value as CameraSourceRecord.deviceId.
std::string sourceDeviceId(const WMCF::MediaFrameSourceInfo& info)
{
    const WDE::DeviceInformation device = info.DeviceInformation();
    return device ? winrt::to_string(device.Id()) : std::string{};
}

// Device facts that do not change while the process runs, keyed by DeviceInformation id. A read that throws is not
// stored, so the next enumeration or open reads it again. The lock is never held across a WinRT call.
class DeviceFactCache {
public:
    std::string containerId(const WDE::DeviceInformation& device)
    {
        return cachedFact(containerIds_, device, [&] { return containerIdOf(device); });
    }

    std::string panel(const WDE::DeviceInformation& device)
    {
        return cachedFact(panels_, device, [&] { return panelOf(device); });
    }

    bool builtIn(const WDE::DeviceInformation& device)
    {
        return cachedFact(builtIns_, device, [&] { return isBuiltInDevice(device); });
    }

private:
    // Returns the stored fact of the device, or reads it and stores the result. A device without an id is not stored.
    template <typename T, typename Read>
    T cachedFact(std::map<std::string, T>& entries, const WDE::DeviceInformation& device, Read&& read)
    {
        const std::string key = device ? winrt::to_string(device.Id()) : std::string{};
        if (!key.empty()) {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto found = entries.find(key);
            if (found != entries.end()) {
                return found->second;
            }
        }
        // A read that throws propagates before anything is stored.
        const T value = read();
        if (!key.empty()) {
            std::lock_guard<std::mutex> lock(mutex_);
            entries[key] = value;
        }
        return value;
    }

    std::mutex mutex_;
    std::map<std::string, std::string> containerIds_;
    std::map<std::string, std::string> panels_;
    std::map<std::string, bool> builtIns_;
};

CameraGroupRecord groupRecord(const WMCF::MediaFrameSourceGroup& group, DeviceFactCache& facts)
{
    CameraGroupRecord record;
    record.name = wideText(group.DisplayName());
    // Diagnostic only, so a failed read leaves it empty instead of failing the enumeration.
    record.id = readOr<std::string>({}, [&] { return winrt::to_string(group.Id()); });
    for (const WMCF::MediaFrameSourceInfo& info : group.SourceInfos()) {
        CameraSourceRecord source;
        const WMCF::MediaFrameSourceKind kind = info.SourceKind();
        if (kind == WMCF::MediaFrameSourceKind::Color) {
            source.kind = CameraSourceKind::Color;
        } else if (kind == WMCF::MediaFrameSourceKind::Infrared) {
            source.kind = CameraSourceKind::Infrared;
        }
        const WDE::DeviceInformation device = info.DeviceInformation();
        if (device) {
            source.deviceId = winrt::to_string(device.Id());
        }
        // Each fact is read on its own, so a failed read keeps its default and enumeration goes on.
        source.containerId = readOr<std::string>({}, [&] { return facts.containerId(device); });
        source.panel = readOr<std::string>({}, [&] { return facts.panel(device); });
        source.shareable = readOr<bool>(true, [&] { return info.IsShareable(); });
        source.builtIn = readOr<bool>(false, [&] { return facts.builtIn(device); });
        record.sources.push_back(std::move(source));
    }
    return record;
}

// One record per group, in the order of the groups.
std::vector<CameraGroupRecord> buildGroupRecords(const std::vector<WMCF::MediaFrameSourceGroup>& groups,
                                                 DeviceFactCache& facts)
{
    std::vector<CameraGroupRecord> records;
    records.reserve(groups.size());
    for (const WMCF::MediaFrameSourceGroup& group : groups) {
        records.push_back(groupRecord(group, facts));
    }
    return records;
}

// Name of the device with this id, empty when it cannot be resolved. Used to pick the matching group.
std::wstring deviceNameFor(const std::string& cameraId)
{
    try {
        const WDE::DeviceInformation device = WDE::DeviceInformation::CreateFromIdAsync(winrt::to_hstring(cameraId)).get();
        if (!device) {
            return {};
        }
        return wideText(device.Name());
    } catch (const winrt::hresult_error&) {
        return {};
    }
}

// The DeviceInformation id of the first source that has one, so it matches the watcher ids.
// Falls back to the group id. Only the group-based fallback list uses it; the device list is primary.
std::string stableCameraId(const WMCF::MediaFrameSourceGroup& group)
{
    for (const WMCF::MediaFrameSourceInfo& info : group.SourceInfos()) {
        const WDE::DeviceInformation device = info.DeviceInformation();
        if (device) {
            return winrt::to_string(device.Id());
        }
    }
    return winrt::to_string(group.Id());
}

// Resolves a camera id to its group. Device ids (the listed ids) are matched through the group sources
// first; the group-derived ids from the fallback list are matched last.
WMCF::MediaFrameSourceGroup findGroup(const std::string& cameraId, DeviceFactCache& facts)
{
    const std::vector<WMCF::MediaFrameSourceGroup> groups = readFrameSourceGroups();
    const std::vector<CameraGroupRecord> records = buildGroupRecords(groups, facts);

    std::size_t index = chooseGroupForDevice(records, cameraId, deviceNameFor(cameraId));
    if (index == kNoCameraGroup) {
        for (std::size_t i = 0; i < groups.size(); ++i) {
            if (stableCameraId(groups[i]) == cameraId) {
                index = i;
                break;
            }
        }
    }
    return index == kNoCameraGroup ? WMCF::MediaFrameSourceGroup{nullptr} : groups[index];
}

// One candidate per format the source offers, for chooseCameraFormat.
template <typename Formats>
std::vector<CameraFormatCandidate> candidatesFor(const Formats& formats)
{
    std::vector<CameraFormatCandidate> candidates;
    candidates.reserve(formats.Size());
    for (const WMCF::MediaFrameFormat& format : formats) {
        CameraFormatCandidate candidate;
        const WMCF::VideoMediaFrameFormat video = format.VideoFormat();
        if (video) {
            candidate.width = video.Width();
            candidate.height = video.Height();
            candidate.subtype = winrt::to_string(format.Subtype());
            const auto rate = format.FrameRate();
            candidate.fps = rate.Denominator() == 0
                                ? 0.0
                                : static_cast<double>(rate.Numerator()) / static_cast<double>(rate.Denominator());
        }
        candidates.push_back(std::move(candidate));
    }
    return candidates;
}

// The infrared source paired with the selected color camera, and the group that holds it. Nullopt when there is no
// partner. The source is matched by kind as well as device id, because a color source can share an id in its group.
struct InfraredTarget {
    WMCF::MediaFrameSourceGroup group{nullptr};
    WMCF::MediaFrameSourceInfo info{nullptr};
};

// One enumeration pass: the records come from the same groups that the target is looked up in.
std::optional<InfraredTarget> findInfraredTarget(const std::string& cameraId, DeviceFactCache& facts)
{
    const std::vector<WMCF::MediaFrameSourceGroup> groups = readFrameSourceGroups();
    const std::vector<CameraGroupRecord> records = buildGroupRecords(groups, facts);
    const std::optional<InfraredPartner> partner = findInfraredPartner(records, cameraId);
    if (!partner || partner->groupIndex >= groups.size()) {
        return std::nullopt;
    }
    const WMCF::MediaFrameSourceGroup& group = groups[partner->groupIndex];
    for (const WMCF::MediaFrameSourceInfo& info : group.SourceInfos()) {
        if (info.SourceKind() == WMCF::MediaFrameSourceKind::Infrared && sourceDeviceId(info) == partner->sourceDeviceId) {
            return InfraredTarget{group, info};
        }
    }
    return std::nullopt;
}

// Group-based list for when the device list is unavailable. Duplicate ids are removed by the caller.
std::vector<CameraInfo> groupCameras(const std::vector<WMCF::MediaFrameSourceGroup>& groups)
{
    std::vector<CameraInfo> cameras;
    for (const WMCF::MediaFrameSourceGroup& group : groups) {
        bool hasColor = false;
        bool hasInfrared = false;
        bool builtIn = false;
        for (const WMCF::MediaFrameSourceInfo& info : group.SourceInfos()) {
            const WMCF::MediaFrameSourceKind kind = info.SourceKind();
            if (kind == WMCF::MediaFrameSourceKind::Color) {
                hasColor = true;
                builtIn = builtIn || isBuiltInPanel(info);
            } else if (kind == WMCF::MediaFrameSourceKind::Infrared) {
                hasInfrared = true;
            }
        }
        // Depth-only or other groups cannot give the presence pipeline frames.
        if (!hasColor && !hasInfrared) {
            continue;
        }
        CameraInfo camera;
        camera.id = stableCameraId(group);
        camera.name = wideText(group.DisplayName());
        camera.infrared = isInfraredOnlySource(hasColor, hasInfrared);
        camera.builtIn = builtIn && !camera.infrared;
        cameras.push_back(std::move(camera));
    }
    return cameras;
}

// Copies a BGRA8 bitmap into tightly packed rows. The bitmap is only read, never closed.
bool copyBgra(const WGI::SoftwareBitmap& source, CameraFrame& out)
{
    WGI::SoftwareBitmap bitmap = source;
    bool converted = false;
    if (bitmap.BitmapPixelFormat() != WGI::BitmapPixelFormat::Bgra8) {
        // Alpha is ignored by the detector, so the ignore mode avoids unpremultiply work.
        bitmap = WGI::SoftwareBitmap::Convert(source, WGI::BitmapPixelFormat::Bgra8, WGI::BitmapAlphaMode::Ignore);
        converted = true;
    }
    ScopeExit closeConverted{[&] {
        if (converted) {
            bitmap.Close();
        }
    }};

    const int32_t width = bitmap.PixelWidth();
    const int32_t height = bitmap.PixelHeight();
    if (width <= 0 || height <= 0) {
        return false;
    }
    const uint32_t byteCount = static_cast<uint32_t>(width) * static_cast<uint32_t>(height) * 4u;
    WSS::Buffer buffer(byteCount);
    buffer.Length(byteCount);
    bitmap.CopyToBuffer(buffer);
    if (buffer.Length() != byteCount) {
        return false;
    }
    out.pixels.resize(byteCount);
    WSS::DataReader::FromBuffer(buffer).ReadBytes(winrt::array_view<uint8_t>(out.pixels));
    out.width = width;
    out.height = height;
    out.stride = width * 4;
    return true;
}

// Copies an infrared bitmap as top-down Gray8 rows, one byte per pixel. The bitmap is only read, never closed.
// The bytes are read as tightly packed rows, then GrayConversion makes the Gray8 rows: Gray8 is copied as is, Gray16 is
// scaled by its largest sample, NV12 keeps the Y plane and YUY2 keeps the luma byte of each pair.
bool copyGray8(const WGI::SoftwareBitmap& source, CameraFrame& out)
{
    const int32_t width = source.PixelWidth();
    const int32_t height = source.PixelHeight();
    if (width <= 0 || height <= 0) {
        return false;
    }
    const std::size_t w = static_cast<std::size_t>(width);
    const std::size_t h = static_cast<std::size_t>(height);
    const std::size_t pixelCount = w * h;

    const WGI::BitmapPixelFormat format = source.BitmapPixelFormat();
    std::size_t byteCount = 0;
    if (format == WGI::BitmapPixelFormat::Gray8) {
        byteCount = pixelCount;
    } else if (format == WGI::BitmapPixelFormat::Gray16 || format == WGI::BitmapPixelFormat::Yuy2) {
        byteCount = pixelCount * 2;
    } else if (format == WGI::BitmapPixelFormat::Nv12) {
        // The Y plane, then the interleaved UV plane with one row per two luma rows, rounded up.
        byteCount = pixelCount + w * ((h + 1) / 2);
    } else {
        return false;
    }

    WGI::SoftwareBitmap bitmap = source;
    WSS::Buffer buffer(static_cast<uint32_t>(byteCount));
    buffer.Length(static_cast<uint32_t>(byteCount));
    bitmap.CopyToBuffer(buffer);
    if (buffer.Length() != byteCount) {
        return false;
    }
    std::vector<uint8_t> raw(byteCount);
    WSS::DataReader::FromBuffer(buffer).ReadBytes(winrt::array_view<uint8_t>(raw));

    // The conversion is pure (GrayConversion.cpp) and fails only when the bytes are shorter than the layout needs.
    bool converted = false;
    if (format == WGI::BitmapPixelFormat::Gray8) {
        converted = gray8Copy(raw.data(), raw.size(), width, height, out.pixels);
    } else if (format == WGI::BitmapPixelFormat::Nv12) {
        converted = nv12ToGray8(raw.data(), raw.size(), width, height, out.pixels);
    } else if (format == WGI::BitmapPixelFormat::Yuy2) {
        converted = yuy2ToGray8(raw.data(), raw.size(), width, height, out.pixels);
    } else if (format == WGI::BitmapPixelFormat::Gray16) {
        converted = gray16ToGray8(raw.data(), raw.size(), width, height, out.pixels);
    }
    if (!converted) {
        return false;
    }
    out.width = width;
    out.height = height;
    out.stride = width;
    out.layout = PixelLayout::Gray8;
    return true;
}

// False only when the frame's infrared metadata says the illuminator was off. A frame without that metadata,
// or whose metadata cannot be read, counts as lit and goes on to the copy.
bool isIlluminatedOrUnknown(const WMCF::MediaFrameReference& frame)
{
    try {
        const WMCF::VideoMediaFrame video = frame.VideoMediaFrame();
        const WMCF::InfraredMediaFrame infrared = video ? video.InfraredMediaFrame() : WMCF::InfraredMediaFrame{nullptr};
        return !infrared || infrared.IsIlluminated();
    } catch (const winrt::hresult_error&) {
        return true;
    }
}

void handleFrameArrived(Session& s, const WMCF::MediaFrameReader& reader)
{
    withDelivery(s, [&] {
        const WMCF::MediaFrameReference frame = reader.TryAcquireLatestFrame();
        if (!frame) {
            return;
        }
        const double now = s.clock.steadySeconds();
        // An infrared frame whose illuminator was off is released before the rate limit, so the rate counts lit frames.
        if (s.sensor == CameraSensor::Infrared && !isIlluminatedOrUnknown(frame)) {
            frame.Close();
            return;
        }
        // Infrared frames from the first kInfraredWarmupSeconds after the session opened are released before any copy,
        // while the sensor settles. They do not count against the rate limit either.
        if (s.sensor == CameraSensor::Infrared && now < s.openedSeconds + kInfraredWarmupSeconds) {
            frame.Close();
            return;
        }
        // Frames above the target rate are released at once so the reader's pool keeps turning.
        if (!shouldRetainFrame(s.lastRetainedSeconds, now, s.targetFps)) {
            frame.Close();
            return;
        }

        CameraFrame cameraFrame;
        cameraFrame.steadySeconds = now;
        cameraFrame.sensor = s.sensor;
        bool copied = false;
        try {
            const WMCF::VideoMediaFrame video = frame.VideoMediaFrame();
            const WGI::SoftwareBitmap bitmap = video ? video.SoftwareBitmap() : WGI::SoftwareBitmap{nullptr};
            if (s.sensor == CameraSensor::Infrared) {
                copied = bitmap && copyGray8(bitmap, cameraFrame);
            } else {
                copied = bitmap && copyBgra(bitmap, cameraFrame);
            }
        } catch (const winrt::hresult_error&) {
            copied = false;
        }
        // The copy is complete, so the frame can be released before the callback runs.
        frame.Close();

        if (!copied) {
            CameraFailure failure;
            failure.conversionFailed = true;
            failure.devicePresent = s.devicePresent.load();
            failure.sensor = s.sensor;
            s.callbacks.onFailure(failure);
            return;
        }
        s.lastRetainedSeconds = now;
        s.callbacks.onFrame(cameraFrame);
    });
}

// Returns nullopt when capture is running. On failure the caller must call teardown().
// Color opens the color source of the camera's group. Infrared opens the infrared source of the partner group
// that findInfraredPartner names for the camera. Every failure carries the sensor the session was opened on.
std::optional<CameraFailure> startCapture(const std::shared_ptr<Session>& session, const std::string& cameraId,
                                          CameraSensor sensor, DeviceFactCache& facts)
{
    Session& s = *session;
    s.openedSeconds = s.clock.steadySeconds();
    const std::weak_ptr<Session> weak = session;
    const bool infrared = sensor == CameraSensor::Infrared;

    // Defaults describe a present device whose start failed. Each branch overrides them.
    CameraFailure failure;
    failure.startFailed = true;
    failure.sensor = sensor;
    try {
        WMCF::MediaFrameSourceGroup group{nullptr};
        WMCF::MediaFrameSourceInfo sourceInfo{nullptr};
        if (infrared) {
            const std::optional<InfraredTarget> target = findInfraredTarget(cameraId, facts);
            if (!target) {
                CameraFailure noPartner;
                noPartner.sensor = CameraSensor::Infrared;
                noPartner.noPartner = true;
                return noPartner;
            }
            // Checked before the group is opened, so a source that cannot be shared is never opened at all.
            if (!target->info.IsShareable()) {
                CameraFailure notShareable;
                notShareable.sensor = CameraSensor::Infrared;
                notShareable.notShareable = true;
                return notShareable;
            }
            group = target->group;
            sourceInfo = target->info;
        } else {
            group = findGroup(cameraId, facts);
            if (!group) {
                failure.devicePresent = false;
                failure.startFailed = false;
                return failure;
            }
            for (const WMCF::MediaFrameSourceInfo& info : group.SourceInfos()) {
                if (info.SourceKind() == WMCF::MediaFrameSourceKind::Color) {
                    sourceInfo = info;
                    break;
                }
            }
            if (!sourceInfo) {
                // Infrared-only groups are hidden by the selection layer and never opened here.
                failure.devicePresent = false;
                failure.startFailed = false;
                return failure;
            }
        }

        WMC::MediaCaptureInitializationSettings settings;
        settings.SourceGroup(group);
        // Shared read-only lets other apps keep the camera, and the frame reader does not need exclusive access.
        settings.SharingMode(WMC::MediaCaptureSharingMode::SharedReadOnly);
        settings.StreamingCaptureMode(WMC::StreamingCaptureMode::Video);
        settings.MemoryPreference(WMC::MediaCaptureMemoryPreference::Cpu);
        s.capture = WMC::MediaCapture();
        s.capture.InitializeAsync(settings).get();

        s.captureFailedToken = s.capture.Failed([weak](const WMC::MediaCapture&, const WMC::MediaCaptureFailedEventArgs& args) {
            if (const std::shared_ptr<Session> live = weak.lock()) {
                CameraFailure report;
                report.hresult = static_cast<uint32_t>(args.Code());
                report.devicePresent = live->devicePresent.load();
                report.startFailed = true;
                report.sensor = live->sensor;
                withDelivery(*live, [&] { live->callbacks.onFailure(report); });
            }
        });

        const auto sources = s.capture.FrameSources();
        const winrt::hstring sourceId = sourceInfo.Id();
        if (!sources.HasKey(sourceId)) {
            failure.devicePresent = false;
            failure.startFailed = false;
            return failure;
        }
        const WMCF::MediaFrameSource source = sources.Lookup(sourceId);

        const auto formats = source.SupportedFormats();
        const std::vector<CameraFormatCandidate> candidates = candidatesFor(formats);
        const CameraSubtypeList& subtypes = infrared ? infraredCameraSubtypes() : colorCameraSubtypes();
        const std::size_t index = chooseCameraFormat(candidates, subtypes);
        if (index == kNoCameraFormat) {
            if (infrared) {
                // No usable infrared format: reported as unsupported.
                failure.hresult = kHresultInfraredUnsupported;
                failure.startFailed = false;
                return failure;
            }
            // No format the reader can use: reported as the device not delivering frames.
            failure.devicePresent = false;
            failure.startFailed = false;
            return failure;
        }
        const WMCF::MediaFrameFormat chosen = formats.GetAt(static_cast<uint32_t>(index));
        source.SetFormatAsync(chosen).get();

        // Infrared frames are read as L8 when L8 is the chosen format, and otherwise in the source's own subtype.
        winrt::hstring readerSubtype = WMP::MediaEncodingSubtypes::Bgra8();
        if (infrared) {
            const winrt::hstring chosenSubtype = chosen.Subtype();
            readerSubtype = chosenSubtype == WMP::MediaEncodingSubtypes::L8() ? WMP::MediaEncodingSubtypes::L8() : chosenSubtype;
        }
        s.reader = s.capture.CreateFrameReaderAsync(source, readerSubtype).get();
        s.reader.AcquisitionMode(WMCF::MediaFrameReaderAcquisitionMode::Realtime);
        s.frameArrivedToken = s.reader.FrameArrived([weak](const WMCF::MediaFrameReader& sender, const WMCF::MediaFrameArrivedEventArgs&) {
            if (const std::shared_ptr<Session> live = weak.lock()) {
                handleFrameArrived(*live, sender);
            }
        });

        s.watcher = WDE::DeviceInformation::CreateWatcher(WDE::DeviceClass::VideoCapture);
        s.watcherAddedToken = s.watcher.Added([weak](const WDE::DeviceWatcher&, const WDE::DeviceInformation&) {
            notifyDevicesChanged(weak);
        });
        s.watcherRemovedToken = s.watcher.Removed([weak](const WDE::DeviceWatcher&, const WDE::DeviceInformationUpdate& update) {
            if (const std::shared_ptr<Session> live = weak.lock()) {
                if (winrt::to_string(update.Id()) == live->cameraId) {
                    live->devicePresent.store(false);
                }
            }
            notifyDevicesChanged(weak);
        });
        s.watcherUpdatedToken = s.watcher.Updated([weak](const WDE::DeviceWatcher&, const WDE::DeviceInformationUpdate&) {
            notifyDevicesChanged(weak);
        });
        s.watcherCompletedToken = s.watcher.EnumerationCompleted([weak](const WDE::DeviceWatcher&, const winrt::Windows::Foundation::IInspectable&) {
            if (const std::shared_ptr<Session> live = weak.lock()) {
                live->watcherReady.store(true);
            }
        });

        const WMCF::MediaFrameReaderStartStatus status = s.reader.StartAsync().get();
        if (status != WMCF::MediaFrameReaderStartStatus::Success) {
            failure.startFailed = true;
            return failure;
        }
        s.watcher.Start();
        return std::nullopt;
    } catch (const winrt::hresult_error& error) {
        // E_ACCESSDENIED from InitializeAsync maps to permission in classifyCameraFailure.
        failure.hresult = static_cast<uint32_t>(error.code());
        failure.startFailed = true;
        return failure;
    }
}

// Clears alive, then passes through the delivery lock so no callback runs once this returns.
// The recursive lock is also safe on the delivery thread; other threads wait for the running callback.
void markDead(Session& s)
{
    s.alive.store(false);
    { std::lock_guard<std::recursive_mutex> barrier(s.deliveryMutex); }
}

// Stops and releases the WinRT objects. StopAsync waits for in-flight handlers, so this must not run on the delivery thread.
void release(Session& s)
{
    if (s.watcher) {
        bestEffort([&] {
            s.watcher.Added(s.watcherAddedToken);
            s.watcher.Removed(s.watcherRemovedToken);
            s.watcher.Updated(s.watcherUpdatedToken);
            s.watcher.EnumerationCompleted(s.watcherCompletedToken);
            s.watcher.Stop();
        });
    }
    if (s.reader) {
        bestEffort([&] {
            s.reader.FrameArrived(s.frameArrivedToken);
            s.reader.StopAsync().get();
            s.reader.Close();
        });
    }
    if (s.capture) {
        bestEffort([&] {
            s.capture.Failed(s.captureFailedToken);
            s.capture.Close();
        });
    }
}

// For a session that open() has not stored (a failed open, or a close requested while it was starting). It runs on the
// open() thread, never on the delivery thread, so the inline form is safe.
void teardown(Session& s)
{
    markDead(s);
    release(s);
}

// Ends a session that the backend has taken out of its state (close, or an open that replaces it). Callbacks have
// stopped when this returns. The WinRT objects are released on a detached thread when called from a callback.
void endSession(const std::shared_ptr<Session>& session)
{
    if (!session) {
        return;
    }
    markDead(*session);
    // StopAsync must not be awaited from FrameArrived, so release on a detached thread
    // when close() is called from a callback. The lambda keeps the Session alive.
    if (tInDelivery) {
        std::thread([session] { release(*session); }).detach();
    } else {
        release(*session);
    }
}

}  // namespace

struct MediaCaptureBackend::Impl {
    explicit Impl(const IClock& clockRef) : clock(clockRef) {}

    // Takes the stored session out under stateMutex. The caller ends it outside the lock.
    std::shared_ptr<Session> takeSession()
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        return std::move(session);
    }

    const IClock& clock;
    std::mutex stateMutex;  // guards session and the check of closeRequested in open(); never held while a callback runs
    std::shared_ptr<Session> session;
    // Set by close() and cleared by open(). open() checks it under stateMutex before it stores the session it started.
    std::atomic<bool> closeRequested{false};
    DeviceFactCache facts;  // device facts read through WinRT; shared by enumerate, open and groupRecords
};

MediaCaptureBackend::MediaCaptureBackend(const IClock& clock) : impl_(std::make_unique<Impl>(clock)) {}

MediaCaptureBackend::~MediaCaptureBackend()
{
    close();
}

std::vector<CameraInfo> MediaCaptureBackend::enumerate()
{
    // The device list is what other apps show. Groups only classify infrared devices, so a
    // virtual group that shares a device id never adds a second entry.
    const std::vector<CameraDeviceRecord> devices = readVideoCaptureDevices();
    const std::vector<WMCF::MediaFrameSourceGroup> groups = readFrameSourceGroups();
    if (!devices.empty()) {
        const std::vector<CameraGroupRecord> records = buildGroupRecords(groups, impl_->facts);
        // Applied to the final list as well: no two entries may share an id, whatever the merge produced.
        return dedupeCameras(mergeCameraLists(devices, records), devices);
    }
    // No device list: an empty result means nothing is selectable. Duplicate ids are removed.
    return dedupeCameras(groupCameras(groups), devices);
}

bool MediaCaptureBackend::open(const std::string& cameraId, double targetFps, CameraSensor sensor,
                               ICameraBackendCallbacks& callbacks)
{
    // Clears a close request left by an earlier close(). The session this open replaces is ended without setting the
    // request, so the request checked below only means a close that arrived while this open was starting.
    impl_->closeRequested.store(false);
    endSession(impl_->takeSession());

    const auto session = std::make_shared<Session>(impl_->clock, callbacks, targetFps, cameraId, sensor);
    if (const std::optional<CameraFailure> failure = startCapture(session, cameraId, sensor, impl_->facts)) {
        teardown(*session);
        callbacks.onFailure(*failure);
        return false;
    }

    bool stored = false;
    std::shared_ptr<Session> replaced;
    {
        std::lock_guard<std::mutex> lock(impl_->stateMutex);
        // A close() that ran before this point found no stored session, so the request is checked here, under the lock.
        if (!impl_->closeRequested.load()) {
            replaced = std::exchange(impl_->session, session);
            stored = true;
        }
    }
    // Null unless another open stored a session meanwhile. It is ended, never just dropped: a dropped session keeps
    // its stream running.
    endSession(replaced);
    if (!stored) {
        // The session that just started is ended. A requested close is not an error, so nothing is reported.
        teardown(*session);
        return false;
    }
    return true;
}

void MediaCaptureBackend::close()
{
    // Set before the stored session is taken, so an open() that is still starting sees the request when it stores.
    impl_->closeRequested.store(true);
    endSession(impl_->takeSession());
}

std::vector<CameraGroupRecord> MediaCaptureBackend::groupRecords() const
{
    return buildGroupRecords(readFrameSourceGroups(), impl_->facts);
}

bool MediaCaptureBackend::isOpen() const
{
    std::lock_guard<std::mutex> lock(impl_->stateMutex);
    return impl_->session && impl_->session->alive.load();
}

}  // namespace telaviva
