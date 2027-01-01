import SwiftUI

let scaleChoices: [(Int, String)] = [(0, "Auto"), (1, "1×"), (2, "2×"), (3, "3×"), (4, "4×")]
func scaleLabel(_ s: Int) -> String { scaleChoices.first { $0.0 == s }?.1 ?? "\(s)×" }

struct Panel<C: View>: View {
    let title: String, icon: String
    @ViewBuilder var content: C
    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Label(title, systemImage: icon).font(.headline).foregroundStyle(Theme.accent)
            content
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(Device.phone ? 16 : 20)
        .background(Theme.card.opacity(0.92), in: RoundedRectangle(cornerRadius: 18, style: .continuous))
    }
}

struct DetailView: View {
    let id: String
    @Bindable var store = Store.shared
    @State private var confirmReset = false
    @State private var viewer: ShotFile?
    @State private var shots: [ShotFile] = []

    var body: some View {
        if let g = store.game(id) {
            GeometryReader { geo in
                let wide = geo.size.width > (Device.phone ? 600 : 900)
                ScrollView {
                    VStack(alignment: .leading, spacing: Device.phone ? 16 : 24) {
                        hero(g, wide: wide)
                        if wide {
                            HStack(alignment: .top, spacing: Device.phone ? 14 : 20) {
                                settings(g).frame(maxWidth: .infinity)
                                controls(g).frame(maxWidth: .infinity)
                            }
                        } else { settings(g); controls(g) }
                        if !shots.isEmpty { gallery }
                    }
                    .padding(.horizontal, Device.phone ? (wide ? 8 : 16) : 28).padding(.bottom, 32).padding(.top, 8)
                }
            }
            .background {
                ZStack {
                    Theme.bg
                    ArtView(image: Art.shot(g.id)).blur(radius: 50, opaque: true).opacity(0.35)
                    LinearGradient(colors: [.clear, Theme.bg], startPoint: .top, endPoint: .center)
                }.ignoresSafeArea()
            }
            .navigationBarTitleDisplayMode(.inline)
            .toolbarBackground(.hidden, for: .navigationBar)
            .onAppear { loadShots() }
            .onChange(of: AppModel.shared.sessions) { loadShots() }
            .fullScreenCover(item: $viewer) { ShotViewer(shot: $0) { loadShots() } }
            .confirmationDialog("Delete saved games for \(g.title)?", isPresented: $confirmReset, titleVisibility: .visible) {
                Button("Delete saves", role: .destructive) { try? FileManager.default.removeItem(at: g.files.saves) }
            } message: { Text("Save files and in-game settings for this game will be removed from this \(Device.name).") }
        }
    }

    private func loadShots() {
        let names = (try? FileManager.default.contentsOfDirectory(atPath: Paths.shots.path)) ?? []
        shots = names.filter { $0.hasPrefix(id + "-") && $0.hasSuffix(".png") }.sorted(by: >).prefix(12).map { ShotFile(url: Paths.shots.appendingPathComponent($0)) }
    }

