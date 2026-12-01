/**
    @file ToolLocations.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Where command line tools install themselves, beyond the usual
    folders.
    @details
    An app opened from the Finder doesn't get the shell's PATH, so a
    pack whose server or tool installs somewhere unusual names that
    folder in its LanguageServerDefinition's searchDirectories (or
    passes it to ProcessHost.findExecutable); "~" and "*" are
    expanded on the project's host. These are the
    folders Aember's own servers use.
*/

import Foundation

/// @brief Folders tools install themselves in
public enum ToolLocations {

    /// @brief Where `npm install -g` puts a package's command.
    /// @details
    /// Beyond Homebrew's and /usr/local, which Aember always searches:
    /// ~/.npm-global, Volta's, and each nvm Node version's, newest
    /// first (the host expands "*", ProcessHost.findExecutable).
    public static let npmGlobalDirectories = [
        "~/.npm-global/bin",
        "~/.volta/bin",
        "~/.nvm/versions/node/*/bin",
    ]

    /// Where Cargo installs commands (rustup's rust-analyzer too)
    public static let cargoDirectory = "~/.cargo/bin"
}
