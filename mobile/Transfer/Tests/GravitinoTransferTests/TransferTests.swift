// Capability parsing must never turn QR data into filesystem paths or accept
// unbounded manifests before an import starts writing to disk.
import XCTest

@testable import GravitinoTransfer

final class TransferTests: XCTestCase {
  func testPathsCannotEscapeThePrivateImportDirectory() {
    for name in ["../a", "/tmp/a", "x/y", "a\\b", "..", ".hidden", "foo..wav", ""] {
      XCTAssertFalse(safeName(name))
    }
    XCTAssertTrue(safeName("incoming-other.wav"))
  }
  func testInvitationRequiresAllSecurityFieldsAndRejectsDuplicates() {
    XCTAssertThrowsError(try Invite(url: "https://example.com"))
    let key = String(repeating: "a", count: 64)
    let base =
      "gravitino://import?ticket=abc&key=\(key)&hash=\(key)&expires=\(Int(Date().timeIntervalSince1970)+300)"
    XCTAssertNoThrow(try Invite(url: base))
    XCTAssertThrowsError(try Invite(url: base + "&key=\(key)"))
    XCTAssertThrowsError(
      try Invite(url: base.replacingOccurrences(of: "expires=", with: "expires=-")))
  }
  func testManifestRejectsDuplicatePathsAndExcessiveSizes() throws {
    let hash = String(repeating: "a", count: 64)
    var o: [String: Any] = [
      "format": "gravitino.mobile", "version": 1, "id": UUID().uuidString, "name": "Test",
      "recipe": "recipe.transition",
      "assets": [
        ["name": "recipe.transition", "bytes": 1, "sha256": hash],
        ["name": "a.wav", "bytes": 1, "sha256": hash],
        ["name": "b.wav", "bytes": 1, "sha256": hash],
      ],
    ]
    XCTAssertNoThrow(try Manifest.parse(JSONSerialization.data(withJSONObject: o)))
    o["assets"] = [
      ["name": "a.wav", "bytes": 1, "sha256": hash], ["name": "a.wav", "bytes": 1, "sha256": hash],
      ["name": "recipe.transition", "bytes": 1, "sha256": hash],
    ]
    XCTAssertThrowsError(try Manifest.parse(JSONSerialization.data(withJSONObject: o)))
    o["assets"] = [
      ["name": "a.wav", "bytes": Int64.max, "sha256": hash],
      ["name": "b.wav", "bytes": 1, "sha256": hash],
      ["name": "recipe.transition", "bytes": 1, "sha256": hash],
    ]
    XCTAssertThrowsError(try Manifest.parse(JSONSerialization.data(withJSONObject: o)))
  }
}
