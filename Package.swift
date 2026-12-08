// swift-tools-version: 6.0
/**
    @file Package.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    AemberLanguageKit: aember_pack.h, the SDK Aember's language packs
    are written in C against, as a Swift package for apps that read
    packs.
    @details
    AemberPackABI is the header and the data-only loader
    (C/src/aember_loader.c): what an app needs to read a pack's
    descriptor and call its grammars, without running the pack's
    behavior. The packs themselves, the SDK's tests and its helpers
    build with make (C/Makefile, C/pack.mk, Packs/<Name>/C).
*/

import PackageDescription

let package = Package(
    name: "AemberLanguageKit",
    platforms: [
        .macOS(.v14)
    ],
    products: [
        .library(name: "AemberPackABI", targets: ["AemberPackABI"])
    ],
    targets: [
        .target(
            name: "AemberPackABI",
            path: "C",
            sources: ["src/aember_loader.c"],
            publicHeadersPath: "include"
        )
    ]
)
