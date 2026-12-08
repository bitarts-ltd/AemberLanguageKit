#!/usr/bin/env swift
/**
    @file make-pack-file.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    Makes a pack file (.aemberpack) from a pack's libraries.
    @details
    A pack file is a ustar archive of flat files: manifest.json, which
    lists every other file with its SHA-256, the libraries by platform,
    and what a loader shows before loading the pack; an optional
    signature.json, an Ed25519 signature of manifest.json's bytes; and
    the files themselves.

        make-pack-file.swift --id ID --version X.Y.Z --name NAME
            [--summary TEXT] [--author NAME] [--language ID]...
            [--macos FILE] [--linux-x86_64 FILE] [--linux-arm64 FILE]
            [--grammar-wasm FILE] [--sign KEYFILE] --output FILE.aemberpack

    The key file holds an Ed25519 private key's 32-byte seed in hex. The
    ABI recorded is the header's (AEMBER_PACK_ABI_MAJOR and _MINOR), read
    from ../include/aember_pack.h beside this script.
*/

import CryptoKit
import Foundation

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data("make-pack-file: \(message)\n".utf8))
    exit(1)
}

func hex(_ bytes: some Sequence<UInt8>) -> String {
    bytes.map { String(format: "%02x", $0) }.joined()
}

func bytes(fromHex text: String) -> Data? {
    let clean = text.trimmingCharacters(in: .whitespacesAndNewlines)
    guard clean.count % 2 == 0 else { return nil }
    var data = Data()
    var index = clean.startIndex
    while index < clean.endIndex {
        let next = clean.index(index, offsetBy: 2)
        guard let byte = UInt8(clean[index..<next], radix: 16) else { return nil }
        data.append(byte)
        index = next
    }
    return data
}

/// @brief A ustar header and the file's bytes, padded to 512.
func tarEntry(name: String, data: Data) -> Data {
    var header = [UInt8](repeating: 0, count: 512)
    func put(_ text: String, at offset: Int, length: Int) {
        let utf8 = Array(text.utf8.prefix(length))
        header.replaceSubrange(offset..<(offset + utf8.count), with: utf8)
    }
    guard name.utf8.count < 100 else { fail("name too long: \(name)") }
    put(name, at: 0, length: 100)
    put(String(format: "%07o", 0o644), at: 100, length: 8)
    put(String(format: "%07o", 0), at: 108, length: 8)
    put(String(format: "%07o", 0), at: 116, length: 8)
    put(String(format: "%011o", data.count), at: 124, length: 12)
    put(String(format: "%011o", 0), at: 136, length: 12)
    put("        ", at: 148, length: 8)
    header[156] = UInt8(ascii: "0")
    put("ustar", at: 257, length: 6)
    put("00", at: 263, length: 2)
    let sum = header.reduce(0) { $0 + Int($1) }
    put(String(format: "%06o", sum) + "\0 ", at: 148, length: 8)
    var entry = Data(header)
    entry.append(data)
    let padding = (512 - data.count % 512) % 512
    entry.append(Data(repeating: 0, count: padding))
    return entry
}

var options: [String: String] = [:]
var languages: [String] = []
var arguments = CommandLine.arguments.dropFirst()
while let argument = arguments.popFirst() {
    guard argument.hasPrefix("--"), let value = arguments.popFirst() else { fail("bad argument: \(argument)") }
    let key = String(argument.dropFirst(2))
    if key == "language" {
        languages.append(value)
    } else {
        options[key] = value
    }
}
guard let id = options["id"], let version = options["version"], let name = options["name"], let output = options["output"] else {
    fail("--id, --version, --name and --output are needed")
}

let scriptFolder = URL(fileURLWithPath: CommandLine.arguments[0]).deletingLastPathComponent()
let header = (try? String(contentsOf: scriptFolder.appendingPathComponent("../include/aember_pack.h"), encoding: .utf8)) ?? ""
func define(_ name: String) -> String? {
    header.split(separator: "\n").first { $0.hasPrefix("#define \(name) ") }.map { String($0.split(separator: " ").last ?? "") }
}
guard let major = define("AEMBER_PACK_ABI_MAJOR"), let minor = define("AEMBER_PACK_ABI_MINOR") else { fail("can't read the ABI from aember_pack.h") }

var files: [(String, Data)] = []
var libraries: [String: String] = [:]
for (platform, fileName) in [("macos", "macos-universal.dylib"), ("linux-x86_64", "linux-x86_64.so"), ("linux-arm64", "linux-arm64.so")] {
    guard let path = options[platform] else { continue }
    guard let data = FileManager.default.contents(atPath: path) else { fail("can't read \(path)") }
    files.append((fileName, data))
    libraries[platform] = fileName
}
guard !libraries.isEmpty else { fail("no library given") }
var manifest: [String: Any] = ["format": 1, "id": id, "version": version, "abi": "\(major).\(minor)", "libraries": libraries, "name": name, "languages": languages]
if let summary = options["summary"] { manifest["summary"] = summary }
if let author = options["author"] { manifest["author"] = author }
if let wasm = options["grammar-wasm"] {
    guard let data = FileManager.default.contents(atPath: wasm) else { fail("can't read \(wasm)") }
    files.append(("grammar.wasm", data))
    manifest["grammarWasm"] = "grammar.wasm"
}
manifest["files"] = Dictionary(uniqueKeysWithValues: files.map { ($0.0, hex(SHA256.hash(data: $0.1))) })
guard let manifestData = try? JSONSerialization.data(withJSONObject: manifest, options: [.sortedKeys, .prettyPrinted]) else { fail("can't write the manifest") }

var archive = tarEntry(name: "manifest.json", data: manifestData)
if let keyFile = options["sign"] {
    guard let text = try? String(contentsOfFile: keyFile, encoding: .utf8), let seed = bytes(fromHex: text), let key = try? Curve25519.Signing.PrivateKey(rawRepresentation: seed) else { fail("can't read the key in \(keyFile)") }
    guard let signature = try? key.signature(for: manifestData) else { fail("can't sign") }
    let signatureJSON = try! JSONSerialization.data(withJSONObject: ["publicKey": hex(key.publicKey.rawRepresentation), "signature": hex(signature)], options: [.sortedKeys])
    archive.append(tarEntry(name: "signature.json", data: signatureJSON))
}
for (fileName, data) in files {
    archive.append(tarEntry(name: fileName, data: data))
}
archive.append(Data(repeating: 0, count: 1024))
do {
    try archive.write(to: URL(fileURLWithPath: output))
} catch {
    fail("can't write \(output): \(error.localizedDescription)")
}
print("\(output): \(id) \(version), ABI \(major).\(minor), \(libraries.keys.sorted().joined(separator: ", "))")
