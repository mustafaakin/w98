import SwiftUI

enum Theme {
    static let accent = Color(red: 0.25, green: 0.85, blue: 0.80)
    static let bg = Color(red: 0.045, green: 0.06, blue: 0.08)
    static let card = Color(red: 0.10, green: 0.125, blue: 0.155)
}

struct ArtView: View {
    let image: UIImage?
    var title = ""
    var fit = false
    var body: some View {
        GeometryReader { g in
            if let image {
                ZStack {
                    Image(uiImage: image).resizable().scaledToFill().frame(width: g.size.width, height: g.size.height).clipped()
                        .blur(radius: fit ? 18 : 0, opaque: true).brightness(fit ? -0.25 : 0)
                    if fit { Image(uiImage: image).resizable().scaledToFit().frame(width: g.size.width, height: g.size.height) }
                }
            } else {
                ZStack {
                    LinearGradient(colors: [Color(red: 0, green: 0.4, blue: 0.42), Color(red: 0.05, green: 0.1, blue: 0.3)], startPoint: .topLeading, endPoint: .bottomTrailing)
                    Text(title).font(.headline).multilineTextAlignment(.center).padding()
                }
            }
        }
        .clipped()
        .accessibilityHidden(true)
    }
}

struct StatusBadge: View {
    let status: Status
    var solid = false
    var body: some View {
        HStack(spacing: 5) {
            Circle().fill(status.color).frame(width: 7, height: 7)
            Text(status.label).font(.caption.weight(.semibold))
        }
        .padding(.horizontal, 9).padding(.vertical, 4)
        .background(solid ? AnyShapeStyle(.black.opacity(0.65)) : AnyShapeStyle(status.color.opacity(0.16)), in: Capsule())
        .foregroundStyle(solid ? .white : status.color)
    }
}

struct LibraryView: View {
    @Bindable var store = Store.shared
    @Bindable var app = AppModel.shared
    @State private var query = ""
    @State private var filter: Status? = nil
    @State private var showSettings = TestEnv.env["W98_SETTINGS"] != nil
    @Environment(\.horizontalSizeClass) private var hsize
    private var narrow: Bool { Device.phone && hsize == .compact }
    @AppStorage("compactLibrary") private var compact = false
    @AppStorage("smallLibrary") private var small = false
    private var mode: Binding<LibraryMode> {
        Binding(get: { compact ? .list : small ? .small : .covers }, set: { compact = $0 == .list; small = $0 == .small })
    }
    private var tiles: [GridItem] { [GridItem(.adaptive(minimum: Device.phone ? 110 : 150, maximum: 200), spacing: Device.phone ? 12 : 18, alignment: .top)] }

    private func matches(_ g: Game) -> Bool {
        (query.isEmpty || g.title.localizedCaseInsensitiveContains(query)) && (filter == nil || g.status == filter)
    }
    private var installed: [Game] {
        store.games.filter { $0.files.installed && matches($0) }.sorted {
            let a = store[$0.id].lastPlayed ?? .distantPast, b = store[$1.id].lastPlayed ?? .distantPast
            if a != b { return a > b }
            if $0.status != $1.status { return $0.status.rank < $1.status.rank }
            return $0.title < $1.title
        }
    }
    private var others: [Game] {
        store.games.filter { !$0.files.installed && matches($0) }.sorted { ($0.status.rank, $0.title) < ($1.status.rank, $1.title) }
    }

