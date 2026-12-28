#import "tester_window.h"

#include <math.h>
#include <string.h>

#define TESTER_BTN_COUNT   18
#define TESTER_TRAIL_MAX   240
#define TESTER_CANVAS_W    760.0
#define TESTER_CANVAS_H    448.0
#define TESTER_TOOLBAR_H   56.0

static NSColor *tester_hex(uint32_t rgb, CGFloat alpha) {
    return [NSColor colorWithCalibratedRed:((rgb >> 16) & 0xFF) / 255.0
                                     green:((rgb >> 8) & 0xFF) / 255.0
                                      blue:(rgb & 0xFF) / 255.0
                                     alpha:alpha];
}

static NSString *tester_loc(BOOL isEs, NSString *en, NSString *es) {
    return isEs ? es : en;
}

static const char *const k_tester_btn_names[TESTER_BTN_COUNT] = {
    "A", "B", "X", "Y",
    "LB", "RB", "LT", "RT",
    "View", "Menu", "LS", "RS",
    "Up", "Down", "Left", "Right",
    "Guide", "Share"
};

@interface PowerAControllerCanvasView : NSView {
    gip_gamepad_state_t _state;
    BOOL _tested[TESTER_BTN_COUNT];
    double _ltPeak;
    double _rtPeak;
    NSPoint _lsTrail[TESTER_TRAIL_MAX];
    int _lsTrailCount;
    int _lsTrailHead;
    NSPoint _rsTrail[TESTER_TRAIL_MAX];
    int _rsTrailCount;
    int _rsTrailHead;
}
@property (nonatomic, assign) BOOL keepPainted;
@property (nonatomic, assign) BOOL isSpanish;
- (void)updateState:(const gip_gamepad_state_t *)snap;
- (void)resetPainted;
- (int)paintedButtonCount;
@end

@implementation PowerAControllerCanvasView

- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (self) {
        memset(&_state, 0, sizeof(_state));
        _keepPainted = YES;
    }
    return self;
}

- (BOOL)isFlipped {
    return YES;
}

- (void)appendTrail:(NSPoint *)buf
              count:(int *)count
               head:(int *)head
                  x:(double)x
                  y:(double)y {
    if (*count > 0) {
        int prevIdx = (*head + TESTER_TRAIL_MAX - 1) % TESTER_TRAIL_MAX;
        double dx = x - buf[prevIdx].x;
        double dy = y - buf[prevIdx].y;
        if (dx * dx + dy * dy < 0.04 * 0.04) {
            return;
        }
    }
    buf[*head] = NSMakePoint(x, y);
    *head = (*head + 1) % TESTER_TRAIL_MAX;
    if (*count < TESTER_TRAIL_MAX) {
        (*count)++;
    }
}

- (void)updateState:(const gip_gamepad_state_t *)snap {
    if (!snap) return;
    _state = *snap;

    if (snap->connected) {
        for (int i = 0; i < TESTER_BTN_COUNT; i++) {
            double v = snap->buttons[i];
            if (i == 6) {
                if (v > _ltPeak) _ltPeak = v;
                if (v > 0.25) _tested[i] = YES;
            } else if (i == 7) {
                if (v > _rtPeak) _rtPeak = v;
                if (v > 0.25) _tested[i] = YES;
            } else if (v > 0.5) {
                _tested[i] = YES;
            }
        }

        double lx = snap->axes[0];
        double ly = snap->axes[1];
        double rx = snap->axes[2];
        double ry = snap->axes[3];
        if (hypot(lx, ly) > 0.08) {
            [self appendTrail:_lsTrail count:&_lsTrailCount head:&_lsTrailHead x:lx y:ly];
        }
        if (hypot(rx, ry) > 0.08) {
            [self appendTrail:_rsTrail count:&_rsTrailCount head:&_rsTrailHead x:rx y:ry];
        }
    }

    [self setNeedsDisplay:YES];
}

- (void)resetPainted {
    memset(_tested, 0, sizeof(_tested));
    _ltPeak = 0.0;
    _rtPeak = 0.0;
    _lsTrailCount = 0;
    _lsTrailHead = 0;
    _rsTrailCount = 0;
    _rsTrailHead = 0;
    [self setNeedsDisplay:YES];
}

