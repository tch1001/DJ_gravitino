// swift-tools-version: 5.9
import PackageDescription
let package = Package(
    name: "GravitinoTransfer",
    platforms: [.iOS("17.5"), .macOS("14.5")],
    products: [.library(name: "GravitinoTransfer", targets: ["GravitinoTransfer"]),
               .executable(name: "gravitino-share", targets: ["GravitinoShare"])],
    dependencies: [.package(url: "https://github.com/n0-computer/iroh-ffi", exact: "1.1.0")],
    targets: [
        .target(name: "GravitinoTransfer", dependencies: [.product(name: "IrohLib", package: "iroh-ffi")]),
        .executableTarget(name: "GravitinoShare", dependencies: ["GravitinoTransfer"]),
        .testTarget(name: "GravitinoTransferTests", dependencies: ["GravitinoTransfer"])
    ])
