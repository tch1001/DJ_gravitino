import AVFoundation
import GravitinoTransfer
// UI state is a snapshot of the shared C++ engine. AVAudioEngine only consumes
// its lock-free PCM ring; the UI never interprets or schedules recipe events.
import SwiftUI

struct SongView: Decodable {
  var title: String, artist: String, key: String
  var bpm: Double, durationSeconds: Double, firstBeatSeconds: Double, canonicalOffset: Double
  var low: [Double], mid: [Double], high: [Double]
  static let empty = SongView(
    title: "Waiting for a song", artist: "Scan a transition to begin", key: "—", bpm: 0,
    durationSeconds: 1, firstBeatSeconds: 0, canonicalOffset: 0, low: [], mid: [], high: [])
}
struct ToneNote: Decodable {
  enum CodingKeys: String, CodingKey {
    case beat = "at_beat"
    case duration = "duration_beats"
    case pitch, velocity
  }
  let beat: Double, duration: Double, pitch: Int, velocity: Double
}
struct ToneView: Decodable { var notes: [ToneNote] }
struct PerformanceView: Decodable {
  var name: String, tracks: [SongView], endBeat: Double
  var tonePlay: ToneView?
}
struct LibraryItem: Identifiable {
  var id: String { url.lastPathComponent }
  let name: String, url: URL
}
@MainActor final class PlayerModel: ObservableObject {
  @Published var performance: PerformanceView?
  @Published var state = GVMobileSnapshot()
  @Published var status = "Scan a transition from Gravitino on your Mac."
  @Published var library: [LibraryItem] = []
  @Published var importing = false
  @Published var importProgress = 0.0
  @Published var error: String?
  @Published var cinema = false
  private let runtime: OpaquePointer
  private let audio = AVAudioEngine()
  private var source: AVAudioSourceNode!
  private var timer: Timer?
  private var importTask: Task<Void, Never>?
  private var observers: [NSObjectProtocol] = []
  private var loadedInfo = ""
  let libraryURL: URL
  init() {
    gv_mobile_initialize()
    runtime = gv_mobile_create()!
    libraryURL = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
      .appendingPathComponent("Transitions", isDirectory: true)
    let p = runtime
    let format = AVAudioFormat(
      commonFormat: .pcmFormatFloat32, sampleRate: 48000, channels: 2, interleaved: false)!
    source = AVAudioSourceNode(format: format) { _, _, count, list in
      let buffers = UnsafeMutableAudioBufferListPointer(list)
      if buffers.count == 2, let left = buffers[0].mData, let right = buffers[1].mData {
        gv_mobile_read_planar(
          p, left.assumingMemoryBound(to: Float.self), right.assumingMemoryBound(to: Float.self),
          Int32(count))
      } else {
        for b in buffers { if let data = b.mData { memset(data, 0, Int(b.mDataByteSize)) } }
      }
      return noErr
    }
    audio.attach(source)
    audio.connect(source, to: audio.mainMixerNode, format: format)
    timer = Timer.scheduledTimer(withTimeInterval: 1.0 / 30, repeats: true) { [weak self] _ in
      Task { @MainActor [weak self] in self?.refresh() }
    }
    let center = NotificationCenter.default
    observers.append(
      center.addObserver(
        forName: AVAudioSession.interruptionNotification, object: nil, queue: .main
      ) { [weak self] _ in
        Task { @MainActor in
          self?.pause()
          self?.status = "Audio interrupted · tap Play to resume"
        }
      })
    observers.append(
      center.addObserver(forName: AVAudioSession.routeChangeNotification, object: nil, queue: .main)
      { [weak self] note in
        let reason = (note.userInfo?[AVAudioSessionRouteChangeReasonKey] as? UInt) ?? 0
        Task { @MainActor in
          if reason == AVAudioSession.RouteChangeReason.oldDeviceUnavailable.rawValue {
            self?.pause()
            self?.status = "Headphones disconnected · tap Play when ready"
          }
        }
      })
    observers.append(
      center.addObserver(forName: .AVAudioEngineConfigurationChange, object: audio, queue: .main) {
        [weak self] _ in
        Task { @MainActor in
          // The first audio-session activation also changes configuration;
          // it must not cancel the user's first PERFORM before it even starts.
          if self?.state.playing != 0 { self?.pause() }
        }
      })
    refreshLibrary()
    if let first = library.first { load(first) }
  }
  deinit {
    timer?.invalidate()
    audio.stop()
    for o in observers { NotificationCenter.default.removeObserver(o) }
    gv_mobile_destroy(runtime)
  }
  func refreshLibrary() {
    let urls =
      (try? FileManager.default.contentsOfDirectory(
        at: libraryURL, includingPropertiesForKeys: nil, options: .skipsHiddenFiles)) ?? []
    library = urls.compactMap { url in
      guard let data = try? Data(contentsOf: url.appendingPathComponent("manifest.json")),
        let manifest = try? Manifest.parse(data)
      else { return nil }
      return LibraryItem(name: manifest.name, url: url)
    }.sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
  }
  func load(_ item: LibraryItem) {
    pause()
    performance = nil
    loadedInfo = ""
    status = "Loading \(item.name)…"
    gv_mobile_load(runtime, item.url.path)
  }
  private func readString(_ fn: (OpaquePointer?, UnsafeMutablePointer<CChar>?, Int32) -> Int32)
    -> String
  {
    let count = fn(runtime, nil, 0)
    guard count > 1, count < 1_048_576 else { return "" }
    var bytes = [CChar](repeating: 0, count: Int(count))
    _ = fn(runtime, &bytes, count)
    return String(cString: bytes)
  }
  private func refresh() {
    state = gv_mobile_snapshot(runtime)
    if !importing { status = readString(gv_mobile_status) }
    if state.ready != 0 {
      let text = readString(gv_mobile_info)
      if text != loadedInfo, let data = text.data(using: .utf8) {
        performance = try? JSONDecoder().decode(PerformanceView.self, from: data)
        loadedInfo = text
      }
    }
    UIApplication.shared.isIdleTimerDisabled = state.playing != 0 || importing
  }
  func playPause() {
    if state.playing != 0 {
      pause()
      return
    }
    do {
      let session = AVAudioSession.sharedInstance()
      try session.setCategory(.playback, mode: .default, options: [])
      try session.setPreferredSampleRate(48000)
      try session.setPreferredIOBufferDuration(256.0 / 48000)
      try session.setActive(true)
      if !audio.isRunning { try audio.start() }
      gv_mobile_play(runtime)
    } catch { self.error = error.localizedDescription }
  }
  func pause() { gv_mobile_pause(runtime) }
  func rewind() { gv_mobile_rewind(runtime) }
  func jog(deck: Int, pixels: Double) { gv_mobile_jog(runtime, Int32(deck), pixels * 0.0002) }
  func cancelImport() {
    importTask?.cancel()
    importTask = nil
    importing = false
  }
  func importInvite(_ text: String) {
    guard !importing else { return }
    do {
      let invite = try Invite(url: text)
      pause()
      importing = true
      importProgress = 0
      status = "Connecting to your Mac…"
      importTask = Task {
        do {
          let url = try await receivePackage(invite: invite, library: libraryURL) {
            [weak self] fraction, message in
            Task { @MainActor in
              self?.importProgress = fraction
              self?.status = message
            }
          }
          importing = false
          refreshLibrary()
          if let item = library.first(where: { $0.url == url }) { load(item) }
        } catch {
          importing = false
          if !Task.isCancelled { self.error = error.localizedDescription }
        }
      }
    } catch { self.error = error.localizedDescription }
  }
  func song(_ i: Int) -> SongView {
    performance?.tracks.indices.contains(i) == true ? performance!.tracks[i] : .empty
  }
  func beat(_ i: Int) -> Double { i == 0 ? state.trackBeat.0 : state.trackBeat.1 }
  func seconds(_ i: Int) -> Double { i == 0 ? state.seconds.0 : state.seconds.1 }
  func bpm(_ i: Int) -> Double { i == 0 ? state.bpm.0 : state.bpm.1 }
}
