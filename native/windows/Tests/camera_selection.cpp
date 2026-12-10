#include "TestHarness.h"

#include "Platform/CameraSelection.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace {

telaviva::CameraInfo makeCamera(const std::string& id, bool infrared = false, bool builtIn = false)
{
    telaviva::CameraInfo camera;
    camera.id = id;
    camera.name = L"Test camera";
    camera.infrared = infrared;
    camera.builtIn = builtIn;
    return camera;
}

// Compares the fields that the functions under test could change.
bool sameCameras(const std::vector<telaviva::CameraInfo>& a, const std::vector<telaviva::CameraInfo>& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].id != b[i].id || a[i].name != b[i].name || a[i].infrared != b[i].infrared ||
            a[i].builtIn != b[i].builtIn) {
            return false;
        }
    }
    return true;
}

}  // namespace

TEST(camera_selection_history_prefers_most_recent_connected)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("rgb-a"), makeCamera("rgb-b")};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {"rgb-a", "rgb-b"});
    CHECK(choice.effective.has_value());
    if (!choice.effective) {
        return;
    }
    CHECK_EQ(choice.effective->id, std::string("rgb-a"));
    CHECK(!choice.fallbackToDefault);
}

TEST(camera_selection_history_skips_disconnected_entry)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("rgb-b"), makeCamera("rgb-c")};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {"rgb-a", "rgb-b"});
    CHECK(choice.effective.has_value());
    if (!choice.effective) {
        return;
    }
    CHECK_EQ(choice.effective->id, std::string("rgb-b"));
    CHECK(!choice.fallbackToDefault);
}

TEST(camera_selection_history_skips_infrared_entry)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("ir-front", true), makeCamera("rgb-a")};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {"ir-front", "rgb-a"});
    CHECK(choice.effective.has_value());
    if (!choice.effective) {
        return;
    }
    CHECK_EQ(choice.effective->id, std::string("rgb-a"));
    CHECK(!choice.fallbackToDefault);
}

TEST(camera_selection_default_prefers_builtin_without_history)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("usb-a"), makeCamera("builtin", false, true)};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {});
    CHECK(choice.effective.has_value());
    if (!choice.effective) {
        return;
    }
    CHECK_EQ(choice.effective->id, std::string("builtin"));
    CHECK(choice.fallbackToDefault);
}

TEST(camera_selection_default_prefers_builtin_when_history_missing)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("usb-a"), makeCamera("builtin", false, true)};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {"missing"});
    CHECK(choice.effective.has_value());
    if (!choice.effective) {
        return;
    }
    CHECK_EQ(choice.effective->id, std::string("builtin"));
    CHECK(choice.fallbackToDefault);
}

TEST(camera_selection_default_first_non_infrared_without_builtin)
{
    const std::vector<telaviva::CameraInfo> connected = {
        makeCamera("ir-front", true), makeCamera("usb-a"), makeCamera("usb-b")};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {});
    CHECK(choice.effective.has_value());
    if (!choice.effective) {
        return;
    }
    CHECK_EQ(choice.effective->id, std::string("usb-a"));
    CHECK(choice.fallbackToDefault);
}

TEST(camera_selection_only_infrared_gives_nullopt)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("ir-front", true, true)};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {"ir-front"});
    CHECK(!choice.effective.has_value());
    CHECK(!choice.fallbackToDefault);
}

TEST(camera_selection_empty_connected_gives_nullopt)
{
    const telaviva::CameraChoice choice = telaviva::chooseCamera({}, {"rgb-a"});
    CHECK(!choice.effective.has_value());
    CHECK(!choice.fallbackToDefault);
}

TEST(camera_selection_select_drops_infrared_and_keeps_order)
{
    const std::vector<telaviva::CameraInfo> connected = {
        makeCamera("rgb-b"), makeCamera("ir-front", true), makeCamera("rgb-a")};
    const std::vector<telaviva::CameraInfo> result = telaviva::selectableCameras(connected);
    CHECK_EQ(result.size(), std::size_t(2));
    if (result.size() != 2) {
        return;
    }
    CHECK_EQ(result[0].id, std::string("rgb-b"));
    CHECK_EQ(result[1].id, std::string("rgb-a"));
}

