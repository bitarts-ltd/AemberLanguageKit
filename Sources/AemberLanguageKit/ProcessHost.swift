/**
    @file ProcessHost.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief The interface every process a project starts goes through.
    @details
    Language servers, builds and package managers' tools run where the
    project's files are: on this Mac or, later, on another machine
    reached through aember-server (plans-todo/server). They start
    through the window's ProcessHost (ProjectWindowController
    .processHost), never through Process or posix_spawn, so the same
    code works wherever they run.

    A process is described by a ProcessLaunch: the program and its
    arguments (no shell), the working folder, the environment, and what
    its standard input and error are. Its output, error output and exit
    come as ProcessEvents, in order, the exit last, after all output.
    Writing to its input is queued, so a process that stops reading
    can't block the caller. Each process gets a process group of its
    own when asked, so a signal reaches what it started too.

    Defined in the SDK so language packs start their tools through it
    too. Aember's LocalProcessHost is the implementation on the Mac;
    tests supply fakes.
*/

import Foundation

/// @brief How a process is to be started.
public struct ProcessLaunch: Sendable, Equatable {

    /// @brief Where a process's standard input comes from
    public enum Input: Sendable, Equatable {
        /// Nothing: it reads end of file
        case null
        /// Whatever HostedProcess.write sends
        case pipe
    }

    /// @brief Where a process's standard error goes
    public enum ErrorOutput: Sendable, Equatable {
        /// Delivered apart, as .errorOutput events
        case separate
        /// Into standard output, as a terminal shows them
        case merged
        /// Nowhere
        case discarded
    }

    /// The program
    public var executable: URL

    /// Its arguments, without the program's name
    public var arguments: [String]

    /// Its working folder; nil for the host's default
    public var directory: URL?

    /// The whole environment; nil for the host's own
    public var environment: [String: String]?

    /// Folders put first on PATH, in this order, after the environment
    /// is chosen (the folder of a language server written as a Node
    /// script, so `#!/usr/bin/env node` finds the node beside it)
    public var pathPrefix: [String]

    /// Its standard input
    public var input: Input

    /// Its standard error
    public var errorOutput: ErrorOutput

    /// Whether it gets a process group of its own, so a signal reaches
    /// the processes it starts
    public var ownsProcessGroup: Bool

    /// @brief A launch.
    /// @return The launch: no input, separate error output, a group of
    /// its own
    public init(executable: URL, arguments: [String] = [], directory: URL? = nil, environment: [String: String]? = nil, pathPrefix: [String] = [], input: Input = .null, errorOutput: ErrorOutput = .separate, ownsProcessGroup: Bool = true) {
        self.executable = executable
        self.arguments = arguments
        self.directory = directory
        self.environment = environment
        self.pathPrefix = pathPrefix
        self.input = input
        self.errorOutput = errorOutput
        self.ownsProcessGroup = ownsProcessGroup
    }

    /// @brief An environment with folders put first on its PATH.
    /// @detail
    /// A folder already on PATH isn't added again.
    /// @param environment The environment
    /// @param prefix The folders
    /// @return The environment
    public static func environment(_ environment: [String: String], prefixingPATHWith prefix: [String]) -> [String: String] {
        guard !prefix.isEmpty else { return environment }
        var result = environment
        let path = environment["PATH"] ?? "/usr/bin:/bin:/usr/sbin:/sbin"
        let existing = path.split(separator: ":").map(String.init)
        let added = prefix.filter { !existing.contains($0) }
        result["PATH"] = (added + existing).joined(separator: ":")
        return result
    }
}

/// @brief What a started process reports
public enum ProcessEvent: Sendable, Equatable {

    /// Bytes it wrote to standard output (or to both, merged)
    case output(Data)

    /// Bytes it wrote to standard error, when separate
    case errorOutput(Data)

    /// It ended, after all its output: its exit status, or 128 + the
    /// signal that ended it
    case exited(Int32)
}

/// @brief A process a host started.
public protocol HostedProcess: AnyObject, Sendable {

    /// @brief Queues bytes for its standard input.
    /// @detail
    /// Does nothing after closeInput() or once it has ended.
    /// @param data The bytes
    /// @return Nothing
    func write(_ data: Data)

    /// @brief Closes its standard input after what was queued.
    /// @return Nothing
    func closeInput()

    /// @brief Sends it a signal: to its group when it has its own.
    /// @param signal The signal (SIGTERM)
    /// @return Nothing
    func signal(_ signal: Int32)
}

/// @brief Where a project's processes run.
public protocol ProcessHost: AnyObject, Sendable {

