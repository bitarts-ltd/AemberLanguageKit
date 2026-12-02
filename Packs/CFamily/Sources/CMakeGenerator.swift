/**
    @file CMakeGenerator.swift
    @author Warren Mann
    @copyright Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Generates compilation database using CMake's native support.
    @details
    CMake natively supports compilation database generation via the
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON flag. This generator runs cmake
    to configure the project in its build directory (made if missing),
    with the project's cmake build environment, and copies the generated
    compile_commands.json to .aember/. A cache left by the project at
    another path is cleared and the configuration run again. cmake runs
    on the project's host and the files are reached through its file
    system (ProjectIO).
*/

import Foundation
import AemberLanguageKit

/// @brief Error types for CMake generation.
/// @detail
/// cmake missing, and writing the database, are
/// CompilationDatabaseError's.
enum CMakeGeneratorError: Error, LocalizedError {
    case buildDirectoryCreationFailed(URL)
    case cmakeConfigurationFailed(String)
    case compilationDatabaseNotFound(URL)

    var errorDescription: String? {
        switch self {
        case .buildDirectoryCreationFailed(let url):
            return String(
                format: PackStrings.text("Failed to create build directory at %@").localized,
                url.path
            )
        case .cmakeConfigurationFailed(let output):
            return String(
                format: PackStrings.text("CMake configuration failed: %@").localized,
                output
            )
        case .compilationDatabaseNotFound(let url):
            return String(
                format: PackStrings.text("compile_commands.json not found at %@").localized,
                url.path
            )
        }
    }
}

/// @brief Generates compilation database using CMake.
struct CMakeGenerator {

    /// Path to the cmake executable, or nil to search for it
    private let executablePath: String?

    /// The project's files and where cmake runs
    private let io: ProjectIO

    /// @brief Create a generator.
    /// @param executablePath Path to the cmake executable, or nil to
    /// locate it at run time
    /// @param io The project's I/O
    /// @return Nothing
    init(executablePath: String? = nil, io: ProjectIO) {
        self.executablePath = executablePath
        self.io = io
    }

    /// @brief Generate compilation database for a CMake project.
    /// @details
    /// Runs cmake with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON to generate
    /// compile_commands.json in the build directory, then copies it to
    /// .aember/compile_commands.json.
    /// @param projectURL The project root directory
    /// @param buildDirectory Optional build directory name (default: "build")
    /// @param onOutput Optional callback for cmake output lines
    /// @return URL of the generated compile_commands.json file
    func generate(projectURL: URL, buildDirectory: String? = nil, onOutput: ((String) -> Void)? = nil) async throws -> URL {
        let fileSystem = io.fileSystem
        let buildDir = buildDirectory ?? "build"
        let buildDirURL = projectURL.appendingPathComponent(buildDir)

        // Create build directory if it doesn't exist
        if await !fileSystem.exists(buildDirURL) {
            do {
                try await fileSystem.createDirectory(at: buildDirURL, intermediates: true)
                onOutput?(String(format: PackStrings.text("Created build directory: %@").localized, buildDir))
            } catch {
                throw CMakeGeneratorError.buildDirectoryCreationFailed(buildDirURL)
            }
        }

        // Run cmake configuration
        do {
            try await runCMake(projectURL: projectURL, buildDirURL: buildDirURL, onOutput: onOutput)
        } catch CMakeGeneratorError.cmakeConfigurationFailed(let output) {
            // Check if error is due to stale cache from different source directory
            // l10n-exempt-begin: CMake's English output
            if output.contains("CMakeCache.txt directory") && output.contains("is different than the directory") {
                // l10n-exempt-end
                onOutput?(PackStrings.text("Detected stale CMake cache, cleaning build directory…").localized)
                try await cleanCMakeCache(in: buildDirURL)
                try await runCMake(projectURL: projectURL, buildDirURL: buildDirURL, onOutput: onOutput)
            } else {
                throw CMakeGeneratorError.cmakeConfigurationFailed(output)
            }
        }

        // Copy the generated compile_commands.json to .aember
        let generatedURL = buildDirURL.appendingPathComponent("compile_commands.json")
        let data: Data?
        do {
            data = try await fileSystem.readIfExists(generatedURL)
        } catch {
            throw CompilationDatabaseError.writeError(error)
        }
        guard let data else {
            throw CMakeGeneratorError.compilationDatabaseNotFound(generatedURL)
        }
        let destinationURL = try await CompilationDatabaseFile.write(data, projectURL: projectURL, fileSystem: fileSystem)
        onOutput?(PackStrings.text("Copied compilation database to .aember directory").localized)
        return destinationURL
    }

    // MARK: - Private Methods

    /// @brief Clean CMake cache files from the build directory.
    /// @detail
    /// Removes CMakeCache.txt and CMakeFiles directory to allow cmake to
    /// reconfigure from scratch. This is necessary when the project has been
    /// moved to a different location or the cache is stale.
    /// @param buildDirURL The build directory URL
    /// @return Nothing
    private func cleanCMakeCache(in buildDirURL: URL) async throws {
        let items = [buildDirURL.appendingPathComponent("CMakeCache.txt"), buildDirURL.appendingPathComponent("CMakeFiles")]
        let infos = await io.fileSystem.infos(at: items)
        for item in items where infos[item] != nil {
            try await io.fileSystem.delete(item)
        }
    }