    @ViewBuilder private func hero(_ g: Game, wide: Bool) -> some View {
        let cover = ArtView(image: Art.cover(g.id), title: g.title, fit: true)
            .frame(width: Device.phone ? (wide ? 150 : 110) : wide ? 230 : 170, height: Device.phone ? (wide ? 184 : 135) : wide ? 280 : 208)
            .clipShape(RoundedRectangle(cornerRadius: 14, style: .continuous))
            .overlay(RoundedRectangle(cornerRadius: 14, style: .continuous).stroke(.white.opacity(0.15)))
            .shadow(color: .black.opacity(0.5), radius: 20, y: 10)
        let info = VStack(alignment: .leading, spacing: Device.phone ? 8 : 12) {
            StatusBadge(status: g.status)
            Text(g.title).font(.system(size: Device.phone ? 26 : 34, weight: .bold, design: .rounded)).fixedSize(horizontal: false, vertical: true)
            HStack(spacing: Device.phone ? 10 : 14) {
                if g.info.year > 0 { Label(String(g.info.year), systemImage: "calendar") }
                if !g.gfxLabel.isEmpty { Label(g.gfxLabel, systemImage: "cube") }
                Label(g.kind.label, systemImage: g.kind.icon)
            }.font(Device.phone ? .footnote : .subheadline).foregroundStyle(.secondary).lineLimit(1).minimumScaleFactor(Device.phone ? 0.7 : 1)
            if !g.info.note.isEmpty {
                Label(g.info.note, systemImage: "info.circle").font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            if g.files.installed {
                Button { AppModel.shared.play(g) } label: {
                    Label("Play", systemImage: "play.fill").font(.title3.weight(.bold)).foregroundStyle(.black)
                        .frame(width: Device.phone ? 160 : 180, height: Device.phone ? 48 : 54).background(Theme.accent, in: Capsule())
                }.buttonStyle(.plain).hoverEffect().padding(.top, 6).accessibilityIdentifier("play")
                PackageActions(game: g)
                if let d = store[g.id].lastPlayed {
                    Text("Last played \(d.formatted(.relative(presentation: .named)))").font(.footnote).foregroundStyle(.secondary)
                }
            } else {
                VStack(alignment: .leading, spacing: 6) {
                    Label(g.files.hasExe ? "The disc image is missing" : "Not installed on this \(Device.name)", systemImage: "externaldrive.badge.xmark").font(.headline)
                    Text("Import its .w98 package to play. Saved games are kept.").font(.callout).foregroundStyle(.secondary).textSelection(.enabled)
                    ImportButton(prominent: true).padding(.top, 4)
                }
                .padding(14).background(.white.opacity(0.07), in: RoundedRectangle(cornerRadius: 12)).padding(.top, 6)
            }
        }
        HStack(alignment: .center, spacing: Device.phone ? 18 : 28) {
            cover
            info.frame(maxWidth: .infinity, alignment: .leading)
            if wide, let s = Art.image("shots", g.id) {
                Image(uiImage: s).resizable().scaledToFit().frame(maxWidth: Device.phone ? 250 : 380, maxHeight: Device.phone ? 184 : 280)
                    .clipShape(RoundedRectangle(cornerRadius: 14, style: .continuous))
                    .overlay(RoundedRectangle(cornerRadius: 14, style: .continuous).stroke(.white.opacity(0.15)))
                    .accessibilityHidden(true)
            }
        }
    }

    private func field<C: View>(_ t: String, _ help: String? = nil, @ViewBuilder _ c: () -> C) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(t).font(.subheadline.weight(.semibold))
            c()
            if let help { Text(help).font(.footnote).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true) }
        }
    }

    private func settings(_ g: Game) -> some View {
        let s = $store[g.id]
        let up = Upscaler(rawValue: store.upscale(for: g.id)) ?? .auto
        let soft = store[g.id].soft && !g.info.alt.isEmpty
        return Panel(title: "Settings", icon: "slider.horizontal.3") {
            if g.is3D && !soft {
                field("3D resolution", "Higher is sharper and uses more power. Auto matches the screen.") {
                    Picker("3D resolution", selection: Binding(get: { s.wrappedValue.scale ?? -1 }, set: { s.wrappedValue.scale = $0 < 0 ? nil : $0 })) {
                        Text("Default").tag(-1)
                        ForEach(scaleChoices, id: \.0) { Text($0.1).tag($0.0) }
                    }.pickerStyle(.segmented).accessibilityIdentifier("scale")
                }
            }
            field("Upscaler", up.help) {
                Picker("Upscaler", selection: Binding(get: { s.wrappedValue.upscale ?? "" }, set: { s.wrappedValue.upscale = $0.isEmpty ? nil : $0 })) {
                    Text("Default").tag("")
                    ForEach(Upscaler.allCases) { Text($0.label).tag($0.rawValue) }
                }.pickerStyle(.segmented).accessibilityIdentifier("upscaler")
            }
            if !g.info.alt.isEmpty {
                toggle("Software renderer", "Runs the game's software-rendered version instead of \(g.gfxLabel).", s.soft)
                    .disabled(g.files.installed && !g.files.hasAlt)
            }
            let lay = ControlLayout(g)
            field("Screen layout", "Rails keeps system buttons off the picture. Docked shrinks the picture so controls sit beside it.") {
                Picker("Screen layout", selection: Binding(get: { s.wrappedValue.frame ?? "" }, set: { s.wrappedValue.frame = $0.isEmpty ? nil : $0 })) {
                    Text("Default").tag("")
                    ForEach(Frame.allCases, id: \.rawValue) { Text($0.label).tag($0.rawValue) }
                }.pickerStyle(.segmented)
            }
            if lay.main.genre == .race {
                toggle("Tilt steering", "Steer by turning the \(Device.name).", s.tilt)
                if !store[g.id].tilt { toggle("Analog steering slider", "A slider instead of ◀ ▶ buttons. Small movements steer gently.", s.steerButtons) }
            }
            if !lay.kids { toggle("Trackpad-style touch", "Slide anywhere to move the pointer, tap to click.", s.trackpad) }
            if FileManager.default.fileExists(atPath: g.files.saves.path) {
                Divider()
                Button("Delete saved games…", role: .destructive) { confirmReset = true }.font(.subheadline)
            }
        }
    }
    private func toggle(_ t: String, _ help: String, _ b: Binding<Bool>) -> some View {
        Toggle(isOn: b) {
            VStack(alignment: .leading, spacing: 3) {
                Text(t).font(.subheadline.weight(.semibold))
                Text(help).font(.footnote).foregroundStyle(.secondary)
            }
        }
    }

    private func controls(_ g: Game) -> some View {
        let l = ControlLayout(g)
        return Panel(title: "Controls", icon: "gamecontroller") {
            Grid(alignment: .leading, horizontalSpacing: Device.phone ? 12 : 16, verticalSpacing: 8) {
                ForEach(l.help, id: \.0) { h in
                    GridRow { Text(h.0).font(.subheadline.weight(.semibold)); Text(h.1).font(.subheadline).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: Device.phone) }
                }
            }
            ForEach(l.notes, id: \.self) { Text($0).font(.subheadline).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true) }
            ForEach(l.scenes.filter { !($0.face + $0.left + $0.quick + $0.tray).isEmpty }, id: \.id) { sc in
                Divider()
                Text(l.scenes.count > 1 ? sc.id : "On-screen buttons").font(.subheadline.weight(.semibold))
                Flow(spacing: 8) {
                    ForEach(Array((sc.face + sc.left + sc.quick + sc.tray).enumerated()), id: \.offset) {
                        chip($0.element.sub.isEmpty ? $0.element.label : "\($0.element.label) / \($0.element.sub)", $0.element.describe)
                    }
                }
            }
            Divider()
            Text("Game controller").font(.subheadline.weight(.semibold))
            if g.info.joystick && !l.padMap.isEmpty {
                let all = l.main.face + l.main.left + l.main.quick + l.main.tray
                let names = [("a", "A"), ("b", "B"), ("x", "X"), ("y", "Y"), ("lb", "LB"), ("rb", "RB"), ("lt", "LT"), ("rt", "RT")]
                Flow(spacing: 8) {
                    chip("L stick", "Move")
                    ForEach(names, id: \.0) { n in
                        if let t = l.padMap[Action.padNames["@" + n.0]!], let b = all.first(where: { $0.actions == [.pad(t)] && $0.mode != .double }) { chip(n.1, b.label) }
                    }
                    chip("Menu", "Esc")
                }
            } else if g.info.joystick {
                Text("Drives the game's joystick directly. Start also presses Esc.").font(.subheadline).foregroundStyle(.secondary)
            } else {
                let names = ["A", "B", "X", "Y", "LB", "RB", "LT", "RT"]
                Flow(spacing: 8) {
                    if g.kind == .mouse { chip("L stick", "Pointer"); chip("RT", "Click"); chip("LT", "Right click") }
                    else { chip("L stick", "Arrows") }
                    if g.info.options["padmode"] == "mouse" { chip("D-pad", "Pointer") }
                    ForEach(Array(zip(names, g.info.pad).enumerated()), id: \.offset) { i, p in
                        if !p.1.isEmpty && !(g.kind == .mouse && i >= 6) { chip(p.0, Action.keyName(p.1)) }
                    }
                    chip("View", "Esc"); chip("Menu", "Enter")
                }
            }
            Divider()
            VStack(alignment: .leading, spacing: 6) {
                Text("To leave a game, tap the HOME button in the top right corner and choose Quit to library" + (l.kids ? " (press and hold it, so children don't quit by accident)." : ".") + " A swipe down from the top edge, View + Menu or Home on a controller, and ⌘P on a keyboard open the same menu.")
                Text("Keyboards, trackpads and mice work too. Touch controls hide while you use a controller or keyboard.")
            }.font(.footnote).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
    }
    private func chip(_ a: String, _ b: String) -> some View {
        HStack(spacing: 6) {
            Text(a).font(.caption.weight(.bold))
            if a.caseInsensitiveCompare(b) != .orderedSame { Text(b).font(.caption).foregroundStyle(.secondary) }
        }
        .padding(.horizontal, 10).padding(.vertical, 6).background(.white.opacity(0.08), in: Capsule())
    }

    private var gallery: some View {
        Panel(title: "Your screenshots", icon: "photo.on.rectangle") {
            ScrollView(.horizontal, showsIndicators: false) {
                LazyHStack(spacing: 12) {
                    ForEach(shots) { s in
                        Button { viewer = s } label: { Thumb(url: s.url).frame(width: 200, height: 150).clipShape(RoundedRectangle(cornerRadius: 10)) }
                            .buttonStyle(.plain).accessibilityLabel("Screenshot")
                    }
                }
            }.frame(height: 150)
        }
    }
}

