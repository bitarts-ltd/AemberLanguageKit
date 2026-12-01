/**
    @file ProjectIO.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Where one project is: its files and where its processes run.
    @details
    A pack is activated once for the app, but each project may be on a
    different machine. So Aember hands a pack the project's ProjectIO
    with each call that concerns a project: detecting a build system
    (BuildSystemProvider), a build system's commands and compilation
    database (BuildSystemContext.io), a package backend (its init), and
    a language server's hooks. A pack reads, lists and writes the
    project's files through `fileSystem` and starts its tools through
    `processHost`, never through FileManager, Data(contentsOf:) or
    Process, so it works the same wherever the project is.
*/

import Foundation

/// @brief A project's files and the host its processes run on.
public struct ProjectIO: Sendable {

    /// The project's files
    public let fileSystem: any ProjectFileSystem

    /// Where the project's processes run
    public let processHost: any ProcessHost

    /// @brief A project's I/O.
    /// @param fileSystem The project's files
    /// @param processHost Where its processes run
    /// @return The I/O
    public init(fileSystem: any ProjectFileSystem, processHost: any ProcessHost) {
        self.fileSystem = fileSystem
        self.processHost = processHost
    }
}
