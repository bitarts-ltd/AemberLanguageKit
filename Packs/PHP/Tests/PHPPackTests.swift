/**
    @file PHPPackTests.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for the PHP pack's contributions.
    @details
    Aember's tests load the built pack and check it through Aember's
    lookups; these check the pack's own code.
*/

import Foundation
import Testing
import AemberLanguageKit
import PackTestSupport
@testable import PHPPack

@Suite struct PHPPackTests {

    let pack = PHPPack()

    @Test func definesPHP() throws {
        #expect(pack.manifest.id == "php")
        let php = try #require(pack.languages.first)
        #expect(php.id == "php")
        #expect(php.extensions == ["php", "phtml"])
        #expect(php.lspLanguageID(forExtension: "phtml") == "php")
        #expect(php.grammar?.language() != nil)
        #expect(php.queries.highlights?.contains("@keyword") == true)
        #expect(php.docComment == "/**")
    }

    @Test func runsIntelephense() async throws {
        let server = try #require(pack.languageServers.first)
        #expect(server.name == "intelephense")
        #expect(await server.arguments(for: URL(fileURLWithPath: "/p"), io: .disk) == ["--stdio"])
        #expect(server.searchDirectories == ToolLocations.npmGlobalDirectories)
    }

    @Test func detectsComposerProjects() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("php-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: root) }
        let provider = try #require(pack.buildSystems.first)
        #expect(provider.identifier == "php")
        #expect(await provider.detect(root, .disk) == nil)
        try Data("{}".utf8).write(to: root.appendingPathComponent("composer.json"))
        let system = try #require(await provider.detect(root, .disk))
        await #expect(throws: BuildCommandError.unsupported(action: .test, system: "PHP/Composer")) {
            try await system.command(for: .test, in: root, config: nil, filter: nil, outputDirectory: root, context: DiskBuildContext())
        }
    }
}
