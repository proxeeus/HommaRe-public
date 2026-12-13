// GamePointer.swift - the pointer over a view on the Mac: the game's own
// gauntlet, and its pointing finger over what can be clicked.
//
// The game draws its cursor into its picture, under the view, so while a view
// shows the host brings the system's pointer back (sdl/main.cpp) and this
// gives it the game's look. The host sets it, not a cursor rect here: SDL puts
// its own cursor back on every move of the mouse.

import SwiftUI

#if os(macOS)
/// The host's setter (sdl/native_screen_mac.mm): a picture w x h points large,
/// 2w x 2h pixels of straight RGBA, its hot spot in points; null: the arrow.
public typealias PointerSetFn = @convention(c) (UnsafePointer<UInt8>?, Int32, Int32, Int32, Int32) -> Void

/// Used on the main thread.
final class GamePointer {
    static let shared = GamePointer()

    private enum Look: String, CaseIterable {
        /// CURSOR_DEFAULT and CURSOR_FINGER of UI/RefTables/Cursors.xdb.
        case hand = "TestCursor", finger = "Finger"
        var ref: String { "/Textures/Interface/Cursors/\(rawValue).xdb" }
    }
    /// Both cursors' <Center> there, in the picture's pixels.
    private static let hotSpot = CGPoint(x: 9, y: 4)

    var set: PointerSetFn?
    private var pictures: [Look: CGImage] = [:]
    private var reading = false
    private var up = false
    /// Points per unit of the game's interface, which is 1024 x 768 or wider:
    /// the cursor's pixels are its units, so it is as large as in the game.
    private var scale: CGFloat = 1
    /// The control under the pointer.
    private var over: UUID?
    private var shown: (look: Look, scale: CGFloat)?

    func show(in size: CGSize) {
        up = true
        read()
        resize(size)
    }

    /// The view's size, which the pointer's follows.
    func resize(_ size: CGSize) {
        scale = max(min(size.width / 1024, size.height / 768), 0.25)
        update()
    }

    func hide() {
        up = false
        over = nil
        shown = nil
        set?(nil, 0, 0, 0, 0)
    }

    /// The pointer came over a control or left it. The next control's coming
    /// may be told before the last one's leaving.
    func hover(_ control: UUID, _ inside: Bool) {
        if inside { over = control } else if over == control { over = nil }
        update()
    }

    private func read() {
        guard pictures.isEmpty, !reading else { return }
        reading = true
        DispatchQueue.global(qos: .userInitiated).async {
            var found: [Look: CGImage] = [:]
            for look in Look.allCases { found[look] = GameArt.shared.image(look.ref)?.cgImage }
            DispatchQueue.main.async {
                self.pictures = found
                self.reading = false
                self.update()
            }
        }
    }

    private func update() {
        let look: Look = over == nil ? .hand : .finger
        guard up, let set, let picture = pictures[look], shown?.look != look || shown?.scale != scale else { return }
        let w = Int((CGFloat(picture.width) * scale).rounded()), h = Int((CGFloat(picture.height) * scale).rounded())
        guard let px = Self.pixels(picture, 2 * w, 2 * h) else { return }
        set(px, Int32(w), Int32(h), Int32((Self.hotSpot.x * scale).rounded()), Int32((Self.hotSpot.y * scale).rounded()))
        shown = (look, scale)
    }

    /// The picture drawn w x h, its alpha straight, as SDL takes it.
    private static func pixels(_ picture: CGImage, _ w: Int, _ h: Int) -> [UInt8]? {
        var px = [UInt8](repeating: 0, count: w * h * 4)
        let drawn = px.withUnsafeMutableBytes { buf -> Bool in
            guard let ctx = CGContext(data: buf.baseAddress, width: w, height: h, bitsPerComponent: 8,
                                      bytesPerRow: w * 4, space: CGColorSpaceCreateDeviceRGB(),
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return false }
            ctx.interpolationQuality = .high
            ctx.draw(picture, in: CGRect(x: 0, y: 0, width: w, height: h))
            return true
        }
        guard drawn else { return nil }
        for i in stride(from: 0, to: px.count, by: 4) where px[i + 3] != 0 && px[i + 3] != 255 {
            let a = Int(px[i + 3])
            for c in i..<(i + 3) { px[c] = UInt8(min(255, (Int(px[c]) * 255 + a / 2) / a)) }
        }
        return px
    }
}

private struct PointerOver: ViewModifier {
    @State private var id = UUID()

    func body(content: Content) -> some View {
        content
            .onHover { GamePointer.shared.hover(id, $0) }
            .onDisappear { GamePointer.shared.hover(id, false) }
    }
}

@_cdecl("recomp_native_screens_pointer")
public func recomp_native_screens_pointer(_ set: PointerSetFn?) {
    GamePointer.shared.set = set
}
#endif

extension View {
    /// Something to click: the Mac's pointer turns into the game's finger.
    @ViewBuilder func clickable() -> some View {
        #if os(macOS)
        modifier(PointerOver())
        #else
        self
        #endif
    }
}