struct ShotFile: Identifiable { let url: URL; var id: URL { url } }

struct Thumb: View {
    let url: URL
    @State private var img: UIImage?
    var body: some View {
        ZStack {
            Color.black
            if let img { Image(uiImage: img).resizable().scaledToFill() }
        }
        .task(id: url) {
            let u = url
            img = await Task.detached { UIImage(contentsOfFile: u.path)?.preparingThumbnail(of: CGSize(width: 400, height: 300)) }.value
        }
    }
}

struct ShotViewer: View {
    let shot: ShotFile
    var changed: () -> Void
    @Environment(\.dismiss) private var dismiss
    var body: some View {
        ZStack(alignment: .top) {
            Color.black.ignoresSafeArea()
            if let i = UIImage(contentsOfFile: shot.url.path) { Image(uiImage: i).resizable().scaledToFit().frame(maxWidth: .infinity, maxHeight: .infinity) }
            HStack {
                Button { dismiss() } label: { Image(systemName: "xmark") }.accessibilityLabel("Close")
                Spacer()
                ShareLink(item: shot.url) { Image(systemName: "square.and.arrow.up") }
                Button(role: .destructive) { try? FileManager.default.removeItem(at: shot.url); changed(); dismiss() } label: { Image(systemName: "trash") }
                    .accessibilityLabel("Delete")
            }.buttonStyle(.bordered).controlSize(.large).padding()
        }.preferredColorScheme(.dark)
    }
}

