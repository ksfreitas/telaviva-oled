import Foundation

@main
enum CameraLocalizationTests {
    static func main() {
        expect(
            AppText.cameraInlineStatus(status: "ready", locale: "pt-BR"),
            equals: "Câmera: funcionando"
        )
        expect(
            AppText.cameraInlineStatus(status: "ready", locale: "en-US"),
            equals: "Camera: functioning"
        )
        expect(
            AppText.cameraInlineStatus(status: "suspended_low_brightness", locale: "pt-BR"),
            equals: "Câmera: suspensa com brilho baixo"
        )
        expect(
            AppText.cameraInlineStatus(status: "suspended_low_brightness", locale: "en-US"),
            equals: "Camera: suspended at low brightness"
        )
        expect(AppText.inferenceActiveLabel(id: "auto", fallback: "Automatic", locale: "en-US"),
               equals: "Automatic (CoreML preference)")
        expect(AppText.inferenceActiveLabel(id: "auto", fallback: "Automatic", locale: "pt-BR"),
               equals: "Automático (preferência CoreML)")
        expect(AppText.inferenceActiveLabel(id: "cpu", fallback: "CPU", locale: "pt-BR"), equals: "CPU")
        expect(AppText.inferenceActiveLabel(id: "ane", fallback: "Neural Engine", locale: "en-US"),
               equals: "Neural Engine preference")
        expect(AppText.inferenceActiveLabel(id: "gpu", fallback: "GPU", locale: "pt-BR"),
               equals: "GPU (preferência)")
        expect(AppText.string("inference.help", locale: "en-US"),
               equals: "Automatic uses validated CoreML and falls back to the CPU if it fails.")
        expect(AppText.string("inference.help", locale: "pt-BR"),
               equals: "O modo Automático usa CoreML validado e retorna à CPU em caso de falha.")
        expect(AppText.inferenceUnavailableLabel(id: "gpu:1002:164e:0", locale: "en-US"),
               equals: "Unavailable device: gpu:1002:164e:0")
        expect(AppText.inferenceUnavailableLabel(id: "gpu:1002:164e:0", locale: "pt-BR"),
               equals: "Dispositivo indisponível: gpu:1002:164e:0")
        expect(AppText.string("popup.lowLight.title", locale: "en-US"), equals: "Low light")
        expect(AppText.string("popup.lowLight.title", locale: "pt-BR"), equals: "Pouca iluminação")
        expect(AppText.string("popup.lowLight.text", locale: "en-US"),
               equals: "The camera cannot see enough to confirm presence. Protection waits for the light to return.")
        expect(AppText.string("popup.lowLight.text", locale: "pt-BR"),
               equals: "A câmera não enxerga o suficiente para confirmar presença. A proteção espera a luz voltar.")
        expect(AppText.string("about.thirdParty.detail", locale: "en-US"),
               equals: "ONNX Runtime and RetinaFace model")
        expect(AppText.string("about.thirdParty.detail", locale: "pt-BR"),
               equals: "ONNX Runtime e modelo RetinaFace")
        expect(AppText.cameraInLowLight(snapshot(presence: "insufficient_light")), equals: true)
        expect(AppText.cameraInLowLight(snapshot(presence: "present")), equals: false)
        expect(AppText.cameraInLowLight(snapshot(presence: "absent")), equals: false)
        expect(AppText.cameraInLowLight(snapshot(presence: nil)), equals: false)
        expect(AppText.cameraInLowLight(snapshot(presence: nil, hasCamera: false)), equals: false)
        expect(AppText.cameraStatusKind(snapshot(presence: "insufficient_light")), equals: .warning)
        expect(AppText.cameraStatusKind(snapshot(presence: "present")), equals: .ok)
        expect(AppText.cameraStatusKind(snapshot(presence: "absent")), equals: .neutral)
        expect(AppText.cameraStatusKind(snapshot(presence: nil)), equals: .neutral)
        expect(AppText.cameraStatusKind(snapshot(presence: nil, hasCamera: false)), equals: .neutral)
        expectAdvancedInferenceKeys()
        expectMonitorControlHelpKeys()
        expectMatchingMessageKeys()
        expectKeepAwakeStrings()
        expectAbsenceStrings()
        expectOsdKeys()
        expectFaceConfidenceKeys()
    }

    private static func expectMonitorControlHelpKeys() {
        let expected = [
            "control.brightness.help", "control.volume.help", "control.protectionBrightness.help"
        ]
        for locale in ["en-US", "pt-BR"] {
            for key in expected {
                guard let value = AppText.translations[locale]?[key], !value.isEmpty else {
                    fputs("Missing monitor control help string `\(key)` in \(locale)\n", stderr)
                    exit(1)
                }
            }
        }
    }

    private static func expectAdvancedInferenceKeys() {
        let expected = [
            "settings.tab.advanced", "inference.title", "inference.help", "inference.discreteHelp",
            "inference.auto", "inference.ane", "inference.gpu", "inference.cpu", "inference.autoCoreML",
            "inference.kind.integrated", "inference.kind.discrete", "inference.missing", "inference.missingWithId",
            "inference.inUse", "inference.notDecided", "inference.notice.unavailable", "inference.notice.failed"
        ]
        for locale in ["en-US", "pt-BR"] {
            for key in expected {
                guard let value = AppText.translations[locale]?[key], !value.isEmpty else {
                    fputs("Missing advanced inference string `\(key)` in \(locale)\n", stderr)
                    exit(1)
                }
            }
        }
    }

