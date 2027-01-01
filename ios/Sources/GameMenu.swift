import SwiftUI

struct GameMenu: View {
    @Bindable var model: GameMenuModel
    @Bindable var store = Store.shared

    struct Item { let id, title, icon: String; var on: Bool? = nil }

    static let quitColor = Color(red: 0.86, green: 0.22, blue: 0.22)

    static func items(_ m: GameMenuModel) -> [Item] {
        var i = [Item(id: "resume", title: "Resume", icon: "play.fill"),
                 Item(id: "quit", title: "Quit to library", icon: "house.fill"),
                 Item(id: "upscale", title: "Upscaler", icon: "sparkles"),
                 Item(id: "keyboard", title: "Keyboard", icon: "keyboard"),
                 Item(id: "shot", title: "Screenshot", icon: "camera"),
                 Item(id: "hud", title: "Performance HUD", icon: "gauge.with.dots.needle.67percent", on: m.hud),
                 Item(id: "controls", title: "Touch controls", icon: "hand.tap", on: m.controls)]
        if m.canTilt { i.append(Item(id: "tilt", title: "Tilt steering", icon: "gyroscope", on: m.tilt)) }
        return i
    }

    static func navigate(_ m: GameMenuModel, _ p: UInt32) {
        let items = items(m)
        func has(_ b: Int) -> Bool { p & (1 << b) != 0 }
        if m.confirmQuit {
            if has(0) { m.act("quit") } else if has(1) || has(7) { m.confirmQuit = false }
            return
        }
        if has(1) || has(7) { m.act("resume"); return }
        if has(8) { m.focus = (m.focus + items.count - 1) % items.count }
        if has(9) { m.focus = (m.focus + 1) % items.count }
        let it = items[min(m.focus, items.count - 1)]
        if it.id == "upscale" && (has(10) || has(11) || has(0)) {
            let all = Upscaler.allCases.map(\.rawValue), i = all.firstIndex(of: m.upscale) ?? 0
            m.act("up:" + all[(i + (has(10) ? all.count - 1 : 1)) % all.count])
        } else if has(0) { trigger(m, it.id) }
    }
    static func trigger(_ m: GameMenuModel, _ id: String) {
        if id == "quit" { m.confirmQuit = true } else { m.act(id) }
    }

    var body: some View {
        ZStack {
            Rectangle().fill(.black.opacity(0.55)).ignoresSafeArea().onTapGesture { model.act("resume") }
            if Device.phone && !model.confirmQuit { phoneCard.padding(.vertical, 8) }
            else {
            ViewThatFits(in: .vertical) { card; ScrollView { card }.frame(maxWidth: 460) }
                .padding(16)
            }
        }
        .preferredColorScheme(.dark)
        .tint(Theme.accent)
    }