    var body: some View {
        NavigationStack(path: $app.path) {
            ScrollView {
                VStack(alignment: .leading, spacing: compact || Device.phone ? 16 : 28) {
                    header
                    let inst = installed, rest = others
                    if !store.games.contains(where: \.files.installed) { empty }
                    if compact {
                        if !inst.isEmpty { CompactLibrary(title: "Ready to play", games: inst) }
                        if !rest.isEmpty { CompactLibrary(title: "Not on this \(Device.name)", games: rest, showsOrder: inst.isEmpty) }
                    } else if small && !inst.isEmpty {
                        section("Ready to play", count: inst.count) {
                            LazyVGrid(columns: tiles, spacing: Device.phone ? 16 : 22) {
                                ForEach(inst) { SmallCard(game: $0) }
                            }
                        }
                    } else if !inst.isEmpty {
                        section("Ready to play", count: inst.count) {
                            LazyVGrid(columns: [GridItem(.adaptive(minimum: Device.phone ? 250 : 320, maximum: 480), spacing: Device.phone ? 14 : 20)], spacing: Device.phone ? 14 : 20) {
                                ForEach(inst) { InstalledCard(game: $0).modifier(PackageMenu(game: $0)) }
                            }
                        }
                    }
                    if !compact && !rest.isEmpty {
                        section("Not on this \(Device.name)", count: rest.count) {
                            LazyVGrid(columns: tiles, spacing: Device.phone ? 16 : 22) {
                                ForEach(rest) { CatalogCard(game: $0) }
                            }
                        }
                    }
                    if inst.isEmpty && rest.isEmpty {
                        ContentUnavailableView.search(text: query).frame(maxWidth: .infinity).padding(.top, 40)
                    }
                }
                .padding(.horizontal, Device.phone ? (narrow ? 16 : 8) : compact ? 20 : 28).padding(.vertical, Device.phone ? 12 : compact ? 14 : 20)
            }
            .background(backdrop)
            .refreshable { store.refresh() }
            .toolbar(.hidden, for: .navigationBar)
            .navigationDestination(for: String.self) { id in DetailView(id: id) }
        }
        .sheet(isPresented: $showSettings) { SettingsView() }
        .modifier(PackageHost())
        .alert(item: $app.alert) { a in Alert(title: Text(a.title), message: Text(a.message), dismissButton: .default(Text("OK"))) }
        .preferredColorScheme(.dark)
        .tint(Theme.accent)
    }

    private var backdrop: some View {
        ZStack(alignment: .top) {
            Theme.bg
            RadialGradient(colors: [Color(red: 0, green: 0.45, blue: 0.47).opacity(0.45), .clear], center: .topLeading, startRadius: 0, endRadius: 700)
        }.ignoresSafeArea()
    }

    @ViewBuilder private var header: some View {
        if narrow {
            VStack(spacing: 12) {
                HStack(spacing: 8) { brand; Spacer(minLength: 0); LibraryModeToggle(mode: mode, icons: false) }
                HStack(spacing: 8) { search; actions }
            }
        } else if Device.phone {
            HStack(spacing: 8) { brand; Spacer(minLength: 0); tools }
        } else {
        ViewThatFits(in: .horizontal) {
            HStack(spacing: 12) { brand; Spacer(minLength: 8); tools }
            VStack(alignment: .leading, spacing: 14) { brand; tools }
        }
        }
    }
    private var brand: some View {
        HStack(spacing: Device.phone ? 10 : 14) {
            Logo().frame(width: Device.phone ? 40 : 48, height: Device.phone ? 40 : 48)
            VStack(alignment: .leading, spacing: 1) {
                Text("w98").font(.system(size: Device.phone ? 24 : 30, weight: .heavy, design: .rounded))
                Text("\(store.games.filter(\.files.installed).count) of \(store.games.count)\(Device.phone ? "" : " games") installed")
                    .font(Device.phone ? .caption : .subheadline).foregroundStyle(.secondary)
            }
        }.fixedSize()
    }
    private var tools: some View {
        HStack(spacing: Device.phone ? 8 : 10) {
            LibraryModeToggle(mode: mode, icons: !Device.phone)
            search
            actions
        }
    }
    private var search: some View {
            HStack(spacing: 8) {
                Image(systemName: "magnifyingglass").foregroundStyle(.secondary)
                TextField("Search games", text: $query).autocorrectionDisabled().accessibilityIdentifier("search")
                if !query.isEmpty { Button { query = "" } label: { Image(systemName: "xmark.circle.fill").foregroundStyle(.secondary) } }
            }
            .padding(.horizontal, 12).frame(minWidth: Device.phone ? 100 : 130, idealWidth: 140, maxWidth: narrow ? .infinity : 280, minHeight: 44)
            .background(.white.opacity(0.08), in: Capsule())
    }
    @ViewBuilder private var actions: some View {
            Menu {
                Picker("Status", selection: $filter) {
                    Text("All games").tag(Status?.none)
                    ForEach(Status.allCases.filter { s in store.games.contains { $0.status == s } }, id: \.self) { Text($0.label).tag(Status?.some($0)) }
                }
            } label: {
                Label(filter?.label ?? "All", systemImage: "line.3.horizontal.decrease").font(.subheadline.weight(.semibold))
                    .padding(.horizontal, 14).frame(height: 42).background(.white.opacity(0.08), in: Capsule())
            }.foregroundStyle(.white).fixedSize().accessibilityIdentifier("filter")
            ImportButton()
            Button { showSettings = true } label: {
                Image(systemName: "gearshape.fill").font(.system(size: 17)).frame(width: 42, height: 42).background(.white.opacity(0.08), in: Circle())
            }.foregroundStyle(.white).accessibilityLabel("Settings").accessibilityIdentifier("settings")
    }

