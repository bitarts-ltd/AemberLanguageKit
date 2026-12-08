/**
    @file CLanguagePack.swift
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    A pack written in C (C/include/aember_pack.h), read as a LanguagePack.
    @details
    An editor parsing as the user types needs only a pack's data and its
    grammars: which files are each language's, its comments, queries and
    code graph rules, and its tree_sitter_<name>() functions. CLanguagePack
    calls a C pack's entry point with a host whose functions all fail
    (aember_loader.h), and reads its descriptor's languages into
    LanguageDefinitions, so the catalog, the registries and the
    highlighter use them as they use a Swift pack's. The pack's functions
    (build systems, package backends, output parsers, report readers,
    language servers' hooks, a code graph's call shapes) are the server's
    to call, so none of them is read here: a C pack contributes only its
    languages to a loader of this kind.
*/

import Foundation
@_implementationOnly import AemberPackABI

/// @brief Why a C pack couldn't be read.
public enum CLanguagePackError: Error, Equatable, Sendable {

    /// The entry point returned nothing
    case noDescriptor

    /// The pack was built for an ABI this SDK doesn't load: its version
    case incompatibleABI(LanguagePackVersion)

    /// The descriptor lacks what every pack has: the field
    case missing(String)
}

/// @brief A C pack's languages, read from its descriptor.
public final class CLanguagePack: LanguagePack {

    /// The C ABI this SDK reads (AEMBER_PACK_ABI_MAJOR and _MINOR)
    public static let abiVersion = LanguagePackVersion(Int(AEMBER_PACK_ABI_MAJOR), Int(AEMBER_PACK_ABI_MINOR))

    /// The name of the entry point a C pack exports
    public static let entrySymbol = "aember_pack_entry"

    /// @brief Whether a pack built for an ABI loads: the same major, and
    /// while it is 0 the same minor, after that a minor no newer.
    /// @param version The pack's ABI
    /// @return True when it loads
    public static func isCompatible(_ version: LanguagePackVersion) -> Bool {
        guard version.major == abiVersion.major else {
            return false
        }
        return abiVersion.major == 0 ? version.minor == abiVersion.minor : version.minor <= abiVersion.minor
    }

    public let manifest: LanguagePackManifest

    public let languages: [LanguageDefinition]

    /// The ABI the pack was built for
    public let packABI: LanguagePackVersion

    /// @brief Reads a pack from its entry point.
    /// @param entry The address of the pack's aember_pack_entry, from
    /// dlsym; its library must stay loaded while the pack is used
    /// @param appVersion The loader's version, which the pack can read
    /// @throws CLanguagePackError
    public init(entry: UnsafeRawPointer, appVersion: String) throws {
        let host = aember_data_only_host(appVersion, "macos")
        guard let descriptor = aember_call_entry(entry, host) else {
            throw CLanguagePackError.noDescriptor
        }
        let pack = descriptor.pointee
        packABI = LanguagePackVersion(Int(pack.abi_major), Int(pack.abi_minor))
        guard Self.isCompatible(packABI) else {
            throw CLanguagePackError.incompatibleABI(packABI)
        }
        guard let id = Self.string(pack.id), !id.isEmpty else {
            throw CLanguagePackError.missing("id")
        }
        guard let versionText = Self.string(pack.version), let version = LanguagePackVersion(versionText) else {
            throw CLanguagePackError.missing("version")
        }
        manifest = LanguagePackManifest(id: id, name: Self.text(pack.name) ?? LocalizedText(id), version: version, summary: Self.text(pack.summary) ?? "", author: Self.string(pack.author) ?? "", homepage: Self.string(pack.homepage).flatMap(URL.init(string:)))
        var languages: [LanguageDefinition] = []
        if let list = pack.languages {
            var index = 0
            while let language = list[index] {
                if let definition = Self.language(language) {
                    languages.append(definition)
                }
                index += 1
            }
        }
        self.languages = languages
    }

    // MARK: - Reading the Descriptor

