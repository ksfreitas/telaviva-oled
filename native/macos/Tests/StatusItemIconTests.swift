import AppKit
import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("StatusItemIconTests: \(message)\n".utf8))
        exit(1)
    }
}

private func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data("StatusItemIconTests: \(message)\n".utf8))
    exit(1)
}

@main
private struct StatusItemIconTests {
    private static let allStates: [PresenceIconState] = [.detected, .absent, .dark, .off]
    private static let keys: [PresenceIconState: String] = [
        .detected: "statusItem.presence.detected",
        .absent: "statusItem.presence.absent",
        .dark: "statusItem.presence.dark",
    ]

    static func main() {
        presenceMapping()
        imagesAreTemplatesAt18Points()
        detectedShowsFilledDot()
        absentHasNoDot()
        darkShowsRing()
        screenOutlineIsOpaque()
        accessibilityDescriptionsAreLocalized()
        sensorPresenceMapping()
        offHasNoDot()
        sensorAccessibilityDescriptions()
        print("Status item icon tests passed")
    }

    private static func presenceMapping() {
        expect(PresenceIconState(presence: nil) == .absent, "missing presence maps to absent")
        expect(PresenceIconState(presence: "present") == .detected, "present maps to detected")
        expect(PresenceIconState(presence: "absent") == .absent, "absent maps to absent")
        expect(PresenceIconState(presence: "insufficient_light") == .dark, "insufficient_light maps to dark")
        expect(PresenceIconState(presence: "weird") == .absent, "unknown presence maps to absent")
    }

    private static func imagesAreTemplatesAt18Points() {
        for state in allStates {
            let image = StatusItemIcon.image(for: state)
            expect(image.isTemplate, "\(state) icon is a template image")
            expect(image.size.width == 18 && image.size.height == 18, "\(state) icon is 18x18 points")
        }
    }

    private static func detectedShowsFilledDot() {
        let rep = render(.detected)
        expect(alpha(rep, x: 36, y: 30) > 0.9, "detected icon has a filled dot at the center")
    }

    private static func absentHasNoDot() {
        let rep = render(.absent)
        expect(alpha(rep, x: 36, y: 30) < 0.05, "absent icon has no dot at the center")
        expect(alpha(rep, x: 44, y: 30) < 0.05, "absent icon has no ring on the right of the center")
    }

    private static func darkShowsRing() {
        let rep = render(.dark)
        expect(alpha(rep, x: 36, y: 30) < 0.05, "dark icon has no filled dot at the center")
        expect(alpha(rep, x: 44, y: 30) > 0.5, "dark icon has a ring on the right of the center")
    }

    /// A presence object of the given source and state, with no problem and no name of who detected.
    private static func corePresence(_ source: SensorPresenceSource, _ state: String) -> CorePresence {
        CorePresence(source: source, state: state, by: nil, problem: nil)
    }

    /// The sensor sources read the core's state: present or waiting is detected, absent is absent, and off or unknown is off.
    /// The camera source ignores the sensor's state and keeps the camera's own rule.
    private static func sensorPresenceMapping() {
        for source in [SensorPresenceSource.sensor, .cameraAndSensor] {
            expect(PresenceIconState(presence: corePresence(source, "present"), cameraPresence: nil) == .detected,
                   "\(source) present maps to detected")
            expect(PresenceIconState(presence: corePresence(source, "waiting"), cameraPresence: nil) == .detected,
                   "\(source) waiting maps to detected")
            expect(PresenceIconState(presence: corePresence(source, "absent"), cameraPresence: "present") == .absent,
                   "\(source) absent maps to absent, whatever the camera says")
            expect(PresenceIconState(presence: corePresence(source, "off"), cameraPresence: "present") == .off,
                   "\(source) off maps to off")
            expect(PresenceIconState(presence: corePresence(source, "unknown"), cameraPresence: nil) == .off,
                   "\(source) unknown maps to off")
        }
        let camera = corePresence(.camera, "absent")
        expect(PresenceIconState(presence: camera, cameraPresence: "present") == .detected,
               "the camera source reads the camera presence")
        expect(PresenceIconState(presence: camera, cameraPresence: "insufficient_light") == .dark,
               "the camera source keeps the dark state")
        expect(PresenceIconState(presence: corePresence(.camera, "unknown"), cameraPresence: nil) == .absent,
               "the camera source with no camera presence reads absent")
    }

