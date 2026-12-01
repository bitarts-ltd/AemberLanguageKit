/**
    @file TypeScriptPackTests.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for the TypeScript pack's languages, servers and build.
*/

import Foundation
import Testing
import AemberLanguageKit
import PackTestSupport
@testable import TypeScriptPack

/// @brief A context with nothing in it

@Suite struct TypeScriptPackTests {

    let pack = TypeScriptPack()

    @Test func definesThreeLanguages() throws {
        let languages = Dictionary(uniqueKeysWithValues: pack.languages.map { ($0.id, $0) })
        #expect(Set(languages.keys) == ["javascript", "typescript", "tsx"])
        #expect(languages["javascript"]?.lspLanguageID(forExtension: "jsx") == "javascriptreact")
        #expect(languages["tsx"]?.lspLanguageID == "typescriptreact")
        #expect(languages["typescript"]?.inheritsQueriesFrom == "javascript")
        for language in languages.values {
            #expect(language.grammar?.language() != nil, "\(language.id)")
            #expect(language.queries.highlights != nil, "\(language.id)")
        }
    }

    @Test func prefersNativeTSC() async throws {
        let servers = pack.languageServers
        #expect(servers.map(\.name) == ["tsc", "typescript-language-server"])
        #expect(servers[0].priority < servers[1].priority)
        #expect(servers[0].arguments == ["--lsp", "--stdio"])
        #expect(servers[0].searchDirectories == ToolLocations.npmGlobalDirectories)
        let accepts = try #require(servers[0].accepts)
        // A path that doesn't run isn't accepted
        #expect(!(await accepts(URL(fileURLWithPath: "/nonexistent/tsc"), .disk)))
    }

    @Test func asksTheHostsTscForItsVersion() async throws {
        let fixture = try BuildSystemFixture()
        let native = try fixture.writeScript("new/tsc", "echo 'Version 7.0.2'")
        let old = try fixture.writeScript("old/tsc", "echo 'Version 5.6.3'")
        let failing = try fixture.writeScript("bad/tsc", "echo 'Version 7.0.2'; exit 1")
        let host = DiskProcessHost()
        #expect(await TypeScriptPack.isNativeLanguageServer(native, on: host))
        #expect(!(await TypeScriptPack.isNativeLanguageServer(old, on: host)))
        #expect(!(await TypeScriptPack.isNativeLanguageServer(failing, on: host)))
        // It runs on the host given, with its folder first on PATH
        let launch = try #require(host.launches.first)
        #expect(launch.executable == native)
        #expect(launch.arguments == ["--version"])
        #expect(launch.pathPrefix == [native.deletingLastPathComponent().path])
    }

    @Test(arguments: [
        ("Version 7.0.2", 7),
        ("Version 10.1.0\n", 10),
        ("  Version 5.9.3  ", 5),
        ("Version 7", nil),
        ("tsc 7.0.0", nil),
        ("", nil),
    ] as [(String, Int?)])
    func typeScriptMajorVersion(output: String, major: Int?) {
        #expect(TypeScriptPack.typeScriptMajorVersion(from: output) == major)
    }

    @Test func buildsWithTscAndTestsWithNpm() async throws {
        let root = URL(fileURLWithPath: "/work")
        let system = TypeScriptBuildSystem()
        #expect(try await system.command(for: .build, in: root, config: nil, filter: nil, outputDirectory: root, context: DiskBuildContext()).steps.map { [$0.executable] + $0.arguments } == [["npx", "tsc", "--noEmit", "--pretty", "false"]])
        #expect(try await system.command(for: .test, in: root, config: nil, filter: "x", outputDirectory: root, context: DiskBuildContext()).steps.map { [$0.executable] + $0.arguments } == [["npm", "test", "--", "x"]])
    }
}
