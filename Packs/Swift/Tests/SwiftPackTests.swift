/**
    @file SwiftPackTests.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for what the Swift pack gives Aember.
    @details
    The Swift language with its grammar; sourcekit-lsp's arguments for
    a package, a project with buildServer.json and one without; the
    build systems in order; SwiftPM's Add Package style, its sources
    with and without a registry, and their search sources; and the
    pack's tree-sitter runtime parsing text with non-ASCII characters
    in UTF-16 ranges.
*/

import Foundation
import Testing
import AemberLanguageKit
import PackTestSupport
@testable import SwiftPack
import TreeSitterSwift

@Suite struct SwiftPackTests {

    let pack = SwiftPack()

    @Test func definesSwift() throws {
        let swift = try #require(pack.languages.first)
        #expect(swift.id == "swift")
        #expect(swift.extensions == ["swift"])
        #expect(swift.docComment == "///")
        #expect(swift.grammar?.language() != nil)
        #expect(swift.queries.highlights?.isEmpty == false)
    }

    @Test func sourceKitLSPReadsTheDatabaseOnlyWhenNeeded() async throws {
        let server = try #require(pack.languageServers.first)
        #expect(server.name == "sourcekit-lsp")
        #expect(server.restartTriggers == [.buildServerConfigured])
        #expect(server.locate != nil)
        let fixture = try BuildSystemFixture()
        #expect(await server.arguments(for: fixture.root, io: .disk) == ["--compilation-db-search-path=.aember"])
        try fixture.write("buildServer.json", "{}")
        #expect(await server.arguments(for: fixture.root, io: .disk).isEmpty)
        let package = try BuildSystemFixture()
        try package.write("Package.swift")
        #expect(await server.arguments(for: package.root, io: .disk).isEmpty)
    }

    @Test(arguments: [
        (["usr"], "", "usr"),
        (["t"], "t", "t"),
        (["xcode"], "", "xcode"),
        ([], "t", nil),
    ])
    func locatesSourceKitLSPOnTheHost(executables: [String], xcrun: String, expected: String?) async throws {
        let fixture = try BuildSystemFixture()
        for name in executables {
            try fixture.writeScript(name + "/sourcekit-lsp", "exit 0")
        }
        func path(_ name: String) -> String {
            fixture.url(name + "/sourcekit-lsp").path
        }
        let host = ScriptedHost(xcrunOutput: xcrun.isEmpty ? "" : path(xcrun) + "\n")
        let io = ProjectIO(fileSystem: DiskProjectFileSystem(), processHost: host)
        let found = await SwiftPack.locateSourceKitLSP(io: io, usrBin: path("usr"), xcode: path("xcode"))
        #expect(found?.path == expected.map(path))
        #expect(host.programs.allSatisfy { $0 == "/usr/bin/xcrun" })
    }

    @Test func refusesAFolderXcrunNames() async throws {
        let fixture = try BuildSystemFixture()
        try fixture.write("t/sourcekit-lsp/keep", "")
        let host = ScriptedHost(xcrunOutput: fixture.url("t/sourcekit-lsp").path)
        let io = ProjectIO(fileSystem: DiskProjectFileSystem(), processHost: host)
        #expect(await SwiftPack.locateSourceKitLSP(io: io, usrBin: fixture.url("none").path, xcode: fixture.url("none").path) == nil)
    }

    @Test func detectsPackagesBeforeXcodeProjects() {
        #expect(pack.buildSystems.map(\.identifier) == ["swiftpm", "xcode"])
        #expect(pack.buildSystems.map(\.priority) == [100, 500])
    }

    @Test func addsSwiftPackages() async throws {
        #expect(pack.packageBackends.map { $0.identifier } == ["swiftpm"])
        #expect(SwiftPMBackend.addStyle == .swiftPackage)
        #expect(SwiftPMBackend.packageFileNames == ["Package.swift", "Package.resolved"])
        let fixture = try BuildSystemFixture()
        // The user's own registries.json may name a registry; this
        // checks the project's adds one
        try fixture.write(".swiftpm/configuration/registries.json", #"{"registries": {"[default]": {"url": "https://registry.test"}}, "version": 1}"#)
        #expect(await SwiftPMBackend.addSources(in: fixture.root, io: .disk) == PackageAddSource.allCases)
        #expect(await SwiftPMBackend.searchSource(for: .registry, in: fixture.root, io: .disk) is SwiftRegistrySearch)
        let index = await SwiftPMBackend.searchSource(for: .url, in: fixture.root, io: .disk) as? SwiftProjectPackageSearch
        #expect(index?.index === SwiftPMBackend.packageIndex)
        #expect(index?.folder == fixture.root)
        #expect(await SwiftPMBackend.searchSource(for: .folder, in: fixture.root, io: .disk) == nil)
        let none = try BuildSystemFixture()
        let bareHome = ProjectIO(fileSystem: DiskProjectFileSystem(), processHost: DiskProcessHost(environment: ["HOME": none.root.path]))
        #expect(await SwiftPMBackend.addSources(in: none.root, io: bareHome) == [.search, .url, .folder])
        #expect(SwiftPMBackend.identity(ofLocation: "https://github.com/apple/swift-nio.git") == "swift-nio")
    }

    @Test func parsesUTF16Ranges() throws {
        let parser = Parser()
        try parser.setLanguage(try #require(tree_sitter_swift()))
        let text = "let é = \"ü\"\n"
        let root = try #require(parser.parse(text)?.rootNode)
        #expect(root.nodeType == "source_file")
        #expect(root.range == NSRange(location: 0, length: (text as NSString).length))
        var strings: [String] = []
        func walk(_ node: Node) {
            if node.nodeType == "line_string_literal" {
                strings.append((text as NSString).substring(with: node.range))
            }
            (0..<node.childCount).compactMap { node.child(at: $0) }.forEach(walk)
        }
        walk(root)
        #expect(strings == ["\"ü\""])
    }
}

/// @brief A host that answers `xcrun --find` with fixed output,
/// recording what ran
private final class ScriptedHost: ProcessHost, @unchecked Sendable {
    let xcrunOutput: String
    private let lock = NSLock()
    private var ran: [String] = []

    init(xcrunOutput: String) {
        self.xcrunOutput = xcrunOutput
    }

    var programs: [String] {
        lock.withLock { ran }
    }

    func spawn(_ launch: ProcessLaunch, events: @escaping @Sendable (ProcessEvent) -> Void) async throws -> HostedProcess {
        lock.withLock { ran.append(launch.executable.path) }
        events(.output(Data(xcrunOutput.utf8)))
        events(.exited(xcrunOutput.isEmpty ? 1 : 0))
        return Finished()
    }

    func findExecutable(named name: String, also: [String]) async -> URL? {
        nil
    }

    func environment() async -> [String: String] {
        [:]
    }

    private final class Finished: HostedProcess, @unchecked Sendable {
        func write(_ data: Data) {}
        func closeInput() {}
        func signal(_ signal: Int32) {}
    }
}
