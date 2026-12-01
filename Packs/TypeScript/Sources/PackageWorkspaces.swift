/**
    @file PackageWorkspaces.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Finding a JavaScript workspace's members
    @details
    npm and Yarn list a workspace's members in package.json's
    "workspaces" (an array of patterns, or Yarn's {"packages": [...]}),
    pnpm in pnpm-workspace.yaml's "packages". The patterns are folder
    globs (packages then a star, apps then two stars, "tools/cli"),
    with "!" excluding;
    a member is a folder matching one that holds a package.json. Folders
    are matched by path component: "*" and other wildcards within one
    name (fnmatch), "**" any number of folders. node_modules, hidden
    folders and the root itself are never members. Folders are listed
    through the project's file system a level at a time, each level in
    one call, and the members' package.json files are read in one.
*/

import Foundation
import AemberLanguageKit

/// @brief A JavaScript workspace's members
enum PackageWorkspaces {

    /// @brief The member patterns package.json lists.
    /// @param manifest package.json's object
    /// @return Its "workspaces" patterns, or none
    static func patterns(in manifest: [String: Any]) -> [String] {
        if let list = manifest["workspaces"] as? [String] {
            return list
        }
        return (manifest["workspaces"] as? [String: Any])?["packages"] as? [String] ?? []
    }

    /// @brief The member patterns pnpm-workspace.yaml lists.
    /// @param text The file's text
    /// @return Its "packages" patterns, or none
    static func pnpmPatterns(_ text: String) -> [String] {
        (LockfileText.parse(text)["packages"] as? [Any] ?? []).compactMap { $0 as? String }
    }

    /// @brief A member's name and its package.json, read
    typealias Member = (name: String, hasName: Bool, manifest: [String: Any], url: URL)

    /// @brief The member folders patterns match.
    /// @detail
    /// The patterns are matched a folder level at a time, every folder
    /// a level needs listed in one call, and the members' manifests are
    /// stat-ed in one more.
    /// @param patterns The patterns; "!" ones exclude
    /// @param root The workspace root
    /// @param manifest The file a member must hold ("package.json")
    /// @param fileSystem The project's files
    /// @return The members' paths relative to root, sorted
    static func folders(matching patterns: [String], in root: URL, manifest: String = "package.json", fileSystem: any ProjectFileSystem) async -> [String] {
        // What is left of a pattern to match below a folder
        struct Step: Hashable {
            var rest: [String]
            var path: String
            var isNegated: Bool
        }
        var level = Set<Step>()
        for raw in patterns {
            let isNegated = raw.hasPrefix("!")
            var pattern = isNegated ? String(raw.dropFirst()) : raw
            while pattern.hasPrefix("./") {
                pattern.removeFirst(2)
            }
            while pattern.hasSuffix("/") {
                pattern.removeLast()
            }
            let components = pattern.split(separator: "/").map(String.init)
            guard !components.isEmpty, !components.contains("..") else { continue }
            level.insert(Step(rest: components, path: "", isNegated: isNegated))
        }
        var included = Set<String>()
        var excluded = Set<String>()
        var seen = Set<Step>()
        func join(_ path: String, _ name: String) -> String {
            path.isEmpty ? name : path + "/" + name
        }
        while !level.isEmpty {
            let paths = Array(Set(level.filter { !$0.rest.isEmpty }.map(\.path)))
            let listings = paths.isEmpty ? [:] : await fileSystem.contentsOfDirectories(at: paths.map { root.appendingPathComponent($0) })
            var next = Set<Step>()
            var queue = Array(level)
            while let step = queue.popLast() {
                guard seen.insert(step).inserted else { continue }
                guard let first = step.rest.first else {
                    if step.isNegated {
                        excluded.insert(step.path)
                    } else {
                        included.insert(step.path)
                    }
                    continue
                }
                let rest = Array(step.rest.dropFirst())
                let entries = (listings[root.appendingPathComponent(step.path)] ?? []).filter(\.info.isDirectory)
                if first == "**" {
                    queue.append(Step(rest: rest, path: step.path, isNegated: step.isNegated))
                    for name in memberFolders(entries) {
                        next.insert(Step(rest: step.rest, path: join(step.path, name), isNegated: step.isNegated))
                    }
                } else if !first.contains(where: { "*?[".contains($0) }) {
                    if entries.contains(where: { $0.name == first }) {
                        next.insert(Step(rest: rest, path: join(step.path, first), isNegated: step.isNegated))
                    }
                } else {
                    for name in memberFolders(entries) where fnmatch(first, name, 0) == 0 {
                        next.insert(Step(rest: rest, path: join(step.path, name), isNegated: step.isNegated))
                    }
                }
            }
            level = next
        }
        let candidates = included.subtracting(excluded).filter { !$0.isEmpty }
        guard !candidates.isEmpty else { return [] }
        let manifests = candidates.map { root.appendingPathComponent($0).appendingPathComponent(manifest) }
        let infos = await fileSystem.infos(at: manifests)
        return zip(candidates, manifests).filter { infos[$0.1] != nil }.map(\.0).sorted()
    }

    /// @brief The folders of a listing that can hold members.
    /// @param entries A folder's subfolders
    /// @return Their names, without node_modules and hidden folders,
    /// sorted
    private static func memberFolders(_ entries: [ProjectDirectoryEntry]) -> [String] {
        entries.map(\.name).filter { !$0.hasPrefix(".") && $0 != "node_modules" }.sorted()
    }

    /// @brief The members patterns match, their package.json files read
    /// in one call.
    /// @param patterns The patterns; "!" ones exclude
    /// @param root The workspace root
    /// @param fileSystem The project's files
    /// @return Each member's path relative to root and what was read,
    /// by path; members whose package.json doesn't read are left out
    static func members(matching patterns: [String], in root: URL, fileSystem: any ProjectFileSystem) async -> [(path: String, read: Member)] {
        let paths = await folders(matching: patterns, in: root, fileSystem: fileSystem)
        guard !paths.isEmpty else { return [] }
        let urls = paths.map { root.appendingPathComponent($0).appendingPathComponent("package.json") }
        let files = await fileSystem.read(urls)
        return zip(paths, urls).compactMap { path, url in
            guard let data = try? files[url]?.get(), let read = member(path, url: url, data: data) else { return nil }
            return (path, read)
        }
    }

    /// @brief A member's name and its package.json, parsed.
    /// @param path The member's folder, relative to root
    /// @param url Its package.json
    /// @param data package.json's bytes
    /// @return Its name (the folder's when package.json names none),
    /// whether package.json names it, and the object; nil if unreadable
    static func member(_ path: String, url: URL, data: Data) -> Member? {
        guard let object = try? PackageJSON.object(data, name: url.lastPathComponent) else { return nil }
        let name = object["name"] as? String
        return (name ?? URL(fileURLWithPath: path).lastPathComponent, name != nil, object, url)
    }

    /// @brief Which of some files and folders are there, stat-ed in one
    /// call.
    /// @param urls The paths
    /// @param fileSystem The project's files
    /// @return Those that exist
    static func existing(_ urls: [URL], fileSystem: any ProjectFileSystem) async -> Set<URL> {
        guard !urls.isEmpty else { return [] }
        return Set(await fileSystem.infos(at: urls).keys)
    }
}
