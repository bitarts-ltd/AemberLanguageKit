/**
    @file SwiftPack.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Aember's Swift language pack.
    @details
    - A language: Swift (.swift, swift scripts), with tree-sitter-swift
      compiled in (Grammar/src) and Aember's highlights query for it
      (Queries/).
    - A language server: sourcekit-lsp, found on the project's host
      where Xcode or the Command Line Tools put it (/usr/bin, `xcrun
      --find`, Xcode's default toolchain). A Swift package needs nothing more; another
      project without xcode-build-server's buildServer.json is told to
      read the compilation database in .aember. It restarts when
      xcode-build-server is configured.
    - Build systems: Swift packages (100) and Xcode projects and
      workspaces (500), each configuring xcode-build-server when it is
      installed; an Xcode project without it gets a compilation
      database from xcodebuild's log (XcodeGenerator).
    - A package manager: SwiftPM (SwiftPMBackend), searching the Swift
      Package Index and the registries SwiftPM is set up with
      (SwiftPackageSearch), checking for updates with git tags and
      registry releases (SwiftPMChecks), and removing dependencies from
      Package.swift itself (SwiftPMManifestEditor, which parses with the
      tree-sitter runtime compiled into the pack, Grammar/runtime).

    Its text is in Strings.xcstrings, turned into PackStrings by
    Scripts/pack-strings.py.
*/

import Foundation
import AemberLanguageKit
#if canImport(TreeSitterSwift)
import TreeSitterSwift
#endif

/// @brief The Swift pack
final class SwiftPack: LanguagePack {

    let manifest = LanguagePackManifest(
        id: "swift",
        name: "Swift",
        version: LanguagePackVersion(1, 0, 0),
        summary: PackStrings.text("Swift files, sourcekit-lsp, Swift packages and Xcode projects"),
        author: "BitArts",
        homepage: URL(string: "https://bitarts.us/aember")
    )

    var languages: [LanguageDefinition] {
        [
            LanguageDefinition(
                id: "swift",
                displayName: "Swift",
                extensions: ["swift"],
                shebangInterpreters: ["swift"],
                lspLanguageID: "swift",
                lineComment: "//",
                blockComment: (start: "/*", end: "*/"),
                docComment: "///",
                grammar: Grammar(tree_sitter_swift, abiVersion: 15),
                queries: PackQueries.queries,
                codeGraph: PackCodeGraph.swift
            ),
        ]
    }

    var languageServers: [LanguageServerDefinition] {
        [
            LanguageServerDefinition(
                name: "sourcekit-lsp",
                executable: "sourcekit-lsp",
                languages: ["swift"],
                installGuidance: PackStrings.text("sourcekit-lsp is included with Xcode.\n\nInstall Xcode from the App Store, or install Command Line Tools:\n\n  xcode-select --install"),
                restartTriggers: [.buildServerConfigured],
                locate: { io in await Self.locateSourceKitLSP(io: io) },
                projectArguments: { root, arguments, io in
                    await Self.sourceKitArguments(arguments, for: root, fileSystem: io.fileSystem)
                }
            ),
        ]
    }

    var buildSystems: [BuildSystemProvider] {
        [
            BuildSystemProvider(SwiftPMBuildSystem.self, priority: 100),
            BuildSystemProvider(XcodeBuildSystem.self, priority: 500),
        ]
    }

    var packageBackends: [PackageBackend.Type] {
        [SwiftPMBackend.self]
    }

    var buildOutputParsers: [BuildOutputParserProvider] {
        [BuildOutputParserProvider(identifier: "swift-tests") { SwiftTestOutputParser() }]
    }

    var buildReportReaders: [BuildReportReader] {
        [XcodeResultBundleReader.reader]
    }

    // MARK: - sourcekit-lsp

    /// Where Xcode's default toolchain keeps sourcekit-lsp
    static let xcodeSourceKitLSP = "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin/sourcekit-lsp"

    /// Where the active toolchain's sourcekit-lsp is
    static let usrBinSourceKitLSP = "/usr/bin/sourcekit-lsp"