// Locals keep the braced initializers out of the CHECK_EQ macro arguments.
TEST(camera_selection_lifecycle_id_list_joins_history)
{
    const std::vector<std::string> history = {"rgb-a", "rgb-b"};
    const std::string withoutSelected = telaviva::lifecycleCameraIdList(history, std::nullopt);
    CHECK_EQ(withoutSelected, std::string("rgb-a\nrgb-b"));

    // The selected id is ignored when history exists.
    const std::string withSelected = telaviva::lifecycleCameraIdList(history, std::optional<std::string>("rgb-c"));
    CHECK_EQ(withSelected, std::string("rgb-a\nrgb-b"));
}

TEST(camera_selection_lifecycle_id_list_uses_selected_without_history)
{
    const std::vector<std::string> empty;
    const std::string list = telaviva::lifecycleCameraIdList(empty, std::optional<std::string>("rgb-c"));
    CHECK_EQ(list, std::string("rgb-c"));
}

TEST(camera_selection_lifecycle_id_list_empty_without_either)
{
    const std::vector<std::string> empty;
    const std::string list = telaviva::lifecycleCameraIdList(empty, std::nullopt);
    CHECK_EQ(list, std::string());
}

TEST(camera_selection_inputs_are_not_modified)
{
    const std::vector<telaviva::CameraInfo> connected = {
        makeCamera("ir-front", true), makeCamera("usb-a"), makeCamera("builtin", false, true)};
    const std::vector<std::string> history = {"ir-front", "usb-a", "missing"};
    const std::optional<std::string> selected = std::string("usb-a");

    const std::vector<telaviva::CameraInfo> connectedBefore = connected;
    const std::vector<std::string> historyBefore = history;
    const std::optional<std::string> selectedBefore = selected;

    (void)telaviva::selectableCameras(connected);
    (void)telaviva::chooseCamera(connected, history);
    (void)telaviva::lifecycleCameraIdList(history, selected);

    CHECK(sameCameras(connected, connectedBefore));
    CHECK(history == historyBefore);
    CHECK(selected == selectedBefore);
}

namespace {

telaviva::CameraInfo namedCamera(const std::string& id, const std::wstring& name)
{
    telaviva::CameraInfo camera;
    camera.id = id;
    camera.name = name;
    return camera;
}

telaviva::CameraDeviceRecord deviceRecord(const std::string& id, const std::wstring& name)
{
    telaviva::CameraDeviceRecord device;
    device.id = id;
    device.name = name;
    return device;
}

telaviva::CameraSourceRecord sourceRecord(telaviva::CameraSourceKind kind, const std::string& deviceId)
{
    telaviva::CameraSourceRecord source;
    source.kind = kind;
    source.deviceId = deviceId;
    return source;
}

telaviva::CameraGroupRecord groupRecord(const std::wstring& name, const std::vector<telaviva::CameraSourceRecord>& sources)
{
    telaviva::CameraGroupRecord group;
    group.name = name;
    group.sources = sources;
    return group;
}

}  // namespace

TEST(camera_selection_dedupe_keeps_first_of_same_id)
{
    const std::vector<telaviva::CameraInfo> cameras = {
        namedCamera("dup", L"First"), namedCamera("other", L"Other"), namedCamera("DUP", L"Second")};
    const std::vector<telaviva::CameraInfo> result = telaviva::dedupeCameras(cameras, {});
    CHECK_EQ(result.size(), std::size_t(2));
    if (result.size() != 2) {
        return;
    }
    CHECK(result[0].name == L"First");
    CHECK_EQ(result[1].id, std::string("other"));
}

TEST(camera_selection_dedupe_prefers_device_name_over_earlier_duplicate)
{
    const std::vector<telaviva::CameraDeviceRecord> devices = {deviceRecord("rgb", L"Lenovo Performance RGB Camera")};
    const std::vector<telaviva::CameraInfo> cameras = {
        namedCamera("rgb", L"LenovoCam-Group"), namedCamera("rgb", L"Lenovo Performance RGB Camera")};
    const std::vector<telaviva::CameraInfo> result = telaviva::dedupeCameras(cameras, devices);
    CHECK_EQ(result.size(), std::size_t(1));
    if (result.size() != 1) {
        return;
    }
    CHECK(result[0].name == L"Lenovo Performance RGB Camera");
}

TEST(camera_selection_merge_ids_are_unique)
{
    const std::vector<telaviva::CameraDeviceRecord> devices = {
        deviceRecord("rgb", L"RGB"), deviceRecord("RGB", L"RGB")};
    const std::vector<telaviva::CameraInfo> result = telaviva::mergeCameraLists(devices, {});
    CHECK_EQ(result.size(), std::size_t(1));
}

