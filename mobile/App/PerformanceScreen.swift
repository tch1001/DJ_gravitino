// Native vector visuals keep the recording crisp: two live source waveforms,
// fine linear jog platters, and a read-only, scrolling sampler piano roll.
import SwiftUI

private let pink = Color(red: 1, green: 0.36, blue: 0.59)
private let cyan = Color(red: 0.27, green: 0.89, blue: 0.90)

struct PerformanceScreen: View {
  @ObservedObject var player: PlayerModel
  @State private var scanner = false
  @State private var tones = false
  @State private var paste = false
  @State private var invite = ""
  var body: some View {
    GeometryReader { geometry in
      VStack(spacing: 14) {
        HStack {
          HStack(spacing: 7) {
            Image(systemName: "circle.hexagongrid.fill").foregroundStyle(cyan)
            Text("GRAVITINO").tracking(3).font(.system(size: 12, weight: .heavy))
          }
          Spacer()
          Button {
            player.cinema.toggle()
          } label: {
            Image(systemName: player.cinema ? "viewfinder.circle.fill" : "viewfinder.circle")
          }
          .accessibilityLabel("Toggle clean recording view")
          if !player.cinema {
            Menu {
              Button("Scan transition", systemImage: "qrcode.viewfinder") { scanner = true }
              Button("Paste private invite", systemImage: "link") { paste = true }
              Divider()
              ForEach(player.library) { item in Button(item.name) { player.load(item) } }
            } label: {
              Image(systemName: "square.stack.3d.up")
            }
            Button {
              scanner = true
            } label: {
              Image(systemName: "qrcode.viewfinder")
            }
          }
        }.font(.system(size: 20)).foregroundStyle(.white.opacity(0.8))
        VStack(alignment: .leading, spacing: 5) {
          Text(
            player.performance == nil ? "YOUR NEXT\nGREAT TRANSITION." : player.performance!.name
          )
          .font(.system(size: 27, weight: .bold, design: .rounded)).lineLimit(2).minimumScaleFactor(
            0.65)
          HStack(spacing: 6) {
            Circle().fill(player.state.playing != 0 ? cyan : .gray).frame(width: 5, height: 5)
            Text(
              player.state.playing != 0
                ? "LIVE PERFORMANCE" : player.state.ready != 0 ? "READY TO PERFORM" : "POCKET / 01"
            ).font(.system(size: 9, weight: .semibold)).tracking(2)
          }
          .foregroundStyle(.white.opacity(0.45))
        }.frame(maxWidth: .infinity, alignment: .leading)
        VStack(spacing: 10) {
          ForEach(0..<2) { i in
            VStack(spacing: 6) {
              HStack(alignment: .firstTextBaseline) {
                Text(i == 0 ? "OUT" : "IN").font(.system(size: 9, weight: .heavy)).tracking(1)
                  .foregroundStyle(i == 0 ? pink : cyan)
                Text(player.song(i).title).font(.system(size: 13, weight: .semibold)).lineLimit(1)
                Spacer(minLength: 2)
                Text(player.state.ready != 0 ? String(format: "%.2f", player.bpm(i)) : "—").font(
                  .system(size: 12, weight: .medium, design: .monospaced))
                Text(player.song(i).key).font(.system(size: 10, weight: .bold)).foregroundStyle(
                  .white.opacity(0.4))
              }
              WaveformLane(
                song: player.song(i), seconds: player.seconds(i), accent: i == 0 ? pink : cyan
              )
              .frame(height: geometry.size.height < 720 ? 65 : 84)
            }
          }
        }
        VStack(spacing: 10) {
          GeometryReader { g in
            Capsule().fill(.white.opacity(0.09))
            Capsule().fill(
              LinearGradient(colors: [pink, cyan], startPoint: .leading, endPoint: .trailing)
            )
            .frame(
              width: g.size.width * max(0, min(1, player.state.beat / max(1, player.state.endBeat)))
            )
          }.frame(height: 3)
          HStack {
            Button {
              player.rewind()
            } label: {
              Image(systemName: "backward.end.fill").frame(width: 38, height: 38)
            }.accessibilityLabel("Return to transition start")
            Spacer()
            Button {
              player.playPause()
            } label: {
              HStack(spacing: 10) {
                Image(systemName: player.state.playing != 0 ? "pause.fill" : "play.fill")
                Text(player.state.playing != 0 ? "PAUSE" : "PERFORM").tracking(2)
              }
              .font(.system(size: 12, weight: .bold)).foregroundStyle(Color.black).padding(
                .horizontal, 30
              ).frame(height: 44)
              .background(cyan, in: Capsule())
            }.disabled(player.state.ready == 0 || player.importing).opacity(
              player.state.ready == 0 ? 0.4 : 1)
            Spacer()
            Text(String(format: "%05.1f", max(0, player.state.beat))).font(
              .system(size: 11, design: .monospaced)
            ).foregroundStyle(.white.opacity(0.5)).frame(width: 48)
          }
        }
        HStack {
          Text(tones ? "TONE PLAY" : "FINE JOG").font(.system(size: 10, weight: .heavy)).tracking(2)
            .foregroundStyle(.white.opacity(0.45))
          Spacer()
          if player.performance?.tonePlay != nil {
            Button {
              withAnimation(.easeInOut(duration: 0.2)) { tones.toggle() }
            } label: {
              Label(tones ? "Wheels" : "Tones", systemImage: tones ? "opticaldisc" : "pianokeys")
                .font(.system(size: 11, weight: .semibold))
            }
          }
        }
        if tones, let notes = player.performance?.tonePlay?.notes {
          PianoRoll(notes: notes, beat: player.state.beat).frame(maxHeight: .infinity)
        } else {
          HStack(spacing: 24) {
            ForEach(0..<2) { i in
              VStack(spacing: 8) {
                JogPlatter(seconds: player.seconds(i), accent: i == 0 ? pink : cyan) { pixels in
                  player.jog(deck: i, pixels: pixels)
                }
                .frame(maxWidth: 155, maxHeight: 155).aspectRatio(1, contentMode: .fit)
                .accessibilityLabel(i == 0 ? "Outgoing fine jog" : "Incoming fine jog")
                Text(String(format: "BEAT %.2f", player.beat(i))).font(
                  .system(size: 11, weight: .medium, design: .monospaced)
                ).foregroundStyle(i == 0 ? pink : cyan)
              }.frame(maxWidth: .infinity)
            }
          }.frame(maxHeight: .infinity)
        }
        if !player.cinema {
          if player.importing {
            VStack(spacing: 6) {
              ProgressView(value: player.importProgress).tint(cyan)
              HStack {
                Text(player.status).lineLimit(1)
                Spacer()
                Button("Cancel") { player.cancelImport() }
              }.font(.caption2)
            }
          } else {
            Text(
              player.state.ready != 0
                ? (tones ? "Read-only · notes follow the performance" : "↙ ahead   ·   drag gently to align   ·   back ↗") : player.status
            )
            .font(.system(size: 10)).foregroundStyle(.white.opacity(0.4)).lineLimit(2)
            .multilineTextAlignment(.center)
          }
        }
      }.padding(.horizontal, 23).padding(.top, 12).padding(.bottom, 10)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
    .background(
      LinearGradient(
        colors: [
          Color(red: 0.085, green: 0.06, blue: 0.13), Color(red: 0.025, green: 0.035, blue: 0.065),
        ], startPoint: .topLeading, endPoint: .bottomTrailing
      ).ignoresSafeArea()
    )
    .tint(cyan)
    .task { await DeviceChecks.run(player) { tones = true } }
    .sheet(isPresented: $scanner) {
      QRScanner { text in
        scanner = false
        player.importInvite(text)
      }
    }
    .alert("Private transfer invite", isPresented: $paste) {
      TextField("gravitino://import…", text: $invite)
      Button("Import") { player.importInvite(invite) }
      Button("Cancel", role: .cancel) {}
    }
    .alert(
      "Gravitino",
      isPresented: Binding(get: { player.error != nil }, set: { if !$0 { player.error = nil } })
    ) {
      Button("OK") { player.error = nil }
    } message: {
      Text(player.error ?? "")
    }
  }
}
private struct WaveformLane: View {
  let song: SongView, seconds: Double, accent: Color
  var body: some View {
    Canvas { context, size in
      let width = size.width
      let height = size.height
      let window = 16 * 60 / max(20, song.bpm)
      let start = seconds - window * 0.28
      for x in stride(from: 0.0, to: width, by: 2) {
        let t = start + x / width * window
        let index = Int(t / max(0.01, song.durationSeconds) * Double(song.low.count))
        guard t >= 0, song.low.indices.contains(index) else { continue }
        for (values, color, gain) in [
          (song.low, accent, 0.95), (song.mid, Color.purple, 0.65), (song.high, Color.white, 0.45),
        ] {
          guard values.indices.contains(index) else { continue }
          let h = max(1, values[index] * height * gain)
          context.fill(
            Path(CGRect(x: x, y: (height - h) / 2, width: 1.5, height: h)),
            with: .color(color.opacity(0.8)))
        }
      }
      if song.bpm > 0 {
        let first = (start - song.firstBeatSeconds) * song.bpm / 60 + song.canonicalOffset
        for beat in Int(floor(first))...Int(ceil(first + 16)) {
          let t = song.firstBeatSeconds + (Double(beat) - song.canonicalOffset) * 60 / song.bpm
          let x = (t - start) / window * width
          var line = Path()
          line.move(to: .init(x: x, y: 0))
          line.addLine(to: .init(x: x, y: height))
          context.stroke(
            line, with: .color(.white.opacity(beat % 4 == 0 ? 0.23 : 0.07)), lineWidth: 1)
          if beat % 4 == 0 {
            context.draw(
              Text("\(beat)").font(.system(size: 8, design: .monospaced)).foregroundColor(
                .white.opacity(0.5)), at: .init(x: x + 3, y: 7), anchor: .topLeading)
          }
        }
      }
      context.fill(
        Path(CGRect(x: width * 0.28, y: 0, width: 1.5, height: height)), with: .color(.white))
    }.background(.white.opacity(0.025), in: RoundedRectangle(cornerRadius: 8)).clipShape(
      RoundedRectangle(cornerRadius: 8))
  }
}
private struct JogPlatter: View {
  let seconds: Double, accent: Color, onDrag: (Double) -> Void
  @State private var previous = CGSize.zero
  @State private var touching = false
  var body: some View {
    ZStack {
      Circle().fill(
        RadialGradient(
          colors: [Color(white: 0.08), Color(white: 0.16), Color(white: 0.03)], center: .center,
          startRadius: 10, endRadius: 85))
      ForEach(0..<8) { i in
        Circle().stroke(.white.opacity(0.07), lineWidth: 0.5).padding(CGFloat(i) * 4 + 6)
      }
      Circle().stroke(accent.opacity(touching ? 0.9 : 0.4), lineWidth: 1.5)
      ZStack {
        Circle().fill(accent.opacity(0.85)).padding(49)
        Rectangle().fill(accent).frame(width: 2, height: 25).offset(y: -44)
        Circle().fill(.black).frame(width: 5, height: 5)
      }.rotationEffect(.degrees(seconds * 200))
      if touching {
        Text("↙  +     −  ↗").font(.system(size: 11, weight: .bold)).offset(y: 35).foregroundStyle(
          .white)
      }
    }.contentShape(Circle()).gesture(
      DragGesture(minimumDistance: 0).onChanged { value in
        touching = true
        let dx = value.translation.width - previous.width
        let dy = value.translation.height - previous.height
        onDrag(Double((dy - dx) / sqrt(2)))
        previous = value.translation
      }.onEnded { _ in
        touching = false
        previous = .zero
      })
  }
}
private struct PianoRoll: View {
  let notes: [ToneNote], beat: Double
  var body: some View {
    Canvas { context, size in
      let low = (notes.map(\.pitch).min() ?? 60) - 3
      let high = max(low + 7, (notes.map(\.pitch).max() ?? 60) + 3)
      let row = size.height / Double(high - low + 1)
      let keyWidth = 27.0
      let start = max(0, floor((beat - 4) / 16) * 16)
      let span = 32.0
      let px = (size.width - keyWidth) / span
      for pitch in low...high {
        let y = Double(high - pitch) * row
        let black = [1, 3, 6, 8, 10].contains(pitch % 12)
        context.fill(
          Path(CGRect(x: 0, y: y, width: size.width, height: row - 1)),
          with: .color(.white.opacity(black ? 0.015 : 0.045)))
        context.fill(
          Path(CGRect(x: 0, y: y, width: keyWidth - 3, height: row - 1)),
          with: .color(.white.opacity(black ? 0.14 : 0.65)))
        if pitch % 12 == 0 {
          context.draw(
            Text("C\(pitch/12-1)").font(.system(size: 8)).foregroundColor(.black),
            at: .init(x: 3, y: y + 2), anchor: .topLeading)
        }
      }
      for b in 0...32 {
        let x = keyWidth + Double(b) * px
        context.fill(
          Path(CGRect(x: x, y: 0, width: 1, height: size.height)),
          with: .color(.white.opacity(b % 4 == 0 ? 0.13 : 0.04)))
      }
      for n in notes where n.beat + n.duration >= start && n.beat <= start + span {
        let x = keyWidth + (n.beat - start) * px
        let y = Double(high - n.pitch) * row + 1
        let active = beat >= n.beat && beat < n.beat + n.duration
        context.fill(
          Path(
            roundedRect: CGRect(
              x: max(keyWidth, x), y: y, width: max(2, n.duration * px), height: row - 2),
            cornerRadius: 2), with: .color(active ? .white : cyan.opacity(0.75)))
      }
      let x = keyWidth + (beat - start) * px
      context.fill(Path(CGRect(x: x, y: 0, width: 2, height: size.height)), with: .color(pink))
    }.clipped().background(.black.opacity(0.15), in: RoundedRectangle(cornerRadius: 10))
      .overlay(alignment: .bottomTrailing) {
        Text("READ ONLY").font(.system(size: 8, weight: .bold)).tracking(1).foregroundStyle(
          .white.opacity(0.3)
        ).padding(6)
      }
  }
}
