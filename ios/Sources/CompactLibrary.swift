import SwiftUI

/// How the compact library arranges its titles.
enum CompactOrder: String, CaseIterable, Identifiable {
    case platform, alpha, recent
    var id: String { rawValue }
    var label: String { switch self { case .platform: "Platform"; case .alpha: "A–Z"; case .recent: "Recent" } }
}

enum LibraryMode: String { case covers, small, list }

/// Switches the library between large cards, small covers and the compact title list.
struct LibraryModeToggle: View {
    @Binding var mode: LibraryMode
    var icons = true
    var body: some View {
        HStack(spacing: 2) {
            seg(.covers, "rectangle.grid.1x2.fill", "Covers", "Cover view", "view-grid")
            seg(.small, "square.grid.3x3.fill", "Small", "Small covers", "view-small")
            seg(.list, "list.bullet", "List", "Compact list", "view-list")
        }
        .padding(3).background(.white.opacity(0.12), in: Capsule())
        .overlay(Capsule().stroke(.white.opacity(0.25), lineWidth: 1))
        .fixedSize()
    }
    private func seg(_ m: LibraryMode, _ icon: String, _ title: String, _ label: String, _ id: String) -> some View {
        Button { mode = m } label: {
            HStack(spacing: 6) {
                if icons { Image(systemName: icon).font(.system(size: 13, weight: .bold)) }
                Text(title).font(.subheadline.weight(.bold))
            }
            .padding(.horizontal, Device.phone ? 10 : 13).frame(height: 38)
            .foregroundStyle(mode == m ? Color.black : .white)
            .background(mode == m ? Theme.accent : .clear, in: Capsule())
            .contentShape(Capsule())
        }
        .buttonStyle(.plain).accessibilityLabel(label).accessibilityIdentifier(id)
        .accessibilityAddTraits(mode == m ? .isSelected : [])
    }
}

/// Dense columns of titles. `games` arrives in the library's usual order (recent first).
struct CompactLibrary: View {
    let title: String
    let games: [Game]
    var showsOrder = true
    @AppStorage("compactOrder") private var order = CompactOrder.platform
    @State private var width: CGFloat = Device.phone ? 400 : 1100

    private var groups: [(String, [Game])] {
        let az = games.sorted { $0.title.localizedStandardCompare($1.title) == .orderedAscending }
        let mode: CompactOrder = grouped ? .platform : order == .recent ? .recent : .alpha
        switch mode {
        case .recent: return [("", games)]
        case .alpha: return [("", az)]
        case .platform:
            func dos(_ g: Game) -> Bool { g.info.options["dos"] == "1" || g.info.gfx == "dos" }
            return [("Windows", az.filter { !dos($0) }), ("DOS", az.filter(dos))].filter { !$0.1.isEmpty }
        }
    }
    // A handful of missing games doesn't need its own platform headings.
    private var grouped: Bool { order == .platform && (showsOrder || games.count > 12) }
    private var columns: Int { max(1, min(6, Int((width + 8) / (Device.phone ? 190 : 250)))) }

    var body: some View {
        let gs = groups, merged = grouped
        VStack(alignment: .leading, spacing: 12) {
            if !merged { head(title, games.count, order: showsOrder) }
            ForEach(Array(gs.enumerated()), id: \.element.0) { i, g in
                VStack(alignment: .leading, spacing: 6) {
                    if merged {
                        head(title == "Ready to play" ? g.0 : "\(title) · \(g.0)", g.1.count, order: showsOrder && i == 0)
                    }
                    block(g.1)
                }
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { width = $0 }
    }

    private func head(_ t: String, _ n: Int, order show: Bool) -> some View {
        HStack(spacing: 8) {
            Text(t).font(.headline).lineLimit(1).minimumScaleFactor(0.7)
            Text("\(n)").font(.subheadline.weight(.semibold)).foregroundStyle(.secondary)
            Spacer()
            if show {
                Picker("Arrange", selection: $order) {
                    ForEach(CompactOrder.allCases) { Text($0.label).tag($0) }
                }
                .pickerStyle(.segmented).controlSize(.small).frame(width: Device.phone ? min(240, width * 0.6) : 280).accessibilityIdentifier("order")
            }
        }.frame(height: 28)
    }

    /// Filled top to bottom, so an alphabetical list reads down each column.
    private func block(_ gs: [Game]) -> some View {
        let n = columns, per = gs.count / n, extra = gs.count % n
        func start(_ c: Int) -> Int { c * per + min(c, extra) }
        return HStack(alignment: .top, spacing: 8) {
            ForEach(0..<n, id: \.self) { c in
                VStack(spacing: 3) {
                    ForEach(gs[start(c)..<start(c + 1)]) { CompactRow(game: $0) }
                }.frame(maxWidth: .infinity)
            }
        }
    }
}

struct CompactRow: View {
    let game: Game
    private var ready: Bool { game.files.installed }
    private func details() { AppModel.shared.path.append(game.id) }

    var body: some View {
        HStack(spacing: 0) {
            Button { if ready { AppModel.shared.play(game) } else { details() } } label: {
                HStack(spacing: 8) {
                    Circle().fill(game.status.color.opacity(ready ? 1 : 0.5)).frame(width: 6, height: 6)
                    Text(game.title).font(.system(size: 14, weight: .medium)).lineLimit(1).minimumScaleFactor(0.85)
                        .foregroundStyle(ready ? .white : .secondary)
                    Spacer(minLength: 0)
                }
                .padding(.leading, 10).frame(maxHeight: .infinity).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(ready ? "Play \(game.title)" : "\(game.title), not installed")
            .accessibilityIdentifier((ready ? "play-" : "game-") + game.id)
            if ready {
                Button(action: details) {
                    Image(systemName: "info.circle").font(.system(size: 14)).foregroundStyle(.white.opacity(0.4))
                        .frame(width: Device.phone ? 40 : 32).frame(maxHeight: .infinity).contentShape(Rectangle())
                }
                .buttonStyle(.plain).accessibilityLabel("Details for \(game.title)").accessibilityIdentifier("game-" + game.id)
            }
        }
        .frame(height: Device.phone ? 40 : 32)
        .background(.white.opacity(ready ? 0.07 : 0.035), in: RoundedRectangle(cornerRadius: 8, style: .continuous))
        .contentShape(.contextMenuPreview, RoundedRectangle(cornerRadius: 8, style: .continuous))
        .contentShape(.hoverEffect, RoundedRectangle(cornerRadius: 8, style: .continuous))
        .hoverEffect(.highlight)
        .contextMenu {
            if ready { Button("Play", systemImage: "play.fill") { AppModel.shared.play(game) } }
            Button("Details", systemImage: "info.circle", action: details)
            if ready { Button("Remove Game…", systemImage: "trash", role: .destructive) { Importer.shared.deleting = game } }
        }
    }
}
