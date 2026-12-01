/**
    @file NinjaGenerator.swift
    @author Warren Mann
    @copyright Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Generates compilation database using Ninja's native support.
    @details
    Ninja build system has built-in support for compilation database
    export via the `-t compdb` tool. This generator runs it in the build
    directory (the one given, else the first of
    `NinjaBuildSystem.buildDirectories` with a build.ninja or
    rules.ninja, as the detector finds it) and writes what it prints to
    .aember/compile_commands.json.
*/

import Foundation
import AemberLanguageKit

/// @brief Error types for Ninja generation.
/// @detail
/// ninja missing, no compile commands, and writing the database, are
/// CompilationDatabaseError's.
enum NinjaGeneratorError: Error, LocalizedError {
    case buildDirectoryNotFound(URL)
    case ninjaCommandFailed(String)

    var errorDescription: String? {
        switch self {
        case .buildDirectoryNotFound(let url):
            return String(
                format: PackStrings.text("Ninja build directory not found at %@").localized,
                url.path
            )
        case .ninjaCommandFailed(let output):
            return String(
                format: PackStrings.text("Ninja compdb command failed: %@").localized,
                output
            )
        }
    }
}

/// @brief Generates compilation database using Ninja.
struct NinjaGenerator {

    /// Path to the ninja executable, or nil to search for it
    private let executablePath: String?

    /// The project's files and where ninja runs
    private let io: ProjectIO

    /// @brief Create a generator.
    /// @param executablePath Path to the ninja executable, or nil to
    /// locate it at run time
    /// @param io The project's I/O
    /// @return Nothing
    init(executablePath: String? = nil, io: ProjectIO) {
        self.executablePath = executablePath
        self.io = io
    }

    /// @brief Generate compilation database for a Ninja project.
    /// @details
    /// Runs ninja -t compdb to export compilation database in JSON
    /// format, then writes it to .aember/compile_commands.json.
    /// @param projectURL The project root directory
    /// @param buildDirectory Optional build directory name
    /// @param onOutput Optional callback for ninja output lines
    /// @return URL of the generated compile_commands.json file
    func generate(projectURL: URL, buildDirectory: String? = nil, onOutput: ((String) -> Void)? = nil) async throws -> URL {
        let buildDir: URL
        if let buildDirName = buildDirectory {
            buildDir = projectURL.appendingPathComponent(buildDirName)
        } else {
            // Look for build.ninja in project root or common build directories
            buildDir = try await findBuildDirectory(in: projectURL)
        }

        guard await io.fileSystem.exists(buildDir) else {
            throw NinjaGeneratorError.buildDirectoryNotFound(buildDir)
        }

        onOutput?(PackStrings.text("Running ninja to generate compilation database…").localized)
        let jsonOutput = try await runNinjaCompdb(projectURL: projectURL, buildDirURL: buildDir, onOutput: onOutput)
        guard !jsonOutput.isEmpty else {
            throw CompilationDatabaseError.noCompilationCommands
        }
        let destinationURL = try await CompilationDatabaseFile.write(Data(jsonOutput.utf8), projectURL: projectURL, fileSystem: io.fileSystem)
        onOutput?(PackStrings.text("Generated compilation database").localized)
        return destinationURL
    }

    // MARK: - Private Methods

    /// @brief Find the build directory with the Ninja build's files.
    /// @param projectURL The project root directory
    /// @return URL of the build directory
    private func findBuildDirectory(in projectURL: URL) async throws -> URL {
        guard let system = await NinjaBuildSystem.detect(in: projectURL, io: io) else {
            throw NinjaGeneratorError.buildDirectoryNotFound(projectURL)
        }
        return system.buildDirectory.map { projectURL.appendingPathComponent($0) } ?? projectURL
    }

    /// @brief Run ninja -t compdb command.
    /// @detail
    /// ninja runs on the project's host, with the project's ninja
    /// environment.
    /// @param projectURL The project root, for its build environment
    /// @param buildDirURL The build directory URL
    /// @param onOutput Optional callback for output
    /// @return JSON output as string
    private func runNinjaCompdb(projectURL: URL, buildDirURL: URL, onOutput: ((String) -> Void)?) async throws -> String {
        let ninja: URL? = if let executablePath { URL(fileURLWithPath: executablePath) } else { await io.processHost.findExecutable(named: "ninja") }
        guard let ninja else {
            throw CompilationDatabaseError.toolNotFound("ninja")
        }
        let environment = await BuildEnvironmentLoader.loadEnvironment(projectURL: projectURL, identifier: "ninja", io: io)
        let launch = ProcessLaunch(executable: ninja, arguments: ["-C", buildDirURL.path, "-t", "compdb"], environment: environment)
        let result: ProcessRunResult
        do {
            guard let finished = try await io.processHost.run(launch) else {
                throw NinjaGeneratorError.ninjaCommandFailed(PackStrings.text("Unknown error").localized)
            }
            result = finished
        } catch let error as NinjaGeneratorError {
            throw error
        } catch {
            throw NinjaGeneratorError.ninjaCommandFailed(error.localizedDescription)
        }
        guard let jsonOutput = String(data: result.output, encoding: .utf8) else {
            throw NinjaGeneratorError.ninjaCommandFailed("Invalid UTF-8 output")
        }
        // Report stderr output, if any
        if let errorOutput = String(data: result.errorOutput, encoding: .utf8), !errorOutput.isEmpty {
            onOutput?(errorOutput)
        }
        if result.status != 0 {
            let errorMessage = String(data: result.errorOutput, encoding: .utf8) ?? PackStrings.text("Unknown error").localized
            throw NinjaGeneratorError.ninjaCommandFailed(errorMessage)
        }
        return jsonOutput
    }
}