- (int)paintedButtonCount {
    int total = 0;
    for (int i = 0; i < TESTER_BTN_COUNT; i++) {
        if (_tested[i]) total++;
    }
    return total;
}

- (void)drawCenteredText:(NSString *)text
                    rect:(NSRect)rect
                    font:(NSFont *)font
                   color:(NSColor *)color {
    NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
    ps.alignment = NSTextAlignmentCenter;
    NSDictionary *attrs = @{
        NSFontAttributeName: font,
        NSForegroundColorAttributeName: color,
        NSParagraphStyleAttributeName: ps,
    };
    NSSize sz = [text sizeWithAttributes:attrs];
    NSRect drawRect = NSMakeRect(rect.origin.x,
                                 rect.origin.y + (rect.size.height - sz.height) * 0.5,
                                 rect.size.width,
                                 sz.height);
    [text drawInRect:drawRect withAttributes:attrs];
}

- (void)drawPillBadge:(NSString *)text
                 rect:(NSRect)rect
                   bg:(NSColor *)bg
               border:(NSColor *)border
                   fg:(NSColor *)fg {
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:rect
                                                         xRadius:rect.size.height * 0.5
                                                         yRadius:rect.size.height * 0.5];
    [bg setFill];
    [path fill];
    [border setStroke];
    path.lineWidth = 1.0;
    [path stroke];
    [self drawCenteredText:text
                      rect:rect
                      font:[NSFont systemFontOfSize:11.0 weight:NSFontWeightSemibold]
                     color:fg];
}

- (void)drawTrigger:(NSRect)rect
              label:(NSString *)label
              value:(double)val
               peak:(double)peak
             tested:(BOOL)isTested {
    BOOL active = val > 0.05;
    BOOL painted = self.keepPainted && isTested;

    NSBezierPath *bg = [NSBezierPath bezierPathWithRoundedRect:rect xRadius:8 yRadius:8];
    [tester_hex(0x0b1324, 1.0) setFill];
    [bg fill];

    if (val > 0.01) {
        [NSGraphicsContext saveGraphicsState];
        [bg addClip];
        NSRect fillRect = NSMakeRect(rect.origin.x,
                                     rect.origin.y,
                                     rect.size.width * fmin(1.0, fmax(0.0, val)),
                                     rect.size.height);
        [tester_hex(0x38bdf8, 0.88) setFill];
        [[NSBezierPath bezierPathWithRect:fillRect] fill];
        [NSGraphicsContext restoreGraphicsState];
    }

    if (painted && peak > 0.01) {
        CGFloat px = rect.origin.x + rect.size.width * fmin(1.0, peak);
        NSBezierPath *mark = [NSBezierPath bezierPath];
        [mark moveToPoint:NSMakePoint(px, rect.origin.y + 3)];
        [mark lineToPoint:NSMakePoint(px, rect.origin.y + rect.size.height - 3)];
        [tester_hex(0x34d399, 0.9) setStroke];
        mark.lineWidth = 2.0;
        [mark stroke];
    }

    NSColor *strokeCol = active ? tester_hex(0x7dd3fc, 1.0)
                                : (painted ? tester_hex(0x34d399, 0.95) : tester_hex(0x334e7a, 1.0));
    [strokeCol setStroke];
    bg.lineWidth = active ? 2.0 : 1.4;
    [bg stroke];

    NSString *txt = [NSString stringWithFormat:@"%@  %d%%", label, (int)llround(val * 100.0)];
    NSColor *txtCol = active && val > 0.55 ? tester_hex(0x04121d, 1.0) : tester_hex(0xf1f5f9, 1.0);
    [self drawCenteredText:txt
                      rect:rect
                      font:[NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightBold]
                     color:txtCol];
}

