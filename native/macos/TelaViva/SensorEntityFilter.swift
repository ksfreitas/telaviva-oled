import Foundation

// The pure rules of the Add sensor list: which entities it shows, what a search matches, the name a chosen entity
// suggests, and whether a browse answer is final. Nothing here draws or calls the core, so the tests compile these rules alone.

enum SensorEntityFilter {
    /// Whether a browse answer is final: a connected list does not change, and a failed session never will, so the list is
    /// not read again. A connecting or disabled answer is not final.
    static func browseStateIsFinal(_ state: String) -> Bool {
        state == "connected" || state == "failed"
    }

    /// The entities the list shows: the relevant ones unless `showAll` is on, narrowed by `search`. The search keeps an
    /// entity whose name, entity ID or state text contains the search text, ignoring case. The unit is not searched.
    static func visible(_ entities: [SensorBrowseEntity], showAll: Bool, search: String) -> [SensorBrowseEntity] {
        let shown = showAll ? entities : entities.filter { $0.relevant }
        guard !search.isEmpty else { return shown }
        return shown.filter { entity in
            matches(entity.name, search) || matches(entity.entityID, search) || matches(entity.text, search)
        }
    }

    /// Whether `text` contains `query`, ignoring case for every letter, non-ASCII letters included, so "área" finds "Área".
    static func matches(_ text: String, _ query: String) -> Bool {
        text.range(of: query, options: .caseInsensitive) != nil
    }

    /// The name a chosen entity suggests: its listed name, or the text after the dot of its ID when it has no name. A typed
    /// entity ID that the list does not hold has no listed name, so it gets the same object part.
    static func suggestedName(entityID: String, listedName: String) -> String {
        listedName.isEmpty ? objectPart(of: entityID) : listedName
    }

    /// The name the field takes after a choice. The suggestion replaces the field only while the field is empty or still
    /// holds the last suggestion, so a name the user typed is kept.
    static func nameAfterChoice(current: String, lastSuggestion: String, suggestion: String) -> String {
        if current.isEmpty || current == lastSuggestion {
            return suggestion
        }
        return current
    }

    /// The text after the dot of an entity ID, or "" when the ID does not have exactly one dot.
    static func objectPart(of entityID: String) -> String {
        let parts = entityID.split(separator: ".", omittingEmptySubsequences: false)
        return parts.count == 2 ? String(parts[1]) : ""
    }
}
