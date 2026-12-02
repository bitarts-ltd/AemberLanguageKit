/**
    @file ProjectFileSystem.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief The interface every access to a project's files goes through.
    @details
    A project's files may be on this Mac or, later, on another machine
    reached through aember-server (plans-todo/server). Code that reads,
    writes, lists or watches a project's files does it through the
    window's ProjectFileSystem (ProjectWindowController.fileSystem),
    never through FileManager or Data(contentsOf:), so the same code
    works wherever the files are. Aember's own files (settings, History's stores, caches) stay direct.

    Everything that touches the disk is asynchronous: over a connection
    each call is a request that completes later. Watching is the
    exception: starting a watch returns at once and its events arrive on
    the main queue.

    Errors are the ones FileManager throws (CocoaError, with .fileNoSuchFile for a missing file and .fileWriteFileExists for one in the way), so callers check the same codes wherever the files are;
    ProjectFileSystemError adds what FileManager has no code for (Aember
    gives it its localized description).

    Defined in the SDK so language packs read and list a project's files
    through it too. Aember's LocalProjectFileSystem is the implementation
    on the Mac; tests supply an in-memory one.
*/

import Foundation

// MARK: - Items

/// @brief What kind of item a path names
public enum ProjectFileKind: String, Sendable, Equatable {
    case file
    case directory
    case symbolicLink
    case other
}

/// @brief What a stat of a path tells.
public struct ProjectFileInfo: Sendable, Equatable {

    /// The item's kind; a symbolic link is .symbolicLink
    public var kind: ProjectFileKind

    /// What a symbolic link points to, or the item's own kind; nil for
    /// a link whose target is missing
    public var resolvedKind: ProjectFileKind?

    /// Size in bytes
    public var size: Int64

    /// When the contents last changed
    public var modificationDate: Date

    /// When the file came to be, where the host keeps it
    public var creationDate: Date?

    /// POSIX permission bits (0o755)
    public var permissions: UInt16

    /// @brief Whether the item is a folder, or a link to one
    public var isDirectory: Bool {
        (resolvedKind ?? kind) == .directory
    }

    /// @brief Whether anyone may execute it
    public var isExecutable: Bool {
        permissions & 0o111 != 0
    }

    /// @brief An item's information.
    /// @param kind Its kind
    /// @param resolvedKind A link's target's kind; the kind by default
    /// @param size Its size
    /// @param modificationDate When it last changed
    /// @param creationDate When it came to be
    /// @param permissions Its permission bits
    /// @return The information
    public init(kind: ProjectFileKind, resolvedKind: ProjectFileKind? = nil, size: Int64 = 0, modificationDate: Date = Date(), creationDate: Date? = nil, permissions: UInt16 = 0o644) {
        self.kind = kind
        self.resolvedKind = kind == .symbolicLink ? resolvedKind : kind
        self.size = size
        self.modificationDate = modificationDate
        self.creationDate = creationDate
        self.permissions = permissions
    }
}

/// @brief One item of a folder's listing
public struct ProjectDirectoryEntry: Sendable, Equatable {

    /// The item, below the folder listed
    public var url: URL

    /// What it is
    public var info: ProjectFileInfo

    /// @brief The item's name
    public var name: String {
        url.lastPathComponent
    }

    /// @brief An item of a listing.
    /// @param url The item
    /// @param info What it is
    /// @return The entry
    public init(url: URL, info: ProjectFileInfo) {
        self.url = url
        self.info = info
    }
}

// MARK: - Writing

/// @brief How a write goes.
public struct ProjectWriteOptions: Sendable, Equatable {

    /// Fail with ProjectFileSystemError.changedSinceRead when the file's
    /// modification date isn't this one (it changed since it was read);
    /// nil writes whatever is there
    public var expectedModificationDate: Date?

    /// Fail with CocoaError.fileWriteFileExists when something is
    /// already there
    public var failsIfExists = false

    /// Make the missing folders above the file
    public var createsFolders = false

    /// Keep the replaced file's creation date, which History takes as
    /// when the file came to be (HistoryProjectSnapshot)
    public var keepsCreationDate = true

    /// Write a temporary file and rename it over the file, so a reader
    /// never sees half of it
    public var isAtomic = true

    /// The permission bits (mode & 0o7777) to give the file, as for a
    /// file copied from another machine; nil keeps the replaced file's,
    /// or gives a new one the default
    public var permissions: UInt16?

