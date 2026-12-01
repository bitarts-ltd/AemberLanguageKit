/**
    @file BuildEnvironmentLoader.swift
    @author Warren Mann
    @copyright Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Loads a project's build environment from its .aember folder.
    @details
    Provides the environment for the build system's processes: builds,
    tests and the compilation database generators, so a Makefile or
    CMakeLists can be configured through defines in it. Variables are
    KEY=VALUE lines, with comments and quoted values.

    Three layers, each over the one before: the host's own environment;
    the project's shared variables, .aember/{identifier}-env; and the
    project's active named environment (Debug, Release, Sanitizers...),
    .aember/{identifier}-env.{name}. The Build Environments dialog edits
    them. The active environment's name is in .aember/active-env, which
    is the user's own (.aember is kept out of git by default); with
    none, or one whose file is gone, only the shared variables apply.
    Every file is read and written through the project's file system.
*/

import Foundation

/// @brief Loads environment variables from .aember env files for
/// build system processes.
public enum BuildEnvironmentLoader {

    /// @brief The file naming the active environment
    public static let activeFileName = "active-env"

    /// @brief Load environment for a build system process.
    /// @detail
    /// Starts with the host's own environment, merges in the project's
    /// shared variables, then its active environment's.
    /// @param projectURL The project root directory
    /// @param identifier The build system identifier (e.g. "cmake")
    /// @param io The project's I/O
    /// @return Merged environment dictionary
    public static func loadEnvironment(projectURL: URL, identifier: String, io: ProjectIO) async -> [String: String] {
        let active = await activeEnvironment(projectURL: projectURL, identifier: identifier, fileSystem: io.fileSystem)
        return await loadEnvironment(projectURL: projectURL, identifier: identifier, environment: active, io: io)
    }

    /// @brief Load environment with a given named environment.
    /// @param projectURL The project root directory
    /// @param identifier The build system identifier (e.g. "cmake")
    /// @param environment The named environment laid over the shared
    /// variables, or nil for the shared variables only
    /// @param io The project's I/O
    /// @return Merged environment dictionary
    public static func loadEnvironment(projectURL: URL, identifier: String, environment name: String?, io: ProjectIO) async -> [String: String] {
        var environment = await io.processHost.environment()
        let shared = environmentFileURL(projectURL: projectURL, identifier: identifier)
        let named = name.map { environmentFileURL(projectURL: projectURL, identifier: identifier, environment: $0) }
        let files = await io.fileSystem.read([shared] + (named.map { [$0] } ?? []))
        for url in [shared] + (named.map { [$0] } ?? []) {
            guard let data = try? files[url]?.get(), let text = String(data: data, encoding: .utf8) else { continue }
            environment.merge(parse(text)) { _, new in new }
        }
        return environment
    }

    /// @brief The variables in one file.
    /// @param projectURL The project root directory
    /// @param identifier The build system identifier
    /// @param environment A named environment, or nil for the shared
    /// variables
    /// @param fileSystem The project's files
    /// @return The variables, none when there is no file
    public static func variables(projectURL: URL, identifier: String, environment: String? = nil, fileSystem: any ProjectFileSystem) async -> [String: String] {
        let url = environmentFileURL(projectURL: projectURL, identifier: identifier, environment: environment)
        guard let content = await fileSystem.readTextIfExists(url) else {
            return [:]
        }
        return parse(content)
    }

    /// @brief Parses KEY=VALUE lines.
    /// @detail
    /// Lines starting with # are comments, and values may be single-
    /// or double-quoted.
    /// @param content The text
    /// @return The variables
    public static func parse(_ content: String) -> [String: String] {
        var variables: [String: String] = [:]
        for line in content.components(separatedBy: .newlines) {
            let trimmed = line.trimmingCharacters(
                in: .whitespaces
            )
            // Skip comments and empty lines
            guard !trimmed.isEmpty,
                  !trimmed.hasPrefix("#") else {
                continue
            }
            // Parse KEY=VALUE format
            if let equalIndex = trimmed.firstIndex(of: "=") {
                let key = String(trimmed[..<equalIndex])
                var value = String(
                    trimmed[trimmed.index(after: equalIndex)...]
                )
                // Strip surrounding quotes (shell-style)
                if (value.hasPrefix("\"")
                    && value.hasSuffix("\""))
                    || (value.hasPrefix("'")
                        && value.hasSuffix("'")) {
                    value = String(
                        value.dropFirst().dropLast()
                    )
                }
                variables[key] = value
            }
        }
        return variables
    }

