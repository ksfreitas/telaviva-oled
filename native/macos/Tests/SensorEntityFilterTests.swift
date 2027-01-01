import Foundation

// The Add sensor list rules: which entities the list shows, what a search matches (ignoring case for non-ASCII letters too,
// in the name, the entity ID and the state text, never the unit), and the name a chosen entity suggests.

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("SensorEntityFilterTests: \(message)") }
}

private func entity(_ entityID: String, name: String, text: String = "1", unit: String? = nil,
                    relevant: Bool = true) -> SensorBrowseEntity {
    SensorBrowseEntity(entityID: entityID, name: name, kind: .numeric, deviceClass: nil, unit: unit, text: text,
                       relevant: relevant)
}

@main
private struct SensorEntityFilterTests {
    static func main() {
        searchIgnoresCaseForNonASCIILetters()
        searchMatchesNameEntityIDAndStateText()
        searchDoesNotMatchTheUnit()
        showAllAddsTheIrrelevantEntities()
        suggestedNameUsesTheListedNameOrTheObjectPart()
        nameAfterChoiceKeepsATypedName()
        browseStateIsFinalOnceConnectedOrFailed()
        print("Sensor entity filter tests passed")
    }

    /// A connecting or disabled browse is still on its way, so the sheet keeps reading it. A connected list and a failed
    /// session are final, so the sheet stops reading.
    private static func browseStateIsFinalOnceConnectedOrFailed() {
        expect(!SensorEntityFilter.browseStateIsFinal("connecting"), "a connecting browse is not final")
        expect(!SensorEntityFilter.browseStateIsFinal("disabled"), "a disabled browse is not final")
        expect(!SensorEntityFilter.browseStateIsFinal(""), "an empty state is not final")
        expect(SensorEntityFilter.browseStateIsFinal("connected"), "a connected browse is final")
        expect(SensorEntityFilter.browseStateIsFinal("failed"), "a failed browse is final")
    }

    /// "área" finds "Área" and "ÁREA" finds it too: the case of every letter is ignored, accented ones included.
    private static func searchIgnoresCaseForNonASCIILetters() {
        let entities = [entity("sensor.area_externa", name: "Área externa"), entity("sensor.desk", name: "Mesa")]
        let found = SensorEntityFilter.visible(entities, showAll: false, search: "área")
        expect(found.map { $0.entityID } == ["sensor.area_externa"], "área finds Área")
        expect(SensorEntityFilter.visible(entities, showAll: false, search: "ÁREA").count == 1, "ÁREA finds Área")
        expect(SensorEntityFilter.matches("Ñandu", "ñandu"), "a non-ASCII letter ignores case in both directions")
        expect(!SensorEntityFilter.matches("Mesa", "área"), "a different word does not match")
    }

    /// The name, the entity ID and the state text are each searched, ignoring case. A search that matches none shows none.
    private static func searchMatchesNameEntityIDAndStateText() {
        let entities = [
            entity("sensor.desk_lux", name: "Sala", text: "Ligado"),
            entity("sensor.other", name: "Outro", text: "142")
        ]
        expect(SensorEntityFilter.visible(entities, showAll: false, search: "SALA").count == 1,
               "the name is searched, ignoring case")
        expect(SensorEntityFilter.visible(entities, showAll: false, search: "DESK_LUX").count == 1,
               "the entity ID is searched, ignoring case")
        expect(SensorEntityFilter.visible(entities, showAll: false, search: "ligado").count == 1,
               "the state text is searched, ignoring case")
        expect(SensorEntityFilter.visible(entities, showAll: false, search: "zzz").isEmpty,
               "a search that matches nothing shows nothing")
    }

    /// The unit is shown next to the state but is not part of the search.
    private static func searchDoesNotMatchTheUnit() {
        let entities = [entity("sensor.lux", name: "Luz", text: "142", unit: "lx")]
        expect(SensorEntityFilter.visible(entities, showAll: false, search: "lx").isEmpty, "the unit is not searched")
    }

    /// Only the relevant entities are listed by default. Show all adds the others, and the search still applies to both.
    private static func showAllAddsTheIrrelevantEntities() {
        let entities = [entity("sensor.a", name: "A"), entity("switch.b", name: "B", relevant: false)]
        expect(SensorEntityFilter.visible(entities, showAll: false, search: "").map { $0.entityID } == ["sensor.a"],
               "only the relevant entities are shown by default")
        expect(SensorEntityFilter.visible(entities, showAll: true, search: "").count == 2, "Show all shows every entity")
        expect(SensorEntityFilter.visible(entities, showAll: true, search: "b").map { $0.entityID } == ["switch.b"],
               "Show all and the search work together")
    }

    /// A listed name is suggested. A typed entity ID that the list does not hold suggests its object part, the text after the dot.
    private static func suggestedNameUsesTheListedNameOrTheObjectPart() {
        expect(SensorEntityFilter.suggestedName(entityID: "sensor.office_illuminance", listedName: "Escritório")
               == "Escritório", "a listed name is suggested")
        expect(SensorEntityFilter.suggestedName(entityID: "sensor.office_illuminance", listedName: "")
               == "office_illuminance", "an entity without a listed name suggests its object part")
        expect(SensorEntityFilter.objectPart(of: "sensor.office_illuminance") == "office_illuminance",
               "the object part is the text after the dot")
        expect(SensorEntityFilter.objectPart(of: "sensor") == "", "an ID without a dot has no object part")
        expect(SensorEntityFilter.objectPart(of: "a.b.c") == "", "an ID with two dots has no object part")
    }

    /// The suggestion replaces the name only while the name is empty or still holds the last suggestion.
    private static func nameAfterChoiceKeepsATypedName() {
        expect(SensorEntityFilter.nameAfterChoice(current: "", lastSuggestion: "", suggestion: "Sala") == "Sala",
               "an empty name takes the suggestion")
        expect(SensorEntityFilter.nameAfterChoice(current: "Sala", lastSuggestion: "Sala", suggestion: "Cozinha")
               == "Cozinha", "the last suggestion is replaced")
        expect(SensorEntityFilter.nameAfterChoice(current: "Minha luz", lastSuggestion: "Sala", suggestion: "Cozinha")
               == "Minha luz", "a name the user typed is kept")
    }
}