TEST(camera_selection_merge_classifies_infrared_only_device)
{
    const std::vector<telaviva::CameraDeviceRecord> devices = {
        deviceRecord("ir-id", L"IR Cam"), deviceRecord("rgb-id", L"RGB Cam")};
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"IR Cam", {sourceRecord(telaviva::CameraSourceKind::Infrared, "ir-id")}),
        groupRecord(L"RGB Cam", {sourceRecord(telaviva::CameraSourceKind::Color, "rgb-id")})};
    const std::vector<telaviva::CameraInfo> result = telaviva::mergeCameraLists(devices, groups);
    CHECK_EQ(result.size(), std::size_t(2));
    if (result.size() != 2) {
        return;
    }
    CHECK(result[0].infrared);
    CHECK(!result[1].infrared);
}

TEST(camera_selection_merge_hello_group_is_not_infrared)
{
    // A group with both a color and an infrared source stays a color camera.
    const std::vector<telaviva::CameraDeviceRecord> devices = {deviceRecord("hello", L"Hello")};
    const std::vector<telaviva::CameraGroupRecord> groups = {groupRecord(L"Hello", {
        sourceRecord(telaviva::CameraSourceKind::Color, "hello"),
        sourceRecord(telaviva::CameraSourceKind::Infrared, "hello")})};
    const std::vector<telaviva::CameraInfo> result = telaviva::mergeCameraLists(devices, groups);
    CHECK_EQ(result.size(), std::size_t(1));
    if (result.size() != 1) {
        return;
    }
    CHECK(!result[0].infrared);
}

TEST(camera_selection_merge_drops_group_without_device)
{
    const std::vector<telaviva::CameraDeviceRecord> devices = {deviceRecord("rgb", L"RGB")};
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"RGB", {sourceRecord(telaviva::CameraSourceKind::Color, "rgb")}),
        groupRecord(L"Virtual", {sourceRecord(telaviva::CameraSourceKind::Color, "rgb")}),
        groupRecord(L"Orphan", {sourceRecord(telaviva::CameraSourceKind::Color, "orphan")})};
    const std::vector<telaviva::CameraInfo> result = telaviva::mergeCameraLists(devices, groups);
    CHECK_EQ(result.size(), std::size_t(1));
    if (result.size() != 1) {
        return;
    }
    CHECK_EQ(result[0].id, std::string("rgb"));
    CHECK(result[0].name == L"RGB");
}

TEST(camera_selection_choose_group_prefers_device_name)
{
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"LenovoCam-Group", {sourceRecord(telaviva::CameraSourceKind::Color, "rgb")}),
        groupRecord(L"Lenovo Performance RGB Camera", {sourceRecord(telaviva::CameraSourceKind::Color, "rgb")})};
    CHECK_EQ(telaviva::chooseGroupForDevice(groups, "rgb", L"Lenovo Performance RGB Camera"), std::size_t(1));
    CHECK_EQ(telaviva::chooseGroupForDevice(groups, "missing", L"Lenovo Performance RGB Camera"), telaviva::kNoCameraGroup);
}

TEST(camera_selection_merge_duplicate_devices_keep_unique_first)
{
    // Layer 1: the merge over duplicated device records still yields unique ids and the first entry.
    const std::vector<telaviva::CameraDeviceRecord> devices = {
        deviceRecord("Dup", L"First"), deviceRecord("dup", L"Second"), deviceRecord("other", L"Other")};
    const std::vector<telaviva::CameraInfo> result = telaviva::mergeCameraLists(devices, {});
    CHECK_EQ(result.size(), std::size_t(2));
    if (result.size() != 2) {
        return;
    }
    CHECK_EQ(result[0].id, std::string("Dup"));
    CHECK(result[0].name == L"First");
    CHECK_EQ(result[1].id, std::string("other"));
}

TEST(camera_selection_picker_pipeline_has_unique_ids)
{
    // Layer 3: the page pipeline (selectable, then dedupe) never yields two items with one id, and
    // applying the dedupe again changes nothing.
    telaviva::CameraInfo infraredCamera = namedCamera("ir", L"IR");
    infraredCamera.infrared = true;
    const std::vector<telaviva::CameraInfo> backend = {
        namedCamera("rgb", L"LenovoCam-Group"), infraredCamera, namedCamera("RGB", L"Lenovo Performance RGB Camera")};
    const std::vector<telaviva::CameraInfo> once = telaviva::dedupeCameras(telaviva::selectableCameras(backend), {});
    CHECK_EQ(once.size(), std::size_t(1));
    if (once.size() != 1) {
        return;
    }
    CHECK_EQ(once[0].id, std::string("rgb"));
    CHECK(once[0].name == L"LenovoCam-Group");

    const std::vector<telaviva::CameraInfo> twice = telaviva::dedupeCameras(once, {});
    CHECK_EQ(twice.size(), std::size_t(1));
}

