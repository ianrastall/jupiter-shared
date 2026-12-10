#include <jupiter/core.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

extern "C" std::size_t jupiter_core_header_check(void);

namespace {

namespace fs = std::filesystem;
using jupiter::core::Document;
using jupiter::core::Edit;
using jupiter::core::Encoding;
using jupiter::core::ErrorKind;

std::string readFile(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

struct TempDir {
    fs::path path = fs::temp_directory_path() / ("jupiter-core-test-" + std::to_string(std::rand()));
    TempDir() { fs::create_directories(path); }
    ~TempDir() { fs::remove_all(path); }
};

std::string utf8(const fs::path& p)
{
    const auto u8 = p.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

} // namespace

TEST_CASE("The core reports the project version", "[core]")
{
    CHECK(jupiter::core::version() == JUPITER_PROJECT_VERSION);
    CHECK(jupiter_core_header_check() > 0);
}

TEST_CASE("User edits, undo and redo go through the session", "[core]")
{
    auto document = Document::create("hello");
    REQUIRE(document);
    const Edit typed[] = {{5, 0, " w"}};
    REQUIRE(document->applyUser(typed));
    CHECK(document->text() == "hello w");
    auto state = document->state();
    CHECK(state.dirty);
    CHECK(state.canUndo);
    CHECK_FALSE(state.canRedo);

    auto undone = document->undo();
    REQUIRE(undone);
    REQUIRE(undone->size() == 1);
    CHECK(undone->front() == Edit{5, 2, ""});
    CHECK(document->text() == "hello");
    CHECK_FALSE(document->state().dirty);

    auto redone = document->redo();
    REQUIRE(redone);
    CHECK(redone->front() == Edit{5, 0, " w"});
    CHECK(document->text() == "hello w");
}

TEST_CASE("External edits are one undo step", "[core]")
{
    auto document = Document::create("a b c");
    REQUIRE(document);
    const Edit edits[] = {{0, 1, "AA"}, {3, 1, "BB"}};
    auto applied = document->applyExternal(edits);
    REQUIRE(applied);
    CHECK(applied->size() == 2);
    CHECK(document->text() == "AA BB c");
    REQUIRE(document->undo());
    CHECK(document->text() == "a b c");
    CHECK_FALSE(document->state().canUndo);
}

TEST_CASE("Positions inside a character are refused", "[core]")
{
    auto document = Document::create("a\xC3\xA9");
    REQUIRE(document);
    const Edit inside[] = {{2, 0, "x"}};
    const auto result = document->applyUser(inside);
    REQUIRE_FALSE(result);
    CHECK(result.error().kind == ErrorKind::Position);
    CHECK(document->text() == "a\xC3\xA9");
}

TEST_CASE("Saving writes the encoding and keeps the text", "[core]")
{
    TempDir dir;
    const fs::path path = dir.path / "out.txt";
    auto document = Document::create("caf\xC3\xA9\r\n");
    REQUIRE(document);
    CHECK_FALSE(document->save());

    auto job = document->beginSave(utf8(path), Encoding::Utf16Le);
    REQUIRE(job);
    job->run();
    REQUIRE(document->finishSave(*job));
    CHECK(readFile(path) == std::string("\xFF\xFE" "c\0a\0f\0\xE9\0\r\0\n\0", 14));
    CHECK(document->path() == utf8(path));
    CHECK(document->state().encoding == Encoding::Utf16Le);
    CHECK(document->lineEndings().label() == "CRLF");

    auto reopened = Document::open(utf8(path));
    REQUIRE(reopened);
    CHECK(reopened->text() == "caf\xC3\xA9\r\n");
    CHECK(reopened->state().encoding == Encoding::Utf16Le);
}

TEST_CASE("Failures carry a kind and a message", "[core]")
{
    const auto missing = Document::open("Z:\\no such folder\\none.txt");
    REQUIRE_FALSE(missing);
    CHECK(missing.error().kind == ErrorKind::Io);
    CHECK_FALSE(missing.error().message.empty());

    TempDir dir;
    auto document = Document::create("snow \xE2\x98\x83");
    REQUIRE(document);
    const auto refused = document->save(utf8(dir.path / "snow.txt"), Encoding::Windows1252);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().kind == ErrorKind::Encoding);
    CHECK(refused.error().message.find("U+2603") != std::string::npos);
    CHECK(document->path().empty());
}

TEST_CASE("Search, replace, conversion and reload go through the wrapper", "[core]")
{
    auto document = Document::create("one two one\r\n");
    REQUIRE(document);
    const jupiter::core::Query query{"one", false, true, true};

    auto search = document->beginSearch(query);
    REQUIRE(search);
    search->run();
    using Range = jupiter::core::Range;
    CHECK(search->matches() == std::vector<Range>{{0, 3}, {8, 11}});
    CHECK_FALSE(search->truncated());
    CHECK(document->beginSearch({"(", true, false, false}).error().kind == ErrorKind::InvalidArgument);

    auto replace = document->beginReplaceAll(query, "1");
    REQUIRE(replace);
    replace->run();
    auto replaced = document->finishReplaceAll(*replace);
    REQUIRE(replaced);
    CHECK(replaced->count == 2);
    CHECK(document->text() == "1 two 1\r\n");
    CHECK(document->replaceMatch(query, "x", 0, 1).error().kind == ErrorKind::InvalidArgument);

    REQUIRE(document->convertLineEndings(jupiter::core::LineEnding::Lf));
    CHECK(document->text() == "1 two 1\n");
    CHECK(document->diskState() == jupiter::core::DiskState::Unchanged);
    CHECK(document->beginReload().error().kind == ErrorKind::InvalidArgument);

    const TempDir dir;
    const fs::path path = dir.path / "reload.txt";
    std::ofstream(path, std::ios::binary) << "disk";
    auto opened = Document::open(utf8(path));
    REQUIRE(opened);
    std::ofstream(path, std::ios::binary) << "disk, changed";
    CHECK(opened->diskState() == jupiter::core::DiskState::Changed);
    auto reload = opened->beginReload();
    REQUIRE(reload);
    reload->run();
    REQUIRE(opened->finishReload(*reload));
    CHECK(opened->text() == "disk, changed");
    CHECK_FALSE(opened->state().dirty);
}
