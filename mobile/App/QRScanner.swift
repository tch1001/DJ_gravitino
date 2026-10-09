import AVFoundation
// Camera access is requested only when Scan is opened, never at app startup.
import SwiftUI

struct QRScanner: View {
  let found: (String) -> Void
  @Environment(\.dismiss) private var dismiss
  var body: some View {
    ZStack {
      ScannerSurface(found: found).ignoresSafeArea()
      VStack {
        HStack {
          Text("SCAN TRANSITION").font(.headline)
          Spacer()
          Button("Close") { dismiss() }
        }
        .padding().background(.ultraThinMaterial)
        Spacer()
        RoundedRectangle(cornerRadius: 24).stroke(.white.opacity(0.6), lineWidth: 2).frame(
          width: 270, height: 270)
        Spacer()
        Text(
          "On your Mac: right-click a transition → Send to phone · QR.\nKeep both apps open until the transfer finishes."
        )
        .font(.callout).multilineTextAlignment(.center).padding(24).background(.ultraThinMaterial)
      }
    }
  }
}
private struct ScannerSurface: UIViewControllerRepresentable {
  let found: (String) -> Void
  func makeUIViewController(context: Context) -> ScannerController {
    ScannerController(found: found)
  }
  func updateUIViewController(_ controller: ScannerController, context: Context) {}
  static func dismantleUIViewController(_ controller: ScannerController, coordinator: ()) {
    controller.stop()
  }
}
private final class ScannerController: UIViewController, AVCaptureMetadataOutputObjectsDelegate {
  private let session = AVCaptureSession()
  private let queue = DispatchQueue(label: "gravitino.camera")
  private var preview: AVCaptureVideoPreviewLayer?
  private let found: (String) -> Void
  private var delivered = false
  init(found: @escaping (String) -> Void) {
    self.found = found
    super.init(nibName: nil, bundle: nil)
  }
  required init?(coder: NSCoder) { fatalError("Not used") }
  override func viewDidLoad() {
    super.viewDidLoad()
    view.backgroundColor = .black
    switch AVCaptureDevice.authorizationStatus(for: .video) {
    case .authorized: configure()
    case .notDetermined:
      AVCaptureDevice.requestAccess(for: .video) { [weak self] allowed in
        DispatchQueue.main.async { if allowed { self?.configure() } else { self?.showDenied() } }
      }
    default: showDenied()
    }
  }
  private func showDenied() {
    let label = UILabel()
    label.text =
      "Allow camera access in Settings to scan a QR.\nYou can also paste a private invite from the library menu."
    label.textColor = .white
    label.numberOfLines = 0
    label.textAlignment = .center
    label.frame = view.bounds.insetBy(dx: 30, dy: 100)
    label.autoresizingMask = [.flexibleWidth, .flexibleHeight]
    view.addSubview(label)
  }
  private func configure() {
    let preview = AVCaptureVideoPreviewLayer(session: session)
    preview.videoGravity = .resizeAspectFill
    preview.frame = view.bounds
    view.layer.addSublayer(preview)
    self.preview = preview
    queue.async { [weak self] in
      guard let self, let camera = AVCaptureDevice.default(for: .video),
        let input = try? AVCaptureDeviceInput(device: camera)
      else { return }
      session.beginConfiguration()
      let output = AVCaptureMetadataOutput()
      guard session.canAddInput(input), session.canAddOutput(output) else {
        session.commitConfiguration()
        return
      }
      session.addInput(input)
      session.addOutput(output)
      output.setMetadataObjectsDelegate(self, queue: .main)
      output.metadataObjectTypes = [.qr]
      session.commitConfiguration()
      session.startRunning()
    }
  }
  override func viewDidLayoutSubviews() {
    super.viewDidLayoutSubviews()
    preview?.frame = view.bounds
  }
  func stop() { queue.async { [session] in session.stopRunning() } }
  func metadataOutput(
    _ output: AVCaptureMetadataOutput, didOutput objects: [AVMetadataObject],
    from connection: AVCaptureConnection
  ) {
    guard !delivered, let code = objects.first as? AVMetadataMachineReadableCodeObject,
      let value = code.stringValue
    else { return }
    delivered = true
    stop()
    found(value)
  }
}