    /// @brief Finds sourcekit-lsp on the project's host: /usr/bin's
    /// (the active toolchain's), else the one `xcrun --find` names, else
    /// Xcode's default toolchain's.
    /// @param io The project's I/O
    /// @param usrBin The active toolchain's path; tests give their own
    /// @param xcode Xcode's default toolchain's path; tests give their
    /// own
    /// @return Its URL, or nil when none is installed
    static func locateSourceKitLSP(io: ProjectIO, usrBin: String = usrBinSourceKitLSP, xcode: String = xcodeSourceKitLSP) async -> URL? {
        let fixed = [usrBin, xcode].map { URL(fileURLWithPath: $0) }
        let infos = await io.fileSystem.infos(at: fixed)
        func isExecutable(_ info: ProjectFileInfo?) -> Bool {
            info.map { !$0.isDirectory && $0.isExecutable } ?? false
        }
        if isExecutable(infos[fixed[0]]) {
            return fixed[0]
        }
        let launch = ProcessLaunch(executable: URL(fileURLWithPath: "/usr/bin/xcrun"), arguments: ["--find", "sourcekit-lsp"], errorOutput: .discarded)
        if let result = try? await io.processHost.run(launch), result.status == 0 {
            let path = String(decoding: result.output, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
            if !path.isEmpty, isExecutable(try? await io.fileSystem.info(at: URL(fileURLWithPath: path))) {
                return URL(fileURLWithPath: path)
            }
        }
        return isExecutable(infos[fixed[1]]) ? fixed[1] : nil
    }

    /// @brief sourcekit-lsp's arguments for a project: a Swift package,
    /// or a project xcode-build-server is configured for (buildServer.json),
    /// needs none; another reads the compilation database in .aember.
    /// @param arguments The server's arguments
    /// @param root The project's root
    /// @param fileSystem The project's files
    /// @return The arguments
    static func sourceKitArguments(_ arguments: [String], for root: URL, fileSystem: any ProjectFileSystem) async -> [String] {
        let marks = [root.appendingPathComponent("Package.swift"), root.appendingPathComponent("buildServer.json")]
        let found = await fileSystem.infos(at: marks)
        return found.isEmpty ? arguments + ["--compilation-db-search-path=.aember"] : arguments
    }
}

// MARK: - What Aember Asks of the Backend

extension SwiftPMBackend {

    /// Package.swift and Package.resolved, watched for changes
    static let packageFileNames = ["Package.swift", "Package.resolved"]

    /// Packages are added with their sources, rule kinds and products
    static let addStyle = PackageAddStyle.swiftPackage

    /// The Swift Package Index's list, shared so it's read once
    static let packageIndex = SwiftPackageIndexSearch()

    /// @brief The Swift Package Index, for the Add Package sheet when no
    /// project is given: it lists no git tags.
    /// @return The source
    static func searchSource() -> PackageSearchSource? {
        packageIndex
    }

    /// @brief Search, a git URL and a folder, and a registry identity
    /// when SwiftPM is set up with a registry.
    /// @param folder The package's folder
    /// @param io The project's I/O, for the registries
    /// @return The sources
    static func addSources(in folder: URL, io: ProjectIO) async -> [PackageAddSource] {
        await SwiftRegistryConfiguration.load(for: folder, io: io).isEmpty ? [.search, .url, .folder] : PackageAddSource.allCases
    }

    /// @brief The Swift Package Index for a search or a URL (whose
    /// versions it knows), the registries for an identity, none for a
    /// folder.
    /// @param source The source
    /// @param folder The package's folder, for its registries and where
    /// git lists tags
    /// @param io The project's I/O
    /// @return The search source
    static func searchSource(for source: PackageAddSource, in folder: URL, io: ProjectIO) async -> PackageSearchSource? {
        switch source {
        case .search, .url:
            return SwiftProjectPackageSearch(index: packageIndex, runner: ProcessPackageToolRunner(processHost: io.processHost), folder: folder)
        case .registry:
            return SwiftRegistrySearch(configuration: await SwiftRegistryConfiguration.load(for: folder, io: io))
        case .folder:
            return nil
        }
    }
}

#if !SWIFT_PACKAGE
/// @brief Hands Aember the pack. Left out of SwiftPM builds, where the
/// pack is a module the SDK's tests link with the other packs.
/// @return The pack, retained
@_cdecl("aember_language_pack")
public func aemberLanguagePack() -> UnsafeMutableRawPointer {
    LanguagePackAPI.export(SwiftPack())
}
#endif