TEST(camera_selection_dedupe_name_match_survives_across_layers)
{
    // Layer 1 and 2: the entry whose name matches the device name survives, and a second dedupe keeps it.
    const std::vector<telaviva::CameraDeviceRecord> devices = {deviceRecord("rgb", L"Lenovo Performance RGB Camera")};
    const std::vector<telaviva::CameraInfo> cameras = {
        namedCamera("rgb", L"LenovoCam-Group"), namedCamera("rgb", L"Lenovo Performance RGB Camera")};
    const std::vector<telaviva::CameraInfo> once = telaviva::dedupeCameras(cameras, devices);
    CHECK_EQ(once.size(), std::size_t(1));
    if (once.size() != 1) {
        return;
    }
    CHECK(once[0].name == L"Lenovo Performance RGB Camera");
    const std::vector<telaviva::CameraInfo> twice = telaviva::dedupeCameras(once, {});
    CHECK_EQ(twice.size(), std::size_t(1));
    CHECK(twice[0].name == L"Lenovo Performance RGB Camera");
}

TEST(camera_selection_find_index_exact_match)
{
    const std::vector<telaviva::CameraInfo> cameras = {namedCamera("a", L"A"), namedCamera("b", L"B")};
    const std::optional<std::string> stored = std::string("b");
    const std::optional<std::size_t> found = telaviva::findCameraIndex(cameras, stored);
    CHECK(found.has_value());
    if (found) {
        CHECK_EQ(*found, std::size_t(1));
    }
    const std::optional<std::size_t> upper = telaviva::findCameraIndex(cameras, std::optional<std::string>("B"));
    CHECK(upper.has_value());
}

TEST(camera_selection_find_index_missing_id_gives_nullopt)
{
    const std::vector<telaviva::CameraInfo> cameras = {namedCamera("a", L"A")};
    const std::optional<std::size_t> missing = telaviva::findCameraIndex(cameras, std::optional<std::string>("gone"));
    CHECK(!missing.has_value());
    const std::optional<std::size_t> none = telaviva::findCameraIndex(cameras, std::nullopt);
    CHECK(!none.has_value());
}

// Lid closed (FR-020): built-in cameras are never chosen, and the remembered choice is only skipped.
TEST(camera_selection_lid_closed_history_skips_builtin_for_usb)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("builtin", false, true), makeCamera("usb-a")};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {"builtin", "usb-a"}, true);
    CHECK(choice.effective.has_value());
    if (!choice.effective) {
        return;
    }
    CHECK_EQ(choice.effective->id, std::string("usb-a"));
    CHECK(!choice.fallbackToDefault);
}

TEST(camera_selection_lid_closed_history_of_builtin_only_gives_nullopt)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("builtin", false, true)};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {"builtin"}, true);
    CHECK(!choice.effective.has_value());
    CHECK(!choice.fallbackToDefault);
}

TEST(camera_selection_lid_closed_default_skips_builtin_without_history)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("builtin", false, true), makeCamera("usb-a")};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {}, true);
    CHECK(choice.effective.has_value());
    if (!choice.effective) {
        return;
    }
    CHECK_EQ(choice.effective->id, std::string("usb-a"));
    CHECK(choice.fallbackToDefault);
}

TEST(camera_selection_lid_closed_only_builtin_gives_nullopt)
{
    const std::vector<telaviva::CameraInfo> connected = {makeCamera("builtin", false, true)};
    const telaviva::CameraChoice choice = telaviva::chooseCamera(connected, {}, true);
    CHECK(!choice.effective.has_value());
    CHECK(!choice.fallbackToDefault);
}

TEST(camera_selection_lid_closed_selectable_hides_builtin)
{
    const std::vector<telaviva::CameraInfo> connected = {
        makeCamera("builtin", false, true), makeCamera("ir-front", true), makeCamera("usb-a")};
    const std::vector<telaviva::CameraInfo> closed = telaviva::selectableCameras(connected, true);
    CHECK_EQ(closed.size(), std::size_t(1));
    if (closed.size() != 1) {
        return;
    }
    CHECK_EQ(closed[0].id, std::string("usb-a"));

    // With the lid open the built-in camera is listed again, in order.
    const std::vector<telaviva::CameraInfo> open = telaviva::selectableCameras(connected, false);
    CHECK_EQ(open.size(), std::size_t(2));
    if (open.size() == 2) {
        CHECK_EQ(open[0].id, std::string("builtin"));
        CHECK_EQ(open[1].id, std::string("usb-a"));
    }
}

