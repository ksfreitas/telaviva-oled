#include "CameraSelection.h"

#include "CameraFormatSelection.h"

#include <cstddef>
#include <utility>
#include <vector>

namespace telaviva {

namespace {

using camera_format_detail::equalsIgnoreAsciiCase;

bool groupHasDevice(const CameraGroupRecord& group, const std::string& deviceId)
{
    for (const CameraSourceRecord& source : group.sources) {
        if (!source.deviceId.empty() && equalsIgnoreAsciiCase(source.deviceId, deviceId)) {
            return true;
        }
    }
    return false;
}

bool groupHasKind(const CameraGroupRecord& group, CameraSourceKind kind)
{
    for (const CameraSourceRecord& source : group.sources) {
        if (source.kind == kind) {
            return true;
        }
    }
    return false;
}

// True when the group has sources and every one of them is infrared.
bool groupIsInfraredOnly(const CameraGroupRecord& group)
{
    if (group.sources.empty()) {
        return false;
    }
    for (const CameraSourceRecord& source : group.sources) {
        if (source.kind != CameraSourceKind::Infrared) {
            return false;
        }
    }
    return true;
}

// The computer's own container, which every built-in device shares. The camera rule keeps this GUID in its
// normalized form, unlike AudioOwner.cpp which returns empty for it. containerPairs needs to see it to apply the
// built-in panel rule, and an audio endpoint must never match a monitor through it.
constexpr const char* kComputerContainerId = "00000000-0000-0000-ffff-ffffffffffff";

// Container ids compare ASCII case-insensitively with braces ignored. An empty result never matches.
std::string normalizeCameraContainerId(const std::string& containerId)
{
    std::string normalized;
    normalized.reserve(containerId.size());
    for (char c : containerId) {
        if (c == '{' || c == '}') {
            continue;
        }
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
        normalized.push_back(c);
    }
    return normalized;
}

// Infrared when the device's own source is infrared and the group has no color source.
bool deviceIsInfrared(const CameraGroupRecord& group, const std::string& deviceId)
{
    bool matchedInfrared = false;
    for (const CameraSourceRecord& source : group.sources) {
        if (source.kind == CameraSourceKind::Infrared && !source.deviceId.empty() &&
            equalsIgnoreAsciiCase(source.deviceId, deviceId)) {
            matchedInfrared = true;
        }
    }
    return isInfraredOnlySource(groupHasKind(group, CameraSourceKind::Color), matchedInfrared);
}

// Same id and same name as a device in the list: the entry the device list itself reports.
bool matchesDeviceName(const CameraInfo& camera, const std::vector<CameraDeviceRecord>& devices)
{
    for (const CameraDeviceRecord& device : devices) {
        if (device.name == camera.name && equalsIgnoreAsciiCase(device.id, camera.id)) {
            return true;
        }
    }
    return false;
}

// Infrared is excluded here too, so a history entry pointing at an IR camera is skipped.
// A built-in camera is skipped while the lid is closed.
const CameraInfo* findSelectable(const std::vector<CameraInfo>& connected, const std::string& id, bool lidClosed)
{
    for (const CameraInfo& camera : connected) {
        if (camera.id == id && !camera.infrared && !(lidClosed && camera.builtIn)) {
            return &camera;
        }
    }
    return nullptr;
}

// A source with the index of the group that holds it.
struct SourceAt {
    std::size_t group = 0;
    const CameraSourceRecord* source = nullptr;
};

// True when a source of the list has the device id, ASCII case-insensitively.
bool listHasDevice(const std::vector<SourceAt>& list, const std::string& deviceId)
{
    for (const SourceAt& entry : list) {
        if (equalsIgnoreAsciiCase(entry.source->deviceId, deviceId)) {
            return true;
        }
    }
    return false;
}

// True when the infrared source may pair with the color source by container id. An empty container never matches. The
// computer's own container is shared by every built-in device, so it matches only for built-in sources on one non-empty panel.
bool containerPairs(const CameraSourceRecord& color, const CameraSourceRecord& infrared)
{
    const std::string colorContainer = normalizeCameraContainerId(color.containerId);
    if (colorContainer.empty() || normalizeCameraContainerId(infrared.containerId) != colorContainer) {
        return false;
    }
    if (colorContainer == kComputerContainerId) {
        return color.builtIn && infrared.builtIn && !color.panel.empty() && color.panel == infrared.panel;
    }
    return true;
}

}  // namespace

std::size_t chooseGroupForDevice(const std::vector<CameraGroupRecord>& groups, const std::string& deviceId,
                                 const std::wstring& deviceName)
{
    std::size_t best = kNoCameraGroup;
    int bestScore = -1;
    for (std::size_t i = 0; i < groups.size(); ++i) {
        const CameraGroupRecord& group = groups[i];
        if (!groupHasDevice(group, deviceId)) {
            continue;
        }
        // The name outranks the color source: the device's own group is named after it, while a
        // virtual group that shares the id is not.
        const int score = (!deviceName.empty() && group.name == deviceName ? 2 : 0) +
                          (groupHasKind(group, CameraSourceKind::Color) ? 1 : 0);
        if (score > bestScore) {
            best = i;
            bestScore = score;
        }
    }
    return best;
}

InfraredPairing explainInfraredPartner(const std::vector<CameraGroupRecord>& groups, const std::string& colorDeviceId)
{
    // (a) Every color source with the id, in any group. An empty id matches no source.
    std::vector<SourceAt> colorSources;
    std::vector<bool> groupHasColor(groups.size(), false);
    if (!colorDeviceId.empty()) {
        for (std::size_t i = 0; i < groups.size(); ++i) {
            for (const CameraSourceRecord& source : groups[i].sources) {
                if (source.kind == CameraSourceKind::Color && !source.deviceId.empty() &&
                    equalsIgnoreAsciiCase(source.deviceId, colorDeviceId)) {
                    colorSources.push_back(SourceAt{i, &source});
                    groupHasColor[i] = true;
                }
            }
        }
    }
    if (colorSources.empty()) {
        return InfraredPairing{std::nullopt, "no color source"};
    }

    // (b) The infrared sources of every group that holds such a color source, one per device id. Groups are visited in
    // order, so the first hit of a device is in the lowest-index group that holds both sources.
    std::vector<SourceAt> sameGroup;
    for (std::size_t i = 0; i < groups.size(); ++i) {
        if (!groupHasColor[i]) {
            continue;
        }
        for (const CameraSourceRecord& source : groups[i].sources) {
            if (source.kind == CameraSourceKind::Infrared && !listHasDevice(sameGroup, source.deviceId)) {
                sameGroup.push_back(SourceAt{i, &source});
            }
        }
    }
    if (sameGroup.size() == 1) {
        return InfraredPairing{InfraredPartner{sameGroup[0].group, sameGroup[0].source->deviceId}, "same group"};
    }
    if (sameGroup.size() > 1) {
        return InfraredPairing{std::nullopt, "ambiguous: several infrared devices"};
    }

    // (c) No color group holds an infrared source: the infrared sources of infrared-only groups whose container id
    // matches a color source, one per device id. A color source without a container id cannot match.
    bool anyColorContainer = false;
    for (const SourceAt& color : colorSources) {
        if (!normalizeCameraContainerId(color.source->containerId).empty()) {
            anyColorContainer = true;
        }
    }
    if (!anyColorContainer) {
        return InfraredPairing{std::nullopt, "no container id"};
    }

    std::vector<SourceAt> byContainer;
    for (std::size_t i = 0; i < groups.size(); ++i) {
        if (!groupIsInfraredOnly(groups[i])) {
            continue;
        }
        for (const CameraSourceRecord& source : groups[i].sources) {
            if (listHasDevice(byContainer, source.deviceId)) {
                continue;
            }
            for (const SourceAt& color : colorSources) {
                if (containerPairs(*color.source, source)) {
                    byContainer.push_back(SourceAt{i, &source});
                    break;
                }
            }
        }
    }

    // Exactly one candidate is a partner; zero or several are not guessed.
    if (byContainer.empty()) {
        return InfraredPairing{std::nullopt, "no infrared source"};
    }
    if (byContainer.size() > 1) {
        return InfraredPairing{std::nullopt, "ambiguous: several infrared devices"};
    }
    return InfraredPairing{InfraredPartner{byContainer[0].group, byContainer[0].source->deviceId}, "same container"};
}

std::optional<InfraredPartner> findInfraredPartner(const std::vector<CameraGroupRecord>& groups,
                                                   const std::string& colorDeviceId)
{
    return explainInfraredPartner(groups, colorDeviceId).partner;
}

std::vector<CameraInfo> mergeCameraLists(const std::vector<CameraDeviceRecord>& devices,
                                         const std::vector<CameraGroupRecord>& groups)
{
    std::vector<CameraInfo> cameras;
    cameras.reserve(devices.size());
    for (const CameraDeviceRecord& device : devices) {
        CameraInfo camera;
        camera.id = device.id;
        camera.name = device.name;
        const std::size_t index = chooseGroupForDevice(groups, device.id, device.name);
        camera.infrared = index != kNoCameraGroup && deviceIsInfrared(groups[index], device.id);
        camera.builtIn = device.builtIn && !camera.infrared;
        camera.hasInfraredPartner = !camera.infrared && findInfraredPartner(groups, device.id).has_value();
        cameras.push_back(std::move(camera));
    }
    return dedupeCameras(cameras, devices);
}

std::vector<CameraInfo> dedupeCameras(const std::vector<CameraInfo>& cameras,
                                      const std::vector<CameraDeviceRecord>& devices)
{
    std::vector<CameraInfo> result;
    std::vector<bool> consumed(cameras.size(), false);
    for (std::size_t i = 0; i < cameras.size(); ++i) {
        if (consumed[i]) {
            continue;
        }
        std::size_t chosen = i;
        bool chosenNamed = matchesDeviceName(cameras[i], devices);
        consumed[i] = true;
        for (std::size_t j = i + 1; j < cameras.size(); ++j) {
            if (consumed[j] || !equalsIgnoreAsciiCase(cameras[j].id, cameras[i].id)) {
                continue;
            }
            consumed[j] = true;
            if (!chosenNamed && matchesDeviceName(cameras[j], devices)) {
                chosen = j;
                chosenNamed = true;
            }
        }
        result.push_back(cameras[chosen]);
    }
    return result;
}

std::optional<std::size_t> findCameraIndex(const std::vector<CameraInfo>& cameras, const std::optional<std::string>& id)
{
    if (!id || id->empty()) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < cameras.size(); ++i) {
        if (equalsIgnoreAsciiCase(cameras[i].id, *id)) {
            return i;
        }
    }
    return std::nullopt;
}

