/**
    @file xcode_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for xcode.c: Xcode projects' bundles and schemes, their
    build folders, and compile commands from xcodebuild's log.
    @details
    The cases of the Swift pack's XcodeProjectLookupTests and
    XcodeGeneratorTests that need no host: the bundle named like the
    folder, the scheme named like the container, schemes from
    `xcodebuild -list -json`, clang lines and swiftc lines with their
    SwiftFileLists, logs without compiler lines, and the build folders per
    project and per host. Running xcodebuild is in swift_pack_test.c.
*/

#define _POSIX_C_SOURCE 200809L

#include "xcode.h"
#include "test_support.h"

#define TOOLCHAIN "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin"

/// @brief A clang line for a source file.
#define CLANG_LINE(source) "    " TOOLCHAIN "/clang -x objective-c -fobjc-arc -I/proj/include -c " source " -o /dd/main.o"

// MARK: - Helpers

/// @brief The commands in a log, with file lists given by path and text.
static aember_json_t *commands_in(const char *log, const char *list_path, const char *list_text) {
    aember_strings_t paths;
    aember_strings_t texts;
    aember_strings_init(&paths);
    aember_strings_init(&texts);
    if (list_path != NULL) {
        aember_strings_add(&paths, list_path);
        aember_strings_add(&texts, list_text);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    size_t count = xcode_write_compile_commands(log, "/proj", &paths, &texts, &writer);
    aember_json_t *commands = written(&writer);
    CHECK(aember_json_count(commands) == count);
    aember_strings_free(&paths);
    aember_strings_free(&texts);
    return commands;
}

/// @brief The bundle preferred among names.
static bool bundle_is(const char *const *names, size_t count, const char *extension, const char *folder, const char *expected) {
    char *bundle = xcode_preferred_bundle(names, count, extension, folder);
    bool is = expected == NULL ? bundle == NULL : same(bundle, expected);
    free(bundle);
    return is;
}

/// @brief The scheme preferred among the NULL-ended schemes.
static const char *scheme_of(const char *const *names, const char *container, aember_strings_t *schemes) {
    aember_strings_init(schemes);
    for (size_t i = 0; names[i] != NULL; i++) {
        aember_strings_add(schemes, names[i]);
    }
    return xcode_preferred_scheme(schemes, container);
}

// MARK: - Bundles and Schemes

/// @brief Among bundles of one kind, the one named like the folder wins,
/// else the first by name; other kinds are ignored.
static void test_preferred_bundle(void) {
    const char *const names[] = {"Zed.xcodeproj", "App.xcodeproj", "Beta.xcodeproj", "App.xcworkspace", "README.md"};
    CHECK(bundle_is(names, 5, "xcodeproj", "Beta", "Beta.xcodeproj"));
    CHECK(bundle_is(names, 5, "xcodeproj", "Other", "App.xcodeproj"));
    CHECK(bundle_is(names, 5, "xcworkspace", "Other", "App.xcworkspace"));
    const char *const readme[] = {"README.md"};
    CHECK(bundle_is(readme, 1, "xcodeproj", "App", NULL));
}

/// @brief The scheme named like the container wins, else the first.
static void test_preferred_scheme(void) {
    aember_strings_t schemes;
    CHECK(same(scheme_of((const char *[]){"AppTests", "App", NULL}, "App", &schemes), "App"));
    aember_strings_free(&schemes);
    CHECK(same(scheme_of((const char *[]){"A", "B", NULL}, "C", &schemes), "A"));
    aember_strings_free(&schemes);
    CHECK(same(scheme_of((const char *[]){"A", "B", NULL}, NULL, &schemes), "A"));
    aember_strings_free(&schemes);
    CHECK(scheme_of((const char *[]){NULL}, "A", &schemes) == NULL);
    aember_strings_free(&schemes);
}

/// @brief Whether -list -json reads as the NULL-ended schemes.
static bool schemes_are(const char *text, const char *const *expected) {
    aember_strings_t schemes;
    aember_strings_init(&schemes);
    xcode_schemes_from_list(text, strlen(text), &schemes);
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    bool equal = schemes.count == count;
    for (size_t i = 0; equal && i < count; i++) {
        equal = same(schemes.items[i], expected[i]);
    }
    aember_strings_free(&schemes);
    return equal;
}

/// @brief The schemes in xcodebuild -list -json, project or workspace.
static void test_schemes_from_list(void) {
    CHECK(schemes_are("{\"workspace\":{\"name\":\"T\",\"schemes\":[\"T-Package\"]}}", (const char *[]){"T-Package", NULL}));
    CHECK(schemes_are("{\"project\":{\"name\":\"A\",\"schemes\":[\"A\",\"B\"],\"targets\":[]}}", (const char *[]){"A", "B", NULL}));
    CHECK(schemes_are("", (const char *[]){NULL}));
    CHECK(schemes_are("Schemes:\n    App\n", (const char *[]){NULL}));
}

// MARK: - Log Parsing

/// @brief clang lines give a command each, in the project's root until a
/// -working-directory is seen.
static void test_parses_clang_invocations(void) {
    const char *log = "CompileC /dd/main.o /proj/src/main.m normal arm64 objective-c\n    cd /proj\n" CLANG_LINE("/proj/src/main.m") "\n\n    " TOOLCHAIN "/clang++ -std=c++20 -c /proj/x.cpp -o x.o\n    " TOOLCHAIN "/clang -c /proj/plain.c\n    " TOOLCHAIN "/clang++ -c /proj/obj.mm -o obj.o\n    " TOOLCHAIN "/clang -c /proj/header.h\n    " TOOLCHAIN "/clang -o app main.o\nLd /dd/App normal";
    aember_json_t *commands = commands_in(log, NULL, NULL);
    CHECK(fields_are(commands, "file", (const char *[]){"/proj/src/main.m", "/proj/x.cpp", "/proj/plain.c", "/proj/obj.mm", NULL}));
    CHECK(fields_are(commands, "directory", (const char *[]){"/proj", "/proj", "/proj", "/proj", NULL}));
    CHECK(same(aember_json_get_string(aember_json_at(commands, 0), "command"), TOOLCHAIN "/clang -x objective-c -fobjc-arc -I/proj/include -c /proj/src/main.m -o /dd/main.o"));
    CHECK(fields_are(commands, "output", (const char *[]){"(null)", "(null)", "(null)", "(null)", NULL}));
    aember_json_free(commands);
}

/// @brief swiftc lines give a command per SwiftFileList entry and set
/// the working directory for later lines.
static void test_parses_swift_file_lists(void) {
    const char *log = "    builtin-SwiftDriver -- " TOOLCHAIN "/swiftc -module-name App -Onone @/fixture/App.SwiftFileList -c -j10 -working-directory /work\n" CLANG_LINE("/proj/after.m");
    aember_strings_t lists;
    aember_strings_init(&lists);
    xcode_file_list_paths(log, &lists);
    CHECK(lists.count == 1 && same(lists.items[0], "/fixture/App.SwiftFileList"));
    aember_strings_free(&lists);
    aember_json_t *commands = commands_in(log, "/fixture/App.SwiftFileList", "/proj/A.swift\n  /proj/B.swift  \n\n");
    CHECK(fields_are(commands, "file", (const char *[]){"/proj/A.swift", "/proj/B.swift", "/proj/after.m", NULL}));
    CHECK(fields_are(commands, "directory", (const char *[]){"/work", "/work", "/work", NULL}));
    // The builtin-SwiftDriver prefix is left out of the command
    const char *command = aember_json_get_string(aember_json_at(commands, 0), "command");
    CHECK(command != NULL && aember_has_prefix(command, TOOLCHAIN "/swiftc "));
    CHECK(command != NULL && aember_has_suffix(command, "-working-directory /work"));
    aember_json_free(commands);
}

/// @brief swiftc lines without a readable file list give nothing.
static void test_skips_swift_without_file_list(void) {
    aember_json_t *commands = commands_in("    swiftc -module-name App -c a.swift b.swift", NULL, NULL);
    CHECK(aember_json_count(commands) == 0);
    aember_json_free(commands);
    commands = commands_in("    swiftc -module-name App @/no/such/App.SwiftFileList -c", NULL, NULL);
    CHECK(aember_json_count(commands) == 0);
    aember_json_free(commands);
}

/// @brief Logs without compiler lines give nothing.
static void test_empty_logs(void) {
    const char *const logs[] = {"", "** BUILD SUCCEEDED **\n", "Ld /dd/App normal\n"};
    for (size_t i = 0; i < 3; i++) {
        aember_json_t *commands = commands_in(logs[i], NULL, NULL);
        CHECK(aember_json_type(commands) == AEMBER_JSON_ARRAY && aember_json_count(commands) == 0);
        aember_json_free(commands);
    }
}

// MARK: - Build Folders

/// @brief Projects at different paths get different build folders.
static void test_build_folder_is_per_project(void) {
    char *one = xcode_derived_data_path("/root", "/a/App");
    char *two = xcode_derived_data_path("/root", "/b/App");
    CHECK(one != NULL && two != NULL && strcmp(one, two) != 0);
    CHECK(one != NULL && aember_has_prefix(one, "/root/App-") && strlen(one) == strlen("/root/App-") + 16);
    free(one);
    free(two);
}

/// @brief The default build folder is in the Caches of the host's user,
/// or a temporary folder of the host's while tests run.
static void test_build_folder_is_the_hosts(void) {
    aember_json_t *user_environment = json("{\"HOME\": \"/home/dev\"}");
    char *user = xcode_default_derived_data_root(user_environment);
    CHECK(same(user, "/home/dev/Library/Caches/Aember/XcodeDerivedData"));
    free(user);
    aember_json_free(user_environment);
    aember_json_t *testing_environment = json("{\"HOME\": \"/home/dev\", \"TMPDIR\": \"/scratch/\", \"XCTestSessionIdentifier\": \"1\"}");
    char *testing = xcode_default_derived_data_root(testing_environment);
    CHECK(same(testing, "/scratch/AemberTests-Caches/XcodeDerivedData"));
    free(testing);
    aember_json_free(testing_environment);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_preferred_bundle();
    test_preferred_scheme();
    test_schemes_from_list();
    test_parses_clang_invocations();
    test_parses_swift_file_lists();
    test_skips_swift_without_file_list();
    test_empty_logs();
    test_build_folder_is_per_project();
    test_build_folder_is_the_hosts();
    return finish("xcode_test");
}