namespace {

// A source with the pairing fields set. Container ids are given as the device reports them.
telaviva::CameraSourceRecord pairedSource(telaviva::CameraSourceKind kind, const std::string& deviceId,
                                          const std::string& containerId, const std::string& panel = std::string(),
                                          bool builtIn = false)
{
    telaviva::CameraSourceRecord source = sourceRecord(kind, deviceId);
    source.containerId = containerId;
    source.panel = panel;
    source.builtIn = builtIn;
    return source;
}

// A color group "RGB" and an infrared-only group "IR" that both carry the computer's own container id.
std::vector<telaviva::CameraGroupRecord> computerContainerGroups(const std::string& colorPanel, bool colorBuiltIn,
                                                                 const std::string& irPanel, bool irBuiltIn)
{
    return {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb",
                                          "{00000000-0000-0000-FFFF-FFFFFFFFFFFF}", colorPanel, colorBuiltIn)}),
        groupRecord(L"IR", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir",
                                         "00000000-0000-0000-ffff-ffffffffffff", irPanel, irBuiltIn)})};
}

}  // namespace

// Infrared partner (architecture Decision 2, contracts.md "Pairing rules"). Container ids compare
// case-insensitively and ignore braces.

TEST(camera_selection_partner_same_group_infrared_wins)
{
    // The infrared-only group has the same container, but the infrared source in the color's group wins.
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"Hello", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-A}"),
                               pairedSource(telaviva::CameraSourceKind::Infrared, "hello-ir", "{CAM-A}")}),
        groupRecord(L"IR", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir-only", "cam-a")})};
    const std::optional<telaviva::InfraredPartner> partner = telaviva::findInfraredPartner(groups, "rgb");
    CHECK(partner.has_value());
    if (!partner) {
        return;
    }
    CHECK_EQ(partner->groupIndex, std::size_t(0));
    CHECK_EQ(partner->sourceDeviceId, std::string("hello-ir"));
}

TEST(camera_selection_partner_infrared_only_group_pairs_by_container)
{
    // "{CAM-A}" matches "cam-a": case and braces are ignored.
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-A}")}),
        groupRecord(L"IR", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "cam-a")})};
    const std::optional<telaviva::InfraredPartner> partner = telaviva::findInfraredPartner(groups, "rgb");
    CHECK(partner.has_value());
    if (!partner) {
        return;
    }
    CHECK_EQ(partner->groupIndex, std::size_t(1));
    CHECK_EQ(partner->sourceDeviceId, std::string("ir"));

    // Braces on the infrared side only, and other case.
    const std::vector<telaviva::CameraGroupRecord> reversed = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "Cam-A")}),
        groupRecord(L"IR", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "{CAM-a}")})};
    const std::optional<telaviva::InfraredPartner> other = telaviva::findInfraredPartner(reversed, "rgb");
    CHECK(other.has_value());
    if (other) {
        CHECK_EQ(other->groupIndex, std::size_t(1));
    }
}

TEST(camera_selection_partner_computer_container_pairs_with_same_builtin_panel)
{
    const std::vector<telaviva::CameraGroupRecord> groups = computerContainerGroups("front", true, "front", true);
    const std::optional<telaviva::InfraredPartner> partner = telaviva::findInfraredPartner(groups, "rgb");
    CHECK(partner.has_value());
    if (!partner) {
        return;
    }
    CHECK_EQ(partner->groupIndex, std::size_t(1));
    CHECK_EQ(partner->sourceDeviceId, std::string("ir"));
}

TEST(camera_selection_partner_computer_container_rejects_other_panel)
{
    const std::vector<telaviva::CameraGroupRecord> groups = computerContainerGroups("front", true, "back", true);
    CHECK(!telaviva::findInfraredPartner(groups, "rgb").has_value());
}

TEST(camera_selection_partner_computer_container_rejects_without_builtin)
{
    // Both sources must be built in.
    const std::vector<telaviva::CameraGroupRecord> colorNotBuiltIn = computerContainerGroups("front", false, "front", true);
    CHECK(!telaviva::findInfraredPartner(colorNotBuiltIn, "rgb").has_value());
    const std::vector<telaviva::CameraGroupRecord> irNotBuiltIn = computerContainerGroups("front", true, "front", false);
    CHECK(!telaviva::findInfraredPartner(irNotBuiltIn, "rgb").has_value());
}

