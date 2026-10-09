// Explicit developer-launch smoke check on a REAL phone. Never runs on normal
// launch. Artifacts contain only this app's UI and playback diagnostics.
import SwiftUI

@MainActor enum DeviceChecks {
  static func run(_ player: PlayerModel, showTones: () -> Void) async {
    guard ProcessInfo.processInfo.arguments.contains("--device-check") else { return }
    let folder = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
      .appendingPathComponent("DeviceChecks", isDirectory: true)
    try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    for _ in 0..<120 {
      if player.state.ready != 0 && player.performance != nil { break }
      try? await Task.sleep(nanoseconds: 500_000_000)
    }
    var report: [String: Any] = ["ready": player.state.ready != 0,
      "presentationDecoded": player.performance != nil, "status": player.status,
      "notes": player.performance?.tonePlay?.notes.count ?? 0]
    if player.state.ready != 0 {
      player.playPause()
      try? await Task.sleep(nanoseconds: 2_000_000_000)
      report["playedBeat"] = player.state.beat
      report["underrunsAfterIntro"] = player.state.underruns
      player.pause()
      try? await Task.sleep(nanoseconds: 200_000_000)
      let paused = player.state.beat
      try? await Task.sleep(nanoseconds: 200_000_000)
      report["pauseHoldsClock"] = player.state.beat == paused && player.state.playing == 0
      capture(folder.appendingPathComponent("wheels.png"))
      player.jog(deck: 1, pixels: 5)
      player.playPause()
      try? await Task.sleep(nanoseconds: 12_000_000_000)
      showTones()
      try? await Task.sleep(nanoseconds: 1_000_000_000)
      capture(folder.appendingPathComponent("tones.png"))
      report["underrunsDuringTones"] = player.state.underruns
      // Exercise the handoff and authored end, not just the outgoing intro.
      for _ in 0..<120 {
        if player.state.finished != 0 || player.state.playing == 0 { break }
        try? await Task.sleep(nanoseconds: 500_000_000)
      }
      report["finalBeat"] = player.state.beat
      report["authoredEndBeat"] = player.state.endBeat
      report["completed"] = player.state.finished != 0
      report["underruns"] = player.state.underruns
      report["playing"] = player.state.playing != 0
      player.pause()
    }
    report["finalStatus"] = player.status
    capture(folder.appendingPathComponent("final.png"))
    if let bytes = try? JSONSerialization.data(withJSONObject: report, options: [.prettyPrinted, .sortedKeys]) {
      try? bytes.write(to: folder.appendingPathComponent("report.json"), options: .atomic)
    }
  }
  private static func capture(_ url: URL) {
    guard let scene = UIApplication.shared.connectedScenes.first as? UIWindowScene,
      let window = scene.windows.first(where: { $0.isKeyWindow }) else { return }
    let image = UIGraphicsImageRenderer(bounds: window.bounds).image { _ in
      window.drawHierarchy(in: window.bounds, afterScreenUpdates: true)
    }
    try? image.pngData()?.write(to: url, options: .atomic)
  }
}
