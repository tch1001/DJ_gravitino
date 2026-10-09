import CryptoKit
// One explicit, expiring capability transfers a bounded manifest and its named
// assets. There is no remote filesystem API, discovery listing, or cloud copy.
import Foundation
import IrohLib
import Security

public struct TransferFailure: LocalizedError {
  public let message: String
  public init(_ message: String) { self.message = message }
  public var errorDescription: String? { message }
}
public struct Asset: Codable, Sendable {
  public let name: String
  public let bytes: Int64
  public let sha256: String
}
public struct Manifest: Decodable, Sendable {
  public let format: String
  public let version: Int
  public let id: String
  public let name: String
  public let recipe: String
  public let assets: [Asset]
  public var totalBytes: Int64 { assets.reduce(0) { $0 + $1.bytes } }
  public static func parse(_ data: Data) throws -> Manifest {
    guard data.count <= 1_048_576 else { throw TransferFailure("Manifest is too large.") }
    let m = try JSONDecoder().decode(Manifest.self, from: data)
    guard m.format == "gravitino.mobile", m.version == 1, UUID(uuidString: m.id) != nil,
      (3...11).contains(m.assets.count), m.name.count <= 2000
    else {
      throw TransferFailure("Unsupported mobile package.")
    }
    var names = Set<String>()
    for a in m.assets {
      guard safeName(a.name), a.name != "manifest.json", names.insert(a.name).inserted,
        (1...536_870_912).contains(a.bytes), validHash(a.sha256)
      else {
        throw TransferFailure("Unsafe asset descriptor.")
      }
    }
    guard m.totalBytes <= 2_147_483_648, names.contains(m.recipe),
      m.recipe.hasSuffix(".transition") || m.recipe.hasSuffix(".gvt")
    else {
      throw TransferFailure("Invalid recipe or package size.")
    }
    return m
  }
}
public func safeName(_ s: String) -> Bool {
  s.range(of: "^[A-Za-z0-9][A-Za-z0-9_.-]{0,100}$", options: .regularExpression) != nil
    && !s.contains("..")
}
private func validHash(_ s: String) -> Bool {
  s.range(of: "^[a-f0-9]{64}$", options: .regularExpression) != nil
}
public func digest(_ bytes: Data) -> String {
  SHA256.hash(data: bytes).map { String(format: "%02x", $0) }.joined()
}
public struct Invite: Sendable {
  public let ticket: String, key: String, hash: String
  public let expires: TimeInterval
  public init(url: String) throws {
    guard url.count < 4096, let c = URLComponents(string: url), c.scheme == "gravitino",
      c.host == "import"
    else {
      throw TransferFailure("This is not a Gravitino transfer QR code.")
    }
    let items = c.queryItems ?? []
    func value(_ key: String) -> String? {
      let matches = items.filter { $0.name == key }
      return matches.count == 1 ? matches[0].value : nil
    }
    guard let ticket = value("ticket"), !ticket.isEmpty, let key = value("key"), validHash(key),
      let hash = value("hash"), validHash(hash), let expiry = value("expires"),
      let expires = Double(expiry), expires.isFinite, expires > Date().timeIntervalSince1970
    else {
      throw TransferFailure("Invalid or expired transfer. Create a fresh QR code on the Mac.")
    }
    self.ticket = ticket
    self.key = key
    self.hash = hash
    self.expires = expires
  }
}
private let alpn = Data("gravitino/mobile/1".utf8)
private func timed<T: Sendable>(
  _ seconds: Double, operation: @escaping @Sendable () async throws -> T
) async throws -> T {
  try await withThrowingTaskGroup(of: T.self) { group in
    group.addTask { try await operation() }
    group.addTask {
      try await Task.sleep(nanoseconds: UInt64(max(0.1, seconds) * 1_000_000_000))
      throw TransferFailure("Transfer timed out. Keep both apps open and try again.")
    }
    defer { group.cancelAll() }
    return try await group.next()!
  }
}
private func fileURL(_ root: URL, _ asset: Asset) throws -> URL {
  let path = root.appendingPathComponent(asset.name)
  let values = try path.resourceValues(forKeys: [
    .isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey,
  ])
  guard values.isRegularFile == true, values.isSymbolicLink != true,
    Int64(values.fileSize ?? -1) == asset.bytes
  else {
    throw TransferFailure("Missing or changed asset: \(asset.name)")
  }
  return path
}
public final class ShareServer: @unchecked Sendable {
  public let url: String
  private let endpoint: Endpoint, manifest: Manifest, bytes: Data, folder: URL, key: Data
  private let expires: Date
  private init(
    endpoint: Endpoint, manifest: Manifest, bytes: Data, folder: URL, key: Data, url: String,
    expires: Date
  ) {
    self.endpoint = endpoint
    self.manifest = manifest
    self.bytes = bytes
    self.folder = folder
    self.key = key
    self.url = url
    self.expires = expires
  }
  public static func start(folder: URL) async throws -> ShareServer {
    let bytes = try Data(contentsOf: folder.appendingPathComponent("manifest.json"))
    let manifest = try Manifest.parse(bytes)
    for a in manifest.assets { _ = try fileURL(folder, a) }
    var secret = [UInt8](repeating: 0, count: 32)
    guard SecRandomCopyBytes(kSecRandomDefault, secret.count, &secret) == errSecSuccess else {
      throw TransferFailure("Cannot create a secure invitation.")
    }
    let token = secret.map { String(format: "%02x", $0) }.joined()
    let endpoint = try await Endpoint.bind(
      options: EndpointOptions(preset: presetN0(), alpns: [alpn]))
    await endpoint.online()
    let ticket = try EndpointTicket.fromAddr(addr: endpoint.addr()).description
    let expires = Date().addingTimeInterval(20 * 60)
    var c = URLComponents()
    c.scheme = "gravitino"
    c.host = "import"
    c.queryItems = [
      .init(name: "ticket", value: ticket), .init(name: "key", value: token),
      .init(name: "hash", value: digest(bytes)),
      .init(name: "expires", value: String(Int(expires.timeIntervalSince1970))),
    ]
    return ShareServer(
      endpoint: endpoint, manifest: manifest, bytes: bytes, folder: folder,
      key: Data(token.utf8), url: c.string!, expires: expires)
  }
  public func close() async { try? await endpoint.close() }
  public func serve(progress: @escaping @Sendable (String) -> Void) async throws {
    let expiry = Task {
      try? await Task.sleep(nanoseconds: 1_200_000_000_000)
      await close()
    }
    defer { expiry.cancel() }
    while Date() < expires, let incoming = await endpoint.acceptNext() {
      do {
        try await timed(min(600, expires.timeIntervalSinceNow)) { [self] in
          let accepting = try await incoming.accept()
          let connection = try await accepting.connect()
          defer { try? connection.close(errorCode: 0, reason: Data()) }
          let stream = try await timed(15) { try await connection.acceptBi() }
          let received = try await timed(15) { try await stream.recv().readExact(size: 64) }
          // Constant-time token comparison; unauthenticated peers never see a manifest.
          guard received.count == key.count,
            zip(received, key).reduce(UInt8(0), { $0 | ($1.0 ^ $1.1) }) == 0
          else {
            throw TransferFailure("Invitation key was refused.")
          }
          let send = stream.send()
          var length = UInt32(bytes.count).bigEndian
          try await send.writeAll(buf: withUnsafeBytes(of: &length) { Data($0) })
          try await send.writeAll(buf: bytes)
          for asset in manifest.assets {
            progress("Sending \(asset.name)")
            let handle = try FileHandle(forReadingFrom: fileURL(folder, asset))
            defer { try? handle.close() }
            var remaining = asset.bytes
            while remaining > 0 {
              try Task.checkCancellation()
              let data = try handle.read(upToCount: Int(min(262144, remaining))) ?? Data()
              guard !data.isEmpty else {
                throw TransferFailure("Source file changed during transfer.")
              }
              try await send.writeAll(buf: data)
              remaining -= Int64(data.count)
            }
          }
          try await send.finish()
          let ack = try await timed(30) { try await stream.recv().readExact(size: 2) }
          guard ack == Data("OK".utf8) else { throw TransferFailure("Import was not confirmed.") }
          progress("Imported on phone · available offline")
        }
      } catch { progress(error.localizedDescription) }
    }
    progress("QR expired · create a new share to send again")
  }
}
public func receivePackage(
  invite: Invite, library: URL,
  progress: @escaping @Sendable (Double, String) -> Void
) async throws -> URL {
  let endpoint = try await Endpoint.bind(options: EndpointOptions(preset: presetN0()))
  do {
    let result = try await timed(min(600, invite.expires - Date().timeIntervalSince1970)) {
      let addr = try EndpointTicket.fromString(str: invite.ticket).endpointAddr()
      let connection = try await endpoint.connect(addr: addr, alpn: alpn)
      defer { try? connection.close(errorCode: 0, reason: Data()) }
      let stream = try await connection.openBi()
      try await stream.send().writeAll(buf: Data(invite.key.utf8))
      let lengthBytes = try await stream.recv().readExact(size: 4)
      let length = lengthBytes.reduce(UInt32(0)) { ($0 << 8) | UInt32($1) }
      guard length > 0, length <= 1_048_576 else { throw TransferFailure("Unsafe manifest size.") }
      let bytes = try await stream.recv().readExact(size: length)
      guard digest(bytes) == invite.hash else {
        throw TransferFailure("The package does not match this QR code.")
      }
      let m = try Manifest.parse(bytes)
      let fm = FileManager.default
      try fm.createDirectory(at: library, withIntermediateDirectories: true)
      let temp = library.appendingPathComponent(".import-" + UUID().uuidString, isDirectory: true)
      try fm.createDirectory(at: temp, withIntermediateDirectories: false)
      var committed = false
      defer { if !committed { try? fm.removeItem(at: temp) } }
      var transferred: Int64 = 0
      for asset in m.assets {
        let file = temp.appendingPathComponent(asset.name)
        guard fm.createFile(atPath: file.path, contents: nil) else {
          throw TransferFailure("Cannot create import file.")
        }
        let handle = try FileHandle(forWritingTo: file)
        defer { try? handle.close() }
        var remaining = asset.bytes
        var hash = SHA256()
        while remaining > 0 {
          try Task.checkCancellation()
          let data = try await stream.recv().readExact(size: UInt32(min(262144, remaining)))
          try handle.write(contentsOf: data)
          hash.update(data: data)
          remaining -= Int64(data.count)
          transferred += Int64(data.count)
          progress(Double(transferred) / Double(m.totalBytes), "Importing \(asset.name)")
        }
        let actual = hash.finalize().map { String(format: "%02x", $0) }.joined()
        guard actual == asset.sha256 else {
          throw TransferFailure("Integrity check failed for \(asset.name).")
        }
      }
      try bytes.write(to: temp.appendingPathComponent("manifest.json"), options: .atomic)
      // Each import gets its own UUID. Never overwrite an existing library item.
      let destination = library.appendingPathComponent(UUID().uuidString, isDirectory: true)
      try fm.moveItem(at: temp, to: destination)
      committed = true
      // The import is already durable. A lost confirmation must not report a
      // failed import or encourage downloading a second copy of the same item.
      try? await stream.send().writeAll(buf: Data("OK".utf8))
      try? await stream.send().finish()
      progress(1, "Imported · ready offline")
      return destination
    }
    try? await endpoint.close()
    return result
  } catch {
    try? await endpoint.close()
    throw error
  }
}