TEST(camera_selection_partner_computer_container_rejects_empty_panel)
{
    const std::vector<telaviva::CameraGroupRecord> groups = computerContainerGroups("", true, "", true);
    CHECK(!telaviva::findInfraredPartner(groups, "rgb").has_value());
}

TEST(camera_selection_partner_two_candidates_give_none)
{
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-B}")}),
        groupRecord(L"IR A", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir-a", "cam-b")}),
        groupRecord(L"IR B", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir-b", "{CAM-B}")})};
    CHECK(!telaviva::findInfraredPartner(groups, "rgb").has_value());
}

TEST(camera_selection_partner_empty_container_gives_none)
{
    // An empty id, or one that is only braces, never matches another such id.
    const std::vector<telaviva::CameraGroupRecord> empty = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "")}),
        groupRecord(L"IR", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "")})};
    CHECK(!telaviva::findInfraredPartner(empty, "rgb").has_value());

    const std::vector<telaviva::CameraGroupRecord> braces = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{}")}),
        groupRecord(L"IR", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "{}")})};
    CHECK(!telaviva::findInfraredPartner(braces, "rgb").has_value());
}

TEST(camera_selection_partner_two_infrared_in_own_group_give_none)
{
    // Several infrared sources in the color's group give no partner, even when an infrared-only group matches.
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"Hello", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-F}"),
                               pairedSource(telaviva::CameraSourceKind::Infrared, "ir-a", "{CAM-F}"),
                               pairedSource(telaviva::CameraSourceKind::Infrared, "ir-b", "{CAM-F}")}),
        groupRecord(L"IR", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir-c", "cam-f")})};
    CHECK(!telaviva::findInfraredPartner(groups, "rgb").has_value());
}

TEST(camera_selection_partner_unknown_color_id_gives_none)
{
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-G}")}),
        groupRecord(L"IR", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "cam-g")})};
    CHECK(!telaviva::findInfraredPartner(groups, "missing").has_value());
    CHECK(!telaviva::findInfraredPartner(groups, "").has_value());
    // An infrared device id is not a color source, so it has no partner either.
    CHECK(!telaviva::findInfraredPartner(groups, "ir").has_value());
}

TEST(camera_selection_partner_repeated_color_id_pairs_to_the_one_infrared_device)
{
    // The same color id on two sources is not ambiguous: the one infrared device of the color groups pairs, in the
    // lowest-index group that holds both the color source and that device (group 0 here).
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"Hello", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-H}"),
                               pairedSource(telaviva::CameraSourceKind::Infrared, "hello-ir", "{CAM-H}")}),
        groupRecord(L"Virtual", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-H}")})};
    const std::optional<telaviva::InfraredPartner> partner = telaviva::findInfraredPartner(groups, "rgb");
    CHECK(partner.has_value());
    if (!partner) {
        return;
    }
    CHECK_EQ(partner->groupIndex, std::size_t(0));
    CHECK_EQ(partner->sourceDeviceId, std::string("hello-ir"));
}

TEST(camera_selection_partner_ignores_shareable)
{
    // A source that is not shareable is reported as unsupported by the open path, not by pairing.
    telaviva::CameraSourceRecord ir = pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "cam-d");
    ir.shareable = false;
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-D}")}),
        groupRecord(L"IR", {ir})};
    const std::optional<telaviva::InfraredPartner> partner = telaviva::findInfraredPartner(groups, "rgb");
    CHECK(partner.has_value());
    if (partner) {
        CHECK_EQ(partner->sourceDeviceId, std::string("ir"));
    }
}

