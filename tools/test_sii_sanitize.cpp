// Standalone tests for the SII sanitiser (client/include/sii_sanitize.hpp).
//
// The sanitiser guards the game's own vehicle loading path: the definition of
// a remote vehicle arrives over the network and is parsed by the ENGINE, so
// it must be treated as untrusted input.
//
//   g++ -std=c++17 -I client/include -o test.exe tools/test_sii_sanitize.cpp

#include <cassert>
#include <cstdio>
#include <string>

#include "sii_sanitize.hpp"

using namespace TruckRoad;

static int g_checks = 0;
static int g_failed = 0;

static void check(bool condition, const char* what) {
    ++g_checks;
    if (!condition) {
        ++g_failed;
        printf("  [FAIL] %s\n", what);
    }
}

// A definition as the game exports it.
static std::string sample_definition() {
    return
        "SiiNunit\n"
        "{\n"
        "\tvehicle : _nameless.truck.sc.s_2016 {\n"
        "\t\tname: \"Scania S 2016\"\n"
        "\t\tauxiliary_data: \"\"\n"
        "\t\tparts: [\n"
        "\t\t\t{ name: \"bumper\" definition: \"/def/vehicle/truck/a/bumper/front.sii\" }\n"
        "\t\t]\n"
        "\t}\n"
        "}\n";
}

// ---------------------------------------------------------------------------
// 1) A valid definition is accepted and renamed
// ---------------------------------------------------------------------------

static void test_valid_definition() {
    const SiiDefinition out = sanitize_sii_definition(sample_definition(), "trump_42_truck");

    check(out.ok, "a valid definition is accepted");
    check(out.block_type == "vehicle", "the block type is read");
    check(out.block_name == "trump_42_truck", "the block is renamed");
    check(out.text.find("SiiNunit") == 0, "the result is a SII unit");
    check(out.text.find("vehicle : trump_42_truck") != std::string::npos,
          "the renamed block is in the result");
    check(out.text.find("Scania S 2016") != std::string::npos,
          "the content of the definition is preserved");
    check(out.text.find("/def/vehicle/truck/a/bumper/front.sii") != std::string::npos,
          "the part paths are preserved");
    check(out.text.find("_nameless.truck.sc.s_2016") == std::string::npos,
          "the original name is gone");

    // Without a new name the original one is only kept when it is a real
    // vehicle path - the sample's name ("_nameless.truck.sc.s_2016") is not
    // one, so a name has to be given.
    const SiiDefinition kept = sanitize_sii_definition(sample_definition(), "");
    check(!kept.ok, "a definition whose name is not a vehicle path needs a name");
    const SiiDefinition named = sanitize_sii_definition(sample_definition(), "trump_42_trailer");
    check(named.ok && named.block_name == "trump_42_trailer", "the given name is used");

    printf("  [ok] a valid definition\n");
}

// ---------------------------------------------------------------------------
// 2) The hostile input is rejected
// ---------------------------------------------------------------------------

static void test_rejections() {
    check(!sanitize_sii_definition("", "x").ok, "an empty definition is rejected");
    check(!sanitize_sii_definition("hello world", "x").ok, "a file that is not a unit is rejected");
    check(!sanitize_sii_definition("SiiNunit\n{\n\tvehicle : a {\n\t\tname: \"\x01\"\n\t}\n}\n", "x").ok,
          "a control character is rejected");

    // A NUL byte would cut the file in the middle.
    std::string with_nul = "SiiNunit\n{\n\tvehicle : a {\n\t\tname: \"";
    with_nul.push_back('\0');
    with_nul += "\"\n\t}\n}\n";
    check(!sanitize_sii_definition(with_nul, "x").ok, "a NUL byte is rejected");

    // An external file must never be pulled in.
    const std::string with_include =
        "SiiNunit\n{\n\tvehicle : a {\n\t\tinclude: \"/base/secret.sii\"\n\t}\n}\n";
    check(!sanitize_sii_definition(with_include, "x").ok, "an include directive is rejected");

    const std::string with_external =
        "SiiNunit\n{\n\tvehicle : a {\n\t\texternal: \"http://evil/x.sii\"\n\t}\n}\n";
    check(!sanitize_sii_definition(with_external, "x").ok, "an external directive is rejected");

    // A second unit would smuggle data past the checks.
    const std::string with_nested =
        "SiiNunit\n{\n\tvehicle : a {\n\t\tname: \"x\"\n\t}\n\tSiiNunit\n\t{\n\t\tvehicle : b {\n\t}\n}\n";
    check(!sanitize_sii_definition(with_nested, "x").ok, "a nested unit is rejected");

    // An unterminated block is a broken file.
    check(!sanitize_sii_definition("SiiNunit\n{\n\tvehicle : a {\n\t\tname: \"x\"\n", "x").ok,
          "an unterminated block is rejected");

    // A huge definition must not fill the disk.
    const std::string huge(1024 * 1024, 'x');
    check(!sanitize_sii_definition(huge, "x").ok, "an oversized definition is rejected");

    // An unsafe new name is rejected.
    check(!sanitize_sii_definition(sample_definition(), "../evil").ok,
          "an unsafe block name is rejected");
    check(!sanitize_sii_definition(sample_definition(), "a b").ok,
          "a block name with a space is rejected");

    printf("  [ok] the hostile input\n");
}

