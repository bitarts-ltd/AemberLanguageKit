/**
    @file XcodeBuildServerManager.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    Manages xcode-build-server integration for Xcode projects.
    @details
    xcode-build-server implements the Build Server Protocol (BSP),
    allowing sourcekit-lsp to query Xcode's build system directly for
    index data. This avoids the need to generate a compilation database
    by running a full xcodebuild. When a buildServer.json file is
    present in the project root, sourcekit-lsp automatically connects
    to the build server for full LSP support.

    It is found on the project's host (PATH, then Homebrew's folders)
    and run there, through the project's I/O.

    Install xcode-build-server via: brew install xcode-build-server
*/

import Foundation
import AemberLanguageKit

/// @brief Error types for xcode-build-server operations.
enum XcodeBuildServerError: Error, LocalizedError {
    case notInstalled
    case configFailed(String)
    case noProjectOrWorkspace
    case noSchemeAvailable

    var errorDescription: String? {
        switch self {
        case .notInstalled:
            return PackStrings.text("xcode-build-server is not installed. Install via: brew install xcode-build-server").localized
        case .configFailed(let output):
            return String(
                format: PackStrings.text("xcode-build-server config failed: %@").localized,
                output
            )
        case .noProjectOrWorkspace:
            return PackStrings.text("No .xcodeproj or .xcworkspace found").localized
        case .noSchemeAvailable:
            return PackStrings.text("No build scheme available").localized
        }
    }
}

/// @brief Manages xcode-build-server for Xcode project LSP support.
struct XcodeBuildServerManager {

    /// Path to xcode-build-server, or nil to search for it
    private let executablePath: String?

    /// Path to xcodebuild, used to list schemes
    private let xcodebuildPath: String

    /// The project's I/O, where xcode-build-server runs
    private let io: ProjectIO

    /// Where Homebrew puts xcode-build-server, searched after PATH
    static let searchDirectories = ["/opt/homebrew/bin", "/usr/local/bin"]

    /// @brief Create a manager.
    /// @param executablePath Path to xcode-build-server, or nil to search
    /// PATH and well-known locations. When set, only this path is used.
    /// @param xcodebuildPath Path to xcodebuild for scheme detection
    /// @param io The project's I/O
    /// @return Nothing
    init(executablePath: String? = nil, xcodebuildPath: String = "/usr/bin/xcodebuild", io: ProjectIO) {
        self.executablePath = executablePath
        self.xcodebuildPath = xcodebuildPath
        self.io = io
    }

    /// @brief Check if xcode-build-server is installed on the project's
    /// host.
    /// @return Path to the executable if found, nil otherwise
    func findExecutable() async -> URL? {
        if let executablePath {
            let url = URL(fileURLWithPath: executablePath)
            guard let info = try? await io.fileSystem.info(at: url), !info.isDirectory, info.isExecutable else {
                return nil
            }
            return url
        }
        return await io.processHost.findExecutable(named: "xcode-build-server", also: Self.searchDirectories)
    }

    /// @brief Generate buildServer.json for an Xcode project.
    /// @detail
    /// Runs xcode-build-server config to create a buildServer.json
    /// file in the project root. sourcekit-lsp will discover this file
    /// automatically and use xcode-build-server as its build server,
    /// getting full index data from Xcode's build system.
    /// @param projectURL The project root directory
    /// @param workspace Optional workspace name (e.g., "Foo.xcworkspace")
    /// @param project Optional project name (e.g., "Foo.xcodeproj")
    /// @param scheme Optional scheme name; XcodeProjectLookup's if nil
    /// @param onOutput Optional callback for status messages
    /// @return URL of the generated buildServer.json file
    func configure(projectURL: URL, workspace: String? = nil, project: String? = nil, scheme: String? = nil, onOutput: ((String) -> Void)? = nil) async throws -> URL {
        guard let executableURL = await findExecutable() else {
            throw XcodeBuildServerError.notInstalled
        }

        // Determine workspace or project path
        let (useWorkspace, useProject) = try await determineProjectType(projectURL: projectURL, workspace: workspace, project: project)

        // Detect scheme if not provided
        let useScheme: String
        if let providedScheme = scheme {
            useScheme = providedScheme
        } else {
            useScheme = try await detectScheme(projectURL: projectURL, workspace: useWorkspace, project: useProject, onOutput: onOutput)
        }

        onOutput?(String(format: PackStrings.text("Configuring xcode-build-server with scheme: %@").localized, useScheme))

        // Build arguments for xcode-build-server config
        var args = ["config", "-scheme", useScheme]
        if let ws = useWorkspace {
            args.append(contentsOf: ["-workspace", projectURL.appendingPathComponent(ws).path])
        } else if let proj = useProject {
            args.append(contentsOf: ["-project", projectURL.appendingPathComponent(proj).path])
        }

        // Run xcode-build-server config on the project's host
        let launch = ProcessLaunch(executable: executableURL, arguments: args, directory: projectURL)
        guard let result = try await io.processHost.run(launch) else {
            throw XcodeBuildServerError.configFailed("")
        }
        if result.status != 0 {
            let errorOutput = String(data: result.errorOutput, encoding: .utf8) ?? ""
            let stdOutput = String(data: result.output, encoding: .utf8) ?? ""
            throw XcodeBuildServerError.configFailed(errorOutput.isEmpty ? stdOutput : errorOutput)
        }

        let buildServerJSON = projectURL.appendingPathComponent("buildServer.json")
        guard await io.fileSystem.exists(buildServerJSON) else {
            throw XcodeBuildServerError.configFailed(PackStrings.text("buildServer.json was not created").localized)
        }

        onOutput?(PackStrings.text("xcode-build-server configured successfully. sourcekit-lsp will use Xcode's build system for indexing.").localized)

        return buildServerJSON
    }

    // MARK: - Private Methods

    /// @brief Determine which workspace or project to configure.
    /// @param projectURL The project root directory
    /// @param workspace The workspace, if given
    /// @param project The project, if given
    /// @return The given workspace, else the given project, else
    /// XcodeProjectLookup's choice
    /// @throws XcodeBuildServerError.noProjectOrWorkspace when there
    /// is none
    private func determineProjectType(projectURL: URL, workspace: String?, project: String?) async throws -> (workspace: String?, project: String?) {
        if let ws = workspace {
            return (ws, nil)
        }
        if let proj = project {
            return (nil, proj)
        }
        guard let found = await XcodeProjectLookup.container(in: projectURL, fileSystem: io.fileSystem) else {
            throw XcodeBuildServerError.noProjectOrWorkspace
        }
        return found
    }

    /// @brief Detect the scheme with XcodeProjectLookup.
    /// @param projectURL The project root directory
    /// @param workspace The workspace, if any
    /// @param project The project, if no workspace
    /// @param onOutput Optional callback, told the scheme chosen
    /// @return The scheme
    /// @throws XcodeBuildServerError.noSchemeAvailable when xcodebuild
    /// lists none
    private func detectScheme(projectURL: URL, workspace: String?, project: String?, onOutput: ((String) -> Void)?) async throws -> String {
        let lookup = XcodeProjectLookup(xcodebuildPath: xcodebuildPath, io: io)
        guard let scheme = await lookup.scheme(in: projectURL, workspace: workspace, project: project) else {
            throw XcodeBuildServerError.noSchemeAvailable
        }
        onOutput?(String(format: PackStrings.text("Detected scheme: %@").localized, scheme))
        return scheme
    }
}
