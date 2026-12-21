import AppKit

/// Compact vector illustration of the Amiga CD32 7-button gamepad with macOS keyboard mapping hints.
final class Cd32PadLegendView: NSView {
    override var intrinsicContentSize: NSSize {
        NSSize(width: NSView.noIntrinsicMetric, height: 146)
    }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        guard let ctx = NSGraphicsContext.current?.cgContext else { return }

        let bounds = self.bounds
        let padRect = bounds.insetBy(dx: 2, dy: 2)

        // Subtle card background
        let cardPath = NSBezierPath(roundedRect: padRect, xRadius: 8, yRadius: 8)
        NSColor.white.withAlphaComponent(0.035).setFill()
        cardPath.fill()
        MonokaiTheme.border.withAlphaComponent(0.6).setStroke()
        cardPath.lineWidth = 1.0
        cardPath.stroke()

        // Title
        let titleAttr: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: 10, weight: .semibold),
            .foregroundColor: MonokaiTheme.muted
        ]
        let title = L10n.t("PAD CD32 (tryb [JOY] • Control)", "CD32 PAD ([JOY] mode • Control)")
        title.draw(at: NSPoint(x: padRect.minX + 8, y: padRect.maxY - 17), withAttributes: titleAttr)

        // Draw stylized CD32 boomerang controller body centered in upper-middle area
        let cx = padRect.midX
        let cy = padRect.maxY - 62

        ctx.saveGState()
        let body = NSBezierPath()
        body.move(to: NSPoint(x: cx - 72, y: cy + 20))
        body.curve(to: NSPoint(x: cx + 72, y: cy + 20),
                   controlPoint1: NSPoint(x: cx - 32, y: cy + 27),
                   controlPoint2: NSPoint(x: cx + 32, y: cy + 27))
        body.curve(to: NSPoint(x: cx + 92, y: cy - 26),
                   controlPoint1: NSPoint(x: cx + 90, y: cy + 18),
                   controlPoint2: NSPoint(x: cx + 98, y: cy - 6))
        body.curve(to: NSPoint(x: cx + 48, y: cy - 22),
                   controlPoint1: NSPoint(x: cx + 82, y: cy - 38),
                   controlPoint2: NSPoint(x: cx + 60, y: cy - 30))
        body.curve(to: NSPoint(x: cx - 48, y: cy - 22),
                   controlPoint1: NSPoint(x: cx + 22, y: cy - 11),
                   controlPoint2: NSPoint(x: cx - 22, y: cy - 11))
        body.curve(to: NSPoint(x: cx - 92, y: cy - 26),
                   controlPoint1: NSPoint(x: cx - 60, y: cy - 30),
                   controlPoint2: NSPoint(x: cx - 82, y: cy - 38))
        body.curve(to: NSPoint(x: cx - 72, y: cy + 20),
                   controlPoint1: NSPoint(x: cx - 98, y: cy - 6),
                   controlPoint2: NSPoint(x: cx - 90, y: cy + 18))
        body.close()

        NSColor(calibratedWhite: 0.16, alpha: 0.95).setFill()
        body.fill()
        NSColor.white.withAlphaComponent(0.18).setStroke()
        body.lineWidth = 1.2
        body.stroke()
        ctx.restoreGState()

        // Shoulder buttons L1 (A) & R1 (D)
        drawPill(center: NSPoint(x: cx - 58, y: cy + 26), size: NSSize(width: 28, height: 12),
                 fill: NSColor(calibratedWhite: 0.28, alpha: 1.0),
                 stroke: NSColor.white.withAlphaComponent(0.3),
                 label: "A", textColor: .white, fontSize: 8.5)
        drawPill(center: NSPoint(x: cx + 58, y: cy + 26), size: NSSize(width: 28, height: 12),
                 fill: NSColor(calibratedWhite: 0.28, alpha: 1.0),
                 stroke: NSColor.white.withAlphaComponent(0.3),
                 label: "D", textColor: .white, fontSize: 8.5)

        // D-Pad on the left
        let dpadCenter = NSPoint(x: cx - 58, y: cy - 2)
        let dpadBg = NSBezierPath(ovalIn: NSRect(x: dpadCenter.x - 16, y: dpadCenter.y - 16, width: 32, height: 32))
        NSColor(calibratedWhite: 0.10, alpha: 0.95).setFill()
        dpadBg.fill()
        let hBar = NSBezierPath(roundedRect: NSRect(x: dpadCenter.x - 12, y: dpadCenter.y - 4.5, width: 24, height: 9), xRadius: 2, yRadius: 2)
        let vBar = NSBezierPath(roundedRect: NSRect(x: dpadCenter.x - 4.5, y: dpadCenter.y - 12, width: 9, height: 24), xRadius: 2, yRadius: 2)
        NSColor(calibratedWhite: 0.26, alpha: 1.0).setFill()
        hBar.fill()
        vBar.fill()

        let arrowAttr: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: 7.5, weight: .bold),
            .foregroundColor: NSColor.white.withAlphaComponent(0.75)
        ]
        "↑".draw(at: NSPoint(x: dpadCenter.x - 3, y: dpadCenter.y + 4), withAttributes: arrowAttr)
        "↓".draw(at: NSPoint(x: dpadCenter.x - 3, y: dpadCenter.y - 13), withAttributes: arrowAttr)
        "←".draw(at: NSPoint(x: dpadCenter.x - 11.5, y: dpadCenter.y - 4.5), withAttributes: arrowAttr)
        "→".draw(at: NSPoint(x: dpadCenter.x + 5, y: dpadCenter.y - 4.5), withAttributes: arrowAttr)

        // PLAY button in center
        drawPill(center: NSPoint(x: cx, y: cy - 4), size: NSSize(width: 24, height: 11),
                 fill: NSColor(calibratedWhite: 0.30, alpha: 1.0),
                 stroke: NSColor.white.withAlphaComponent(0.35),
                 label: "↵", textColor: .white, fontSize: 8.5)

        // 4 colored face buttons on the right (CD32 diamond layout)
        // Green (top) -> S
        drawCircleButton(center: NSPoint(x: cx + 56, y: cy + 10), radius: 7.5,
                         fill: MonokaiTheme.green, label: "S", textColor: .black)
        // Yellow (left) -> Z
        drawCircleButton(center: NSPoint(x: cx + 41, y: cy - 2), radius: 7.5,
                         fill: MonokaiTheme.yellow, label: "Z", textColor: .black)
        let cd32Red = NSColor(calibratedRed: 0.96, green: 0.24, blue: 0.30, alpha: 1.0)
        // Red (bottom/main fire) -> X (or Space/Shift)
        drawCircleButton(center: NSPoint(x: cx + 56, y: cy - 14), radius: 8.0,
                         fill: cd32Red, label: "X", textColor: .white)
        // Blue (right) -> C
        drawCircleButton(center: NSPoint(x: cx + 71, y: cy - 2), radius: 7.5,
                         fill: MonokaiTheme.cyan, label: "C", textColor: .black)

        // Compact two-row key legend at bottom of card
        let legendLine1 = NSMutableAttributedString()
        appendBadge(legendLine1, color: cd32Red, text: "RED: X/Spacja  ")
        appendBadge(legendLine1, color: MonokaiTheme.cyan, text: "BLUE: C/Opt")
        legendLine1.draw(at: NSPoint(x: padRect.minX + 8, y: padRect.minY + 21))

        let legendLine2 = NSMutableAttributedString()
        appendBadge(legendLine2, color: MonokaiTheme.green, text: "GREEN: S  ")
        appendBadge(legendLine2, color: MonokaiTheme.yellow, text: "YELLOW: Z  ")
        appendBadge(legendLine2, color: NSColor(calibratedWhite: 0.75, alpha: 1.0), text: "L/R: A/D  PLAY: ↵")
        legendLine2.draw(at: NSPoint(x: padRect.minX + 8, y: padRect.minY + 7))
    }

    private func drawCircleButton(center: NSPoint, radius: CGFloat, fill: NSColor, label: String, textColor: NSColor) {
        let rect = NSRect(x: center.x - radius, y: center.y - radius, width: radius * 2, height: radius * 2)
        let path = NSBezierPath(ovalIn: rect)
        fill.setFill()
        path.fill()
        NSColor.black.withAlphaComponent(0.35).setStroke()
        path.lineWidth = 0.8
        path.stroke()

        let attr: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: 8.5, weight: .bold),
            .foregroundColor: textColor
        ]
        let sz = label.size(withAttributes: attr)
        label.draw(at: NSPoint(x: center.x - sz.width / 2, y: center.y - sz.height / 2), withAttributes: attr)
    }

    private func drawPill(center: NSPoint, size: NSSize, fill: NSColor, stroke: NSColor, label: String, textColor: NSColor, fontSize: CGFloat) {
        let rect = NSRect(x: center.x - size.width / 2, y: center.y - size.height / 2, width: size.width, height: size.height)
        let path = NSBezierPath(roundedRect: rect, xRadius: size.height / 2, yRadius: size.height / 2)
        fill.setFill()
        path.fill()
        stroke.setStroke()
        path.lineWidth = 0.9
        path.stroke()

        let attr: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: fontSize, weight: .bold),
            .foregroundColor: textColor
        ]
        let sz = label.size(withAttributes: attr)
        label.draw(at: NSPoint(x: center.x - sz.width / 2, y: center.y - sz.height / 2), withAttributes: attr)
    }

    private func appendBadge(_ out: NSMutableAttributedString, color: NSColor, text: String) {
        let dot = NSAttributedString(string: "● ", attributes: [
            .font: NSFont.systemFont(ofSize: 8.5, weight: .bold),
            .foregroundColor: color
        ])
        let lbl = NSAttributedString(string: text, attributes: [
            .font: NSFont.monospacedSystemFont(ofSize: 9.0, weight: .medium),
            .foregroundColor: NSColor.labelColor.withAlphaComponent(0.85)
        ])
        out.append(dot)
        out.append(lbl)
    }
}