    /// @brief Starts a process.
    /// @param launch What to start and how
    /// @param events Called with what it reports, in order, the exit
    /// last, on a background queue of the host's
    /// @return The process
    /// @throws When it can't be started
    func spawn(_ launch: ProcessLaunch, events: @escaping @Sendable (ProcessEvent) -> Void) async throws -> HostedProcess

    /// @brief Finds a program on the host's PATH.
    /// @detail
    /// The folders given are the host's: "~" is the home folder of the
    /// user the host runs as, and a component that is just "*" stands
    /// for every folder there, in descending numeric order, so the
    /// newest of numbered versions comes first
    /// ("~/.nvm/versions/node/*/bin").
    /// @param name The program's name
    /// @param also More folders to look in ("~/.cargo/bin")
    /// @return Its path, or nil if it isn't there
    func findExecutable(named name: String, also: [String]) async -> URL?

    /// @brief The host's own environment, which a process gets when its
    /// launch gives none.
    /// @detail
    /// HOME in it is the home folder of the user the host runs as.
    /// @return The variables
    func environment() async -> [String: String]
}

extension ProcessHost {

    /// @brief Finds a program on the host's PATH alone.
    /// @param name The program's name
    /// @return Its path, or nil if it isn't there
    public func findExecutable(named name: String) async -> URL? {
        await findExecutable(named: name, also: [])
    }

    /// @brief The home folder of the user the host runs as.
    /// @return HOME, or nil when the host has none
    public func homeDirectory() async -> URL? {
        guard let home = await environment()["HOME"], !home.isEmpty else { return nil }
        return URL(fileURLWithPath: home, isDirectory: true)
    }

    /// @brief Runs a process to its end, collecting what it printed.
    /// @param launch What to start; its input is null
    /// @param timeout Seconds to wait before stopping it (SIGKILL to its
    /// group); nil waits for ever
    /// @return Its exit status, output and error output, or nil when it
    /// timed out
    /// @throws When it can't be started
    public func run(_ launch: ProcessLaunch, timeout: TimeInterval? = nil) async throws -> ProcessRunResult? {
        let collector = ProcessOutputCollector()
        let started = try await spawn(launch) { event in
            collector.receive(event)
        }
        return await collector.result(of: started, timeout: timeout)
    }
}

/// @brief What a run of a process printed and how it ended
public struct ProcessRunResult: Sendable, Equatable {

    /// The exit status, or 128 + the signal that ended it
    public var status: Int32

    /// Its standard output
    public var output: Data

    /// Its standard error
    public var errorOutput: Data

    /// @brief A result.
    /// @param status The exit status
    /// @param output Standard output
    /// @param errorOutput Standard error
    /// @return The result
    public init(status: Int32, output: Data, errorOutput: Data) {
        self.status = status
        self.output = output
        self.errorOutput = errorOutput
    }
}

/// @brief Collects a process's events until it exits.
public final class ProcessOutputCollector: @unchecked Sendable {

    private let lock = NSLock()
    private var output = Data()
    private var errorOutput = Data()
    private var status: Int32?
    private var waiter: CheckedContinuation<ProcessRunResult?, Never>?

    /// @brief A collector with nothing yet.
    public init() {}

    /// @brief Takes an event.
    /// @param event The event
    /// @return Nothing
    public func receive(_ event: ProcessEvent) {
        lock.lock()
        switch event {
        case .output(let data):
            output.append(data)
        case .errorOutput(let data):
            errorOutput.append(data)
        case .exited(let code):
            status = code
        }
        let finished = finishedResult()
        let waiter = finished == nil ? nil : self.waiter
        if finished != nil {
            self.waiter = nil
        }
        lock.unlock()
        waiter?.resume(returning: finished)
    }

    /// @brief Waits for the exit.
    /// @param process The process, signalled on a timeout
    /// @param timeout Seconds to wait, or nil
    /// @return The result, or nil on a timeout
    public func result(of process: HostedProcess, timeout: TimeInterval?) async -> ProcessRunResult? {
        await withCheckedContinuation { continuation in
            lock.lock()
            if let finished = finishedResult() {
                lock.unlock()
                continuation.resume(returning: finished)
                return
            }
            waiter = continuation
            lock.unlock()
            guard let timeout else { return }
            DispatchQueue.global().asyncAfter(deadline: .now() + timeout) { [self] in
                lock.lock()
                let waiter = self.waiter
                self.waiter = nil
                lock.unlock()
                guard let waiter else { return }
                process.signal(SIGKILL)
                waiter.resume(returning: nil)
            }
        }
    }

    /// @brief The result once the process has exited; under the lock.
    private func finishedResult() -> ProcessRunResult? {
        status.map { ProcessRunResult(status: $0, output: output, errorOutput: errorOutput) }
    }
}
