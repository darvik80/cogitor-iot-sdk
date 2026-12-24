#include "harness.hpp"

#include <cstdint>
#include <string_view>

#include "cogitor/core/json.hpp"

namespace tests {
namespace {

void test_writer_basic()
{
    char buf[256] = {};
    cogitor::JsonWriter w(buf);
    CHECK(w.begin_object());
    CHECK(w.key("a"));
    CHECK(w.string("x\"\n"));
    CHECK(w.key("n"));
    CHECK(w.i64(-42));
    CHECK(w.key("ok"));
    CHECK(w.boolean(true));
    CHECK(w.key("null"));
    CHECK(w.null());
    CHECK(w.key("arr"));
    CHECK(w.begin_array());
    CHECK(w.i64(1));
    CHECK(w.i64(2));
    CHECK(w.end_array());
    CHECK(w.key("obj"));
    CHECK(w.begin_object());
    CHECK(w.key("k"));
    CHECK(w.u64(7));
    CHECK(w.end_object());
    CHECK(w.end_object());

    const auto res = w.finish();
    CHECK(res.ok());
    const std::string_view expected =
        R"({"a":"x\"\n","n":-42,"ok":true,"null":null,"arr":[1,2],"obj":{"k":7}})";
    CHECK_EQ_INT(res.value(), expected.size());
    CHECK(std::string_view(buf, res.value()) == expected);
}

void test_writer_escapes()
{
    char buf[64] = {};
    cogitor::JsonWriter w(buf);
    CHECK(w.begin_array());
    CHECK(w.string(std::string_view("\x01\x1f", 2)));
    CHECK(w.string("a\\b/c"));
    CHECK(w.end_array());
    const auto res = w.finish();
    CHECK(res.ok());
    const std::string_view expected = R"(["\u0001\u001f","a\\b/c"])";
    CHECK(std::string_view(buf, res.value()) == expected);
}

void test_writer_numbers()
{
    char buf[128] = {};
    cogitor::JsonWriter w(buf);
    CHECK(w.begin_array());
    CHECK(w.i64(INT64_MIN));
    CHECK(w.i64(0));
    CHECK(w.u64(UINT64_MAX));
    CHECK(w.boolean(false));
    CHECK(w.end_array());
    const auto res = w.finish();
    CHECK(res.ok());
    const std::string_view expected =
        "[-9223372036854775808,0,18446744073709551615,false]";
    CHECK(std::string_view(buf, res.value()) == expected);
}

void test_writer_errors()
{
    char small[5] = {};
    cogitor::JsonWriter w1(small);
    CHECK(w1.begin_object());
    CHECK(!w1.key("longkey"));
    CHECK(w1.overflowed());
    CHECK(w1.finish().status() == cogitor::Status::NoMem);

    char buf[64] = {};
    cogitor::JsonWriter w2(buf);
    CHECK(w2.begin_object());
    CHECK(w2.finish().status() == cogitor::Status::InvalidArg);

    // Standalone scalar at top level is allowed; key() outside an object is not.
    char buf3[64] = {};
    cogitor::JsonWriter w3(buf3);
    CHECK(!w3.key("a"));
    CHECK(w3.string("top"));
    const auto r3 = w3.finish();
    CHECK(r3.ok());
    CHECK(std::string_view(buf3, r3.value()) == R"("top")");

    // Object member requires a key; two keys in a row are rejected; mismatched end.
    char buf4[64] = {};
    cogitor::JsonWriter w4(buf4);
    CHECK(w4.begin_object());
    CHECK(!w4.string("v"));
    CHECK(w4.key("a"));
    CHECK(!w4.key("b"));
    CHECK(!w4.end_object());
    CHECK(w4.string("v"));
    CHECK(!w4.end_array());
    CHECK(w4.end_object());
    const auto r4 = w4.finish();
    CHECK(r4.ok());
    CHECK(std::string_view(buf4, r4.value()) == R"({"a":"v"})");

    char buf5[64] = {};
    cogitor::JsonWriter w5(buf5);
    CHECK(w5.begin_array());
    CHECK(!w5.key("a"));
    CHECK(!w5.end_object());
    CHECK(w5.end_array());
    CHECK(!w5.end_array());
    CHECK(w5.finish().ok());
}

void test_writer_depth()
{
    char buf[64] = {};
    cogitor::JsonWriter w(buf);
    for (int i = 0; i < cogitor::JsonWriter::kMaxDepth; ++i) {
        CHECK(w.begin_array());
    }
    CHECK(!w.begin_array());
    CHECK(w.finish().status() == cogitor::Status::InvalidArg);
    for (int i = 0; i < cogitor::JsonWriter::kMaxDepth; ++i) {
        CHECK(w.end_array());
    }
    const auto res = w.finish();
    CHECK(res.ok());
    CHECK_EQ_INT(res.value(), cogitor::JsonWriter::kMaxDepth * 2);
}