TEST(camera_selection_merge_sets_partner_flag_for_paired_color_only)
{
    const std::vector<telaviva::CameraDeviceRecord> devices = {
        deviceRecord("rgb", L"RGB Cam"), deviceRecord("ir", L"IR Cam"), deviceRecord("plain", L"Plain Cam")};
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"RGB Cam", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-C}")}),
        groupRecord(L"IR Cam", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "cam-c")}),
        groupRecord(L"Plain Cam", {pairedSource(telaviva::CameraSourceKind::Color, "plain", "{CAM-E}")})};
    const std::vector<telaviva::CameraInfo> cameras = telaviva::mergeCameraLists(devices, groups);
    CHECK_EQ(cameras.size(), std::size_t(3));
    if (cameras.size() != 3) {
        return;
    }
    CHECK_EQ(cameras[0].id, std::string("rgb"));
    CHECK(!cameras[0].infrared);
    CHECK(cameras[0].hasInfraredPartner);
    CHECK_EQ(cameras[1].id, std::string("ir"));
    CHECK(cameras[1].infrared);
    CHECK(!cameras[1].hasInfraredPartner);
    CHECK_EQ(cameras[2].id, std::string("plain"));
    CHECK(!cameras[2].hasInfraredPartner);

    // The infrared-only entry is in none of the picker, the history or the default.
    const std::vector<telaviva::CameraInfo> picker = telaviva::selectableCameras(cameras);
    CHECK_EQ(picker.size(), std::size_t(2));
    const telaviva::CameraChoice fromHistory = telaviva::chooseCamera(cameras, {"ir"});
    CHECK(fromHistory.effective.has_value());
    if (fromHistory.effective) {
        CHECK_EQ(fromHistory.effective->id, std::string("rgb"));
    }
    CHECK(fromHistory.fallbackToDefault);
    const telaviva::CameraChoice fallback = telaviva::chooseCamera(cameras, {});
    CHECK(fallback.effective.has_value());
    if (fallback.effective) {
        CHECK_EQ(fallback.effective->id, std::string("rgb"));
    }
    CHECK(fallback.fallbackToDefault);
}

namespace {

const char* const kLenovoContainer = "{4A1F3C2E-9B7D-4E60-8A15-6C2D9F0B3E71}";

// The Lenovo Performance Camera as the hardware reports it. Group 0 is infrared only, group 1 is color only, and group 2
// holds the color and the infrared device together. Every source shares one container id, has no panel and is not built in.
std::vector<telaviva::CameraGroupRecord> lenovoGroups()
{
    return {
        groupRecord(L"IR Camera", {pairedSource(telaviva::CameraSourceKind::Infrared, "lenovo-ir", kLenovoContainer)}),
        groupRecord(L"RGB Camera", {pairedSource(telaviva::CameraSourceKind::Color, "lenovo-color", kLenovoContainer)}),
        groupRecord(L"LenovoCam-Group",
                    {pairedSource(telaviva::CameraSourceKind::Color, "lenovo-color", kLenovoContainer),
                     pairedSource(telaviva::CameraSourceKind::Infrared, "lenovo-ir", kLenovoContainer)})};
}

}  // namespace

TEST(camera_selection_partner_lenovo_topology_pairs_in_combined_group)
{
    const std::vector<telaviva::CameraGroupRecord> groups = lenovoGroups();
    const std::optional<telaviva::InfraredPartner> partner = telaviva::findInfraredPartner(groups, "lenovo-color");
    CHECK(partner.has_value());
    if (!partner) {
        return;
    }
    CHECK_EQ(partner->groupIndex, std::size_t(2));
    CHECK_EQ(partner->sourceDeviceId, std::string("lenovo-ir"));
}

TEST(camera_selection_partner_lenovo_topology_without_combined_group_pairs_by_container)
{
    // Without group 2 the color source has no infrared source in its group, so the shared container pairs it with group 0.
    const std::vector<telaviva::CameraGroupRecord> all = lenovoGroups();
    const std::vector<telaviva::CameraGroupRecord> groups = {all[0], all[1]};
    const std::optional<telaviva::InfraredPartner> partner = telaviva::findInfraredPartner(groups, "lenovo-color");
    CHECK(partner.has_value());
    if (!partner) {
        return;
    }
    CHECK_EQ(partner->groupIndex, std::size_t(0));
    CHECK_EQ(partner->sourceDeviceId, std::string("lenovo-ir"));
}

TEST(camera_selection_partner_lenovo_topology_two_infrared_devices_give_none)
{
    // A second infrared device in the combined group, or in the color-only group: either makes two distinct devices.
    std::vector<telaviva::CameraGroupRecord> combined = lenovoGroups();
    combined[2].sources.push_back(pairedSource(telaviva::CameraSourceKind::Infrared, "lenovo-ir-2", kLenovoContainer));
    CHECK(!telaviva::findInfraredPartner(combined, "lenovo-color").has_value());

    std::vector<telaviva::CameraGroupRecord> colorOnly = lenovoGroups();
    colorOnly[1].sources.push_back(pairedSource(telaviva::CameraSourceKind::Infrared, "lenovo-ir-2", kLenovoContainer));
    CHECK(!telaviva::findInfraredPartner(colorOnly, "lenovo-color").has_value());
}