    // MARK: - Files

    /// @brief The file of the shared variables, or of an environment.
    /// @param projectURL The project root directory
    /// @param identifier The build system identifier
    /// @param environment A named environment, or nil for the shared
    /// variables
    /// @return .aember/{identifier}-env or .aember/{identifier}-env.{name}
    public static func environmentFileURL(
        projectURL: URL,
        identifier: String,
        environment: String? = nil
    ) -> URL {
        var name = "\(identifier)-env"
        if let environment {
            name += "." + environment
        }
        return projectURL
            .appendingPathComponent(".aember")
            .appendingPathComponent(name)
    }

    // MARK: - Named Environments

    /// @brief The project's named environments.
    /// @param projectURL The project root directory
    /// @param identifier The build system identifier
    /// @param fileSystem The project's files
    /// @return Their names, sorted
    public static func environments(projectURL: URL, identifier: String, fileSystem: any ProjectFileSystem) async -> [String] {
        let folder = projectURL.appendingPathComponent(".aember")
        let names = ((try? await fileSystem.contentsOfDirectory(at: folder)) ?? []).map(\.name)
        return environments(named: names, identifier: identifier)
    }

    /// @brief The named environments among the names in .aember.
    /// @param names The names of the items in .aember
    /// @param identifier The build system identifier
    /// @return The environments' names, sorted
    public static func environments(named names: [String], identifier: String) -> [String] {
        let prefix = "\(identifier)-env."
        return names
            .filter { $0.hasPrefix(prefix) && $0.count > prefix.count }
            .map { String($0.dropFirst(prefix.count)) }
            .filter(isValidEnvironmentName)
            .sorted { $0.localizedStandardCompare($1) == .orderedAscending }
    }

    /// @brief The project's active environment.
    /// @param projectURL The project root directory
    /// @param identifier The build system identifier
    /// @param fileSystem The project's files
    /// @return Its name, or nil when none is active or its file is gone
    public static func activeEnvironment(projectURL: URL, identifier: String, fileSystem: any ProjectFileSystem) async -> String? {
        let url = projectURL.appendingPathComponent(".aember").appendingPathComponent(activeFileName)
        guard let text = await fileSystem.readTextIfExists(url) else {
            return nil
        }
        let name = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard await environments(projectURL: projectURL, identifier: identifier, fileSystem: fileSystem).contains(name) else {
            return nil
        }
        return name
    }

    /// @brief Makes an environment the project's active one, or none.
    /// @param name The environment's name, or nil for the shared
    /// variables only
    /// @param projectURL The project root directory
    /// @param fileSystem The project's files
    /// @return Nothing
    /// @throws When .aember can't be written
    public static func setActiveEnvironment(_ name: String?, projectURL: URL, fileSystem: any ProjectFileSystem) async throws {
        let url = projectURL.appendingPathComponent(".aember").appendingPathComponent(activeFileName)
        guard let name else {
            do {
                try await fileSystem.delete(url)
            } catch where ProjectFileSystemError.isNoSuchFile(error) {
            }
            return
        }
        try await fileSystem.write(Data((name + "\n").utf8), to: url, options: ProjectWriteOptions(createsFolders: true))
    }

    /// @brief Whether a name can name an environment: not empty, and
    /// letters, digits, "-", "_" and "." only (not first), so it makes
    /// a file name.
    public static func isValidEnvironmentName(_ name: String) -> Bool {
        let allowed = CharacterSet.alphanumerics
            .union(CharacterSet(charactersIn: "-_."))
        return !name.isEmpty && !name.hasPrefix(".")
            && name.unicodeScalars.allSatisfy(allowed.contains)
    }
}