void test_writer_raw()
{
    char buf[64] = {};
    cogitor::JsonWriter w(buf);
    CHECK(w.begin_object());
    CHECK(w.key("r"));
    CHECK(!w.raw(""));
    CHECK(w.raw(R"({"z":1})"));
    CHECK(w.end_object());
    const auto res = w.finish();
    CHECK(res.ok());
    CHECK(std::string_view(buf, res.value()) == R"({"r":{"z":1}})");
}

void test_reader()
{
    const std::string_view json =
        R"({"s":"he\"llo","n":-42,"t":true,"f":false,"z":null,"o":{"a":[1,2]},"e":"","empty": { } })";
    const cogitor::JsonReader r(json);
    std::string_view raw;

    CHECK(r.find("s", raw));
    CHECK(raw == R"("he\"llo")");
    char scratch[16] = {};
    std::string_view out;
    CHECK(cogitor::JsonReader::as_string(raw, scratch, out));
    CHECK(out == "he\"llo");

    CHECK(r.find("n", raw));
    CHECK(raw == "-42");
    int64_t n = 0;
    CHECK(cogitor::JsonReader::as_i64(raw, n));
    CHECK_EQ_INT(n, -42);

    CHECK(r.find("t", raw));
    bool b = false;
    CHECK(cogitor::JsonReader::as_bool(raw, b));
    CHECK(b);

    CHECK(r.find("f", raw));
    CHECK(cogitor::JsonReader::as_bool(raw, b));
    CHECK(!b);
    CHECK(!cogitor::JsonReader::as_bool("1", b));

    CHECK(r.find("z", raw));
    CHECK(cogitor::JsonReader::is_null(raw));
    CHECK(!cogitor::JsonReader::is_null("false"));

    CHECK(r.find("o", raw));
    CHECK(raw == R"({"a":[1,2]})");

    CHECK(r.find("e", raw));
    CHECK(raw == R"("")");
    CHECK(cogitor::JsonReader::as_string(raw, scratch, out));
    CHECK(out.empty());

    CHECK(r.find("empty", raw));
    CHECK(raw == "{ }");

    CHECK(!r.find("missing", raw));
}

void test_reader_invalid()
{
    std::string_view raw;
    CHECK(!cogitor::JsonReader("[]").find("a", raw));
    CHECK(!cogitor::JsonReader("").find("a", raw));
    CHECK(!cogitor::JsonReader(R"({"a":})").find("a", raw));
    CHECK(!cogitor::JsonReader(R"({"a":1)").find("a", raw));
    CHECK(!cogitor::JsonReader(R"({"a" 1})").find("a", raw));

    bool b = false;
    CHECK(!cogitor::JsonReader::as_bool("", b));

    char scratch[16] = {};
    std::string_view out;
    CHECK(cogitor::JsonReader::as_string(R"("a\\b\/c\n\t\r\b\f\"")", scratch, out));
    CHECK(out == "a\\b/c\n\t\r\b\f\"");
    CHECK(!cogitor::JsonReader::as_string(R"("\q")", scratch, out));
    CHECK(!cogitor::JsonReader::as_string(R"("abc)", scratch, out));
    CHECK(!cogitor::JsonReader::as_string(R"("a\")", scratch, out));
    CHECK(!cogitor::JsonReader::as_string("", scratch, out));
    CHECK(!cogitor::JsonReader::as_string("abc", scratch, out));

    char tiny[4] = {};
    CHECK(!cogitor::JsonReader::as_string(R"("hello")", tiny, out));

    int64_t v = 0;
    CHECK(cogitor::JsonReader::as_i64("9223372036854775807", v));
    CHECK_EQ_INT(v, INT64_MAX);
    CHECK(cogitor::JsonReader::as_i64("-9223372036854775808", v));
    CHECK(v == INT64_MIN);
    CHECK(cogitor::JsonReader::as_i64(" 7 ", v));
    CHECK_EQ_INT(v, 7);
    CHECK(cogitor::JsonReader::as_i64("0", v));
    CHECK_EQ_INT(v, 0);
    CHECK(cogitor::JsonReader::as_i64("-0", v));
    CHECK_EQ_INT(v, 0);
    CHECK(!cogitor::JsonReader::as_i64("9223372036854775808", v));
    CHECK(!cogitor::JsonReader::as_i64("-9223372036854775809", v));
    CHECK(!cogitor::JsonReader::as_i64("", v));
    CHECK(!cogitor::JsonReader::as_i64("-", v));
    CHECK(!cogitor::JsonReader::as_i64("12x", v));
    CHECK(!cogitor::JsonReader::as_i64("1.5", v));
}

} // namespace

void json()
{
    test_writer_basic();
    test_writer_escapes();
    test_writer_numbers();
    test_writer_errors();
    test_writer_depth();
    test_writer_raw();
    test_reader();
    test_reader_invalid();
}

} // namespace tests