- (void)drawRoundedButton:(NSRect)rect
                   radius:(CGFloat)radius
                    label:(NSString *)label
                  pressed:(BOOL)pressed
                   tested:(BOOL)isTested
                     font:(NSFont *)font {
    BOOL painted = self.keepPainted && isTested;
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:rect xRadius:radius yRadius:radius];

    if (pressed) {
        [tester_hex(0x38bdf8, 1.0) setFill];
        [path fill];
        [tester_hex(0xffffff, 1.0) setStroke];
        path.lineWidth = 2.0;
        [path stroke];
        [self drawCenteredText:label rect:rect font:font color:tester_hex(0x04121d, 1.0)];
    } else if (painted) {
        [tester_hex(0x0f3a2b, 1.0) setFill];
        [path fill];
        [tester_hex(0x34d399, 0.95) setStroke];
        path.lineWidth = 1.6;
        [path stroke];
        [self drawCenteredText:label rect:rect font:font color:tester_hex(0x6ee7b7, 1.0)];
    } else {
        [tester_hex(0x16243f, 1.0) setFill];
        [path fill];
        [tester_hex(0x3b5685, 1.0) setStroke];
        path.lineWidth = 1.2;
        [path stroke];
        [self drawCenteredText:label rect:rect font:font color:tester_hex(0xdbe7f5, 1.0)];
    }
}

- (void)drawCircleButton:(NSPoint)center
                  radius:(CGFloat)r
                   label:(NSString *)label
                 pressed:(BOOL)pressed
                  tested:(BOOL)isTested
               baseColor:(uint32_t)baseRgb
              pressedInk:(uint32_t)inkRgb
                    font:(NSFont *)font {
    BOOL painted = self.keepPainted && isTested;
    NSRect rect = NSMakeRect(center.x - r, center.y - r, r * 2, r * 2);

    if (pressed) {
        NSRect glowRect = NSInsetRect(rect, -5, -5);
        NSBezierPath *glow = [NSBezierPath bezierPathWithOvalInRect:glowRect];
        [tester_hex(baseRgb, 0.35) setFill];
        [glow fill];
    }

    NSBezierPath *path = [NSBezierPath bezierPathWithOvalInRect:rect];
    if (pressed) {
        [tester_hex(baseRgb, 1.0) setFill];
        [path fill];
        [tester_hex(0xffffff, 1.0) setStroke];
        path.lineWidth = 2.0;
        [path stroke];
        if (label) {
            [self drawCenteredText:label rect:rect font:font color:tester_hex(inkRgb, 1.0)];
        }
    } else if (painted) {
        [tester_hex(baseRgb, 0.28) setFill];
        [path fill];
        [tester_hex(baseRgb, 0.95) setStroke];
        path.lineWidth = 2.0;
        [path stroke];
        if (label) {
            [self drawCenteredText:label rect:rect font:font color:tester_hex(0xf8fafc, 1.0)];
        }
    } else {
        [tester_hex(0x0c1528, 1.0) setFill];
        [path fill];
        [tester_hex(baseRgb, 0.65) setStroke];
        path.lineWidth = 1.6;
        [path stroke];
        if (label) {
            [self drawCenteredText:label rect:rect font:font color:tester_hex(0xe2e8f0, 1.0)];
        }
    }
}

- (void)drawControllerBody {
    NSBezierPath *body = [NSBezierPath bezierPath];
    [body moveToPoint:NSMakePoint(205, 108)];
    [body lineToPoint:NSMakePoint(555, 108)];
    [body curveToPoint:NSMakePoint(638, 185)
         controlPoint1:NSMakePoint(604, 108)
         controlPoint2:NSMakePoint(626, 134)];
    [body curveToPoint:NSMakePoint(674, 344)
         controlPoint1:NSMakePoint(656, 248)
         controlPoint2:NSMakePoint(676, 304)];
    [body curveToPoint:NSMakePoint(604, 396)
         controlPoint1:NSMakePoint(672, 386)
         controlPoint2:NSMakePoint(638, 408)];
    [body curveToPoint:NSMakePoint(510, 326)
         controlPoint1:NSMakePoint(568, 382)
         controlPoint2:NSMakePoint(542, 340)];
    [body curveToPoint:NSMakePoint(250, 326)
         controlPoint1:NSMakePoint(456, 308)
         controlPoint2:NSMakePoint(304, 308)];
    [body curveToPoint:NSMakePoint(156, 396)
         controlPoint1:NSMakePoint(218, 340)
         controlPoint2:NSMakePoint(192, 382)];
    [body curveToPoint:NSMakePoint(86, 344)
         controlPoint1:NSMakePoint(122, 408)
         controlPoint2:NSMakePoint(88, 386)];
    [body curveToPoint:NSMakePoint(122, 185)
         controlPoint1:NSMakePoint(84, 304)
         controlPoint2:NSMakePoint(104, 248)];
    [body curveToPoint:NSMakePoint(205, 108)
         controlPoint1:NSMakePoint(134, 134)
         controlPoint2:NSMakePoint(156, 108)];
    [body closePath];

    NSGradient *grad = [[NSGradient alloc] initWithStartingColor:tester_hex(0x182744, 1.0)
                                                     endingColor:tester_hex(0x0d1629, 1.0)];
    [grad drawInBezierPath:body angle:90.0];

    [tester_hex(0x354f7c, 1.0) setStroke];
    body.lineWidth = 2.0;
    [body stroke];
}

