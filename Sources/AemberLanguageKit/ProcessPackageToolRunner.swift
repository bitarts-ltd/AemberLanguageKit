/**
    @file ProcessPackageToolRunner.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Running package managers' tools on a project's process host
    @details
    The runner Aember gives backends, and one a pack can make itself
    for what runs outside a backend (a search listing a repository's
    git tags). A tool is found on the host (ProcessHost.findExecutable,
    with the folders package managers install themselves in), run in
    the folder given with that tool's folder first on the PATH, and
    stopped after two minutes.
*/

import Foundation

/// @brief Runs tools as processes on a project's host.
public final class ProcessPackageToolRunner: PackageToolRunner, @unchecked Sendable {

    /// The most seconds one command gets
    public static let timeout: TimeInterval = 120

    /// Where tools install themselves besides the common folders
    public static let toolDirectories = ["~/.cargo/bin", "~/.volta/bin", "~/.bun/bin"]

    /// Gives the host the tools run on, when one runs
    private let host: @Sendable () -> any ProcessHost

    /// @brief A runner on a host.
    /// @param processHost Where the tools run
    /// @return The runner
    public convenience init(processHost: any ProcessHost) {
        self.init(host: { processHost })
    }

    /// @brief A runner on whatever host a closure gives when a tool
    /// runs, for a project that may move.
    /// @param host Gives the host
    /// @return The runner
    public init(host: @escaping @Sendable () -> any ProcessHost) {
        self.host = host
    }

    public func find(_ tool: String) async -> URL? {
        await host().findExecutable(named: tool, also: Self.toolDirectories)
    }

    public func run(_ tool: String, arguments: [String], in folder: URL) async throws -> PackageToolResult {
        let host = host()
        guard let executable = await host.findExecutable(named: tool, also: Self.toolDirectories) else {
            throw PackageError.toolMissing(tool)
        }
        let launch = ProcessLaunch(executable: executable, arguments: arguments, directory: folder, pathPrefix: [executable.deletingLastPathComponent().path])
        let result: ProcessRunResult?
        do {
            result = try await host.run(launch, timeout: Self.timeout)
        } catch {
            throw PackageError.toolMissing(tool)
        }
        guard let result else {
            throw PackageError.timedOut(([tool] + arguments).joined(separator: " "))
        }
        return PackageToolResult(status: result.status, output: result.output, errorText: String(decoding: result.errorOutput, as: UTF8.self))
    }
}