    /// Two columns, so everything fits a phone held sideways.
    private var phoneCard: some View {
        let all = Array(GameMenu.items(model).enumerated())
        func item(_ i: Int) -> some View {
            row(all[i].element).overlay(RoundedRectangle(cornerRadius: 16).stroke(.white, lineWidth: model.padNav && model.focus == i ? 3 : 0).padding(-3))
        }
        return HStack(alignment: .top, spacing: 16) {
            VStack(spacing: 8) {
                VStack(spacing: 2) {
                    Text("PAUSED").font(.caption.weight(.bold)).tracking(2).foregroundStyle(Theme.accent)
                    Text(model.title).font(.headline).lineLimit(1)
                }
                item(0); item(1)
                VStack(alignment: .leading, spacing: 6) {
                    Text("Upscaler").font(.caption.weight(.semibold)).foregroundStyle(.secondary)
                    Picker("Upscaler", selection: Binding(get: { model.upscale }, set: { model.act("up:" + $0) })) {
                        ForEach(Upscaler.allCases) { Text($0.label).tag($0.rawValue) }
                    }.pickerStyle(.segmented)
                    .overlay(RoundedRectangle(cornerRadius: 10).stroke(.white, lineWidth: model.padNav && model.focus == 2 ? 3 : 0).padding(-3))
                    if model.controls {
                        Text("Layout").font(.caption.weight(.semibold)).foregroundStyle(.secondary)
                        Picker("Layout", selection: Binding(get: { model.frame }, set: { model.act("frame:" + $0) })) {
                            ForEach(Frame.allCases, id: \.rawValue) { Text($0.label).tag($0.rawValue) }
                        }.pickerStyle(.segmented)
                    }
                }.padding(.top, 4)
            }.frame(maxWidth: .infinity)
            VStack(spacing: 6) {
                LazyVGrid(columns: [GridItem(.flexible(), spacing: 6), GridItem(.flexible(), spacing: 6)], spacing: 6) {
                    ForEach(3..<all.count, id: \.self) { i in item(i).font(.subheadline).lineLimit(1).minimumScaleFactor(0.7) }
                }
                if model.controls {
                    slider("Opacity", "circle.lefthalf.filled", $store.opacity, 0.2...1).padding(.top, 4)
                    slider("Size", "arrow.up.left.and.arrow.down.right", $store.size, 0.7...1.4)
                    Toggle(isOn: $store.fadeChrome) {
                        HStack(spacing: 12) {
                            Image(systemName: "eye.slash").frame(width: 24).foregroundStyle(.secondary)
                            Text("Fade corner buttons").font(.subheadline)
                        }
                    }.onChange(of: store.fadeChrome) { model.act("look") }
                }
                Text("Swipe down from the top edge to open this menu.").font(.caption2).foregroundStyle(.secondary)
            }.frame(maxWidth: .infinity)
        }
        .padding(16)
        .frame(maxWidth: 720)
        .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 22, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 22, style: .continuous).stroke(.white.opacity(0.12)))
    }

    private var card: some View {
        VStack(spacing: 6) {
            VStack(spacing: 2) {
                Text("PAUSED").font(.caption.weight(.bold)).tracking(2).foregroundStyle(Theme.accent)
                Text(model.title).font(.title3.weight(.bold)).lineLimit(1)
            }.padding(.bottom, 10)
            if model.confirmQuit {
                Text("Quit to the library?").font(.headline).padding(.top, 8)
                Text("Progress you haven't saved in the game will be lost.").font(.subheadline).foregroundStyle(.secondary)
                    .multilineTextAlignment(.center).padding(.bottom, 12)
                HStack(spacing: 10) {
                    Button { model.confirmQuit = false } label: { Text("Cancel").frame(maxWidth: .infinity, minHeight: 36) }.buttonStyle(.bordered)
                    Button(role: .destructive) { model.act("quit") } label: { Text("Quit").frame(maxWidth: .infinity, minHeight: 36) }
                        .buttonStyle(.borderedProminent).tint(.red).accessibilityIdentifier("confirmQuit")
                }
            } else {
                ForEach(Array(GameMenu.items(model).enumerated()), id: \.element.id) { i, it in
                    row(it).overlay(RoundedRectangle(cornerRadius: 16).stroke(.white, lineWidth: model.padNav && model.focus == i ? 3 : 0).padding(-4))
                        .padding(.bottom, it.id == "quit" ? 10 : it.id == "resume" ? 4 : 0)
                }
                if model.controls {
                    VStack(spacing: 4) {
                        HStack(spacing: 12) {
                            Image(systemName: "rectangle.center.inset.filled").frame(width: 24).foregroundStyle(.secondary)
                            Text("Layout").font(.subheadline).frame(width: 64, alignment: .leading)
                            Picker("Layout", selection: Binding(get: { model.frame }, set: { model.act("frame:" + $0) })) {
                                ForEach(Frame.allCases, id: \.rawValue) { Text($0.label).tag($0.rawValue) }
                            }.pickerStyle(.segmented)
                        }.padding(.bottom, 4)
                        slider("Opacity", "circle.lefthalf.filled", $store.opacity, 0.2...1)
                        slider("Size", "arrow.up.left.and.arrow.down.right", $store.size, 0.7...1.4)
                        Toggle(isOn: $store.fadeChrome) {
                            HStack(spacing: 12) {
                                Image(systemName: "eye.slash").frame(width: 24).foregroundStyle(.secondary)
                                Text("Fade corner buttons").font(.subheadline)
                            }
                        }.onChange(of: store.fadeChrome) { model.act("look") }
                    }.padding(.horizontal, 14).padding(.top, 8)
                }
                Text("Open this menu anytime: HOME button · swipe down from the top edge · View + Menu on a controller · ⌘P on a keyboard")
                    .font(.caption).foregroundStyle(.secondary).multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true).padding(.top, 10)
            }
        }
        .padding(18)
        .frame(maxWidth: 420)
        .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 24, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 24, style: .continuous).stroke(.white.opacity(0.12)))
    }

    private func slider(_ t: String, _ icon: String, _ v: Binding<Double>, _ r: ClosedRange<Double>) -> some View {
        HStack(spacing: 12) {
            Image(systemName: icon).frame(width: 24).foregroundStyle(.secondary)
            Text(t).font(.subheadline).frame(width: 64, alignment: .leading)
            Slider(value: v, in: r).accessibilityLabel(t).onChange(of: v.wrappedValue) { model.act("look") }
        }
    }

    @ViewBuilder private func row(_ it: Item) -> some View {
        if it.id == "quit" && model.kids && !model.padNav {
            HoldToQuit { model.act("quit") }
        } else if it.id == "resume" || it.id == "quit" {
            Button { GameMenu.trigger(model, it.id) } label: {
                HStack(spacing: 12) {
                    Image(systemName: it.icon).font(.title3).frame(width: 28)
                    Text(it.title).font(.headline)
                    Spacer()
                }
                .padding(.horizontal, 16).frame(minHeight: Device.phone ? 48 : 54)
                .foregroundStyle(it.id == "resume" ? Color.black : .white)
                .background(it.id == "resume" ? Theme.accent : GameMenu.quitColor, in: RoundedRectangle(cornerRadius: 14))
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain).accessibilityIdentifier("m-" + it.id)
        } else if it.id == "upscale" {
            HStack(spacing: 12) {
                Image(systemName: it.icon).frame(width: 24)
                Text(it.title)
                Spacer(minLength: 4)
                Picker("Upscaler", selection: Binding(get: { model.upscale }, set: { model.act("up:" + $0) })) {
                    ForEach(Upscaler.allCases) { Text($0.label).tag($0.rawValue) }
                }.pickerStyle(.segmented).frame(maxWidth: 220)
            }.padding(.horizontal, 14).frame(minHeight: 48)
        } else {
            Button { GameMenu.trigger(model, it.id) } label: {
                HStack(spacing: Device.phone ? 6 : 12) {
                    Image(systemName: it.icon).frame(width: Device.phone ? 20 : 24)
                    Text(Device.phone ? it.title.replacingOccurrences(of: "Performance HUD", with: "HUD").replacingOccurrences(of: "Touch controls", with: "Controls").replacingOccurrences(of: "Tilt steering", with: "Tilt") : it.title)
                    Spacer(minLength: Device.phone ? 0 : nil)
                    if let on = it.on {
                        Text(on ? "On" : "Off").font(.subheadline.weight(.semibold)).foregroundStyle(on ? Theme.accent : .secondary)
                    }
                }
                .padding(.horizontal, Device.phone ? 10 : 14).frame(minHeight: Device.phone ? 44 : 42)
                .foregroundStyle(.white)
                .background(.white.opacity(0.07), in: RoundedRectangle(cornerRadius: 12))
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain).accessibilityIdentifier("m-" + it.id)
        }
    }
}
