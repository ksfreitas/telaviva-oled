#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace telaviva {

struct CameraInfo {
    std::string id;  // DeviceInformation id or symbolic link; the stable key
    std::wstring name;
    bool infrared = false;
    bool builtIn = false;  // front panel or internal
    bool hasInfraredPartner = false;  // a color camera with a paired infrared source; see findInfraredPartner
};

// Raw inputs for mergeCameraLists, filled from WinRT by the backend. No WinRT types here.
enum class CameraSourceKind { Color, Infrared, Other };

struct CameraSourceRecord {
    CameraSourceKind kind = CameraSourceKind::Other;
    std::string deviceId;  // DeviceInformation id of the source; empty when it has none
    std::string containerId;  // System.Devices.ContainerId as read from the device; any case, braces allowed
    std::string panel;  // enclosure panel, lowercase ("front", "back"); empty when unknown
    // Diagnostic only: production checks IsShareable at open time, on the infrared source.
    bool shareable = true;  // MediaFrameSourceInfo.IsShareable
    bool builtIn = false;  // front panel or internal
};

struct CameraGroupRecord {
    std::wstring name;  // MediaFrameSourceGroup.DisplayName
    std::vector<CameraSourceRecord> sources;
    std::string id;  // MediaFrameSourceGroup.Id as text; diagnostic only, the infrared probe report prints it
};

struct CameraDeviceRecord {
    std::string id;  // DeviceInformation id of a VideoCapture device
    std::wstring name;
    bool builtIn = false;
};

inline constexpr std::size_t kNoCameraGroup = static_cast<std::size_t>(-1);

// Index of the group that backs a device id, or kNoCameraGroup. A group matches when one of its
// sources has that device id. A group whose name equals deviceName wins, then a group with a color
// source, then the first in order.
std::size_t chooseGroupForDevice(const std::vector<CameraGroupRecord>& groups, const std::string& deviceId,
                                 const std::wstring& deviceName);

// The infrared source that pairs with a color camera: its index in the group list and its device id.
struct InfraredPartner {
    std::size_t groupIndex = 0;
    std::string sourceDeviceId;
};

// The partner of a color source and the reason for the outcome. reason is a stable English phrase, such as
// "same group", "same container", "no color source" or "ambiguous: several infrared devices".
struct InfraredPairing {
    std::optional<InfraredPartner> partner;
    std::string reason;
};

// The partner and the reason for the color source(s) with colorDeviceId. Rules, in order:
// (a) every color source with the id counts, in any group; a repeated id is not an ambiguity.
// (b) the infrared sources of every group that holds such a color source, deduplicated by device id: one distinct
//     device gives the partner, in the lowest-index group that holds both sources; several give no partner.
// (c) only when no such group holds an infrared source: the infrared sources of infrared-only groups whose container
//     id matches a color source. The computer's own container matches only when both sources are built in and share a
//     non-empty panel. One distinct device, deduplicated by device id, gives the partner in its lowest-index group;
//     zero or several give no partner.
// Device ids compare ASCII case-insensitively; container ids do too, and ignore braces. shareable is not checked here.
InfraredPairing explainInfraredPartner(const std::vector<CameraGroupRecord>& groups, const std::string& colorDeviceId);

// The partner of explainInfraredPartner, or nullopt.
std::optional<InfraredPartner> findInfraredPartner(const std::vector<CameraGroupRecord>& groups,
                                                   const std::string& colorDeviceId);

// Camera list as other apps show it: one entry per VideoCapture device, with infrared classified
// through the matching group. A group with no matching device is not listed. Ids are unique.
std::vector<CameraInfo> mergeCameraLists(const std::vector<CameraDeviceRecord>& devices,
                                         const std::vector<CameraGroupRecord>& groups);

// Keeps one entry per id (ASCII case-insensitive), at the position of its first occurrence. An entry whose
// name equals the name of a device with the same id is kept in preference to earlier duplicates.
std::vector<CameraInfo> dedupeCameras(const std::vector<CameraInfo>& cameras,
                                      const std::vector<CameraDeviceRecord>& devices);

// Index of the camera whose id equals the stored id exactly (ASCII case-insensitive). Nullopt when the
// stored id is absent or no camera matches; the caller then shows the default item.
std::optional<std::size_t> findCameraIndex(const std::vector<CameraInfo>& cameras,
                                           const std::optional<std::string>& id);

struct CameraChoice {
    std::optional<CameraInfo> effective;
    // True whenever the default camera was used instead of a history entry.
    // This is a runtime choice only and is never written back to settings.
    bool fallbackToDefault = false;
};

// Infrared cameras are hidden until they are validated with the detector (Q8). Order is preserved.
// While lidClosed is true, built-in cameras are hidden too (FR-020). The remembered choice is not changed.
std::vector<CameraInfo> selectableCameras(const std::vector<CameraInfo>& connected, bool lidClosed = false);

// history is ordered most recent first. The default is used only when no history entry is selectable.
// While lidClosed is true, built-in cameras are skipped in both the history and the default (FR-020).
// When nothing else is selectable, effective is empty.
CameraChoice chooseCamera(const std::vector<CameraInfo>& connected, const std::vector<std::string>& history,
                          bool lidClosed = false);

// Value for the core camera lifecycle camera_id: history entries joined by "\n", or the selected id
// alone when the history is empty, or an empty string when neither exists.
std::string lifecycleCameraIdList(const std::vector<std::string>& history, const std::optional<std::string>& selectedId);

}  // namespace telaviva
