import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("SensorSettingsTests: \(message)") }
}

@main
private struct SensorSettingsTests {
    /// The example of contracts.md, with the monitor id filled in.
    private static let contractExample = #"""
    { "server": { "enabled": true, "url": "http://192.168.1.10:8123" },
      "items": [
        { "id": "s-1f3a", "name": "Office illuminance", "kind": "numeric", "entity_id": "sensor.office_illuminance" },
        { "id": "s-88c0", "name": "Desk radar", "kind": "boolean", "entity_id": "binary_sensor.desk_occupancy" }
      ],
      "brightness_enabled": true,
      "monitors": {
        "monitor-a": {
          "sensor_id": "s-1f3a",
          "curves": { "s-1f3a": [ { "value": 5, "brightness": 12 }, { "value": 800, "brightness": 85 } ] }
        }
      },
      "presence_source": "camera_and_sensor",
      "presence_sensor_id": "s-88c0",
      "absence_wait_s": 5 }
    """#

    static func main() {
        decodesTheContractExample()
        emptyObjectDecodesToTheDefaults()
        encodingMatchesTheContract()
        itemsCarryTheirEntityID()
        kindFollowsTheDomain()
        settingsSurviveAJSONRoundTrip()
        snapshotSensorsDecode()
        browseResultDecodes()
        serverValidationRules()
        nameRules()
        makeIDHasTheContractFormat()
        addSensorAssignsUniqueIDsAndRespectsTheLimit()
        renameSensorTrimsAndRejects()
        removeSensorRemovesEveryReference()
        usageCountsMonitorsAndPresence()
        entityIDRules()
        presenceKeysFollowTheWindowsRules()
        curvePointsSortAndReplaceTheSameValue()
        curvePointRulesRefuseOutOfRangeInput()
        curvePointLimitsHold()
        removingAPointKeepsTheSensorChoice()
        switchingTheSensorKeepsEachCurve()
        monitorsChooseOnlyNumericSensors()
        sensorsOfKindKeepListOrder()
        brightnessSourceMapsToTheTwoSwitches()
        macBookScreenIsOfferedWhenUsableOrCurrent()
        presenceSourceUsesCameraAndSensorAsNamed()
        presenceSensorIsChosenWhenThereIsOneBooleanSensor()
        sensorBrightnessStatusKeysFollowTheCore()
        numberTextAndTypedNumbers()
        brightnessIsAWholePercent()
        typedNumbersFollowTheAppLanguage()
        replaceCurvePointFindsThePointByItsStoredValue()
        unknownKindRefusesTheItem()
        sensorsSnapshotReadsOnlyOKNumbers()
        readingLineShowsTheNumberOrTheStatus()
        print("Sensor settings tests passed")
    }

    /// The presence keys and the attention rule of the Windows flyout: a state names its text; an unknown state names the
    /// problem when there is one; only a named problem other than sensor_waiting asks for attention.
    private static func presenceKeysFollowTheWindowsRules() {
        func presence(_ state: String, _ problem: String? = nil) -> CorePresence {
            CorePresence(source: .sensor, state: state, by: nil, problem: problem)
        }
        let states: [(String, String)] = [
            ("present", "flyout.presence.detected"), ("absent", "flyout.presence.absent"),
            ("waiting", "flyout.presence.waiting"), ("off", "flyout.presence.off"), ("unknown", "flyout.presence.unknown"),
        ]
        for (state, key) in states {
            expect(presence(state).stateKey == key, "state \(state) names \(key)")
        }
        let problems: [(String, String)] = [
            ("no_sensor", "flyout.presence.noSensor"), ("server_disconnected", "flyout.presence.serverDisconnected"),
            ("sensor_offline", "flyout.presence.sensorOffline"), ("sensor_waiting", "flyout.presence.sensorWaiting"),
            ("sensor_invalid", "flyout.presence.sensorInvalid"),
        ]
        for (problem, key) in problems {
            expect(presence("unknown", problem).stateKey == key, "an unknown state reads as problem \(problem)")
            expect(presence("unknown", problem).problemKey == key, "problem \(problem) has its text")
            expect(presence("present", problem).stateKey == "flyout.presence.detected", "a present state keeps its own text")
        }
        expect(presence("unknown", "made_up").stateKey == "flyout.presence.unknown"
               && presence("unknown", "made_up").problemKey == nil, "an unnamed problem reads as unknown with no text")
        expect(presence("unknown").problemKey == nil, "no problem has no problem text")
        expect(presence("absent", "sensor_offline").needsAttention, "a named problem asks for attention")
        expect(!presence("present", "sensor_waiting").needsAttention, "sensor_waiting does not ask for attention")
        expect(!presence("present").needsAttention, "no problem asks for nothing")
        expect(presence("present").detected && presence("waiting").detected, "present and waiting count as detected")
        expect(!presence("absent").detected && !presence("off").detected && !presence("unknown").detected,
               "absent, off and unknown do not count as detected")
    }

    private static func decodeSettings(_ text: String) -> SensorSettings {
        try! JSONDecoder().decode(SensorSettings.self, from: Data(text.utf8))
    }

    private static func sensor(_ id: String, _ name: String = "Sensor", kind: SensorKind = .numeric) -> SensorItem {
        SensorItem(id: id, name: name, kind: kind,
                   entityID: kind == .boolean ? "binary_sensor.office_door" : "sensor.office_lux")
    }

    private static func decodesTheContractExample() {
        let settings = decodeSettings(contractExample)
        expect(settings.server == SensorServer(enabled: true, url: "http://192.168.1.10:8123"),
               "the server decodes")
        expect(settings.items.count == 2, "both items decode")
        expect(settings.items[0] == SensorItem(id: "s-1f3a", name: "Office illuminance", kind: .numeric,
                                               entityID: "sensor.office_illuminance"),
               "a numeric item decodes with its entity ID")
        expect(settings.items[1].kind == .boolean && settings.items[1].entityID == "binary_sensor.desk_occupancy",
               "a boolean item keeps its entity ID")
        expect(settings.brightnessEnabled, "brightness from sensors decodes")
        expect(settings.presenceSource == .cameraAndSensor, "the presence source decodes")
        expect(settings.presenceSensorID == "s-88c0", "the presence sensor decodes")
        expect(settings.absenceWaitSeconds == 5, "the absence wait decodes")
        expect(settings.monitors["monitor-a"] == SensorMonitor(
                   sensorID: "s-1f3a",
                   curves: ["s-1f3a": [SensorCurvePoint(value: 5, brightness: 12),
                                       SensorCurvePoint(value: 800, brightness: 85)]]),
               "the monitor's source and curves decode")
    }

    private static func emptyObjectDecodesToTheDefaults() {
        expect(decodeSettings("{}") == SensorSettings.defaults, "an empty object decodes to the defaults")
        let defaults = SensorSettings.defaults
        expect(defaults.server == SensorServer.defaults, "the default server is the core's")
        expect(defaults.absenceWaitSeconds == 5, "the default absence wait is 5 seconds")
        expect(defaults.presenceSource == .camera, "the default presence source is the camera")
        expect(!defaults.brightnessEnabled, "brightness from sensors is off by default")
        expect(defaults.presenceSensorID == nil, "no presence sensor by default")

        let partial = decodeSettings(#"{ "absence_wait_s": 30, "server": { "url": "http://ha.local:8123" } }"#)
        expect(partial.absenceWaitSeconds == 30 && partial.server.url == "http://ha.local:8123"
               && partial.server.enabled == false && partial.items.isEmpty,
               "absent keys take their defaults one by one")

        let unknownSource = decodeSettings(#"{ "presence_source": "radar" }"#)
        expect(unknownSource.presenceSource == .camera, "an unknown presence source reads as the camera")
    }

    private static func encodingMatchesTheContract() {
        let object = SensorSettings.defaults.json
        let keys: Set<String> = ["server", "items", "brightness_enabled", "monitors", "presence_source",
                                 "presence_sensor_id", "absence_wait_s"]
        expect(Set(object.keys) == keys, "the object carries exactly the contract keys")
        expect((object["presence_source"] as? String) == "camera", "the presence source is sent as its name")
        expect((object["absence_wait_s"] as? Int) == 5, "the absence wait is an integer")
        expect((object["brightness_enabled"] as? Bool) == false, "brightness from sensors is sent as a boolean")
        let server = object["server"] as? [String: Any]
        expect((server?["url"] as? String) == "" && (server?["enabled"] as? Bool) == false,
               "the server object carries its keys")
        expect(object["presence_sensor_id"] is NSNull, "an absent presence sensor is an explicit null")
        expect(JSONSerialization.isValidJSONObject(object), "the payload is valid JSON")
    }

    private static func itemsCarryTheirEntityID() {
        let numeric = SensorItem(id: "s-1", name: "Light", kind: .numeric, entityID: "sensor.office_lux")
        let keys: Set<String> = ["id", "name", "kind", "entity_id"]
        expect(Set(numeric.json.keys) == keys, "an item carries exactly the contract keys")
        expect((numeric.json["entity_id"] as? String) == "sensor.office_lux" && (numeric.json["kind"] as? String) == "numeric",
               "the entity ID and the kind are sent")

        var settings = SensorSettings.defaults
        settings.items = [numeric]
        settings.monitors = ["monitor-a": SensorMonitor(sensorID: nil,
                                                        curves: ["s-1": [SensorCurvePoint(value: 5, brightness: 12)]])]
        let monitor = (settings.json["monitors"] as? [String: Any])?["monitor-a"] as? [String: Any]
        expect(monitor?["sensor_id"] is NSNull, "a monitor with no source sends sensor_id as null")
        let points = (monitor?["curves"] as? [String: Any])?["s-1"] as? [[String: Any]]
        expect((points?.first?["brightness"] as? Int) == 12 && (points?.first?["value"] as? Double) == 5,
               "curve points carry their value and brightness")
        expect(JSONSerialization.isValidJSONObject(settings.json), "the settings payload is valid JSON")
    }

    /// The kind of a sensor follows the domain of its entity, and the domain is the text before the first dot.
    private static func kindFollowsTheDomain() {
        expect(SensorKind.forEntityID("sensor.a") == .numeric && SensorKind.forEntityID("number.b") == .numeric
               && SensorKind.forEntityID("input_number.c") == .numeric, "number domains are numeric")
        expect(SensorKind.forEntityID("binary_sensor.a") == .boolean && SensorKind.forEntityID("input_boolean.b") == .boolean
               && SensorKind.forEntityID("person.c") == .boolean && SensorKind.forEntityID("device_tracker.d") == .boolean,
               "yes-or-no domains are boolean")
        expect(SensorKind.forEntityID("light.desk") == nil && SensorKind.forEntityID("nodot") == nil,
               "other domains and IDs without a dot have no kind")
        expect(SensorItem.domain(of: "sensor.office") == "sensor" && SensorItem.domain(of: "nodot") == nil,
               "the domain is the text before the dot")
    }

    private static func settingsSurviveAJSONRoundTrip() {
        var settings = decodeSettings(contractExample)
        settings.presenceSensorID = nil
        let data = try! JSONSerialization.data(withJSONObject: settings.json)
        let again = try! JSONDecoder().decode(SensorSettings.self, from: data)
        expect(again == settings, "encoding and then decoding returns the same settings")
    }

    private static func snapshotSensorsDecode() {
        let snapshot = try! JSONDecoder().decode(SensorsSnapshot.self, from: Data(#"""
        {"connection":"connected","error":null,"next_tick_in_ms":1000,"values":[{"id":"s-1f3a","status":"ok","value":142.0,"live":true,"received_at_ms":120500},{"id":"s-88c0","status":"waiting","value":true,"live":false},{"id":"s-2","status":"invalid","value":null,"live":false}]}
        """#.utf8))
        expect(snapshot.connection == "connected" && snapshot.error == nil && snapshot.nextTickInMs == 1_000,
               "the connection and the next tick decode")
        expect(snapshot.values[0] == SensorValue(id: "s-1f3a", status: "ok", value: .number(142), live: true,
                                                 receivedAtMs: 120_500),
               "a number reading decodes with its arrival time")
        expect(snapshot.values[1].value == .bool(true) && snapshot.values[1].receivedAtMs == nil,
               "a boolean reading decodes, and a missing arrival time is nil")
        expect(snapshot.values[2].value == nil && snapshot.values[2].status == "invalid",
               "a null reading decodes as nil")

        let idle = try! JSONDecoder().decode(SensorsSnapshot.self, from: Data(
            #"{"connection":"disabled","error":"unreachable","next_tick_in_ms":null,"values":[]}"#.utf8))
        expect(idle.nextTickInMs == nil && idle.error == "unreachable" && idle.values.isEmpty,
               "a disabled snapshot with an error decodes")
    }

    private static func browseResultDecodes() {
        let browse = try! JSONDecoder().decode(SensorBrowseResult.self, from: Data(#"""
        { "state": "connected", "error": null, "truncated": false, "entities": [
            { "entity_id": "sensor.office_illuminance", "name": "Office illuminance", "kind": "numeric",
              "device_class": "illuminance", "unit": "lx", "text": "142", "relevant": true },
            { "entity_id": "binary_sensor.desk", "name": "Desk", "kind": "boolean",
              "device_class": null, "unit": null, "text": "on", "relevant": false } ] }
        """#.utf8))
        expect(browse.state == "connected" && browse.error == nil && !browse.truncated && browse.entities.count == 2,
               "the browse header decodes")
        expect(browse.entities[0] == SensorBrowseEntity(entityID: "sensor.office_illuminance", name: "Office illuminance",
                                                        kind: .numeric, deviceClass: "illuminance", unit: "lx",
                                                        text: "142", relevant: true),
               "a numeric entity decodes with its class, unit and state")
        let desk = browse.entities[1]
        expect(desk.deviceClass == nil && desk.unit == nil && desk.kind == .boolean && !desk.relevant,
               "null class and unit decode as nil, and relevance is kept")

        let failed = try! JSONDecoder().decode(SensorBrowseResult.self, from: Data(
            #"{"state":"failed","error":null,"truncated":false,"entities":[]}"#.utf8))
        expect(failed.state == "failed" && failed.error == nil && failed.entities.isEmpty,
               "a failed browse without an error decodes")
    }

    private static func serverValidationRules() {
        expect(SensorServer.defaults.isValid, "the disabled default server is valid")
        expect(SensorServer(enabled: false, url: "").isValid, "a disabled server with no address is valid")
        expect(!SensorServer(enabled: true, url: "").isValid, "an enabled server needs an address")
        expect(SensorServer(enabled: true, url: "http://ha.local:8123").isValid, "a complete enabled server is valid")
        expect(SensorServer.maximumURLBytes == 300, "the address limit is 300 bytes")
        let longest = "http://" + String(repeating: "a", count: 300 - 7)
        expect(longest.utf8.count == 300 && SensorServer(enabled: true, url: longest).isValid,
               "a 300-byte address is valid")
        expect(!SensorServer(enabled: true, url: longest + "a").isValid, "a 301-byte address is refused")
    }

    /// An entity ID as the core accepts it: a domain and an object part, each of a to z, 0 to 9 and underscores, at most
    /// 255 bytes, in a domain that a sensor can use.
    private static func entityIDRules() {
        expect(SensorSettings.isValidEntityID("sensor.office_illuminance"), "a sensor entity is valid")
        expect(SensorSettings.isValidEntityID("binary_sensor.desk_occupancy"), "a binary sensor entity is valid")
        expect(SensorSettings.isValidEntityID("person.anna") && SensorSettings.isValidEntityID("input_number.target"),
               "person and input number entities are valid")
        expect(!SensorSettings.isValidEntityID(""), "an empty entity ID is refused")
        expect(!SensorSettings.isValidEntityID("sensor"), "an ID without a dot is refused")
        expect(!SensorSettings.isValidEntityID("sensor."), "an empty object part is refused")
        expect(!SensorSettings.isValidEntityID(".office"), "an empty domain is refused")
        expect(!SensorSettings.isValidEntityID("sensor.a.b"), "two dots are refused")
        expect(!SensorSettings.isValidEntityID("light.desk"), "a domain that no sensor uses is refused")
        expect(!SensorSettings.isValidEntityID("sensor.Office"), "upper-case letters are refused")
        expect(!SensorSettings.isValidEntityID("sensor.office-lux"), "a hyphen is refused")
        expect(!SensorSettings.isValidEntityID("sensor.office lux"), "a space is refused")
        let longest = "sensor." + String(repeating: "a", count: 248)
        expect(longest.utf8.count == 255 && SensorSettings.isValidEntityID(longest), "a 255-byte entity ID is valid")
        expect(!SensorSettings.isValidEntityID(longest + "a"), "a 256-byte entity ID is refused")
    }

    private static func nameRules() {
        expect(SensorSettings.isValidName("Office light"), "a plain name is valid")
        expect(SensorSettings.isValidName("  Desk  "), "surrounding spaces are removed before the length check")
        expect(!SensorSettings.isValidName(""), "an empty name is refused")
        expect(!SensorSettings.isValidName("   \t  "), "a blank name is refused")
        expect(SensorSettings.isValidName(String(repeating: "n", count: 64)), "a 64-character name is valid")
        expect(!SensorSettings.isValidName(String(repeating: "n", count: 65)), "a 65-character name is refused")
        expect(!SensorSettings.isValidName("bell\u{7}name"), "a control character is refused")
        expect(SensorSettings.trimmedName("  Desk  ") == "Desk", "the stored name is trimmed")
    }

    private static func makeIDHasTheContractFormat() {
        let hex = Set("0123456789abcdef")
        for _ in 0..<50 {
            let id = SensorSettings.makeID()
            expect(id.count == 10 && id.hasPrefix("s-") && id.dropFirst(2).allSatisfy { hex.contains($0) },
                   "an id is \"s-\" and 8 lowercase hex digits")
        }
    }

    private static func addSensorAssignsUniqueIDsAndRespectsTheLimit() {
        let draft = SensorItem(id: "", name: "  Office  ", kind: .numeric, entityID: "sensor.office_lux")
        var sequence: UInt32 = 0
        func nextID() -> String {
            sequence += 1
            return String(format: "s-%08x", sequence)
        }

        var settings = SensorSettings.defaults
        let first = settings.addSensor(draft, makeID: nextID)
        expect(first == "s-00000001" && settings.items.count == 1, "the first sensor takes the first id")
        expect(settings.items[0].id == "s-00000001" && settings.items[0].name == "Office",
               "the stored sensor has its id and a trimmed name")

        // The first draw collides with the stored id, so it is skipped and the next draw is used.
        sequence = 0
        let second = settings.addSensor(draft, makeID: nextID)
        expect(second == "s-00000002", "a colliding id is skipped")

        sequence = 100
        for _ in 0..<30 {
            expect(settings.addSensor(draft, makeID: nextID) != nil, "sensors up to the limit are accepted")
        }
        expect(settings.items.count == SensorSettings.maxItems, "the list holds 32 sensors")
        expect(settings.addSensor(draft, makeID: nextID) == nil && settings.items.count == 32,
               "a 33rd sensor is refused and nothing changes")

        var blank = SensorSettings.defaults
        var blankDraft = draft
        blankDraft.name = "   "
        expect(blank.addSensor(blankDraft, makeID: nextID) == nil && blank.items.isEmpty,
               "a blank name is refused")

        var stuck = SensorSettings.defaults
        expect(stuck.addSensor(draft, makeID: { "s-00000001" }) != nil, "the first sensor takes a constant id")
        expect(stuck.addSensor(draft, makeID: { "s-00000001" }) == nil && stuck.items.count == 1,
               "when no unused id turns up in 16 draws, the add is refused")
    }

    private static func renameSensorTrimsAndRejects() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-1", "Light")]
        expect(settings.renameSensor(id: "s-1", to: "  Desk lamp  "), "a valid name is accepted")
        expect(settings.items[0].name == "Desk lamp", "the new name is stored trimmed")
        expect(!settings.renameSensor(id: "s-1", to: "   "), "a blank name is refused")
        expect(!settings.renameSensor(id: "s-missing", to: "Other"), "an unknown id is refused")
        expect(settings.items[0].name == "Desk lamp", "refused renames change nothing")
    }

    private static func removeSensorRemovesEveryReference() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-a"), sensor("s-b"), sensor("s-p", kind: .boolean)]
        settings.brightnessEnabled = true
        settings.presenceSource = .cameraAndSensor
        settings.presenceSensorID = "s-p"
        let curve = [SensorCurvePoint(value: 5, brightness: 12), SensorCurvePoint(value: 800, brightness: 85)]
        settings.monitors = [
            "monitor-a": SensorMonitor(sensorID: "s-a", curves: ["s-a": curve, "s-b": curve]),
            "monitor-b": SensorMonitor(sensorID: "s-b", curves: ["s-a": curve]),
            "monitor-c": SensorMonitor(sensorID: nil, curves: ["s-a": curve]),
            "monitor-d": SensorMonitor(sensorID: "s-a", curves: [:])
        ]

        settings.removeSensor(id: "s-a")
        expect(settings.items.map { $0.id } == ["s-b", "s-p"], "the item is removed")
        expect(Set(settings.monitors.keys) == ["monitor-a", "monitor-b"],
               "a monitor left with neither a source nor a curve is dropped")
        expect(settings.monitors["monitor-a"]?.sensorID == nil
               && settings.monitors["monitor-a"]?.curves.keys.sorted() == ["s-b"],
               "a monitor that used the sensor keeps its other curves")
        expect(settings.monitors["monitor-b"]?.sensorID == "s-b" && settings.monitors["monitor-b"]?.curves.isEmpty == true,
               "a monitor keeps its own source when only a curve is removed")
        expect(settings.presenceSensorID == "s-p" && settings.presenceSource == .cameraAndSensor,
               "the presence settings of other sensors stay")

        settings.removeSensor(id: "s-p")
        expect(settings.presenceSensorID == nil && settings.presenceSource == .cameraAndSensor,
               "removing the presence sensor keeps the presence source")
    }

    private static func usageCountsMonitorsAndPresence() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-a"), sensor("s-p", kind: .boolean)]
        settings.monitors = [
            "monitor-b": SensorMonitor(sensorID: "s-a", curves: [:]),
            "monitor-a": SensorMonitor(sensorID: "s-a", curves: [:]),
            "monitor-c": SensorMonitor(sensorID: nil, curves: [:]),
            "monitor-d": SensorMonitor(sensorID: nil, curves: ["s-a": [SensorCurvePoint(value: 5, brightness: 12)]])
        ]
        // A monitor counts when the sensor is its brightness source or it holds points for it, whatever the brightness switch.
        let expected = SensorUsage(monitorIDs: ["monitor-a", "monitor-b", "monitor-d"], presence: false)
        expect(settings.usage(of: "s-a") == expected, "with sensor brightness off, the monitors that use the sensor still count")
        settings.brightnessEnabled = true
        expect(settings.usage(of: "s-a") == expected, "the monitors that use the sensor or hold its points are listed in order")
        settings.presenceSource = .sensor
        settings.presenceSensorID = "s-p"
        expect(settings.usage(of: "s-p") == SensorUsage(monitorIDs: [], presence: true),
               "a presence sensor in sensor mode counts as used")
        settings.presenceSource = .camera
        expect(settings.usage(of: "s-p").presence == false, "the camera mode ignores the presence sensor")
        expect(settings.usage(of: "s-z") == SensorUsage(monitorIDs: [], presence: false), "an unused sensor has no usage")
    }


    /// Points keep a curve sorted by value, and a value already on the curve takes the new brightness.
    private static func curvePointsSortAndReplaceTheSameValue() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-1"), sensor("s-2"), sensor("b-1", kind: .boolean)]
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 800, brightness: 85), "a first point is added")
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 5, brightness: 12), "a point below is added")
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 300, brightness: 40), "a point between is added")
        expect(settings.curve(monitorID: "m1", sensorID: "s-1").map(\.value) == [5, 300, 800], "the curve is sorted by value")
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 300, brightness: 60), "a repeated value is accepted")
        let replaced = settings.curve(monitorID: "m1", sensorID: "s-1")
        expect(replaced.count == 3 && replaced[1].brightness == 60,
               "a repeated value takes the new brightness instead of a second point")
    }

    /// A refused point changes nothing: a yes-or-no or unknown sensor, a NaN value, or a brightness outside 1 to 100.
    private static func curvePointRulesRefuseOutOfRangeInput() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-1"), sensor("b-1", kind: .boolean)]
        expect(!settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 5, brightness: 0), "brightness 0 is refused")
        expect(!settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 5, brightness: 101), "brightness 101 is refused")
        expect(!settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: .nan, brightness: 50), "a NaN value is refused")
        expect(!settings.addCurvePoint(monitorID: "m1", sensorID: "b-1", value: 1, brightness: 50),
               "a yes-or-no sensor has no curve")
        expect(!settings.addCurvePoint(monitorID: "m1", sensorID: "missing", value: 1, brightness: 50),
               "an unknown sensor has no curve")
        expect(settings.monitors.isEmpty, "a refused point leaves no monitor entry behind")
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 5, brightness: 1), "brightness 1 is accepted")
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 6, brightness: 100), "brightness 100 is accepted")
    }

    /// A curve holds 32 points and a monitor holds 16 curves; another monitor has its own allowance.
    private static func curvePointLimitsHold() {
        var settings = SensorSettings.defaults
        settings.items = (1...17).map { sensor("s-\($0)") }
        for value in 1...32 {
            expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: Double(value), brightness: 50),
                   "point \(value) of a curve is accepted")
        }
        expect(settings.curve(monitorID: "m1", sensorID: "s-1").count == SensorSettings.maxPointsPerCurve,
               "a curve holds 32 points")
        expect(!settings.canAddCurvePoint(monitorID: "m1", sensorID: "s-1", value: 33, brightness: 50), "a 33rd point is refused")
        expect(settings.canAddCurvePoint(monitorID: "m1", sensorID: "s-1", value: 7, brightness: 10),
               "a full curve still takes a new brightness for a value on it")
        for index in 2...16 {
            expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-\(index)", value: 10, brightness: 50),
                   "curve \(index) of the monitor is accepted")
        }
        expect(!settings.addCurvePoint(monitorID: "m1", sensorID: "s-17", value: 10, brightness: 50), "a 17th curve is refused")
        expect(settings.addCurvePoint(monitorID: "m2", sensorID: "s-17", value: 10, brightness: 50),
               "another monitor has its own curves")
    }

    /// Removing one point keeps the sensor choice; an emptied curve goes, and the monitor keeps its sensor.
    private static func removingAPointKeepsTheSensorChoice() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-1"), sensor("s-2"), sensor("b-1", kind: .boolean)]
        settings.setMonitorSensor(monitorID: "m1", sensorID: "s-1")
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 5, brightness: 12), "a point is added")
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 800, brightness: 85), "a second point is added")
        expect(settings.removeCurvePoint(monitorID: "m1", sensorID: "s-1", value: 5), "a point is removed")
        expect(settings.curve(monitorID: "m1", sensorID: "s-1").count == 1, "one point is left")
        expect(!settings.removeCurvePoint(monitorID: "m1", sensorID: "s-1", value: 5), "a removed point cannot be removed again")
        expect(settings.removeCurvePoint(monitorID: "m1", sensorID: "s-1", value: 800), "the last point is removed")
        expect(settings.monitors["m1"]?.sensorID == "s-1", "the monitor keeps its sensor when its curve is emptied")
        expect(settings.monitors["m1"]?.curves.isEmpty == true, "the emptied curve is dropped")
    }

    /// Switching the monitor's sensor keeps each sensor's own points.
    private static func switchingTheSensorKeepsEachCurve() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-1"), sensor("s-2")]
        settings.setMonitorSensor(monitorID: "m1", sensorID: "s-1")
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 5, brightness: 12), "a point is added")
        settings.setMonitorSensor(monitorID: "m1", sensorID: "s-2")
        expect(settings.curve(monitorID: "m1", sensorID: "s-1").count == 1, "the first sensor keeps its curve")
        expect(settings.curve(monitorID: "m1", sensorID: "s-2").isEmpty, "the second sensor starts empty")
        expect(settings.monitors["m1"]?.sensorID == "s-2", "the monitor now uses the second sensor")
    }

    /// A monitor takes only numeric sensors; choosing none drops an entry that has no curves.
    private static func monitorsChooseOnlyNumericSensors() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-1"), sensor("b-1", kind: .boolean)]
        settings.setMonitorSensor(monitorID: "m1", sensorID: "b-1")
        expect(settings.monitors["m1"] == nil, "a yes-or-no sensor cannot be a brightness source")
        settings.setMonitorSensor(monitorID: "m1", sensorID: "missing")
        expect(settings.monitors["m1"] == nil, "an unknown sensor cannot be a brightness source")
        settings.setMonitorSensor(monitorID: "m1", sensorID: "s-1")
        expect(settings.monitors["m1"] != nil, "a numeric sensor is chosen")
        settings.setMonitorSensor(monitorID: "m1", sensorID: nil)
        expect(settings.monitors["m1"] == nil, "choosing none drops the entry when it has no curves")
    }

    private static func sensorsOfKindKeepListOrder() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-2"), sensor("b-1", kind: .boolean), sensor("s-1")]
        expect(settings.sensorsOfKind(.numeric).map(\.id) == ["s-2", "s-1"], "numeric sensors keep the list order")
        expect(settings.sensorsOfKind(.boolean).map(\.id) == ["b-1"], "yes-or-no sensors are listed on their own")
    }

    /// The Automatic brightness choices map to the two switches; the sensor switch wins, and the MacBook-screen switch is kept.
    private static func brightnessSourceMapsToTheTwoSwitches() {
        expect(AmbientBrightnessSource.describing(ambientFollow: false, sensorBrightness: false) == .off,
               "both switches off is Off")
        expect(AmbientBrightnessSource.describing(ambientFollow: true, sensorBrightness: false) == .macBookScreen,
               "only the MacBook-screen switch is the MacBook screen")
        expect(AmbientBrightnessSource.describing(ambientFollow: false, sensorBrightness: true) == .sensor,
               "only the sensor switch is the sensor")
        expect(AmbientBrightnessSource.describing(ambientFollow: true, sensorBrightness: true) == .sensor,
               "the sensor switch wins when both are on")
        expect(AmbientBrightnessSource.off.switches(ambientFollow: true)
               == BrightnessSwitches(ambientFollow: false, sensorBrightness: false), "Off clears both switches")
        expect(AmbientBrightnessSource.macBookScreen.switches(ambientFollow: false)
               == BrightnessSwitches(ambientFollow: true, sensorBrightness: false), "the MacBook screen clears the sensor")
        expect(AmbientBrightnessSource.sensor.switches(ambientFollow: true)
               == BrightnessSwitches(ambientFollow: true, sensorBrightness: true), "Sensor keeps the MacBook-screen switch")
        expect(AmbientBrightnessSource.sensor.switches(ambientFollow: false)
               == BrightnessSwitches(ambientFollow: false, sensorBrightness: true), "Sensor with the MacBook-screen switch off")
    }

    private static func macBookScreenIsOfferedWhenUsableOrCurrent() {
        expect(AmbientBrightnessSource.macBookScreenOffered(available: true, current: .off), "an available MacBook screen is offered")
        expect(!AmbientBrightnessSource.macBookScreenOffered(available: false, current: .off),
               "an unavailable MacBook screen is not offered")
        expect(!AmbientBrightnessSource.macBookScreenOffered(available: false, current: .sensor),
               "not offered while the sensor is the choice")
        expect(AmbientBrightnessSource.macBookScreenOffered(available: false, current: .macBookScreen),
               "kept while it is the current choice")
    }

    private static func presenceSourceUsesCameraAndSensorAsNamed() {
        expect(SensorPresenceSource.camera.usesCamera && !SensorPresenceSource.camera.usesSensor, "the camera uses only the camera")
        expect(!SensorPresenceSource.sensor.usesCamera && SensorPresenceSource.sensor.usesSensor, "the sensor uses only the sensor")
        expect(SensorPresenceSource.cameraAndSensor.usesCamera && SensorPresenceSource.cameraAndSensor.usesSensor,
               "camera and sensor use both")
    }

    /// The presence sensor is picked for the user only when there is exactly one yes-or-no sensor.
    private static func presenceSensorIsChosenWhenThereIsOneBooleanSensor() {
        var one = SensorSettings.defaults
        one.items = [sensor("s-1"), sensor("b-1", kind: .boolean)]
        one.choosePresenceSource(.sensor)
        expect(one.presenceSource == .sensor && one.presenceSensorID == "b-1", "the only yes-or-no sensor is chosen")

        var stale = one
        stale.presenceSensorID = "gone"
        stale.choosePresenceSource(.cameraAndSensor)
        expect(stale.presenceSensorID == "b-1", "a missing choice is replaced by the only yes-or-no sensor")

        var several = SensorSettings.defaults
        several.items = [sensor("b-1", kind: .boolean), sensor("b-2", kind: .boolean)]
        several.choosePresenceSource(.sensor)
        expect(several.presenceSensorID == nil, "with several yes-or-no sensors none is chosen")

        var camera = one
        camera.choosePresenceSource(.camera)
        expect(camera.presenceSource == .camera && camera.presenceSensorID == "b-1", "the camera source keeps the choice")
    }

    /// The status under a monitor's brightness, per the core's sensor states.
    private static func sensorBrightnessStatusKeysFollowTheCore() {
        expect(SensorBrightnessText.statusKey(sensorFollow: "following", followActive: "sensor") == "ambient.sensorStatus.following",
               "following")
        expect(SensorBrightnessText.statusKey(sensorFollow: "calibrating", followActive: "none") == "ambient.sensorStatus.calibrating",
               "calibrating")
        expect(SensorBrightnessText.statusKey(sensorFollow: "not_configured", followActive: "none")
               == "ambient.sensorStatus.notConfigured", "not configured")
        expect(SensorBrightnessText.statusKey(sensorFollow: "held", followActive: "sensor") == "flyout.sensorHeld", "held")
        expect(SensorBrightnessText.statusKey(sensorFollow: "waiting", followActive: "sensor") == "flyout.sensorWaiting", "waiting")
        expect(SensorBrightnessText.statusKey(sensorFollow: "fallback", followActive: "laptop")
               == "flyout.sensorFallbackLaptop", "fallback to the MacBook screen")
        expect(SensorBrightnessText.statusKey(sensorFollow: "fallback", followActive: "none")
               == "flyout.sensorFallbackManual", "fallback to manual control")
        expect(SensorBrightnessText.statusKey(sensorFollow: "off", followActive: "none") == nil, "off has no status")
        expect(SensorBrightnessText.statusKey(sensorFollow: nil, followActive: nil) == nil, "a missing state has no status")
    }

    /// A curve brightness typed in a field is a whole percent from 1 to 100; a fraction is refused, as the sliders never make one.
    private static func brightnessIsAWholePercent() {
        expect(SensorSettings.parseBrightness("42") == 42, "a whole percent is read")
        expect(SensorSettings.parseBrightness(" 42 ") == 42, "spaces around a whole percent are ignored")
        expect(SensorSettings.parseBrightness("1") == 1 && SensorSettings.parseBrightness("100") == 100,
               "the limits 1 and 100 are accepted")
        expect(SensorSettings.parseBrightness("42.5") == nil, "a fraction is refused")
        expect(SensorSettings.parseBrightness("0") == nil && SensorSettings.parseBrightness("101") == nil,
               "values outside 1 to 100 are refused")
        expect(SensorSettings.parseBrightness("") == nil, "an empty field is refused")
    }

    /// Numbers are written with three decimals and the zeros dropped; the edit fields use the app language's decimal separator.
    private static func numberTextAndTypedNumbers() {
        expect(SensorSettings.numberText(12) == "12", "a whole number has no point")
        expect(SensorSettings.numberText(0.5) == "0.5", "trailing zeros are dropped")
        expect(SensorSettings.numberText(1.23456) == "1.235", "three decimals at most")
        expect(SensorSettings.numberText(-0.0001) == "0", "a negative zero reads as zero")
        expect(SensorSettings.numberText(.nan) == "", "a non-finite number reads as empty")
        expect(SensorSettings.editText(0.125, language: "pt-BR") == "0,125", "pt-BR edit text uses a decimal comma")
        expect(SensorSettings.editText(0.125, language: "en-US") == "0.125", "en-US edit text uses a decimal point")
        expect(SensorSettings.editText(-12.5, language: "pt-BR") == "-12,5", "a negative pt-BR edit text keeps its sign")
    }

    /// Typed numbers take a decimal point or a decimal comma in either language. A whole number grouped with the language's
    /// separator is refused: "1,000" is a thousand in en-US, "1.000" in pt-BR.
    private static func typedNumbersFollowTheAppLanguage() {
        expect(SensorSettings.parseNumber("1,000", language: "en-US") == nil, "en-US: 1,000 is a grouped thousand and is refused")
        expect(SensorSettings.parseNumber("1.000", language: "en-US") == 1, "en-US: 1.000 is a decimal")
        expect(SensorSettings.parseNumber("0.125", language: "en-US") == 0.125, "en-US: 0.125 is read")
        expect(SensorSettings.parseNumber("142,5", language: "en-US") == 142.5, "en-US: 142,5 is read")
        expect(SensorSettings.parseNumber("1,000", language: "pt-BR") == 1, "pt-BR: 1,000 is a decimal")
        expect(SensorSettings.parseNumber("1.000", language: "pt-BR") == nil, "pt-BR: 1.000 is a grouped thousand and is refused")
        expect(SensorSettings.parseNumber("0.125", language: "pt-BR") == 0.125, "pt-BR: 0.125 is read")
        expect(SensorSettings.parseNumber("142,5", language: "pt-BR") == 142.5, "pt-BR: 142,5 is read")
        expect(SensorSettings.parseNumber("-1,000", language: "en-US") == nil, "a grouped negative is refused")
        expect(SensorSettings.parseNumber("1,000,000", language: "en-US") == nil, "several groups are refused")
        expect(SensorSettings.parseNumber("1,0000", language: "en-US") == 1, "a group of four digits is not a grouped number")
        expect(SensorSettings.parseNumber(" 7 ", language: "en-US") == 7, "spaces around a number are ignored")
        expect(SensorSettings.parseNumber("abc", language: "pt-BR") == nil, "text is refused")
        expect(SensorSettings.parseNumber("nan", language: "en-US") == nil, "NaN is refused")
        expect(SensorSettings.parseNumber("inf", language: "pt-BR") == nil, "infinity is refused")
        for language in ["en-US", "pt-BR"] {
            for value in [0.125, 142.5, -3.25, 1000.5, 12.0] {
                let text = SensorSettings.editText(value, language: language)
                expect(SensorSettings.parseNumber(text, language: language) == value,
                       "edit text of \(value) reads back in \(language)")
            }
        }
    }

    /// Editing a point finds it by its stored value, so two points that read the same are told apart.
    private static func replaceCurvePointFindsThePointByItsStoredValue() {
        var settings = SensorSettings.defaults
        settings.items = [sensor("s-1")]
        // 0.1234 and 0.1236 both read as "0.123" and "0.124" to a user: the stored value must decide.
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 0.1234, brightness: 10), "the first point is added")
        expect(settings.addCurvePoint(monitorID: "m1", sensorID: "s-1", value: 0.1236, brightness: 20), "the second point is added")
        expect(settings.replaceCurvePoint(monitorID: "m1", sensorID: "s-1", oldValue: 0.1236, value: 0.5, brightness: 60),
               "the point with the stored old value is replaced")
        expect(settings.curve(monitorID: "m1", sensorID: "s-1")
               == [SensorCurvePoint(value: 0.1234, brightness: 10), SensorCurvePoint(value: 0.5, brightness: 60)],
               "only the replaced point changes, and the curve stays sorted")
        let curve = settings.curve(monitorID: "m1", sensorID: "s-1")
        expect(!settings.replaceCurvePoint(monitorID: "m1", sensorID: "s-1", oldValue: 0.1235, value: 1, brightness: 5),
               "a value that is not on the curve replaces nothing")
        expect(!settings.replaceCurvePoint(monitorID: "m1", sensorID: "s-1", oldValue: 0.5, value: 1, brightness: 0),
               "a brightness outside 1 to 100 is refused")
        expect(settings.curve(monitorID: "m1", sensorID: "s-1") == curve, "a refused replacement changes nothing")
        expect(settings.canReplaceCurvePoint(monitorID: "m1", sensorID: "s-1", oldValue: 0.5, value: 0.5, brightness: 70),
               "the check accepts the same change")
        expect(settings.curve(monitorID: "m1", sensorID: "s-1") == curve, "the check changes nothing")
        expect(settings.replaceCurvePoint(monitorID: "m1", sensorID: "s-1", oldValue: 0.5, value: 0.5, brightness: 70),
               "a point keeps its value and takes a new brightness")
        expect(settings.curve(monitorID: "m1", sensorID: "s-1").last?.brightness == 70, "the new brightness is stored")
        expect(settings.replaceCurvePoint(monitorID: "m1", sensorID: "s-1", oldValue: 0.5, value: 0.1234, brightness: 33),
               "a point moved onto a value already on the curve takes its brightness, as adding does")
        expect(settings.curve(monitorID: "m1", sensorID: "s-1") == [SensorCurvePoint(value: 0.1234, brightness: 33)],
               "the curve keeps one point for that value")
    }

    /// An item whose kind is not one of the two kinds is refused whole, so the list never holds a sensor of unknown kind.
    private static func unknownKindRefusesTheItem() {
        let item = try? JSONDecoder().decode(SensorItem.self, from: Data(
            #"{"id":"s-1","name":"Light","kind":"light","entity_id":"light.desk"}"#.utf8))
        expect(item == nil, "an unknown kind refuses the whole item")
    }

    /// A numeric sensor's value is read only when it is ok and a number.
    private static func sensorsSnapshotReadsOnlyOKNumbers() {
        let snapshot = SensorsSnapshot(connection: "connected", error: nil, nextTickInMs: nil, values: [
            SensorValue(id: "s-1", status: "ok", value: .number(412.5), live: true, receivedAtMs: nil),
            SensorValue(id: "s-2", status: "waiting", value: nil, live: false, receivedAtMs: nil),
            SensorValue(id: "b-1", status: "ok", value: .bool(true), live: true, receivedAtMs: nil),
        ])
        expect(snapshot.numericValue(of: "s-1") == 412.5, "an ok number is read")
        expect(snapshot.numericValue(of: "s-2") == nil, "a waiting sensor has no value")
        expect(snapshot.numericValue(of: "b-1") == nil, "a yes-or-no value is not a number")
        expect(snapshot.numericValue(of: "missing") == nil, "an unknown sensor has no value")
    }

    /// The line under a monitor's light sensor: an ok number is the reading; any other sensor, or a missing entry or snapshot,
    /// gives its status, which the Sensors page turns into text.
    private static func readingLineShowsTheNumberOrTheStatus() {
        let snapshot = SensorsSnapshot(connection: "connected", error: nil, nextTickInMs: nil, values: [
            SensorValue(id: "s-ok", status: "ok", value: .number(412.5), live: true, receivedAtMs: nil),
            SensorValue(id: "s-waiting", status: "waiting", value: nil, live: false, receivedAtMs: nil),
            SensorValue(id: "s-offline", status: "offline", value: nil, live: false, receivedAtMs: nil),
            SensorValue(id: "s-invalid", status: "invalid", value: nil, live: false, receivedAtMs: nil),
        ])
        expect(SensorReadingLine.choose(sensorID: "s-ok", in: snapshot) == .number(412.5),
               "an ok number is the reading")
        expect(SensorSettings.editText(412.5, language: "pt-BR") == "412,5"
               && SensorSettings.editText(412.5, language: "en-US") == "412.5",
               "the reading is written with the language's decimal separator")
        expect(SensorReadingLine.choose(sensorID: "s-waiting", in: snapshot) == .status(snapshot.values[1]),
               "a waiting sensor shows its status")
        expect(SensorReadingLine.choose(sensorID: "s-offline", in: snapshot) == .status(snapshot.values[2]),
               "an offline sensor shows its status")
        expect(SensorReadingLine.choose(sensorID: "s-invalid", in: snapshot) == .status(snapshot.values[3]),
               "an invalid sensor shows its status")
        expect(SensorReadingLine.choose(sensorID: "s-missing", in: snapshot) == .status(nil),
               "a sensor missing from the snapshot shows a status with no value")
        expect(SensorReadingLine.choose(sensorID: "s-ok", in: nil) == .status(nil),
               "no sensors snapshot shows a status with no value")
    }
}