    /// Protection off, or an unknown sensor, draws no mark, as absent does.
    private static func offHasNoDot() {
        let rep = render(.off)
        expect(alpha(rep, x: 36, y: 30) < 0.05, "off icon has no dot at the center")
        expect(alpha(rep, x: 44, y: 30) < 0.05, "off icon has no ring on the right of the center")
    }

    /// A sensor source speaks of presence and never of a face; absent and off share the no-presence label.
    private static func sensorAccessibilityDescriptions() {
        let english: [PresenceIconState: String] = [
            .detected: "TelaViva OLED: presence detected",
            .absent: "TelaViva OLED: no presence detected",
            .off: "TelaViva OLED: no presence detected",
        ]
        let portuguese: [PresenceIconState: String] = [
            .detected: "TelaViva OLED: presença detectada",
            .absent: "TelaViva OLED: nenhuma presença detectada",
            .off: "TelaViva OLED: nenhuma presença detectada",
        ]
        for (locale, texts) in [("en-US", english), ("pt-BR", portuguese)] {
            for (state, text) in texts {
                let description = StatusItemIcon.accessibilityDescription(for: state, sensor: true, locale: locale)
                expect(description == text, "\(locale) sensor \(state) label is \(text), got \(description)")
                let lowered = description.lowercased()
                expect(!lowered.contains("face") && !lowered.contains("rosto"),
                       "\(locale) sensor \(state) label does not speak of a face")
            }
        }
        expect(StatusItemIcon.accessibilityDescription(for: .detected, sensor: false, locale: "en-US")
               == "TelaViva OLED: face detected", "the camera detected label is unchanged")
    }

    private static func screenOutlineIsOpaque() {
        for state in allStates {
            let rep = render(state)
            expect(alpha(rep, x: 6, y: 40) > 0.9, "\(state) icon has an opaque screen outline")
        }
    }

    private static func accessibilityDescriptionsAreLocalized() {
        for locale in ["en-US", "pt-BR"] {
            var seen: Set<String> = []
            for state in [PresenceIconState.detected, .absent, .dark] {
                guard let key = keys[state] else { fail("missing key for \(state)") }
                let description = StatusItemIcon.accessibilityDescription(for: state, locale: locale)
                expect(!description.isEmpty, "\(locale) description is not empty for \(state)")
                expect(description != key, "\(locale) description is translated for \(state)")
                let isNew = seen.insert(description).inserted
                expect(isNew, "\(locale) descriptions are distinct per state")
            }
        }
    }

    /// Draws the state's template image into a 72x72 pixel bitmap (4x of 18 points).
    private static func render(_ state: PresenceIconState) -> NSBitmapImageRep {
        guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 72, pixelsHigh: 72,
                                         bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                         colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) else {
            fail("could not create a 72x72 bitmap")
        }
        guard let context = NSGraphicsContext(bitmapImageRep: rep) else {
            fail("could not create a bitmap graphics context")
        }
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = context
        StatusItemIcon.image(for: state).draw(in: NSRect(x: 0, y: 0, width: 72, height: 72))
        NSGraphicsContext.restoreGraphicsState()
        return rep
    }

    /// Alpha at a pixel; the origin is the top-left corner.
    private static func alpha(_ rep: NSBitmapImageRep, x: Int, y: Int) -> CGFloat {
        rep.colorAt(x: x, y: y)?.alphaComponent ?? 0
    }
}