TEST(camera_selection_partner_repeated_infrared_device_is_one_candidate)
{
    // One device listed twice in a group, and the same device in a second color group: one candidate, in the lowest group.
    const std::vector<telaviva::CameraGroupRecord> groups = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-K}"),
                             pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "{CAM-K}"),
                             pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "{CAM-K}")}),
        groupRecord(L"Virtual", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-K}"),
                                 pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "{CAM-K}")})};
    const std::optional<telaviva::InfraredPartner> partner = telaviva::findInfraredPartner(groups, "rgb");
    CHECK(partner.has_value());
    if (!partner) {
        return;
    }
    CHECK_EQ(partner->groupIndex, std::size_t(0));
    CHECK_EQ(partner->sourceDeviceId, std::string("ir"));
}

TEST(camera_selection_partner_reasons_name_each_outcome)
{
    const std::vector<telaviva::CameraGroupRecord> lenovo = lenovoGroups();
    const telaviva::InfraredPairing combined = telaviva::explainInfraredPartner(lenovo, "lenovo-color");
    CHECK(combined.partner.has_value());
    CHECK_EQ(combined.reason, std::string("same group"));

    const std::vector<telaviva::CameraGroupRecord> withoutCombined = {lenovo[0], lenovo[1]};
    const telaviva::InfraredPairing byContainer = telaviva::explainInfraredPartner(withoutCombined, "lenovo-color");
    CHECK(byContainer.partner.has_value());
    CHECK_EQ(byContainer.reason, std::string("same container"));

    const telaviva::InfraredPairing missing = telaviva::explainInfraredPartner(lenovo, "missing");
    CHECK(!missing.partner.has_value());
    CHECK_EQ(missing.reason, std::string("no color source"));

    // A color source with a container id and no infrared source anywhere.
    const std::vector<telaviva::CameraGroupRecord> colorOnly = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "{CAM-R}")})};
    const telaviva::InfraredPairing noInfrared = telaviva::explainInfraredPartner(colorOnly, "rgb");
    CHECK(!noInfrared.partner.has_value());
    CHECK_EQ(noInfrared.reason, std::string("no infrared source"));

    // A color source without a container id: the container rule cannot match.
    const std::vector<telaviva::CameraGroupRecord> noContainer = {
        groupRecord(L"RGB", {pairedSource(telaviva::CameraSourceKind::Color, "rgb", "")}),
        groupRecord(L"IR", {pairedSource(telaviva::CameraSourceKind::Infrared, "ir", "")})};
    const telaviva::InfraredPairing noContainerPairing = telaviva::explainInfraredPartner(noContainer, "rgb");
    CHECK(!noContainerPairing.partner.has_value());
    CHECK_EQ(noContainerPairing.reason, std::string("no container id"));

    // Two distinct infrared devices in the combined group.
    std::vector<telaviva::CameraGroupRecord> several = lenovoGroups();
    several[2].sources.push_back(pairedSource(telaviva::CameraSourceKind::Infrared, "lenovo-ir-2", kLenovoContainer));
    const telaviva::InfraredPairing ambiguous = telaviva::explainInfraredPartner(several, "lenovo-color");
    CHECK(!ambiguous.partner.has_value());
    CHECK_EQ(ambiguous.reason, std::string("ambiguous: several infrared devices"));
}

TEST(camera_selection_merge_lenovo_topology_marks_color_and_hides_infrared)
{
    // The device names equal their group names, as on the hardware, so the infrared device is read from its own group 0.
    const std::vector<telaviva::CameraDeviceRecord> devices = {
        deviceRecord("lenovo-color", L"RGB Camera"), deviceRecord("lenovo-ir", L"IR Camera")};
    const std::vector<telaviva::CameraInfo> cameras = telaviva::mergeCameraLists(devices, lenovoGroups());
    CHECK_EQ(cameras.size(), std::size_t(2));
    if (cameras.size() != 2) {
        return;
    }
    CHECK_EQ(cameras[0].id, std::string("lenovo-color"));
    CHECK(!cameras[0].infrared);
    CHECK(cameras[0].hasInfraredPartner);
    CHECK_EQ(cameras[1].id, std::string("lenovo-ir"));
    CHECK(cameras[1].infrared);
    CHECK(!cameras[1].hasInfraredPartner);

    // The infrared-only entry is not offered in the picker.
    const std::vector<telaviva::CameraInfo> picker = telaviva::selectableCameras(cameras);
    CHECK_EQ(picker.size(), std::size_t(1));
}