std::vector<CameraInfo> selectableCameras(const std::vector<CameraInfo>& connected, bool lidClosed)
{
    std::vector<CameraInfo> result;
    for (const CameraInfo& camera : connected) {
        if (!camera.infrared && !(lidClosed && camera.builtIn)) {
            result.push_back(camera);
        }
    }
    return result;
}

CameraChoice chooseCamera(const std::vector<CameraInfo>& connected, const std::vector<std::string>& history,
                          bool lidClosed)
{
    CameraChoice choice;
    for (const std::string& id : history) {
        if (const CameraInfo* camera = findSelectable(connected, id, lidClosed)) {
            choice.effective = *camera;
            return choice;
        }
    }

    // Prefer the first built-in selectable camera; otherwise the first selectable one.
    const CameraInfo* fallback = nullptr;
    for (const CameraInfo& camera : connected) {
        if (camera.infrared || (lidClosed && camera.builtIn)) {
            continue;
        }
        if (camera.builtIn) {
            fallback = &camera;
            break;
        }
        if (fallback == nullptr) {
            fallback = &camera;
        }
    }

    if (fallback != nullptr) {
        choice.effective = *fallback;
        choice.fallbackToDefault = true;
    }
    return choice;
}

std::string lifecycleCameraIdList(const std::vector<std::string>& history, const std::optional<std::string>& selectedId)
{
    if (history.empty()) {
        return selectedId.value_or(std::string());
    }

    std::string list;
    for (std::size_t i = 0; i < history.size(); ++i) {
        if (i > 0) {
            list += '\n';
        }
        list += history[i];
    }
    return list;
}

}  // namespace telaviva