- (void)drawStickAt:(NSPoint)center
             radius:(CGFloat)radius
                  x:(double)x
                  y:(double)y
            clicked:(BOOL)clicked
             tested:(BOOL)isTested
              trail:(NSPoint *)trail
         trailCount:(int)trailCount
              label:(NSString *)label {
    NSRect wellRect = NSMakeRect(center.x - radius, center.y - radius, radius * 2, radius * 2);
    NSBezierPath *well = [NSBezierPath bezierPathWithOvalInRect:wellRect];
    [tester_hex(0x091121, 1.0) setFill];
    [well fill];

    BOOL painted = self.keepPainted && isTested;
    NSColor *ringColor = clicked ? tester_hex(0x38bdf8, 1.0)
                                 : (painted ? tester_hex(0x34d399, 0.85) : tester_hex(0x36507d, 1.0));
    [ringColor setStroke];
    well.lineWidth = clicked ? 2.5 : 1.5;
    [well stroke];

    /* Deadzone guide circle (15%) */
    CGFloat dzR = radius * 0.15;
    NSBezierPath *dz = [NSBezierPath bezierPathWithOvalInRect:
                        NSMakeRect(center.x - dzR, center.y - dzR, dzR * 2, dzR * 2)];
    [tester_hex(0x94a3b8, 0.25) setStroke];
    dz.lineWidth = 1.0;
    [dz stroke];

    /* Crosshair */
    NSBezierPath *cross = [NSBezierPath bezierPath];
    [cross moveToPoint:NSMakePoint(center.x - radius + 6, center.y)];
    [cross lineToPoint:NSMakePoint(center.x + radius - 6, center.y)];
    [cross moveToPoint:NSMakePoint(center.x, center.y - radius + 6)];
    [cross lineToPoint:NSMakePoint(center.x, center.y + radius - 6)];
    [tester_hex(0x94a3b8, 0.22) setStroke];
    cross.lineWidth = 1.0;
    [cross stroke];

    /* Painted stick travel trail */
    if (self.keepPainted && trailCount > 0) {
        CGFloat travelR = radius - 8.0;
        [tester_hex(0x34d399, 0.48) setFill];
        for (int i = 0; i < trailCount; i++) {
            CGFloat tx = center.x + trail[i].x * travelR;
            CGFloat ty = center.y + trail[i].y * travelR;
            NSBezierPath *dot = [NSBezierPath bezierPathWithOvalInRect:
                                 NSMakeRect(tx - 2.3, ty - 2.3, 4.6, 4.6)];
            [dot fill];
        }
    }

    /* Live vector & thumb cap */
    CGFloat travelR = radius - 10.0;
    CGFloat px = center.x + fmax(-1.0, fmin(1.0, x)) * travelR;
    CGFloat py = center.y + fmax(-1.0, fmin(1.0, y)) * travelR;

    NSBezierPath *vec = [NSBezierPath bezierPath];
    [vec moveToPoint:center];
    [vec lineToPoint:NSMakePoint(px, py)];
    [tester_hex(0x38bdf8, 0.75) setStroke];
    vec.lineWidth = 2.0;
    [vec stroke];

    CGFloat capR = clicked ? 14.5 : 13.0;
    NSRect capRect = NSMakeRect(px - capR, py - capR, capR * 2, capR * 2);
    NSBezierPath *cap = [NSBezierPath bezierPathWithOvalInRect:capRect];
    [(clicked ? tester_hex(0x38bdf8, 1.0) : tester_hex(0x1f3356, 1.0)) setFill];
    [cap fill];
    [(clicked ? tester_hex(0xffffff, 1.0) : tester_hex(0x7dd3fc, 0.9)) setStroke];
    cap.lineWidth = 1.6;
    [cap stroke];

    [self drawCenteredText:label
                      rect:capRect
                      font:[NSFont systemFontOfSize:9.5 weight:NSFontWeightBold]
                     color:(clicked ? tester_hex(0x04121d, 1.0) : tester_hex(0xe2e8f0, 1.0))];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;

    /* Background */
    [tester_hex(0x070c18, 1.0) setFill];
    [[NSBezierPath bezierPathWithRect:self.bounds] fill];

    BOOL isEs = self.isSpanish;
    int paintedCount = [self paintedButtonCount];

    /* Top status strip */
    NSString *connText = _state.connected
        ? [NSString stringWithFormat:@"%s (0x%04x:0x%04x)",
           _state.device_name[0] ? _state.device_name : "PowerA Controller",
           _state.vid, _state.pid]
        : tester_loc(isEs, @"Waiting for controller...", @"Esperando control...");
    [self drawPillBadge:connText
                   rect:NSMakeRect(20, 12, 316, 24)
                     bg:(_state.connected ? tester_hex(0x0f2f22, 1.0) : tester_hex(0x1e293b, 1.0))
                 border:(_state.connected ? tester_hex(0x1d6f49, 1.0) : tester_hex(0x475569, 1.0))
                     fg:(_state.connected ? tester_hex(0x4ade80, 1.0) : tester_hex(0xcbd5e1, 1.0))];

    NSString *pauseText = tester_loc(isEs,
                                     @"Mouse/keyboard paused while testing",
                                     @"Ratón/teclado pausado durante la prueba");
    [self drawPillBadge:pauseText
                   rect:NSMakeRect(346, 12, 244, 24)
                     bg:tester_hex(0x32240d, 1.0)
                 border:tester_hex(0x876015, 1.0)
                     fg:tester_hex(0xfbbf24, 1.0)];

    BOOL allPainted = (paintedCount == TESTER_BTN_COUNT);
    NSString *countText = [NSString stringWithFormat:
                           tester_loc(isEs, @"Painted: %d / %d", @"Pintados: %d / %d"),
                           paintedCount, TESTER_BTN_COUNT];
    [self drawPillBadge:countText
                   rect:NSMakeRect(600, 12, 140, 24)
                     bg:(allPainted ? tester_hex(0x0f2f22, 1.0) : tester_hex(0x16243f, 1.0))
                 border:(allPainted ? tester_hex(0x34d399, 1.0) : tester_hex(0x3b5685, 1.0))
                     fg:(allPainted ? tester_hex(0x4ade80, 1.0) : tester_hex(0x7dd3fc, 1.0))];

    /* Triggers & Bumpers */
    [self drawTrigger:NSMakeRect(118, 50, 138, 24)
                label:@"LT"
                value:_state.buttons[6]
                 peak:_ltPeak
               tested:_tested[6]];
    [self drawTrigger:NSMakeRect(504, 50, 138, 24)
                label:@"RT"
                value:_state.buttons[7]
                 peak:_rtPeak
               tested:_tested[7]];

    NSFont *btnFont = [NSFont systemFontOfSize:11.5 weight:NSFontWeightBold];
    [self drawRoundedButton:NSMakeRect(128, 81, 118, 22)
                     radius:7
                      label:@"LB"
                    pressed:_state.buttons[4] > 0.5
                     tested:_tested[4]
                       font:btnFont];
    [self drawRoundedButton:NSMakeRect(514, 81, 118, 22)
                     radius:7
                      label:@"RB"
                    pressed:_state.buttons[5] > 0.5
                     tested:_tested[5]
                       font:btnFont];

    /* Xbox body silhouette */
    [self drawControllerBody];

    /* Sticks */
    [self drawStickAt:NSMakePoint(214, 200)
               radius:42
                    x:_state.axes[0]
                    y:_state.axes[1]
              clicked:_state.buttons[10] > 0.5
               tested:_tested[10]
                trail:_lsTrail
           trailCount:_lsTrailCount
                label:@"LS"];

    [self drawStickAt:NSMakePoint(482, 286)
               radius:42
                    x:_state.axes[2]
                    y:_state.axes[3]
              clicked:_state.buttons[11] > 0.5
               tested:_tested[11]
                trail:_rsTrail
           trailCount:_rsTrailCount
                label:@"RS"];

    /* D-Pad */
    NSPoint dpadC = NSMakePoint(278, 286);
    NSBezierPath *dish = [NSBezierPath bezierPathWithOvalInRect:
                          NSMakeRect(dpadC.x - 42, dpadC.y - 42, 84, 84)];
    [tester_hex(0x0a1222, 1.0) setFill];
    [dish fill];
    [tester_hex(0x2a4066, 1.0) setStroke];
    dish.lineWidth = 1.4;
    [dish stroke];

    NSFont *dpFont = [NSFont systemFontOfSize:11.0 weight:NSFontWeightBold];
    [self drawRoundedButton:NSMakeRect(dpadC.x - 13, dpadC.y - 36, 26, 26)
                     radius:5 label:@"▲" pressed:_state.buttons[12] > 0.5 tested:_tested[12] font:dpFont];
    [self drawRoundedButton:NSMakeRect(dpadC.x - 13, dpadC.y + 10, 26, 26)
                     radius:5 label:@"▼" pressed:_state.buttons[13] > 0.5 tested:_tested[13] font:dpFont];
    [self drawRoundedButton:NSMakeRect(dpadC.x - 36, dpadC.y - 13, 26, 26)
                     radius:5 label:@"◀" pressed:_state.buttons[14] > 0.5 tested:_tested[14] font:dpFont];
    [self drawRoundedButton:NSMakeRect(dpadC.x + 10, dpadC.y - 13, 26, 26)
                     radius:5 label:@"▶" pressed:_state.buttons[15] > 0.5 tested:_tested[15] font:dpFont];

    /* Center buttons */
    [self drawCircleButton:NSMakePoint(380, 166)
                    radius:20
                     label:@"X"
                   pressed:_state.buttons[16] > 0.5
                    tested:_tested[16]
                 baseColor:0x38bdf8
                pressedInk:0x04121d
                      font:[NSFont systemFontOfSize:14.0 weight:NSFontWeightBlack]];

    NSFont *smFont = [NSFont systemFontOfSize:9.0 weight:NSFontWeightBold];
    [self drawCircleButton:NSMakePoint(332, 212)
                    radius:14
                     label:@"VW"
                   pressed:_state.buttons[8] > 0.5
                    tested:_tested[8]
                 baseColor:0x38bdf8
                pressedInk:0x04121d
                      font:smFont];
    [self drawCircleButton:NSMakePoint(428, 212)
                    radius:14
                     label:@"MN"
                   pressed:_state.buttons[9] > 0.5
                    tested:_tested[9]
                 baseColor:0x38bdf8
                pressedInk:0x04121d
                      font:smFont];
    [self drawRoundedButton:NSMakeRect(356, 232, 48, 20)
                     radius:10
                      label:@"Share"
                    pressed:_state.buttons[17] > 0.5
                     tested:_tested[17]
                       font:smFont];

    /* Face buttons (A/B/X/Y) */
    NSFont *faceFont = [NSFont systemFontOfSize:14.0 weight:NSFontWeightBlack];
    NSPoint faceC = NSMakePoint(546, 200);
    [self drawCircleButton:NSMakePoint(faceC.x, faceC.y - 34)
                    radius:18 label:@"Y" pressed:_state.buttons[3] > 0.5 tested:_tested[3]
                 baseColor:0xeab308 pressedInk:0x1f1600 font:faceFont];
    [self drawCircleButton:NSMakePoint(faceC.x - 34, faceC.y)
                    radius:18 label:@"X" pressed:_state.buttons[2] > 0.5 tested:_tested[2]
                 baseColor:0x3b82f6 pressedInk:0xffffff font:faceFont];
    [self drawCircleButton:NSMakePoint(faceC.x + 34, faceC.y)
                    radius:18 label:@"B" pressed:_state.buttons[1] > 0.5 tested:_tested[1]
                 baseColor:0xef4444 pressedInk:0xffffff font:faceFont];
    [self drawCircleButton:NSMakePoint(faceC.x, faceC.y + 34)
                    radius:18 label:@"A" pressed:_state.buttons[0] > 0.5 tested:_tested[0]
                 baseColor:0x22c55e pressedInk:0x052210 font:faceFont];

    /* Bottom telemetry bar */
    NSRect barRect = NSMakeRect(20, 412, TESTER_CANVAS_W - 40, 26);
    NSBezierPath *barPath = [NSBezierPath bezierPathWithRoundedRect:barRect xRadius:6 yRadius:6];
    [tester_hex(0x0b1324, 1.0) setFill];
    [barPath fill];
    [tester_hex(0x243554, 1.0) setStroke];
    barPath.lineWidth = 1.0;
    [barPath stroke];

    NSMutableArray<NSString *> *held = [NSMutableArray array];
    for (int i = 0; i < TESTER_BTN_COUNT; i++) {
        double thr = (i == 6 || i == 7) ? 0.05 : 0.5;
        if (_state.buttons[i] > thr) {
            [held addObject:[NSString stringWithUTF8String:k_tester_btn_names[i]]];
        }
    }
    NSString *heldStr = held.count > 0
        ? [held componentsJoinedByString:@" "]
        : tester_loc(isEs, @"None", @"Ninguno");

    NSString *telemetry = [NSString stringWithFormat:
                           @"LS %+.2f,%+.2f   RS %+.2f,%+.2f   LT %d%%   RT %d%%   |   %@",
                           _state.axes[0], _state.axes[1],
                           _state.axes[2], _state.axes[3],
                           (int)llround(_state.buttons[6] * 100.0),
                           (int)llround(_state.buttons[7] * 100.0),
                           heldStr];
    [self drawCenteredText:telemetry
                      rect:barRect
                      font:[NSFont monospacedDigitSystemFontOfSize:11.0 weight:NSFontWeightMedium]
                     color:tester_hex(0x9fb3cf, 1.0)];
}

