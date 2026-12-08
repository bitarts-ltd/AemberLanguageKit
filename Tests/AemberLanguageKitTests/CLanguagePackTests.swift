/**
    @file CLanguagePackTests.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    Tests for CLanguagePack: a C pack's descriptor read as a LanguagePack.
    @details
    The packs are C linked into the tests (Tests/CTestPack); their entry
    points' addresses stand for what dlsym gives a loader.
*/

import Foundation
import Testing
import CTestPack
@testable import AemberLanguageKit

@Suite struct CLanguagePackTests {

    @Test func readsTheManifest() throws {
        let pack = try CLanguagePack(entry: try #require(c_test_pack_entry()), appVersion: "1.0.0")
        #expect(pack.manifest.id == "ctest")
        #expect(pack.manifest.name == LocalizedText("C Test Pack", translations: ["de": "Testsprache"]))
        #expect(pack.manifest.version == LanguagePackVersion(1, 2, 3))
        #expect(pack.manifest.summary == "Tests the reader")
        #expect(pack.manifest.author == "BitArts")
        #expect(pack.manifest.homepage == URL(string: "https://example.com/ctest"))
        #expect(pack.packABI == CLanguagePack.abiVersion)
        #expect(pack.languageServers.isEmpty && pack.buildSystems.isEmpty && pack.packageBackends.isEmpty)
    }

    @Test func readsALanguage() throws {
        let pack = try CLanguagePack(entry: try #require(c_test_pack_entry()), appVersion: "1.0.0")
        #expect(pack.languages.map(\.id) == ["ctest", "ctest-bare"])
        let language = pack.languages[0]
        #expect(language.displayName.english == "C Test")
        #expect(language.extensions == ["ct", "ctest"])
        #expect(language.fileNames == ["Ctestfile"])
        #expect(language.fileNamePrefixes == ["ctestfile."])
        #expect(language.shebangInterpreters == ["ctest"])
        #expect(language.lspLanguageID == "ctest")
        #expect(language.lspLanguageID(forExtension: "ct") == "ctest-upper")
        #expect(language.lspLanguageID(forExtension: "ctest") == "ctest")
        #expect(language.lineComment == "//")
        #expect(language.blockComment?.start == "/*" && language.blockComment?.end == "*/")
        #expect(language.docComment == "///")
        #expect(language.queries == LanguageQueries(highlights: "(identifier) @variable\n", folds: "(block) @fold\n"))
        #expect(language.inheritsQueriesFrom == "c")
        let grammar = try #require(language.grammar)
        #expect(grammar.abiVersion == 14)
        #expect(UnsafeRawPointer(grammar.language()) == c_test_pack_grammar_value())

        let bare = pack.languages[1]
        #expect(bare.extensions.isEmpty && bare.grammar == nil && bare.blockComment == nil && bare.codeGraph == nil)
        #expect(bare.queries == LanguageQueries())
    }

    @Test func readsTheCodeGraph() throws {
        let pack = try CLanguagePack(entry: try #require(c_test_pack_entry()), appVersion: "1.0.0")
        let graph = try #require(pack.languages[0].codeGraph)
        #expect(graph.symbols == ["function_definition": .function, "class_definition": .classDeclaration, "macro_definition": .macro])
        #expect(graph.kindKeywords == ["type_declaration": ["struct": .structDeclaration, "enum": .enumDeclaration]])
        #expect(graph.nameFields == ["impl_item": "type"])
        #expect(graph.nameChildTypes == ["init_declaration": "init"])
        #expect(graph.namesAreUses == ["impl_item"])
        #expect(graph.imports == ["import_statement"])
        #expect(graph.anonymousFunctions == ["lambda"])
        #expect(graph.firstDeclarators == ["variable_declarator": ["lexical_declaration", "variable_declaration"]])
        #expect(graph.fileScopedModifiers == ["private"])
        #expect(graph.callShapes == nil)
    }

    @Test func namesTheOtherContributions() throws {
        let pack = try CLanguagePack(entry: try #require(c_test_pack_entry()), appVersion: "1.0.0")
        let contributions = pack.contributions
        #expect(contributions.buildSystems == [.init(id: "ctest-build", priority: 250)])
        #expect(contributions.outputParsers == ["ctest-output"])
        #expect(contributions.reportReaders == ["ctest-report"])
        let backend = try #require(contributions.packageBackends.first)
        #expect(backend.id == "ctest-packages" && backend.toolName == "ctool")
        #expect(backend.displayName.english == "CTest Packages")
        #expect(backend.installHint == LocalizedText("Install ctool", translations: ["de": "Installiere ctool"]))
        #expect(backend.packageFileNames == ["Ctest.toml", "Ctest.lock"])
        #expect(backend.dependencyKinds == ["normal", "dev"])
        #expect(backend.bareVersionIsExact && backend.addStyle == "swiftPackage")
        #expect(backend.functions == ["manifest", "readGraph", "search"])
        let server = try #require(contributions.languageServers.first)
        #expect(server.name == "ctest-lsp" && server.executable == "ctest-lsp" && server.arguments == ["--stdio"])
        #expect(server.languages == ["ctest"] && server.serverKey == "ctest-family" && server.priority == 5)
        #expect(server.restartsOnBuildServer && !server.restartsOnCompilationDatabase)
        #expect(server.tool == "ctest-lsp" && server.functions == ["prepare"])
        #expect(!contributions.isEmpty)
    }

    @Test func refusesAnotherABI() throws {
        #expect(throws: CLanguagePackError.incompatibleABI(LanguagePackVersion(CLanguagePack.abiVersion.major, CLanguagePack.abiVersion.minor + 1))) {
            try CLanguagePack(entry: try #require(c_test_old_pack_entry()), appVersion: "1.0.0")
        }
        #expect(throws: CLanguagePackError.noDescriptor) {
            try CLanguagePack(entry: try #require(c_test_empty_pack_entry()), appVersion: "1.0.0")
        }
    }

    @Test func comparesABIs() {
        let current = CLanguagePack.abiVersion
        #expect(CLanguagePack.isCompatible(current))
        #expect(!CLanguagePack.isCompatible(LanguagePackVersion(current.major + 1, 0)))
        if current.major == 0 {
            #expect(!CLanguagePack.isCompatible(LanguagePackVersion(0, current.minor + 1)))
            #expect(current.minor == 0 || !CLanguagePack.isCompatible(LanguagePackVersion(0, current.minor - 1)))
        }
    }
}