    /// @brief A language's definition; nil when it has no id.
    private static func language(_ pointer: UnsafePointer<aember_language_t>) -> LanguageDefinition? {
        let language = pointer.pointee
        guard let id = string(language.id), !id.isEmpty else {
            return nil
        }
        var blockComment: (start: String, end: String)?
        if let start = string(language.block_comment_start), let end = string(language.block_comment_end) {
            blockComment = (start, end)
        }
        var grammar: Grammar?
        if let function = language.grammar {
            typealias GrammarFunction = @convention(c) () -> OpaquePointer?
            grammar = Grammar(unsafeBitCast(function, to: GrammarFunction.self), abiVersion: language.grammar_abi > 0 ? Int(language.grammar_abi) : nil)
        }
        let queries = LanguageQueries(highlights: string(language.queries.highlights), injections: string(language.queries.injections), locals: string(language.queries.locals), folds: string(language.queries.folds))
        return LanguageDefinition(
            id: id,
            displayName: text(language.display_name) ?? LocalizedText(id),
            extensions: strings(language.extensions).map { $0.lowercased() },
            fileNames: strings(language.file_names),
            fileNamePrefixes: strings(language.file_name_prefixes),
            shebangInterpreters: strings(language.shebang_interpreters),
            lspLanguageID: string(language.lsp_language_id),
            lspLanguageIDsByExtension: Dictionary(pairs(language.lsp_language_ids_by_extension).map { ($0.0.lowercased(), $0.1) }, uniquingKeysWith: { first, _ in first }),
            lineComment: string(language.line_comment),
            blockComment: blockComment,
            docComment: string(language.doc_comment),
            grammar: grammar,
            queries: queries,
            inheritsQueriesFrom: string(language.inherits_queries_from),
            codeGraph: language.code_graph.map { codeGraph($0.pointee) }
        )
    }

    /// The C symbol kinds, in their enum's order
    private static let symbolKinds: [CodeSymbolKind] = [.other, .function, .method, .initializer, .property, .variable, .constant, .classDeclaration, .structDeclaration, .enumDeclaration, .extensionDeclaration, .enumCase, .protocolDeclaration, .interfaceDeclaration, .typeAlias, .module, .namespace, .macro]

    private static func symbolKind(_ kind: aember_symbol_kind_t) -> CodeSymbolKind {
        let index = Int(kind.rawValue)
        return symbolKinds.indices.contains(index) ? symbolKinds[index] : .other
    }

    /// @brief A language's code graph rules, without its call shapes,
    /// which are the server's to read.
    private static func codeGraph(_ graph: aember_code_graph_t) -> CodeGraphRules {
        var symbols: [String: CodeSymbolKind] = [:]
        if var rule = graph.symbols {
            while let type = string(rule.pointee.node_type) {
                symbols[type] = symbolKind(rule.pointee.kind)
                rule += 1
            }
        }
        var kindKeywords: [String: [String: CodeSymbolKind]] = [:]
        if var rule = graph.kind_keywords {
            while let type = string(rule.pointee.node_type) {
                if let keyword = string(rule.pointee.keyword) {
                    kindKeywords[type, default: [:]][keyword] = symbolKind(rule.pointee.kind)
                }
                rule += 1
            }
        }
        var firstDeclarators: [String: Set<String>] = [:]
        for (declarator, declaration) in pairs(graph.first_declarators) {
            firstDeclarators[declarator, default: []].insert(declaration)
        }
        return CodeGraphRules(
            symbols: symbols,
            kindKeywords: kindKeywords,
            nameFields: Dictionary(pairs(graph.name_fields), uniquingKeysWith: { first, _ in first }),
            nameChildTypes: Dictionary(pairs(graph.name_child_types), uniquingKeysWith: { first, _ in first }),
            namesAreUses: Set(strings(graph.names_are_uses)),
            imports: Set(strings(graph.imports)),
            anonymousFunctions: Set(strings(graph.anonymous_functions)),
            firstDeclarators: firstDeclarators,
            fileScopedModifiers: Set(strings(graph.file_scoped_modifiers))
        )
    }

    private static func string(_ pointer: UnsafePointer<CChar>?) -> String? {
        pointer.map { String(cString: $0) }
    }

    /// @brief A list of strings ended by NULL; empty for a NULL list.
    private static func strings(_ list: UnsafePointer<UnsafePointer<CChar>?>?) -> [String] {
        guard var item = list else {
            return []
        }
        var result: [String] = []
        while let pointer = item.pointee {
            result.append(String(cString: pointer))
            item += 1
        }
        return result
    }

    /// @brief A list of pairs ended by a NULL key; empty for a NULL list.
    private static func pairs(_ list: UnsafePointer<aember_pair_t>?) -> [(String, String)] {
        guard var pair = list else {
            return []
        }
        var result: [(String, String)] = []
        while let key = pair.pointee.key {
            if let value = pair.pointee.value {
                result.append((String(cString: key), String(cString: value)))
            }
            pair += 1
        }
        return result
    }

    /// @brief A text and its translations; nil when it has no English.
    private static func text(_ text: aember_text_t) -> LocalizedText? {
        guard let english = string(text.english) else {
            return nil
        }
        return LocalizedText(english, translations: Dictionary(pairs(text.translations), uniquingKeysWith: { first, _ in first }))
    }
}