    private var empty: some View {
        let box = narrow ? AnyLayout(VStackLayout(alignment: .leading, spacing: 12)) : AnyLayout(HStackLayout(spacing: 18))
        return box {
            Image(systemName: "externaldrive.badge.plus").font(.system(size: 36)).foregroundStyle(Theme.accent)
            VStack(alignment: .leading, spacing: 6) {
                Text("No games on this \(Device.name) yet").font(.title3.weight(.semibold))
                Text("Import a .w98 game package, or open one from Files or AirDrop.")
                    .foregroundStyle(.secondary)
            }
            if !narrow { Spacer() }
            Button("Check again") { store.refresh() }.buttonStyle(.bordered)
            ImportButton(prominent: true)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(22).background(Theme.card, in: RoundedRectangle(cornerRadius: 20, style: .continuous))
    }

    private func section<C: View>(_ t: String, count: Int, @ViewBuilder _ c: () -> C) -> some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Text(t).font(.title2.weight(.bold))
                Text("\(count)").font(.headline).foregroundStyle(.secondary)
            }
            c()
        }
    }
}

struct Logo: View {
    var body: some View {
        if let i = UIImage(named: "Logo") { Image(uiImage: i).resizable().clipShape(RoundedRectangle(cornerRadius: 11, style: .continuous)) }
    }
}

struct InstalledCard: View {
    let game: Game
    var body: some View {
        ZStack(alignment: .bottomTrailing) {
            Button { AppModel.shared.path.append(game.id) } label: {
                VStack(alignment: .leading, spacing: 0) {
                    ArtView(image: Art.shot(game.id), title: game.title)
                        .aspectRatio(16 / 9, contentMode: .fit)
                        .overlay(alignment: .bottom) { LinearGradient(colors: [.clear, Theme.card], startPoint: .center, endPoint: .bottom) }
                        .overlay(alignment: .topLeading) { StatusBadge(status: game.status, solid: true).padding(12) }
                    HStack(alignment: .bottom, spacing: 12) {
                        ArtView(image: Art.cover(game.id), title: game.title)
                            .frame(width: Device.phone ? 60 : 74, height: Device.phone ? 75 : 92).clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
                            .overlay(RoundedRectangle(cornerRadius: 8, style: .continuous).stroke(.white.opacity(0.2)))
                            .shadow(radius: 8, y: 3)
                        VStack(alignment: .leading, spacing: 4) {
                            Text(game.title).font(.headline).lineLimit(2).multilineTextAlignment(.leading)
                            Text(meta(game)).font(.caption).foregroundStyle(.secondary).lineLimit(1).minimumScaleFactor(Device.phone ? 0.75 : 1)
                        }
                        Spacer(minLength: Device.phone ? 44 : 52)
                    }
                    .padding(.horizontal, 14).padding(.bottom, 14).padding(.top, -44)
                }
                .background(Theme.card)
                .clipShape(RoundedRectangle(cornerRadius: 18, style: .continuous))
                .overlay(RoundedRectangle(cornerRadius: 18, style: .continuous).stroke(.white.opacity(0.08)))
                .contentShape(.hoverEffect, RoundedRectangle(cornerRadius: 18, style: .continuous))
                .hoverEffect(.lift)
            }
            .buttonStyle(.plain).accessibilityLabel(game.title).accessibilityIdentifier("game-" + game.id)
            Button { AppModel.shared.play(game) } label: {
                Image(systemName: "play.fill").font(.system(size: 18, weight: .bold)).foregroundStyle(.black)
                    .frame(width: 46, height: 46).background(Theme.accent, in: Circle())
            }
            .buttonStyle(.plain).hoverEffect().padding(14)
            .accessibilityLabel("Play \(game.title)").accessibilityIdentifier("play-" + game.id)
        }
    }
}

