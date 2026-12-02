// The macOS app's icon (BF1943 Reborn.app, Contents/Resources/bf1943-reborn.icns) from the Linux one
// (bf/data/linux/bf1943-reborn.png, tools/linux/make_icon.py): the same picture in Apple's app icon shape, a rounded
// square of 824 on a 1024 canvas with a soft shadow under it. A square picture filling the canvas is shown by macOS 26
// shrunk onto a grey plate.
//
//   swift tools/macos/make_icon.swift <in.png> <out.icns>
//
// A bigger picture in makes a sharper icon: make_icon.py draws any size (python -I make_icon.py icon.png 1024).
import AppKit
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

let args = CommandLine.arguments
guard args.count == 3 else {
    FileHandle.standardError.write("usage: swift make_icon.swift <in.png> <out.icns>\n".data(using: .utf8)!)
    exit(2)
}
let input = URL(fileURLWithPath: args[1])
let output = URL(fileURLWithPath: args[2])

guard let source = CGImageSourceCreateWithURL(input as CFURL, nil),
      let picture = CGImageSourceCreateImageAtIndex(source, 0, nil)
else {
    FileHandle.standardError.write("could not read \(input.path)\n".data(using: .utf8)!)
    exit(1)
}

// The icon at `size` pixels, drawn at that size (not one large drawing scaled down: the small ones stay crisp).
func icon(_ size: Int) -> CGImage {
    let s = CGFloat(size) / 1024
    let context = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0,
                            space: CGColorSpace(name: CGColorSpace.sRGB)!,
                            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    context.interpolationQuality = .high
    let shape = CGRect(x: 100 * s, y: 100 * s, width: 824 * s, height: 824 * s)
    let path = CGPath(roundedRect: shape, cornerWidth: 185.4 * s, cornerHeight: 185.4 * s, transform: nil)
    context.saveGState()
    context.setShadow(offset: CGSize(width: 0, height: -10 * s), blur: 28 * s,
                      color: CGColor(gray: 0, alpha: 0.35))
    context.addPath(path)
    context.setFillColor(CGColor(gray: 0, alpha: 1))
    context.fillPath()
    context.restoreGState()
    context.addPath(path)
    context.clip()
    context.draw(picture, in: shape)
    return context.makeImage()!
}

// The sizes an .icns holds: 16 to 512 points, each at 1x and 2x.
let set = FileManager.default.temporaryDirectory.appendingPathComponent("bf1943-reborn-\(getpid()).iconset")
try? FileManager.default.removeItem(at: set)
try FileManager.default.createDirectory(at: set, withIntermediateDirectories: true)
for points in [16, 32, 128, 256, 512] {
    for scale in [1, 2] {
        let name = scale == 1 ? "icon_\(points)x\(points).png" : "icon_\(points)x\(points)@2x.png"
        let url = set.appendingPathComponent(name)
        let file = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil)!
        CGImageDestinationAddImage(file, icon(points * scale), nil)
        guard CGImageDestinationFinalize(file) else {
            FileHandle.standardError.write("could not write \(url.path)\n".data(using: .utf8)!)
            exit(1)
        }
    }
}

let iconutil = Process()
iconutil.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
iconutil.arguments = ["-c", "icns", set.path, "-o", output.path]
try iconutil.run()
iconutil.waitUntilExit()
try? FileManager.default.removeItem(at: set)
guard iconutil.terminationStatus == 0 else { exit(1) }
print("\(output.path): \(picture.width)x\(picture.height) picture in, 16 to 1024 pixels out")
