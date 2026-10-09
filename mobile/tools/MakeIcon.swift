// Code-native identity: two record grooves connected by a transition arc.
// This generates a reproducible app icon, not a bundled stock image.
import AppKit
let destination = CommandLine.arguments[1]
let size = 1024
let bitmap = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: size, pixelsHigh: size,
                             bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true,
                             isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: bitmap)
let rect = NSRect(x: 0, y: 0, width: size, height: size)
NSColor(calibratedRed: 0.035, green: 0.04, blue: 0.08, alpha: 1).setFill()
rect.fill()
let pink=NSColor(calibratedRed:1,green:0.36,blue:0.59,alpha:1)
let cyan=NSColor(calibratedRed:0.27,green:0.89,blue:0.90,alpha:1)
for (center,color) in [(NSPoint(x:365,y:545),pink),(NSPoint(x:655,y:480),cyan)] {
    for radius in stride(from:200.0,through:125.0,by:-25.0) {
        let circle=NSBezierPath(ovalIn:NSRect(x:center.x-radius,y:center.y-radius,width:radius*2,height:radius*2))
        circle.lineWidth=radius==200 ? 12:3
        color.withAlphaComponent(radius==200 ? 1:0.35).setStroke();circle.stroke()
    }
    color.setFill();NSBezierPath(ovalIn:NSRect(x:center.x-50,y:center.y-50,width:100,height:100)).fill()
}
NSGraphicsContext.restoreGraphicsState()
try bitmap.representation(using:.png,properties:[:])!.write(to:URL(fileURLWithPath:destination))