@end

@interface PowerATesterWindowController ()
@property (nonatomic, copy) PowerATesterStateReader stateReader;
@property (nonatomic, copy) PowerATesterRumbleSender rumbleSender;
@property (nonatomic, copy) PowerATesterVisibilityCallback onVisibilityChange;
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) PowerAControllerCanvasView *canvasView;
@property (nonatomic, strong) NSButton *keepPaintedBtn;
@property (nonatomic, strong) NSButton *resetBtn;
@property (nonatomic, strong) NSButton *rumbleBtn;
@property (nonatomic, strong) NSTextField *hintLabel;
@property (nonatomic, strong) NSTimer *pollTimer;
@property (nonatomic, assign) BOOL isSpanish;
@end

@implementation PowerATesterWindowController

- (instancetype)initWithStateReader:(PowerATesterStateReader)reader
                       rumbleSender:(PowerATesterRumbleSender)rumble
                 onVisibilityChange:(PowerATesterVisibilityCallback)onVis {
    self = [super init];
    if (self) {
        _stateReader = [reader copy];
        _rumbleSender = [rumble copy];
        _onVisibilityChange = [onVis copy];
    }
    return self;
}

- (BOOL)isVisible {
    return self.window != nil && self.window.isVisible;
}

- (void)applyLocalizedText {
    if (!self.window) return;
    self.window.title = tester_loc(self.isSpanish,
                                   @"PowerA MacAdapter — Controller Tester",
                                   @"PowerA MacAdapter — Probador visual del control");
    self.keepPaintedBtn.title = tester_loc(self.isSpanish,
                                           @"Keep painted",
                                           @"Mantener pintados");
    self.resetBtn.title = tester_loc(self.isSpanish, @"Reset", @"Reiniciar");
    self.rumbleBtn.title = tester_loc(self.isSpanish, @"Test Rumble", @"Probar vibración");
    self.hintLabel.stringValue = tester_loc(self.isSpanish,
                                            @"Close window to resume mouse/keyboard",
                                            @"Cierra la ventana para retomar ratón/teclado");
    self.canvasView.isSpanish = self.isSpanish;
    [self.canvasView setNeedsDisplay:YES];
}

