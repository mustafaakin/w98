// In-game overlay menu for the Mac host. Included by host.mm, whose state and actions it drives.
// Opened with Cmd+. , View+Menu (or Home) on a gamepad, or the button that appears in the top right corner.

enum OvRow { OvResume, OvQuit, OvFull, OvShot, OvUp, OvGrab, OvCount };
enum OvNav { NavUp, NavDown, NavLeft, NavRight, NavOk, NavBack };

static struct {
    NSView *view, *corner;
    bool open = false, confirm = false, pad_nav = false;
    int focus = 0, hover = -1;
    bool shot_done = false;
    bool corner_on = false, corner_hot = false;
    double corner_until = 0;
    u32 pad_last = 0;
    bool home_last = false, swallow = false, pad_seen = false;
    double start_at = 0;
    u32 fake = 0; bool faking = false;
} OV;

static NSString* const kOvKey = @"⌘.";
static const CGFloat kOvW = 380, kOvH = 452;

static NSColor* ov_rgb(int h, CGFloat a = 1) { return [NSColor colorWithSRGBRed:(h >> 16 & 255) / 255.0 green:(h >> 8 & 255) / 255.0 blue:(h & 255) / 255.0 alpha:a]; }
static void ov_fill(NSRect r, CGFloat rad, NSColor* c) { [c setFill]; [[NSBezierPath bezierPathWithRoundedRect:r xRadius:rad yRadius:rad] fill]; }
static void ov_stroke(NSRect r, CGFloat rad, NSColor* c, CGFloat w) {
    NSBezierPath* p = [NSBezierPath bezierPathWithRoundedRect:r xRadius:rad yRadius:rad];
    p.lineWidth = w; [c setStroke]; [p stroke];
}
static NSDictionary* ov_attrs(CGFloat size, NSFontWeight w, NSColor* c, NSTextAlignment al = NSTextAlignmentLeft) {
    NSMutableParagraphStyle* p = [NSMutableParagraphStyle new];
    p.alignment = al; p.lineBreakMode = NSLineBreakByTruncatingTail;
    return @{NSFontAttributeName: [NSFont systemFontOfSize:size weight:w], NSForegroundColorAttributeName: c, NSParagraphStyleAttributeName: p};
}
static void ov_text(NSString* s, NSRect r, NSDictionary* a) {
    CGFloat h = ceil([s sizeWithAttributes:a].height);
    [s drawWithRect:NSMakeRect(r.origin.x, round(NSMidY(r) - h / 2), r.size.width, h) options:NSStringDrawingUsesLineFragmentOrigin attributes:a];
}
static void ov_icon(NSString* name, NSRect r, CGFloat size, NSColor* c) {
    NSImage* im = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    im = [im imageWithSymbolConfiguration:[[NSImageSymbolConfiguration configurationWithPointSize:size weight:NSFontWeightSemibold]
                                              configurationByApplyingConfiguration:[NSImageSymbolConfiguration configurationWithPaletteColors:@[c]]]];
    NSSize s = im.size;
    [im drawInRect:NSMakeRect(round(NSMidX(r) - s.width / 2), round(NSMidY(r) - s.height / 2), s.width, s.height)
          fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
}

static NSString* ov_quit_label() { return getenv("W98_LAUNCHER") ? @"Quit to Library" : @"Quit Game"; }
static CGFloat ov_height() { return OV.confirm ? 170 : kOvH; }
// The card is laid out in fixed units and shrunk to fit small windows.
static CGFloat ov_scale() { NSSize b = H.box.bounds.size; return std::min<CGFloat>(std::clamp<CGFloat>(b.height / 900, 1, 1.5), std::min((b.width - 16) / kOvW, (b.height - 16) / kOvH)); }
static NSPoint ov_origin() {
    NSSize b = H.box.bounds.size; CGFloat k = ov_scale();
    return NSMakePoint(round((b.width - kOvW * k) / 2), round((b.height - ov_height() * k) / 2));
}
static NSRect ov_row(int i) {
    if (OV.confirm) return NSMakeRect(i ? 196 : 20, 106, 164, 44);
    if (i < 2) return NSMakeRect(20, 78 + i * 58, kOvW - 40, 50);
    return NSMakeRect(20, 206 + (i - 2) * 50, kOvW - 40, 44);
}
static int ov_count() { return OV.confirm ? 2 : OvCount; }
static NSPoint ov_local(NSEvent* e) {
    NSPoint p = [OV.view convertPoint:e.locationInWindow fromView:nil], o = ov_origin();
    CGFloat k = ov_scale();
    return NSMakePoint((p.x - o.x) / k, (p.y - o.y) / k);
}
static int ov_hit(NSPoint p) {
    for (int i = 0; i < ov_count(); i++) if (NSPointInRect(p, ov_row(i))) return i;
    return -1;
}
static void ov_redraw() { OV.view.needsDisplay = YES; [OV.view displayIfNeeded]; }

@interface HGOverlay : NSView
@end
@implementation HGOverlay
- (BOOL)isFlipped { return YES; }
- (NSView*)hitTest:(NSPoint)p { return nil; }  // input is routed in handle()
- (void)drawRect:(NSRect)dirty {
    [ov_rgb(0, 0.55) setFill]; NSRectFillUsingOperation(self.bounds, NSCompositingOperationSourceOver);
    NSPoint o = ov_origin(); CGFloat k = ov_scale();
    NSAffineTransform* t = [NSAffineTransform transform];
    [t translateXBy:o.x yBy:o.y]; [t scaleBy:k]; [t concat];
    NSRect card = NSMakeRect(0, 0, kOvW, ov_height());
    ov_fill(card, 20, ov_rgb(0x1c1f26, 0.97));
    ov_stroke(NSInsetRect(card, 0.5, 0.5), 20, ov_rgb(0xffffff, 0.14), 1);
    NSColor *white = ov_rgb(0xf2f3f5), *dim = ov_rgb(0x9aa0ab), *accent = ov_rgb(0x3d8bff), *red = ov_rgb(0xdb3838);
    auto ring = [&](int i, NSRect r) { if (OV.focus == i) ov_stroke(NSInsetRect(r, -3.5, -3.5), 14, NSColor.whiteColor, 2.5); };
    if (OV.confirm) {
        ov_text(getenv("W98_LAUNCHER") ? @"Quit to the library?" : @"Quit the game?", NSMakeRect(20, 22, kOvW - 40, 28), ov_attrs(19, NSFontWeightBold, white, NSTextAlignmentCenter));
        ov_text(@"Progress you haven't saved will be lost.", NSMakeRect(20, 56, kOvW - 40, 22), ov_attrs(14, NSFontWeightRegular, dim, NSTextAlignmentCenter));
        for (int i = 0; i < 2; i++) {
            NSRect r = ov_row(i);
            ov_fill(r, 11, i ? red : ov_rgb(0xffffff, OV.hover == i ? 0.18 : 0.1));
            if (i && OV.hover == i) ov_fill(r, 11, ov_rgb(0xffffff, 0.1));
            ov_text(i ? @"Quit" : @"Cancel", r, ov_attrs(15, NSFontWeightSemibold, NSColor.whiteColor, NSTextAlignmentCenter));
            ring(i, r);
        }
        return;
    }
    ov_text(@"PAUSED", NSMakeRect(20, 18, kOvW - 40, 16), ov_attrs(11, NSFontWeightBold, accent, NSTextAlignmentCenter));
    ov_text(H.title, NSMakeRect(24, 36, kOvW - 48, 28), ov_attrs(19, NSFontWeightBold, white, NSTextAlignmentCenter));
    struct R { NSString *icon, *title, *value, *key; };
    R rows[OvCount] = {
        {@"play.fill", @"Resume", @"", @"esc"},
        {@"house.fill", ov_quit_label(), @"", @"⌘Q"},
        {is_fs() ? @"arrow.down.right.and.arrow.up.left" : @"arrow.up.left.and.arrow.down.right", @"Full Screen", is_fs() ? @"On" : @"Off", @"⌘F"},
        {@"camera.fill", @"Screenshot", OV.shot_done ? @"Saved" : @"", @"⌘S"},
        {@"sparkles", @"Upscaler", [NSString stringWithFormat:@"‹  %@  ›", up_label(upscale_mode())], @"⌘U"},
        {@"computermouse.fill", @"Mouse Capture", wants_grab() ? @"On" : @"Off", @"⌘G"},
    };
    for (int i = 0; i < OvCount; i++) {
        NSRect r = ov_row(i);
        bool big = i < 2, hot = OV.hover == i;
        ov_fill(r, 11, i == OvResume ? accent : i == OvQuit ? red : ov_rgb(0xffffff, hot ? 0.14 : 0.07));
        if (big && hot) ov_fill(r, 11, ov_rgb(0xffffff, 0.12));
        ov_icon(rows[i].icon, NSMakeRect(r.origin.x + 12, r.origin.y, 26, r.size.height), big ? 16 : 14, white);
        ov_text(rows[i].title, NSMakeRect(r.origin.x + 48, r.origin.y, 180, r.size.height), ov_attrs(big ? 16 : 14, big ? NSFontWeightSemibold : NSFontWeightMedium, white));
        CGFloat right = NSMaxX(r) - 14;
        if (!OV.pad_nav) {
            ov_text(rows[i].key, NSMakeRect(right - 30, r.origin.y, 30, r.size.height), ov_attrs(12, NSFontWeightMedium, big ? ov_rgb(0xffffff, 0.7) : ov_rgb(0x6b717d), NSTextAlignmentRight));
            right -= 40;
        }
        bool on = [rows[i].value isEqualToString:@"On"] || [rows[i].value isEqualToString:@"Saved"] || i == OvUp;
        ov_text(rows[i].value, NSMakeRect(right - 110, r.origin.y, 110, r.size.height), ov_attrs(13, NSFontWeightSemibold, on ? ov_rgb(0x7fb3ff) : dim, NSTextAlignmentRight));
        ring(i, r);
    }
    NSString* foot = OV.pad_nav ? @"A Select   ·   B Back   ·   View + Menu opens this menu"
                                : [NSString stringWithFormat:@"↑↓ Move   ·   ↩ Select   ·   %@ opens this menu", kOvKey];
    ov_text(foot, NSMakeRect(10, kOvH - 38, kOvW - 20, 20), ov_attrs(12, NSFontWeightRegular, dim, NSTextAlignmentCenter));
}
@end

@interface HGCorner : NSView
@end
@implementation HGCorner
- (BOOL)isFlipped { return YES; }
- (NSView*)hitTest:(NSPoint)p { return nil; }
- (void)drawRect:(NSRect)dirty {
    NSRect r = NSInsetRect(self.bounds, 1, 1);
    ov_fill(r, r.size.height / 2, OV.corner_hot ? ov_rgb(0x3d8bff, 0.97) : ov_rgb(0x1c1f26, 0.88));
    ov_stroke(r, r.size.height / 2, ov_rgb(0xffffff, 0.5), 1.5);
    ov_icon(@"house.fill", NSMakeRect(10, 0, 22, r.size.height + 2), 14, NSColor.whiteColor);
    ov_text(@"Menu", NSMakeRect(36, 0, 50, r.size.height + 2), ov_attrs(13, NSFontWeightSemibold, NSColor.whiteColor));
    ov_text(kOvKey, NSMakeRect(80, 0, 26, r.size.height + 2), ov_attrs(12, NSFontWeightMedium, ov_rgb(0xffffff, 0.7)));
}
@end

static NSRect ov_corner_rect() {
    NSSize b = H.box.bounds.size;
    return NSMakeRect(b.width - 114 - 14, b.height - 34 - (is_fs() ? 40 : 14), 114, 34);  // clear of the menu bar in full screen
}
static void ov_layout() {
    if (!OV.view) return;
    OV.view.frame = H.box.bounds;
    OV.corner.frame = ov_corner_rect();
    OV.view.needsDisplay = YES;
}
static void ov_install() {
    OV.corner = [[HGCorner alloc] initWithFrame:ov_corner_rect()];
    OV.corner.wantsLayer = YES; OV.corner.hidden = YES; OV.corner.layer.zPosition = 20;
    [H.box addSubview:OV.corner];
    OV.view = [[HGOverlay alloc] initWithFrame:H.box.bounds];
    OV.view.wantsLayer = YES; OV.view.hidden = YES; OV.view.layer.zPosition = 30;
    [H.box addSubview:OV.view];
}

static void ov_corner(bool on, bool hot = false) {
    if (on == OV.corner_on && hot == OV.corner_hot) return;
    bool was = OV.corner_hot;
    OV.corner_on = on; OV.corner_hot = hot;
    OV.corner.hidden = !on;
    OV.corner.needsDisplay = YES;
    if (was != hot) update_cursor();  // games that draw their own cursor still need a pointer over the button
}
static bool ov_wants_cursor() { return OV.open || OV.corner_hot; }
static bool ov_is_open() { return OV.open; }

static void ov_open(bool pad = false) {
    if (OV.open || !OV.view) return;
    OV.open = true; OV.confirm = false; OV.focus = 0; OV.hover = -1; OV.pad_nav = pad; OV.shot_done = false;
    ov_corner(false);
    if (!H.paused && !H.pause_pending) toggle_pause();
    ov_layout();
    OV.view.hidden = NO;
    ov_redraw();
    update_cursor();
    logf("host: menu opened");
}
static void ov_close() {
    if (!OV.open) return;
    OV.open = false; OV.swallow = true;
    OV.view.hidden = YES;
    if (H.paused || H.pause_pending) toggle_pause();
    update_cursor();
    logf("host: menu closed");
}
static void ov_toggle(bool pad) { OV.open ? ov_close() : ov_open(pad); }

static void ov_grab() {
    bool on = !wants_grab();
    H.grab = H.GrabAuto;
    if (wants_grab() != on) H.grab = on ? H.GrabOn : H.GrabOff;
}
static void ov_shot() {
    if (!core_has_frame()) { show_hud(@"No frame to capture yet"); return; }
    w98_screenshot();
    OV.shot_done = true;
}
static void ov_upscale(int d) {
    int i = 0;
    while (i < 3 && upscale_mode() != kUp[i].id) i++;
    i = (i + d + 4) % 4;
    if (i == 3 && !ai_available()) i = (i + d + 4) % 4;
    choose_upscale(i);
}

static void ov_act(int i, int d = 1) {
    if (OV.confirm) {
        if (i == 1) { push_simple(HostEvent::Quit, true); return; }
        OV.confirm = false; OV.focus = OvQuit; OV.hover = -1;
        ov_redraw();
        return;
    }
    switch (i) {
    case OvResume: ov_close(); return;
    case OvQuit: OV.confirm = true; OV.focus = 1; OV.hover = -1; break;
    case OvFull: toggle_fs(); break;
    case OvShot: ov_shot(); break;
    case OvUp: ov_upscale(d); break;
    case OvGrab: ov_grab(); break;
    }
    ov_redraw();
}

static void ov_nav(OvNav n) {
    int c = ov_count();
    switch (n) {
    case NavUp: OV.focus = (OV.focus + c - 1) % c; break;
    case NavDown: OV.focus = (OV.focus + 1) % c; break;
    case NavLeft: case NavRight:
        if (OV.confirm) OV.focus = n == NavRight;
        else if (OV.focus == OvUp) ov_act(OvUp, n == NavLeft ? -1 : 1);
        break;
    case NavOk: ov_act(OV.focus); return;
    case NavBack: if (OV.confirm) ov_act(0); else ov_close(); return;
    }
    ov_redraw();
}

// Returns 1 if consumed, 0 to pass to AppKit, -1 to let handle() process the event.
static int ov_event(NSEvent* e) {
    if (!OV.view) return -1;
    NSEventType t = e.type;
    if (t == NSEventTypeKeyDown && (e.modifierFlags & NSEventModifierFlagCommand)) {
        NSString* c = e.charactersIgnoringModifiers.lowercaseString;
        if ([c isEqualToString:@"."] || [c isEqualToString:@","]) { if (!e.isARepeat) ov_toggle(false); return 1; }
        if (!OV.open) return -1;
        if (e.isARepeat) return 1;
        if ([c isEqualToString:@"p"]) ov_close();
        else if ([c isEqualToString:@"g"]) { ov_grab(); ov_redraw(); }
        else if ([c isEqualToString:@"s"]) { ov_shot(); ov_redraw(); }
        else if ([c isEqualToString:@"u"]) { ov_upscale(1); ov_redraw(); }
        else return -1;
        return 1;
    }
    bool move = t == NSEventTypeMouseMoved || t == NSEventTypeLeftMouseDragged || t == NSEventTypeRightMouseDragged || t == NSEventTypeOtherMouseDragged;
    bool down = t == NSEventTypeLeftMouseDown || t == NSEventTypeRightMouseDown || t == NSEventTypeOtherMouseDown;
    bool up = t == NSEventTypeLeftMouseUp || t == NSEventTypeRightMouseUp || t == NSEventTypeOtherMouseUp;
    if (OV.open) {
        if (t == NSEventTypeKeyDown) {
            OV.pad_nav = false;
            switch (e.keyCode) {
            case 126: ov_nav(NavUp); break;
            case 125: case 48: ov_nav(NavDown); break;
            case 123: ov_nav(NavLeft); break;
            case 124: ov_nav(NavRight); break;
            case 36: case 76: case 49: if (!e.isARepeat) ov_nav(NavOk); break;
            case 53: if (!e.isARepeat) ov_nav(NavBack); break;
            }
            return 1;
        }
        if (t == NSEventTypeKeyUp || t == NSEventTypeScrollWheel) return 1;
        if (t == NSEventTypeFlagsChanged) return 0;
        if (!(move || down || up)) return -1;
        if (e.window != H.win) return 0;
        NSPoint p = ov_local(e);
        int i = ov_hit(p);
        if (move && i != OV.hover) { OV.hover = i; if (i >= 0) OV.focus = i; OV.pad_nav = false; ov_redraw(); }
        if (t == NSEventTypeLeftMouseDown) {
            if (i >= 0) {
                NSRect r = ov_row(i);
                ov_act(i, !OV.confirm && i == OvUp && p.x > NSMaxX(r) - 170 && p.x < NSMaxX(r) - 120 ? -1 : 1);
            } else if (!NSPointInRect(p, NSMakeRect(0, 0, kOvW, ov_height())) &&
                       NSPointInRect([OV.view convertPoint:e.locationInWindow fromView:nil], OV.view.bounds)) ov_close();
            else return 0;
            return 1;
        }
        return move ? 0 : 1;
    }
    if (H.captured || e.window != H.win) return -1;
    if (move && !(H.buttons[0] || H.buttons[1] || H.buttons[2])) {
        NSPoint p = [H.box convertPoint:e.locationInWindow fromView:nil];
        NSRect r = ov_corner_rect();
        bool hot = NSPointInRect(p, NSInsetRect(r, -4, -4)), near = NSPointInRect(p, NSInsetRect(r, -90, -70));
        if (near) { OV.corner_until = secs() + 1.5; ov_corner(true, hot); }
        else if (OV.corner_hot) ov_corner(true, false);
        if (hot) return 0;
    }
    if (down && OV.corner_on && NSPointInRect([H.box convertPoint:e.locationInWindow fromView:nil], NSInsetRect(ov_corner_rect(), -4, -4))) {
        if (t == NSEventTypeLeftMouseDown) ov_open();
        return 1;
    }
    return -1;
}

static GCExtendedGamepad* ov_gamepad() {
    GCExtendedGamepad* g = GCController.current.extendedGamepad;
    if (!g) for (GCController* c in GCController.controllers) if ((g = c.extendedGamepad)) break;
    return g;
}

// Polled from host_poll, since the runtime stops reading the pad while paused.
static void ov_tick(double now) {
    if (!OV.view) return;
    if (OV.corner_on) {
        if (H.captured || (!OV.corner_hot && now > OV.corner_until)) ov_corner(false);
        else if (OV.corner_hot && !H.testing && now > OV.corner_until) {
            NSPoint p = [H.box convertPoint:[H.win convertPointFromScreen:NSEvent.mouseLocation] fromView:nil];
            if (!NSPointInRect(p, NSInsetRect(ov_corner_rect(), -4, -4))) ov_corner(false);
        }
    }
    GCExtendedGamepad* g = ov_gamepad();
    if (!g && !OV.faking) return;
    u32 s = OV.fake; bool home = false, has_back = true;
    if (g) {
        if (!OV.pad_seen) { OV.pad_seen = true; g.buttonHome.preferredSystemGestureState = GCSystemGestureStateDisabled; }
        GCControllerButtonInput* b[12] = {g.buttonA, g.buttonB, g.buttonX, g.buttonY, g.leftShoulder, g.rightShoulder,
                                          g.buttonOptions, g.buttonMenu, g.dpad.up, g.dpad.down, g.dpad.left, g.dpad.right};
        for (int i = 0; i < 12; i++) if (b[i].pressed) s |= 1u << i;
        float x = g.leftThumbstick.xAxis.value, y = g.leftThumbstick.yAxis.value;
        if (y > 0.6f) s |= 1 << 8; if (y < -0.6f) s |= 1 << 9; if (x < -0.6f) s |= 1 << 10; if (x > 0.6f) s |= 1 << 11;
        home = g.buttonHome.pressed; has_back = g.buttonOptions != nil;
    }
    u32 pr = s & ~OV.pad_last;
    bool home_pr = home && !OV.home_last;
    OV.pad_last = s; OV.home_last = home;
    if (!H.focused && !H.testing) return;
    bool combo = (s & 0xC0) == 0xC0 && (pr & 0xC0);
    if (!has_back && (s & 0x80)) {
        if (pr & 0x80) OV.start_at = now;
        if (OV.start_at && now - OV.start_at > 1) { combo = true; OV.start_at = 0; }
    } else OV.start_at = 0;
    if (home_pr) { ov_toggle(true); return; }
    if (!OV.open) { if (combo) ov_open(true); return; }
    if (!pr) return;
    OV.pad_nav = true;
    if (pr & (1 << 8)) ov_nav(NavUp);
    else if (pr & (1 << 9)) ov_nav(NavDown);
    else if (pr & (1 << 10)) ov_nav(NavLeft);
    else if (pr & (1 << 11)) ov_nav(NavRight);
    else if (pr & 1) ov_nav(NavOk);
    else if (pr & 0x82) ov_nav(NavBack);
}

// Keeps the buttons used to leave the menu away from the game.
static void ov_filter_pad(HostPad& p) {
    if (OV.open) { p.buttons = 0; p.x = p.y = 0; return; }
    if (OV.swallow) {
        if (p.buttons || fabsf(p.x) > 0.5f || fabsf(p.y) > 0.5f) { p.buttons = 0; p.x = p.y = 0; }
        else OV.swallow = false;
    }
}

static void ov_hint() {
    show_hud(ov_gamepad() ? @"View + Menu opens the game menu to pause or quit"
                          : [NSString stringWithFormat:@"%@ opens the game menu to pause or quit   ·   ⌘F Full Screen", kOvKey], 7);
    if (!H.captured) { OV.corner_until = secs() + 7; ov_corner(true); }
}

static void ov_test(const std::string& c) {
    auto mouse = [&](NSEventType t, NSPoint w) {
        ov_event([NSEvent mouseEventWithType:t location:w modifierFlags:0 timestamp:0 windowNumber:H.win.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1]);
    };
    NSRect r = ov_corner_rect();
    NSPoint cw = [H.box convertPoint:NSMakePoint(NSMidX(r), NSMidY(r)) toView:nil];
    if (c == "hover") mouse(NSEventTypeMouseMoved, NSMakePoint(cw.x - 70, cw.y - 30));
    else if (c == "corner") { mouse(NSEventTypeMouseMoved, cw); mouse(NSEventTypeLeftMouseDown, cw); }
    else if (c.starts_with("row ")) {
        NSRect q = ov_row(atoi(c.c_str() + 4)); NSPoint o = ov_origin(); CGFloat k = ov_scale();
        mouse(NSEventTypeLeftMouseDown, [OV.view convertPoint:NSMakePoint(o.x + NSMidX(q) * k, o.y + NSMidY(q) * k) toView:nil]);
    } else if (c.starts_with("nav ")) ov_nav(OvNav(atoi(c.c_str() + 4)));
    else if (c.starts_with("pad ")) { OV.faking = true; OV.fake = u32(strtoul(c.c_str() + 4, nullptr, 0)); ov_tick(secs()); }
    logf("test menu open=%d confirm=%d focus=%d corner=%d grab=%d fs=%d", OV.open, OV.confirm, OV.focus, OV.corner_on, wants_grab(), is_fs());
}
