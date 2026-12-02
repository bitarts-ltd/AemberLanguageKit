/**
    @file DiskProjectIO.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief A ProjectIO on this Mac's disk and processes, for the packs'
    tests.
    @details
    Packs read and run everything through the ProjectIO Aember hands
    them. Their tests work on temporary folders and fake tool scripts,
    so they get this one: DiskProjectFileSystem calls FileManager, and
    DiskProcessHost runs Process and finds programs on PATH and in the
    folders given ("~" and "*" expanded, as a host does). Neither
    watches; Aember's own implementations are what ship. A test can
    also count the calls, or give a host whose environment it chose.
*/

import Foundation
import AemberLanguageKit

extension ProjectIO {

    /// @brief This Mac's disk and processes.
    public static var disk: ProjectIO {
        ProjectIO(fileSystem: DiskProjectFileSystem(), processHost: DiskProcessHost())
    }
}

/// @brief A context for build systems' tests: this Mac's I/O and the
/// fake tools given.
public struct DiskBuildContext: BuildSystemContext {

    /// The project's I/O
    public var io: ProjectIO

    /// Tools to run in place of those found, by name
    public var toolPaths: [String: String]

    /// @brief A context.
    /// @param toolPaths Fake tools by name
    /// @param io The I/O; this Mac's by default
    /// @return The context
    public init(toolPaths: [String: String] = [:], io: ProjectIO = .disk) {
        self.toolPaths = toolPaths
        self.io = io
    }

    public func toolPath(_ name: String) -> String? {
        toolPaths[name]
    }
}

// MARK: - Files

/// @brief A ProjectFileSystem on this Mac's disk, through FileManager.
public final class DiskProjectFileSystem: ProjectFileSystem, @unchecked Sendable {

    private let lock = NSLock()
    private var counts: [String: Int] = [:]

    /// @brief A file system on the disk.
    /// @return The file system
    public init() {}

    /// @brief How many times a method was called ("read", "info").
    /// @param method The method's first name
    /// @return The count
    public func calls(_ method: String) -> Int {
        lock.withLock { counts[method] ?? 0 }
    }

    private func count(_ method: String) {
        lock.withLock { counts[method, default: 0] += 1 }
    }

    public func info(at url: URL) async throws -> ProjectFileInfo? {
        count("info")
        return try Self.stat(url)
    }

    public func infos(at urls: [URL]) async -> [URL: ProjectFileInfo] {
        count("infos")
        var result: [URL: ProjectFileInfo] = [:]
        for url in urls {
            if let info = try? Self.stat(url) {
                result[url] = info
            }
        }
        return result
    }

    public func contentsOfDirectory(at url: URL) async throws -> [ProjectDirectoryEntry] {
        count("contentsOfDirectory")
        return try Self.list(url)
    }

    public func contentsOfDirectories(at urls: [URL]) async -> [URL: [ProjectDirectoryEntry]] {
        count("contentsOfDirectories")
        var result: [URL: [ProjectDirectoryEntry]] = [:]
        for url in urls {
            result[url] = (try? Self.list(url)) ?? []
        }
        return result
    }

    public func tree(at url: URL, excludingNames: Set<String>) async throws -> [ProjectDirectoryEntry] {
        count("tree")
        var result: [ProjectDirectoryEntry] = []
        var folders = [url]
        while !folders.isEmpty {
            let folder = folders.removeFirst()
            for entry in try Self.list(folder).sorted(by: { $0.name < $1.name }) {
                if entry.info.kind == .directory && excludingNames.contains(entry.name) {
                    continue
                }
                result.append(entry)
                if entry.info.kind == .directory {
                    folders.append(entry.url)
                }
            }
        }
        return result
    }

    public func read(_ url: URL) async throws -> Data {
        count("read")
        return try Data(contentsOf: url)
    }

    public func read(_ urls: [URL]) async -> [URL: Result<Data, Error>] {
        count("reads")
        var result: [URL: Result<Data, Error>] = [:]
        for url in urls {
            result[url] = Result { try Data(contentsOf: url) }
        }
        return result
    }