/// An installed game at catalog size: tap to play, hold or use the info button for details.
struct SmallCard: View {
    let game: Game
    private func details() { AppModel.shared.path.append(game.id) }
    var body: some View {
        ZStack(alignment: .topTrailing) {
            Button { AppModel.shared.play(game) } label: {
                VStack(alignment: .leading, spacing: 8) {
                    ArtView(image: Art.cover(game.id) ?? Art.shot(game.id), title: game.title, fit: true)
                        .aspectRatio(0.82, contentMode: .fit)
                        .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                        .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous).stroke(.white.opacity(0.15)))
                        .contentShape(.hoverEffect, RoundedRectangle(cornerRadius: 12, style: .continuous))
                        .hoverEffect(.lift)
                    Text(game.title).font(.subheadline.weight(.semibold)).lineLimit(2).multilineTextAlignment(.leading)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .buttonStyle(.plain).accessibilityLabel("Play \(game.title)").accessibilityIdentifier("play-" + game.id)
            .contextMenu {
                Button("Play", systemImage: "play.fill") { AppModel.shared.play(game) }
                Button("Details", systemImage: "info.circle", action: details)
                Button("Remove Game…", systemImage: "trash", role: .destructive) { Importer.shared.deleting = game }
            }
            Button(action: details) {
                Image(systemName: "info").font(.caption.weight(.heavy)).foregroundStyle(.white)
                    .frame(width: 26, height: 26).background(.black.opacity(0.65), in: Circle())
                    .overlay(Circle().stroke(.white.opacity(0.5)))
                    .frame(width: 40, height: 40).contentShape(Rectangle())
            }
            .buttonStyle(.plain).accessibilityLabel("Details for \(game.title)").accessibilityIdentifier("game-" + game.id)
        }
    }
}

struct CatalogCard: View {
    let game: Game
    var body: some View {
        Button { AppModel.shared.path.append(game.id) } label: {
            VStack(alignment: .leading, spacing: 8) {
                ArtView(image: Art.cover(game.id), title: game.title, fit: true)
                    .aspectRatio(0.82, contentMode: .fit)
                    .saturation(0.55).brightness(-0.12)
                    .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                    .overlay(alignment: .topTrailing) {
                        Image(systemName: "arrow.down.circle.dashed").font(.caption.weight(.bold)).padding(7).background(.black.opacity(0.6), in: Circle()).padding(7)
                    }
                    .contentShape(.hoverEffect, RoundedRectangle(cornerRadius: 12, style: .continuous))
                    .hoverEffect(.lift)
                Text(game.title).font(.subheadline.weight(.semibold)).lineLimit(2).multilineTextAlignment(.leading)
                StatusBadge(status: game.status)
            }
        }
        .buttonStyle(.plain).accessibilityLabel("\(game.title), \(game.status.label), not installed").accessibilityIdentifier("game-" + game.id)
    }
}

func meta(_ g: Game) -> String {
    [g.info.year > 0 ? String(g.info.year) : "", g.gfxLabel].filter { !$0.isEmpty }.joined(separator: " · ")
}