    /// @brief Options for a write.
    /// @return The defaults: atomic, keeping the creation date
    public init(expectedModificationDate: Date? = nil, failsIfExists: Bool = false, createsFolders: Bool = false, keepsCreationDate: Bool = true, isAtomic: Bool = true, permissions: UInt16? = nil) {
        self.expectedModificationDate = expectedModificationDate
        self.failsIfExists = failsIfExists
        self.createsFolders = createsFolders
        self.keepsCreationDate = keepsCreationDate
        self.isAtomic = isAtomic
        self.permissions = permissions
    }
}

/// @brief What a project's file system fails with besides CocoaError
public enum ProjectFileSystemError: Error, Equatable, Sendable {

    /// A write's file changed since it was read
    case changedSinceRead(URL)

    /// @brief Whether an error says nothing is at the path.
    /// @param error The error a call threw
    /// @return True for CocoaError's no-such-file codes and ENOENT
    public static func isNoSuchFile(_ error: Error) -> Bool {
        if let error = error as? CocoaError {
            return error.code == .fileNoSuchFile || error.code == .fileReadNoSuchFile
        }
        if let error = error as? POSIXError {
            return error.code == .ENOENT
        }
        return false
    }
}

// MARK: - Watching

/// @brief What happened to a watched file
public enum ProjectFileEvent: Sendable, Equatable {

    /// Its contents changed, or it was replaced (a safe save, a
    /// checkout)
    case modified

    /// It is gone
    case deleted
}

/// @brief A watch started on a project's file system; it ends when
/// cancelled or released.
public protocol ProjectFileWatch: AnyObject {

    /// @brief Stops the watch; no event is delivered after it.
    /// @return Nothing
    func cancel()
}

// MARK: - The File System

/// @brief A project's files, wherever they are.
/// @detail
/// URLs name the items. Every method may be called from any thread.
public protocol ProjectFileSystem: AnyObject, Sendable {

    /// @brief Stats a path, without following a final symbolic link.
    /// @param url The item
    /// @return Its information, or nil if nothing is there
    /// @throws When it can't be stat-ed for another reason
    func info(at url: URL) async throws -> ProjectFileInfo?

    /// @brief Stats many paths in one call.
    /// @param urls The items
    /// @return The information of those that exist
    func infos(at urls: [URL]) async -> [URL: ProjectFileInfo]

    /// @brief Lists a folder.
    /// @param url The folder
    /// @return Its items, in no particular order
    /// @throws When it isn't a folder or can't be read
    func contentsOfDirectory(at url: URL) async throws -> [ProjectDirectoryEntry]

    /// @brief Lists many folders in one call.
    /// @param urls The folders
    /// @return Each folder's items; one that can't be read lists as
    /// empty
    func contentsOfDirectories(at urls: [URL]) async -> [URL: [ProjectDirectoryEntry]]

    /// @brief Lists a folder's whole tree in one call.
    /// @detail
    /// Symbolic links are listed, not followed. Folders whose name is
    /// excluded are left out with everything below them.
    /// @param url The folder
    /// @param excludingNames Names of folders not to go into (".git")
    /// @return Every item below the folder, folders before what they
    /// hold
    /// @throws When the folder can't be read
    func tree(at url: URL, excludingNames: Set<String>) async throws -> [ProjectDirectoryEntry]

    /// @brief Reads a file.
    /// @param url The file
    /// @return Its bytes
    /// @throws When it can't be read
    func read(_ url: URL) async throws -> Data

    /// @brief Reads many files in one call.
    /// @param urls The files
    /// @return Each file's bytes or why it couldn't be read
    func read(_ urls: [URL]) async -> [URL: Result<Data, Error>]

    /// @brief Writes a file.
    /// @param data Its bytes
    /// @param url The file
    /// @param options How to write it
    /// @return The file's information after the write
    /// @throws When it can't be written, or as the options say
    @discardableResult
    func write(_ data: Data, to url: URL, options: ProjectWriteOptions) async throws -> ProjectFileInfo

    /// @brief Makes a folder.
    /// @param url The folder
    /// @param intermediates Whether to make missing folders above it,
    /// and not fail when it exists
    /// @return Nothing
    /// @throws When it can't be made
    func createDirectory(at url: URL, intermediates: Bool) async throws

