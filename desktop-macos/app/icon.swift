import AppKit

let args = CommandLine.arguments
guard args.count == 3, let logo = NSImage(contentsOfFile: args[1]),
      logo.size.width > 0, logo.size.height > 0 else {
    fatalError("Usage: render-icon logo.png output.iconset")
}
let directory = URL(fileURLWithPath: args[2], isDirectory: true)
try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
for base in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let n = base * scale
        let image = NSImage(size: NSSize(width: n, height: n), flipped: false) { bounds in
            let side = CGFloat(n)
            let tile = bounds.insetBy(dx: side * 0.075, dy: side * 0.075)
            let shape = NSBezierPath(roundedRect: tile, xRadius: side * 0.19, yRadius: side * 0.19)
            NSColor(calibratedWhite: 0.96, alpha: 1).setFill()
            shape.fill()
            let factor = min(side * 0.72 / logo.size.width, side * 0.72 / logo.size.height)
            let w = logo.size.width * factor, h = logo.size.height * factor
            logo.draw(in: NSRect(x: (side-w)/2, y: (side-h)/2, width: w, height: h))
            return true
        }
        guard let tiff = image.tiffRepresentation, let rep = NSBitmapImageRep(data: tiff),
              let png = rep.representation(using: .png, properties: [:]) else { fatalError("Icon rendering failed") }
        let suffix = scale == 2 ? "@2x" : ""
        try png.write(to: directory.appendingPathComponent("icon_\(base)x\(base)\(suffix).png"))
    }
}