- (void)buildWindowIfNeeded {
    if (self.window) return;

    NSRect frame = NSMakeRect(0, 0, TESTER_CANVAS_W, TESTER_CANVAS_H + TESTER_TOOLBAR_H);
    NSWindowStyleMask style = NSWindowStyleMaskTitled |
                              NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable;
    NSWindow *win = [[NSWindow alloc] initWithContentRect:frame
                                                styleMask:style
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    win.delegate = self;
    win.releasedWhenClosed = NO;
    win.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    win.backgroundColor = tester_hex(0x0b1324, 1.0);
    [win center];

    NSView *content = win.contentView;

    PowerAControllerCanvasView *canvas = [[PowerAControllerCanvasView alloc]
                                          initWithFrame:NSMakeRect(0, TESTER_TOOLBAR_H, TESTER_CANVAS_W, TESTER_CANVAS_H)];
    [content addSubview:canvas];

    NSButton *keepCheck = [NSButton checkboxWithTitle:@""
                                               target:self
                                               action:@selector(toggleKeepPainted:)];
    keepCheck.frame = NSMakeRect(20, 16, 170, 24);
    keepCheck.state = NSControlStateValueOn;
    [content addSubview:keepCheck];

    NSButton *resetBtn = [NSButton buttonWithTitle:@""
                                            target:self
                                            action:@selector(handleReset:)];
    resetBtn.frame = NSMakeRect(194, 12, 108, 32);
    [content addSubview:resetBtn];

    NSButton *rumbleBtn = [NSButton buttonWithTitle:@""
                                             target:self
                                             action:@selector(handleRumble:)];
    rumbleBtn.frame = NSMakeRect(310, 12, 148, 32);
    [content addSubview:rumbleBtn];

    NSTextField *hint = [NSTextField labelWithString:@""];
    hint.frame = NSMakeRect(466, 19, 274, 18);
    hint.alignment = NSTextAlignmentRight;
    hint.font = [NSFont systemFontOfSize:11.0];
    hint.textColor = tester_hex(0x94a3b8, 1.0);
    [content addSubview:hint];

    self.window = win;
    self.canvasView = canvas;
    self.keepPaintedBtn = keepCheck;
    self.resetBtn = resetBtn;
    self.rumbleBtn = rumbleBtn;
    self.hintLabel = hint;

    [self applyLocalizedText];
}

- (void)pollTick:(NSTimer *)timer {
    (void)timer;
    if (!self.stateReader) return;
    gip_gamepad_state_t snap;
    memset(&snap, 0, sizeof(snap));
    self.stateReader(&snap);
    [self.canvasView updateState:&snap];
}

- (void)showWithSpanish:(BOOL)isEs {
    self.isSpanish = isEs;
    [self buildWindowIfNeeded];
    [self applyLocalizedText];

    [NSApp activateIgnoringOtherApps:YES];
    [self.window makeKeyAndOrderFront:nil];

    if (self.onVisibilityChange) {
        self.onVisibilityChange(YES);
    }

    if (!self.pollTimer) {
        self.pollTimer = [NSTimer scheduledTimerWithTimeInterval:(1.0 / 60.0)
                                                        target:self
                                                      selector:@selector(pollTick:)
                                                      userInfo:nil
                                                       repeats:YES];
    }
    [self pollTick:nil];
}

- (void)updateLanguage:(BOOL)isEs {
    self.isSpanish = isEs;
    [self applyLocalizedText];
}

- (void)closeIfOpen {
    if (self.pollTimer) {
        [self.pollTimer invalidate];
        self.pollTimer = nil;
    }
    if (self.window && self.window.isVisible) {
        [self.window close];
    }
}

- (void)toggleKeepPainted:(id)sender {
    (void)sender;
    self.canvasView.keepPainted = (self.keepPaintedBtn.state == NSControlStateValueOn);
    [self.canvasView setNeedsDisplay:YES];
}

- (void)handleReset:(id)sender {
    (void)sender;
    [self.canvasView resetPainted];
}

- (void)handleRumble:(id)sender {
    (void)sender;
    if (self.rumbleSender) {
        self.rumbleSender(60, 40, 25);
    }
}

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    if (self.pollTimer) {
        [self.pollTimer invalidate];
        self.pollTimer = nil;
    }
    if (self.onVisibilityChange) {
        self.onVisibilityChange(NO);
    }
}

@end