    /// @brief Run cmake configuration command.
    /// @detail
    /// cmake runs on the project's host, with the project's cmake
    /// environment; its output and error output are passed on a line at
    /// a time as they arrive.
    /// @param projectURL The project root directory
    /// @param buildDirURL The build directory URL
    /// @param onOutput Optional callback for cmake output
    /// @return Nothing
    private func runCMake(projectURL: URL, buildDirURL: URL, onOutput: ((String) -> Void)?) async throws {
        guard let cmake = await executableURL() else {
            throw CompilationDatabaseError.toolNotFound("cmake")
        }
        let environment = await BuildEnvironmentLoader.loadEnvironment(projectURL: projectURL, identifier: "cmake", io: io)
        let launch = ProcessLaunch(executable: cmake, arguments: ["-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", projectURL.path], directory: buildDirURL, environment: environment)
        let outputLines = PipeLines()
        let errorLines = PipeLines()
        let status: Int32
        do {
            status = try await StreamedProcess.run(launch, on: io.processHost) { event in
                switch event {
                case .output(let data):
                    outputLines.receive(data).forEach { onOutput?($0) }
                case .errorOutput(let data):
                    errorLines.receive(data).forEach { onOutput?($0) }
                case .exited:
                    outputLines.finish()?.forEach { onOutput?($0) }
                    errorLines.finish()?.forEach { onOutput?($0) }
                @unknown default:
                    break
                }
            }
        } catch {
            throw CMakeGeneratorError.cmakeConfigurationFailed(error.localizedDescription)
        }
        if status != 0 {
            let allOutput = (outputLines.lines + errorLines.lines).joined(separator: "\n")
            throw CMakeGeneratorError.cmakeConfigurationFailed(allOutput)
        }
    }

    /// @brief cmake: the one given, else the one on the host's PATH.
    /// @return Its URL, or nil when it isn't installed
    private func executableURL() async -> URL? {
        if let executablePath {
            return URL(fileURLWithPath: executablePath)
        }
        return await io.processHost.findExecutable(named: "cmake")
    }
}

/// @brief Runs a process on a host, handing its events to a closure as
/// they arrive, and waits for it to exit.
enum StreamedProcess {

    /// @brief Runs a process to its end.
    /// @param launch What to start
    /// @param host Where it runs
    /// @param events Gets each event, in order, the exit last
    /// @return Its exit status
    /// @throws When it can't be started
    static func run(_ launch: ProcessLaunch, on host: any ProcessHost, events: @escaping @Sendable (ProcessEvent) -> Void) async throws -> Int32 {
        let exit = ExitWaiter()
        _ = try await host.spawn(launch) { event in
            events(event)
            if case .exited(let status) = event {
                exit.finish(status)
            }
        }
        return await exit.status()
    }

    /// @brief Holds a process's exit status until it is waited for
    private final class ExitWaiter: @unchecked Sendable {
        private let lock = NSLock()
        private var exitStatus: Int32?
        private var waiter: CheckedContinuation<Int32, Never>?

        func finish(_ status: Int32) {
            lock.lock()
            exitStatus = status
            let waiter = self.waiter
            self.waiter = nil
            lock.unlock()
            waiter?.resume(returning: status)
        }

        func status() async -> Int32 {
            await withCheckedContinuation { continuation in
                lock.lock()
                if let exitStatus {
                    lock.unlock()
                    continuation.resume(returning: exitStatus)
                    return
                }
                waiter = continuation
                lock.unlock()
            }
        }
    }
}

/// @brief Lines read from one of cmake's output pipes
/// @detail
/// Filled from the process's events, which arrive on a background
/// queue, and read once cmake has exited, so access is locked. A read can
/// end anywhere, even inside a multi-byte character, so bytes are held
/// back until their line ends.
private final class PipeLines: @unchecked Sendable {

    /// @brief Guards the lines, the unfinished line and the EOF flag
    private let lock = NSLock()

    /// @brief Lines read so far
    private var received: [String] = []

    /// @brief Bytes of the line still being read
    private var partialLine = Data()

    /// @brief Whether the pipe has reached EOF
    private var reachedEOF = false

    /// @brief Lines read so far, in order
    var lines: [String] {
        lock.lock()
        defer { lock.unlock() }
        return received
    }

    /// @brief Takes a chunk of output and cuts off the lines it finishes
    /// @detail
    /// Lines end at a line feed or carriage return, neither of which can
    /// occur inside a UTF-8 sequence. Empty lines are dropped, which also
    /// covers a CR LF pair, even one split across two reads.
    /// @param data The bytes read
    /// @return The lines this chunk finished, in order
    func receive(_ data: Data) -> [String] {
        lock.lock()
        defer { lock.unlock() }
        partialLine.append(data)
        var finished: [String] = []
        var start = partialLine.startIndex
        while let end = partialLine[start...].firstIndex(
            where: { $0 == 0x0A || $0 == 0x0D }
        ) {
            if end > start {
                finished.append(String(
                    decoding: partialLine[start..<end], as: UTF8.self
                ))
            }
            start = end + 1
        }
        partialLine.removeSubrange(partialLine.startIndex..<start)
        received.append(contentsOf: finished)
        return finished
    }

    /// @brief Notes that the pipe reached EOF
    /// @return The last, unterminated line if there was one (or an empty
    /// array) the first time it is called, nil after that
    func finish() -> [String]? {
        lock.lock()
        defer { lock.unlock() }
        guard !reachedEOF else { return nil }
        reachedEOF = true
        guard !partialLine.isEmpty else { return [] }
        let last = String(decoding: partialLine, as: UTF8.self)
        partialLine = Data()
        received.append(last)
        return [last]
    }
}
