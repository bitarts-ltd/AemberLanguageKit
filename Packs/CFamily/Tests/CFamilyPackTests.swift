/**
    @file CFamilyPackTests.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for the C Family pack's languages, clangd and build systems.
*/

import Foundation
import Testing
import AemberLanguageKit
import PackTestSupport
@testable import CFamilyPack

@Suite struct CFamilyPackTests {

    let pack = CFamilyPack()

    @Test func definesCAndCpp() throws {
        let languages = Dictionary(uniqueKeysWithValues: pack.languages.map { ($0.id, $0) })
        let c = try #require(languages["c"])
        let cpp = try #require(languages["cpp"])
        // .m is the Objective-C pack's, from the catalog
        #expect(!c.extensions.contains("m"))
        #expect(c.lspLanguageID(forExtension: "h") == "c")
        #expect(cpp.lspLanguageID(forExtension: "mm") == "objective-cpp")
        #expect(cpp.extensions.contains("hxx"))
        #expect(c.grammar?.language() != nil)
        #expect(cpp.grammar?.language() != nil)
    }

    @Test func clangdReadsTheProjectsDatabase() async throws {
        let clangd = try #require(pack.languageServers.first)
        #expect(clangd.serverKey == "c-family")
        #expect(Set(clangd.languages) == ["c", "cpp", "objective-c", "objective-cpp"])
        #expect(clangd.restartTriggers == [.compilationDatabaseChanged])
        #expect(await clangd.arguments(for: URL(fileURLWithPath: "/work"), io: .disk) == ["--background-index", "--clang-tidy", "--compile-commands-dir=/work/.aember"])

        // Starting touches compile_commands.json, when there is one
        let fixture = try BuildSystemFixture()
        let database = try fixture.write(".aember/compile_commands.json", "[]")
        try FileManager.default.setAttributes([.modificationDate: Date(timeIntervalSince1970: 0)], ofItemAtPath: database.path)
        await clangd.prepare?(fixture.root, .disk)
        let date = try FileManager.default.attributesOfItem(atPath: database.path)[.modificationDate] as? Date
        #expect((date ?? .distantPast) > Date(timeIntervalSince1970: 0))
    }

    @Test func detectsCMakeNinjaAndMakeInOrder() throws {
        #expect(pack.buildSystems.map(\.identifier) == ["cmake", "ninja", "make"])
        #expect(pack.buildSystems.map(\.priority) == [300, 400, 600])
    }

    /// @brief Each build system detects itself, with its build
    /// directory, stat-ing the project's files in one call.
    @Test func detectsEachSystemInOneCall() async throws {
        let fixture = try BuildSystemFixture()
        let fileSystem = DiskProjectFileSystem()
        let io = ProjectIO(fileSystem: fileSystem, processHost: DiskProcessHost())
        #expect(await CMakeBuildSystem.detect(in: fixture.root, io: io) == nil)
        #expect(await NinjaBuildSystem.detect(in: fixture.root, io: io) == nil)
        #expect(await MakeBuildSystem.detect(in: fixture.root, io: io) == nil)
        #expect(fileSystem.calls("infos") == 3)
        #expect(fileSystem.calls("info") == 0)

        try fixture.write("CMakeLists.txt")
        try fixture.write("cmake-build-debug/x")
        try fixture.write("out/build.ninja")
        try fixture.write("GNUmakefile")
        #expect(await CMakeBuildSystem.detect(in: fixture.root, io: io) == CMakeBuildSystem(buildDirectory: "cmake-build-debug"))
        #expect(await NinjaBuildSystem.detect(in: fixture.root, io: io) == NinjaBuildSystem(buildDirectory: "out"))
        #expect(await MakeBuildSystem.detect(in: fixture.root, io: io) == MakeBuildSystem())
        #expect(fileSystem.calls("infos") == 6)
        #expect(fileSystem.calls("info") == 0)
    }
}