    /// @brief Moves or renames an item.
    /// @param source The item
    /// @param destination Where it goes; nothing may be there
    /// @return Nothing
    /// @throws When it can't be moved
    func move(_ source: URL, to destination: URL) async throws

    /// @brief Copies an item, a folder with everything in it.
    /// @param source The item
    /// @param destination Where the copy goes; nothing may be there
    /// @return Nothing
    /// @throws When it can't be copied
    func copy(_ source: URL, to destination: URL) async throws

    /// @brief Deletes an item, a folder with everything in it.
    /// @param url The item
    /// @return Nothing
    /// @throws When it can't be deleted
    func delete(_ url: URL) async throws

    /// @brief Moves an item to the trash.
    /// @param url The item
    /// @return Where it went in the trash
    /// @throws When the host has no trash or it can't be moved there
    func trash(_ url: URL) async throws -> URL

    /// @brief Resolves symbolic links and relative parts of a path.
    /// @param url The path
    /// @return The real path
    /// @throws When it doesn't exist
    func realPath(_ url: URL) async throws -> URL

    /// @brief Watches one file.
    /// @param url The file
    /// @param handler Called on the main queue with each change
    /// @return The watch
    func watchFile(_ url: URL, handler: @escaping (ProjectFileEvent) -> Void) -> ProjectFileWatch

    /// @brief Watches a folder's whole tree.
    /// @detail
    /// Changes are gathered for the latency, then reported together.
    /// Only files are reported, not folders; paths with an excluded
    /// name among their components are left out.
    /// @param url The folder
    /// @param latency How long to gather changes, in seconds
    /// @param excludingNames Names to leave out (".git", ".DS_Store")
    /// @param handler Called on the main queue with the files that
    /// changed
    /// @return The watch
    func watchTree(_ url: URL, latency: TimeInterval, excludingNames: Set<String>, handler: @escaping ([URL]) -> Void) -> ProjectFileWatch
}

// MARK: - Conveniences

extension ProjectFileSystem {

    /// @brief Writes a file atomically, keeping its creation date.
    /// @param data Its bytes
    /// @param url The file
    /// @return The file's information after the write
    /// @throws When it can't be written
    @discardableResult
    public func write(_ data: Data, to url: URL) async throws -> ProjectFileInfo {
        try await write(data, to: url, options: ProjectWriteOptions())
    }

    /// @brief Whether something is at a path.
    /// @param url The path
    /// @return True if an item (a dangling link too) is there
    public func exists(_ url: URL) async -> Bool {
        (try? await info(at: url)) != nil
    }

    /// @brief Whether a folder is at a path.
    /// @param url The path
    /// @return True for a folder, or a link to one
    public func isDirectory(_ url: URL) async -> Bool {
        (try? await info(at: url))?.isDirectory ?? false
    }

    /// @brief Reads a UTF-8 text file.
    /// @param url The file
    /// @return Its text
    /// @throws When it can't be read or isn't UTF-8
    public func readText(_ url: URL) async throws -> String {
        let data = try await read(url)
        guard let text = String(data: data, encoding: .utf8) else {
            throw CocoaError(.fileReadInapplicableStringEncoding, userInfo: [NSURLErrorKey: url])
        }
        return text
    }

    /// @brief Reads a file that may not be there.
    /// @param url The file
    /// @return Its bytes, or nil when nothing is there
    /// @throws When it is there but can't be read
    public func readIfExists(_ url: URL) async throws -> Data? {
        do {
            return try await read(url)
        } catch let error where ProjectFileSystemError.isNoSuchFile(error) {
            return nil
        }
    }

    /// @brief Reads a UTF-8 text file that may not be there.
    /// @param url The file
    /// @return Its text, or nil when nothing is there or it isn't UTF-8
    /// or can't be read
    public func readTextIfExists(_ url: URL) async -> String? {
        (try? await readIfExists(url)).flatMap { $0 }.flatMap { String(data: $0, encoding: .utf8) }
    }

    /// @brief Writes a UTF-8 text file atomically.
    /// @param text The text
    /// @param url The file
    /// @return The file's information after the write
    /// @throws When it can't be written
    @discardableResult
    public func writeText(_ text: String, to url: URL) async throws -> ProjectFileInfo {
        try await write(Data(text.utf8), to: url)
    }
}