/// Wrapping row of chips.
struct Flow: Layout {
    var spacing: CGFloat = 8
    private func arrange(_ w: CGFloat, _ subs: Subviews) -> ([CGPoint], CGSize) {
        var pts: [CGPoint] = [], x: CGFloat = 0, y: CGFloat = 0, row: CGFloat = 0, mw: CGFloat = 0
        for s in subs {
            let z = s.sizeThatFits(.unspecified)
            if x > 0 && x + z.width > w { x = 0; y += row + spacing; row = 0 }
            pts.append(CGPoint(x: x, y: y)); x += z.width + spacing; row = max(row, z.height); mw = max(mw, x - spacing)
        }
        return (pts, CGSize(width: mw, height: y + row))
    }
    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize { arrange(proposal.width ?? 500, subviews).1 }
    func placeSubviews(in b: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        for (s, p) in zip(subviews, arrange(b.width, subviews).0) { s.place(at: CGPoint(x: b.minX + p.x, y: b.minY + p.y), proposal: .unspecified) }
    }
}

struct SettingsView: View {
    @Bindable var store = Store.shared
    @Environment(\.dismiss) private var dismiss
    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Picker("3D resolution", selection: $store.scale) { ForEach(scaleChoices, id: \.0) { Text($0.1).tag($0.0) } }
                    Picker("Anti-aliasing", selection: $store.msaa) { Text("Off").tag(1); Text("2× MSAA").tag(2); Text("4× MSAA").tag(4) }
                    Picker("Upscaler", selection: $store.upscale) { ForEach(Upscaler.allCases) { Text($0.label).tag($0.rawValue) } }
                    Toggle("Performance HUD", isOn: $store.hud)
                } header: { Text("Graphics") } footer: { Text("Defaults for every game. Each game's page can override them.") }
                Section("Touch controls") {
                    Picker("Screen layout", selection: $store.frame) {
                        Text("Per game").tag("")
                        ForEach(Frame.allCases, id: \.rawValue) { Text($0.label).tag($0.rawValue) }
                    }
                    LabeledContent("Opacity") { Slider(value: $store.opacity, in: 0.2...1).frame(maxWidth: Device.phone ? 200 : 260) }
                    LabeledContent("Size") { Slider(value: $store.size, in: 0.7...1.4).frame(maxWidth: Device.phone ? 200 : 260) }
                    Toggle("Haptics", isOn: $store.haptics)
                    Toggle("Fade corner buttons over the picture", isOn: $store.fadeChrome)
                }
                Section("About") {
                    LabeledContent("Version", value: Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "1.0")
                    Text("Screenshots and logs are in the Files app under On My \(Device.name) › w98.").font(.footnote).foregroundStyle(.secondary)
                }
            }
            .navigationTitle("Settings").navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button("Done") { dismiss() } } }
        }
        .preferredColorScheme(.dark).tint(Theme.accent)
    }
}