    @discardableResult
    public func write(_ data: Data, to url: URL, options: ProjectWriteOptions) async throws -> ProjectFileInfo {
        count("write")
        let manager = FileManager.default
        if options.createsFolders {
            try manager.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        }
        if options.failsIfExists, manager.fileExists(atPath: url.path) {
            throw CocoaError(.fileWriteFileExists, userInfo: [NSURLErrorKey: url])
        }
        try data.write(to: url, options: options.isAtomic ? .atomic : [])
        if let permissions = options.permissions {
            try manager.setAttributes([.posixPermissions: Int(permissions)], ofItemAtPath: url.path)
        }
        guard let info = try Self.stat(url) else {
            throw CocoaError(.fileNoSuchFile, userInfo: [NSURLErrorKey: url])
        }
        return info
    }

    public func createDirectory(at url: URL, intermediates: Bool) async throws {
        count("createDirectory")
        try FileManager.default.createDirectory(at: url, withIntermediateDirectories: intermediates)
    }

    public func move(_ source: URL, to destination: URL) async throws {
        count("move")
        try FileManager.default.moveItem(at: source, to: destination)
    }

    public func copy(_ source: URL, to destination: URL) async throws {
        count("copy")
        try FileManager.default.copyItem(at: source, to: destination)
    }

    public func delete(_ url: URL) async throws {
        count("delete")
        try FileManager.default.removeItem(at: url)
    }

    public func trash(_ url: URL) async throws -> URL {
        count("trash")
        var result: NSURL?
        try FileManager.default.trashItem(at: url, resultingItemURL: &result)
        return (result as URL?) ?? url
    }

    public func realPath(_ url: URL) async throws -> URL {
        count("realPath")
        guard FileManager.default.fileExists(atPath: url.path) else {
            throw CocoaError(.fileNoSuchFile, userInfo: [NSURLErrorKey: url])
        }
        return url.resolvingSymlinksInPath()
    }

    public func watchFile(_ url: URL, handler: @escaping (ProjectFileEvent) -> Void) -> ProjectFileWatch {
        NoWatch()
    }

    public func watchTree(_ url: URL, latency: TimeInterval, excludingNames: Set<String>, handler: @escaping ([URL]) -> Void) -> ProjectFileWatch {
        NoWatch()
    }

    /// @brief A watch that never reports
    private final class NoWatch: ProjectFileWatch {
        func cancel() {}
    }

    /// @brief Stats a path without following a final link.
    private static func stat(_ url: URL) throws -> ProjectFileInfo? {
        let manager = FileManager.default
        let attributes: [FileAttributeKey: Any]
        do {
            attributes = try manager.attributesOfItem(atPath: url.path)
        } catch let error as CocoaError where error.code == .fileReadNoSuchFile || error.code == .fileNoSuchFile {
            return nil
        }
        let kind = Self.kind(attributes[.type] as? FileAttributeType)
        var resolved: ProjectFileKind? = kind
        if kind == .symbolicLink {
            resolved = (try? manager.attributesOfItem(atPath: url.resolvingSymlinksInPath().path)).map { Self.kind($0[.type] as? FileAttributeType) }
        }
        return ProjectFileInfo(kind: kind, resolvedKind: resolved, size: (attributes[.size] as? NSNumber)?.int64Value ?? 0, modificationDate: attributes[.modificationDate] as? Date ?? Date(), creationDate: attributes[.creationDate] as? Date, permissions: (attributes[.posixPermissions] as? NSNumber)?.uint16Value ?? 0o644)
    }

    private static func kind(_ type: FileAttributeType?) -> ProjectFileKind {
        switch type {
        case .typeRegular?: return .file
        case .typeDirectory?: return .directory
        case .typeSymbolicLink?: return .symbolicLink
        default: return .other
        }
    }

    private static func list(_ url: URL) throws -> [ProjectDirectoryEntry] {
        try FileManager.default.contentsOfDirectory(atPath: url.path).compactMap { name in
            let item = url.appendingPathComponent(name)
            return (try? stat(item)).flatMap { $0 }.map { ProjectDirectoryEntry(url: item, info: $0) }
        }
    }
}

// MARK: - Processes

/// @brief A ProcessHost on this Mac, through Process.
public final class DiskProcessHost: ProcessHost, @unchecked Sendable {

    /// The environment processes get when their launch gives none;
    /// this process's by default
    public var hostEnvironment: [String: String]

