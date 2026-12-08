import Foundation

/// Builds the macOS monitor id. The id names the monitor itself (EDID vendor, product, serial and the
/// CoreGraphics display UUID) and never how or when it is connected, so a monitor keeps its calibration and
/// settings across lock, wake and port changes. The IORegistry location goes to `connection_path` only.
enum MonitorIdentity {
    static func id(vendor: UInt32, product: UInt32, serial: UInt32, displayUUID: String) -> String {
        "\(vendor)-\(product)-\(serial)-\(displayUUID)"
    }
}