// ---------------------------------------------------------------------------
// 3) The scanner is string aware
// ---------------------------------------------------------------------------

static void test_string_aware_scanner() {
    // A brace inside a quoted text must not end the block.
    const std::string tricky =
        "SiiNunit\n{\n\tvehicle : a {\n\t\tname: \"a { b } c\"\n\t\tother: \"d \\\" e\"\n\t}\n}\n";
    const SiiDefinition out = sanitize_sii_definition(tricky, "x");
    check(out.ok, "a brace inside a string does not break the block");
    check(out.text.find("a { b } c") != std::string::npos, "the quoted text is preserved");

    printf("  [ok] the string aware scanner\n");
}

// ---------------------------------------------------------------------------
// 4) The definition paths - the assets the game has to load
// ---------------------------------------------------------------------------

static void test_collect_definition_paths() {
    const std::string definition =
        "SiiNunit\n"
        "{\n"
        "\tvehicle : truck {\n"
        "\t\tparts: [\n"
        "\t\t\t{ name: \"bumper\" definition: \"/def/vehicle/truck/a/bumper/front.sii\" }\n"
        "\t\t\t{ name: \"wheels\" definition: \"/def/vehicle/truck/a/wheels/alloy.sii\" }\n"
        "\t\t]\n"
        "\t\tpaint: \"/def/vehicle/truck/a/customization/paint/modern_lines.sii\"\n"
        "\t}\n"
        "}\n";

    const std::vector<std::string> paths = collect_definition_paths(definition);
    assert(paths.size() == 3);
    assert(paths[0] == "/def/vehicle/truck/a/bumper/front.sii");
    assert(paths[1] == "/def/vehicle/truck/a/wheels/alloy.sii");
    assert(paths[2] == "/def/vehicle/truck/a/customization/paint/modern_lines.sii");

    // The same path twice is only counted once.
    const std::string twice =
        "SiiNunit\n{\n\tvehicle : t {\n\t\ta: \"/def/x.sii\"\n\t\tb: \"/def/x.sii\"\n\t}\n}\n";
    assert(collect_definition_paths(twice).size() == 1);

    // A definition without any path.
    assert(collect_definition_paths("SiiNunit\n{\n\tvehicle : t {\n\t}\n}\n").empty());

    printf("  [ok] the definition paths\n");
}

// ---------------------------------------------------------------------------
// 5) The block name is the vehicle path the engine loads
// ---------------------------------------------------------------------------

static void test_block_name_is_kept() {
    // A definition whose block name is a vehicle path: the name has to be
    // KEPT, because the engine loads exactly that path.
    const std::string definition =
        "SiiNunit\n"
        "{\n"
        "\tvehicle : /def/vehicle/trailer/curtain_sider/krone/krone.profiliner {\n"
        "\t\tname: \"Krone Profiliner\"\n"
        "\t}\n"
        "}\n";
    const SiiDefinition out = sanitize_sii_definition(definition, "trump_42_trailer");
    assert(out.ok);
    assert(out.block_name == "/def/vehicle/trailer/curtain_sider/krone/krone.profiliner");
    assert(out.text.find("vehicle : /def/vehicle/trailer/curtain_sider/krone/krone.profiliner") !=
           std::string::npos);

    // A definition with a hostile name: the given safe name is used instead.
    const std::string hostile =
        "SiiNunit\n"
        "{\n"
        "\tvehicle : ../../gaming/system/config {\n"
        "\t\tname: \"x\"\n"
        "\t}\n"
        "}\n";
    const SiiDefinition safe = sanitize_sii_definition(hostile, "trump_42_trailer");
    assert(safe.ok);
    assert(safe.block_name == "trump_42_trailer");
    assert(safe.text.find("..") == std::string::npos);

    printf("  [ok] the block name is the vehicle path\n");
}

int main() {
    printf("sii_sanitize tests\n");
    test_valid_definition();
    test_rejections();
    test_string_aware_scanner();
    test_collect_definition_paths();
    test_block_name_is_kept();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