    private let lock = NSLock()
    private var storedLaunches: [ProcessLaunch] = []

    /// The launches started, in order
    public var launches: [ProcessLaunch] {
        lock.withLock { storedLaunches }
    }

    /// @brief A host.
    /// @param environment Its environment; this process's by default
    /// @return The host
    public init(environment: [String: String] = ProcessInfo.processInfo.environment) {
        hostEnvironment = environment
    }

    public func environment() async -> [String: String] {
        hostEnvironment
    }

    public func findExecutable(named name: String, also: [String]) async -> URL? {
        let manager = FileManager.default
        let path = (hostEnvironment["PATH"] ?? "/usr/bin:/bin").split(separator: ":").map(String.init)
        for folder in path + also.flatMap(Self.expand) {
            let candidate = (folder as NSString).appendingPathComponent(name)
            var isFolder: ObjCBool = false
            if manager.fileExists(atPath: candidate, isDirectory: &isFolder), !isFolder.boolValue, manager.isExecutableFile(atPath: candidate) {
                return URL(fileURLWithPath: candidate)
            }
        }
        return nil
    }

    /// @brief A folder with "~" and "*" components expanded.
    /// @param folder The folder
    /// @return The folders it names
    public static func expand(_ folder: String) -> [String] {
        let expanded = (folder as NSString).expandingTildeInPath
        var results = [""]
        for component in expanded.split(separator: "/", omittingEmptySubsequences: true).map(String.init) {
            if component == "*" {
                results = results.flatMap { base in
                    ((try? FileManager.default.contentsOfDirectory(atPath: base.isEmpty ? "/" : base)) ?? []).sorted { $0.localizedStandardCompare($1) == .orderedDescending }.map { base + "/" + $0 }
                }
            } else {
                results = results.map { $0 + "/" + component }
            }
        }
        return results
    }

    public func spawn(_ launch: ProcessLaunch, events: @escaping @Sendable (ProcessEvent) -> Void) async throws -> HostedProcess {
        lock.withLock { storedLaunches.append(launch) }
        let process = Process()
        process.executableURL = launch.executable
        process.arguments = launch.arguments
        if let directory = launch.directory {
            process.currentDirectoryURL = directory
        }
        process.environment = ProcessLaunch.environment(launch.environment ?? hostEnvironment, prefixingPATHWith: launch.pathPrefix)
        let output = Pipe()
        let error = Pipe()
        process.standardOutput = output
        switch launch.errorOutput {
        case .separate:
            process.standardError = error
        case .merged:
            process.standardError = output
        case .discarded:
            process.standardError = FileHandle.nullDevice
        }
        let input = Pipe()
        process.standardInput = launch.input == .pipe ? input : FileHandle.nullDevice
        let queue = DispatchQueue(label: "DiskProcessHost.events")
        let group = DispatchGroup()
        func drain(_ pipe: Pipe, _ make: @escaping @Sendable (Data) -> ProcessEvent) {
            group.enter()
            DispatchQueue.global().async {
                while true {
                    let data = pipe.fileHandleForReading.availableData
                    if data.isEmpty { break }
                    queue.sync { events(make(data)) }
                }
                group.leave()
            }
        }
        try process.run()
        drain(output) { .output($0) }
        if launch.errorOutput == .separate {
            drain(error) { .errorOutput($0) }
        }
        DispatchQueue.global().async {
            process.waitUntilExit()
            group.wait()
            let status = process.terminationReason == .uncaughtSignal ? 128 + process.terminationStatus : process.terminationStatus
            queue.sync { events(.exited(status)) }
        }
        return DiskProcess(process: process, input: launch.input == .pipe ? input : nil)
    }

    /// @brief A process Process started
    private final class DiskProcess: HostedProcess, @unchecked Sendable {
        let process: Process
        let input: Pipe?

        init(process: Process, input: Pipe?) {
            self.process = process
            self.input = input
        }

        func write(_ data: Data) {
            try? input?.fileHandleForWriting.write(contentsOf: data)
        }

        func closeInput() {
            try? input?.fileHandleForWriting.close()
        }

        func signal(_ signal: Int32) {
            kill(process.processIdentifier, signal)
        }
    }
}
