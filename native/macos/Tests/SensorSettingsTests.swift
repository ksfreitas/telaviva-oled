import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("SensorSettingsTests: \(message)") }
}

@main
private struct SensorSettingsTests {
    /// The example of contracts.md, with the monitor id filled in.
    private static let contractExample = #"""
    { "server": { "enabled": true, "host": "192.168.1.10", "port": 1883, "username": "telaviva", "tls": false },
      "items": [
        { "id": "s-1f3a", "name": "Office light", "kind": "numeric",
          "topic": "zigbee2mqtt/office", "field": "/illuminance", "availability_topic": "zigbee2mqtt/office/availability" },
        { "id": "s-88c0", "name": "Desk radar", "kind": "boolean",
          "topic": "zigbee2mqtt/desk", "field": "/occupancy", "availability_topic": "",
          "present": "true", "absent": "false" }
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
        numericItemsOmitPresenceAndNullsAreExplicit()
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
        print("Sensor settings tests passed")
    }

    private static func decodeSettings(_ text: String) -> SensorSettings {
        try! JSONDecoder().decode(SensorSettings.self, from: Data(text.utf8))
    }

    private static func sensor(_ id: String, _ name: String = "Sensor", kind: SensorKind = .numeric) -> SensorItem {
        SensorItem(id: id, name: name, kind: kind, topic: "zigbee2mqtt/\(id)", field: "", availabilityTopic: "",
                   present: kind == .boolean ? "true" : nil, absent: kind == .boolean ? "false" : nil)
    }

    private static func decodesTheContractExample() {
        let settings = decodeSettings(contractExample)
        expect(settings.server == SensorServer(enabled: true, host: "192.168.1.10", port: 1_883,
                                               username: "telaviva", tls: false),
               "the server decodes")
        expect(settings.items.count == 2, "both items decode")
        expect(settings.items[0].kind == .numeric && settings.items[0].present == nil && settings.items[0].absent == nil,
               "a numeric item carries no present or absent")
        expect(settings.items[0].field == "/illuminance"
               && settings.items[0].availabilityTopic == "zigbee2mqtt/office/availability",
               "a numeric item keeps its field and availability topic")
        expect(settings.items[1].kind == .boolean && settings.items[1].present == "true"
               && settings.items[1].absent == "false",
               "a boolean item keeps its present and absent texts")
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

        let partial = decodeSettings(#"{ "absence_wait_s": 30, "server": { "host": "mqtt.local" } }"#)
        expect(partial.absenceWaitSeconds == 30 && partial.server.host == "mqtt.local"
               && partial.server.port == 1_883 && partial.items.isEmpty,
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
        expect((server?["port"] as? Int) == 1_883 && (server?["enabled"] as? Bool) == false
               && (server?["tls"] as? Bool) == false,
               "the server object carries its keys")
        expect(object["presence_sensor_id"] is NSNull, "an absent presence sensor is an explicit null")
        expect(JSONSerialization.isValidJSONObject(object), "the payload is valid JSON")
    }

    private static func numericItemsOmitPresenceAndNullsAreExplicit() {
        let numeric = SensorItem(id: "s-1", name: "Light", kind: .numeric, topic: "zigbee2mqtt/office",
                                 field: "/illuminance", availabilityTopic: "", present: nil, absent: nil)
        expect(numeric.json["present"] == nil && numeric.json["absent"] == nil,
               "a numeric item omits present and absent")
        let boolean = SensorItem(id: "s-2", name: "Radar", kind: .boolean, topic: "zigbee2mqtt/desk",
                                 field: "/occupancy", availabilityTopic: "", present: "true", absent: "false")
        expect((boolean.json["present"] as? String) == "true" && (boolean.json["absent"] as? String) == "false",
               "a boolean item carries present and absent")

        var settings = SensorSettings.defaults
        settings.items = [numeric, boolean]
        settings.monitors = ["monitor-a": SensorMonitor(sensorID: nil,
                                                        curves: ["s-1": [SensorCurvePoint(value: 5, brightness: 12)]])]
        let monitor = (settings.json["monitors"] as? [String: Any])?["monitor-a"] as? [String: Any]
        expect(monitor?["sensor_id"] is NSNull, "a monitor with no source sends sensor_id as null")
        let points = (monitor?["curves"] as? [String: Any])?["s-1"] as? [[String: Any]]
        expect((points?.first?["brightness"] as? Int) == 12 && (points?.first?["value"] as? Double) == 5,
               "curve points carry their value and brightness")
        expect(JSONSerialization.isValidJSONObject(settings.json), "the settings payload is valid JSON")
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
        { "state": "connected", "error": null, "truncated": false, "topics": [
            { "topic": "zigbee2mqtt/office", "retained": true,
              "fields": [ { "field": "/illuminance", "text": "142", "kinds": ["numeric"] },
                          { "field": "/occupancy", "text": "true", "kinds": ["boolean"], "pair": ["true", "false"] } ],
              "availability_topic": "zigbee2mqtt/office/availability" } ] }
        """#.utf8))
        expect(browse.state == "connected" && browse.error == nil && !browse.truncated && browse.topics.count == 1,
               "the browse header decodes")
        let topic = browse.topics[0]
        expect(topic.topic == "zigbee2mqtt/office" && topic.retained
               && topic.availabilityTopic == "zigbee2mqtt/office/availability",
               "the topic decodes with its suggested availability topic")
        expect(topic.fields[0].pair == nil && topic.fields[0].kinds == ["numeric"],
               "a numeric field has no pair")
        expect(topic.fields[1].pair == ["true", "false"] && topic.fields[1].text == "true",
               "a boolean field keeps its pair")
    }

    private static func serverValidationRules() {
        expect(SensorServer.isValidHost("192.168.1.10") && SensorServer.isValidHost("mqtt.local"),
               "addresses and names are valid hosts")
        expect(SensorServer.isValidHost(""), "an empty host is valid by itself")
        expect(SensorServer.isValidHost(String(repeating: "a", count: 253)), "a 253-byte host is valid")
        expect(!SensorServer.isValidHost(String(repeating: "a", count: 254)), "a 254-byte host is too long")
        expect(!SensorServer.isValidHost("mqtt://broker") && !SensorServer.isValidHost("user@broker")
               && !SensorServer.isValidHost("bad host") && !SensorServer.isValidHost("bad\tname"),
               "a scheme, an at-sign, a space and a tab are refused")
        expect(SensorServer.isValidPort(1) && SensorServer.isValidPort(65_535)
               && !SensorServer.isValidPort(0) && !SensorServer.isValidPort(65_536),
               "ports are 1 to 65535")
        expect(SensorServer.isValidUsername("") && SensorServer.isValidUsername(String(repeating: "u", count: 128)),
               "a username of up to 128 bytes is valid")
        expect(!SensorServer.isValidUsername(String(repeating: "u", count: 129)) && !SensorServer.isValidUsername("a\u{0}b"),
               "a longer username, or one with a NUL, is refused")
        expect(SensorServer(enabled: false, host: "", port: 1_883, username: "", tls: false).isValid,
               "a disabled server with no host is valid")
        expect(!SensorServer(enabled: true, host: "", port: 1_883, username: "", tls: false).isValid,
               "an enabled server needs a host")
        expect(SensorServer(enabled: true, host: "mqtt.local", port: 8_883, username: "u", tls: true).isValid,
               "a complete enabled server is valid")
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
        let draft = SensorItem(id: "", name: "  Office  ", kind: .numeric, topic: "zigbee2mqtt/office",
                               field: "", availabilityTopic: "", present: nil, absent: nil)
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
            "monitor-c": SensorMonitor(sensorID: nil, curves: [:])
        ]
        expect(settings.usage(of: "s-a") == SensorUsage(monitorIDs: [], presence: false),
               "with sensor brightness off, no monitor uses the sensor")
        settings.brightnessEnabled = true
        expect(settings.usage(of: "s-a") == SensorUsage(monitorIDs: ["monitor-a", "monitor-b"], presence: false),
               "the monitors that use the sensor are listed in order")
        settings.presenceSource = .sensor
        settings.presenceSensorID = "s-p"
        expect(settings.usage(of: "s-p") == SensorUsage(monitorIDs: [], presence: true),
               "a presence sensor in sensor mode counts as used")
        settings.presenceSource = .camera
        expect(settings.usage(of: "s-p").presence == false, "the camera mode ignores the presence sensor")
    }
}
