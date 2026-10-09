import AppKit
import CoreImage
// Small native helper; Qt owns its lifetime, and closing the QR dialog revokes
// the endpoint. It serves only the newly created, immutable export directory.
import Foundation
import GravitinoTransfer

@main struct Main {
  static func main() async {
    do {
      let args = CommandLine.arguments
      if args.count == 4, args[1] == "receive" {
        let result = try await receivePackage(
          invite: Invite(url: args[2]), library: URL(fileURLWithPath: args[3])
        ) { _, _ in }
        print(result.path)
        return
      }
      guard args.count == 2 else {
        throw TransferFailure("Usage: gravitino-share PACKAGE_DIRECTORY")
      }
      let folder = URL(fileURLWithPath: args[1], isDirectory: true)
      let server = try await ShareServer.start(folder: folder)
      let filter = CIFilter(name: "CIQRCodeGenerator")!
      filter.setValue(Data(server.url.utf8), forKey: "inputMessage")
      filter.setValue("M", forKey: "inputCorrectionLevel")
      let output = filter.outputImage!.transformed(by: CGAffineTransform(scaleX: 6, y: 6))
      let cg = CIContext().createCGImage(output, from: output.extent)!
      let png = NSBitmapImageRep(cgImage: cg).representation(using: .png, properties: [:])!
      let qr = folder.appendingPathComponent("invite.png")
      try png.write(to: qr)
      let data = try JSONSerialization.data(
        withJSONObject: ["invite": server.url, "qr": qr.path], options: .sortedKeys)
      print(String(decoding: data, as: UTF8.self))
      fflush(stdout)
      try await server.serve { message in
        if let data = try? JSONSerialization.data(withJSONObject: ["status": message]) {
          print(String(decoding: data, as: UTF8.self))
          fflush(stdout)
        }
      }
      await server.close()
    } catch {
      fputs(error.localizedDescription + "\n", stderr)
      exit(1)
    }
  }
}
