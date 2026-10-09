// Portrait-first performance surface. Audio and imported assets stay on-device.
import SwiftUI

@main struct GravitinoApp: App {
  @StateObject private var player = PlayerModel()
  var body: some Scene {
    WindowGroup {
      PerformanceScreen(player: player)
        .preferredColorScheme(.dark)
        .onOpenURL { player.importInvite($0.absoluteString) }
    }
  }
}
