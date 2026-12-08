import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("MonitorIdentityTests: \(message)") }
}

@main
private struct MonitorIdentityTests {
    static func main() {
        idIsVendorProductSerialAndDisplayUUID()
        differentIdentityFieldsGiveDifferentIDs()
        print("Monitor identity tests passed")
    }

    private static let uuid = "AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE"

    private static func idIsVendorProductSerialAndDisplayUUID() {
        let id = MonitorIdentity.id(vendor: 4268, product: 53685, serial: 12345678, displayUUID: uuid)
        expect(id == "4268-53685-12345678-AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE",
               "the id is vendor, product, serial and display UUID joined by hyphens")
    }

    private static func differentIdentityFieldsGiveDifferentIDs() {
        let base = MonitorIdentity.id(vendor: 4268, product: 53685, serial: 12345678, displayUUID: uuid)
        let otherUUID = MonitorIdentity.id(vendor: 4268, product: 53685, serial: 12345678,
                                           displayUUID: "FFFFFFFF-BBBB-CCCC-DDDD-EEEEEEEEEEEE")
        let otherProduct = MonitorIdentity.id(vendor: 4268, product: 53686, serial: 12345678, displayUUID: uuid)
        let otherSerial = MonitorIdentity.id(vendor: 4268, product: 53685, serial: 12345679, displayUUID: uuid)
        expect(base != otherUUID, "a different display UUID gives a different id")
        expect(base != otherProduct, "a different product gives a different id")
        expect(base != otherSerial, "a different serial gives a different id")
    }
}