    private static func expectMatchingMessageKeys() {
        guard let enUS = AppText.translations["en-US"], let ptBR = AppText.translations["pt-BR"] else {
            fputs("Missing en-US or pt-BR message dictionary\n", stderr)
            exit(1)
        }
        let missingInPtBR = Set(enUS.keys).subtracting(ptBR.keys).sorted()
        let missingInEnUS = Set(ptBR.keys).subtracting(enUS.keys).sorted()
        guard missingInPtBR.isEmpty && missingInEnUS.isEmpty else {
            fputs("Message keys differ. Missing in pt-BR: \(missingInPtBR). Missing in en-US: \(missingInEnUS)\n", stderr)
            exit(1)
        }
    }

    private static func expectKeepAwakeStrings() {
        let expected = [
            "keepAwake.toggle", "keepAwake.help", "keepAwake.monitoring", "keepAwake.requestPermission",
            "keepAwake.openPrivacy", "keepAwake.status.disabled", "keepAwake.status.awaiting",
            "keepAwake.status.active", "keepAwake.status.permission", "keepAwake.status.unavailable",
            "keepAwake.status.suspended"
        ]
        for locale in ["en-US", "pt-BR"] {
            for key in expected where AppText.string(key, locale: locale) == key {
                fputs("Missing keep-awake localization `\(key)` in \(locale)\n", stderr)
                exit(1)
            }
        }
        let en = Set(AppText.keepAwakeTranslations["en-US"]?.keys ?? Dictionary<String, String>().keys)
        let pt = Set(AppText.keepAwakeTranslations["pt-BR"]?.keys ?? Dictionary<String, String>().keys)
        guard en == pt else {
            fputs("Keep-awake localization keys differ between en-US and pt-BR\n", stderr)
            exit(1)
        }
    }

    private static func expectAbsenceStrings() {
        let expected = [
            "absence.section", "absence.toggle", "absence.action", "absence.action.lock",
            "absence.action.screensaver", "absence.delay", "absence.help"
        ]
        for locale in ["en-US", "pt-BR"] {
            for key in expected where AppText.string(key, locale: locale) == key {
                fputs("Missing absence localization `\(key)` in \(locale)\n", stderr)
                exit(1)
            }
            // The help text states the 1 to 300 second range of the wait, in both languages.
            guard AppText.string("absence.help", locale: locale).contains("300") else {
                fputs("Absence help string in \(locale) does not state the 300 second range\n", stderr)
                exit(1)
            }
        }
    }

    private static func expectOsdKeys() {
        let expected = [
            "osd.title", "osd.brightness.toggle", "osd.brightness.help", "osd.volume.toggle", "osd.volume.help",
            "osd.footer", "osd.label.brightness", "osd.label.volume", "osd.announce.brightness",
            "osd.announce.volume", "osd.announce.muted"
        ]
        // Brightness and volume announcements take {0} and {1}; the muted announcement takes {0} only.
        let announcePlaceholders: [(key: String, tokens: [String])] = [
            ("osd.announce.brightness", ["{0}", "{1}"]),
            ("osd.announce.volume", ["{0}", "{1}"]),
            ("osd.announce.muted", ["{0}"])
        ]
        for locale in ["en-US", "pt-BR"] {
            for key in expected {
                guard let value = AppText.translations[locale]?[key], !value.isEmpty else {
                    fputs("Missing OSD string `\(key)` in \(locale)\n", stderr)
                    exit(1)
                }
            }
            for (key, tokens) in announcePlaceholders {
                let value = AppText.translations[locale]?[key] ?? ""
                for token in tokens where !value.contains(token) {
                    fputs("OSD announce string `\(key)` in \(locale) lacks the placeholder \(token)\n", stderr)
                    exit(1)
                }
            }
        }
    }

    private static func expectFaceConfidenceKeys() {
        let expected = [
            "faceConfidence.title", "faceConfidence.help", "faceConfidence.useDefault", "faceConfidence.reading",
            "faceConfidence.noReading", "faceConfidence.readingHelp"
        ]
        // These keys live in AppText.keepAwakeTranslations, so look in both tables as AppText.string does.
        func lookup(_ key: String, _ locale: String) -> String? {
            AppText.translations[locale]?[key] ?? AppText.keepAwakeTranslations[locale]?[key]
        }
        for locale in ["en-US", "pt-BR"] {
            for key in expected {
                guard let value = lookup(key, locale), !value.isEmpty else {
                    fputs("Missing face confidence string `\(key)` in \(locale)\n", stderr)
                    exit(1)
                }
            }
            // The reading line shows the last percentage through {0}; a translation without it would hide the value.
            let reading = lookup("faceConfidence.reading", locale) ?? ""
            guard reading.contains("{0}") else {
                fputs("Face confidence reading string in \(locale) lacks the placeholder {0}\n", stderr)
                exit(1)
            }
        }
    }

    /// Decodes a core snapshot whose camera reports `presence`; a nil presence omits the field,
    /// and `hasCamera: false` omits the camera object altogether.
    private static func snapshot(presence: String?, hasCamera: Bool = true) -> CoreSnapshot {
        var json = "{}"
        if hasCamera {
            let field = presence.map { ", \"presence\": \"\($0)\"" } ?? ""
            json = "{\"camera\": {\"status\": \"ready\"\(field)}}"
        }
        return try! JSONDecoder().decode(CoreSnapshot.self, from: Data(json.utf8))
    }

    private static func expect(_ actual: Bool, equals expected: Bool) {
        guard actual == expected else {
            fputs("Expected `\(expected)`, received `\(actual)`\n", stderr)
            exit(1)
        }
    }

    private static func expect(_ actual: StatusKind, equals expected: StatusKind) {
        guard actual == expected else {
            fputs("Expected `\(expected)`, received `\(actual)`\n", stderr)
            exit(1)
        }
    }

    private static func expect(_ actual: String, equals expected: String) {
        guard actual == expected else {
            fputs("Expected `\(expected)`, received `\(actual)`\n", stderr)
            exit(1)
        }
    }
}
