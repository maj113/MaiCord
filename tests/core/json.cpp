// The JSON reader: the structural scan against a byte-serial reference, visits of a validated value, and string and
// number decoding against the previous scalar implementation. The unit compiles in src/core/json_reader.cpp for its
// internal decode_string_scalar.
#include "../../src/core/json_reader.cpp"

#include "maicord/core/json_scan.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/os/thread.hpp"
#include "../support/json_ends.hpp"
#include "../support/transport_test_shared.hpp"

namespace maicord {
namespace {

bool json_is_structural(char value) noexcept {
    return value == '{' || value == '}' || value == '[' || value == ']' || value == ':' || value == ',';
}

// The byte-serial reference: the offsets it stored before the end or the first error (*stored), and the count or
// that error with its offset.
JsonScanResult reference_scan(const char* text, u32 bytes, u32* output, u32 capacity, u32* stored) noexcept {
    u32& count = *stored;
    count = 0;
    u32 backslashes = 0;
    bool inside = false;
    for (u32 offset = 0; offset < bytes; ++offset) {
        const u8 value = static_cast<u8>(text[offset]);
        const bool quote = value == '"' && (backslashes & 1u) == 0;
        if (quote || (!inside && json_is_structural(static_cast<char>(value)))) {
            if (count == capacity) return JsonScanResult{offset, JsonScanError::output_overflow};
            output[count++] = offset;
            inside = quote ? !inside : inside;
        } else if (inside && value < 0x20) {
            return JsonScanResult{offset, JsonScanError::control_in_string};
        }
        backslashes = value == '\\' ? backslashes + 1 : 0;
    }
    return inside ? JsonScanResult{bytes, JsonScanError::unterminated_string} : JsonScanResult{count, JsonScanError::none};
}

// The scanner and the reference agree: the count or the error with its offset, and every offset stored. The scanner
// writes nothing past `capacity` (at most 320): the 80 words after it keep their guard value.
bool matches_reference(const char* text, u32 bytes, u32 capacity) noexcept {
    u32 expected[320], actual[320 + 80], stored = 0;
    for (u32& word : actual) word = 0xA5A5A5A5u;
    const JsonScanResult want = reference_scan(text, bytes, expected, capacity, &stored);
    const JsonScanResult got = json_scan_structurals_avx1(Utf8View{text, bytes}, Slice<u32>{actual, capacity});
    bool same = want.count == got.count && want.error == got.error;
    for (u32 index = 0; index < stored && same; ++index) same = expected[index] == actual[index];
    for (u32 index = capacity; index < capacity + 80 && same; ++index) same = actual[index] == 0xA5A5A5A5u;
    return same;
}

// A JSON array of 299 ones, 599 bytes: 300 structurals when scanned, 2 when served from a registered index that holds
// only its first and last byte.
struct SourceDocument {
    char text[599];
    u32 index[2];

    void fill() noexcept {
        text[0] = '[';
        for (u32 at = 1; at < 599; at += 2) {
            text[at] = '1';
            text[at + 1] = ',';
        }
        text[598] = ']';
        index[0] = 0;
        index[1] = 598;
    }
    u32 scanned() const noexcept {
        u32 output[320];
        const JsonScanResult result = json_scan_structurals_avx1(Utf8View{text, 599}, Slice<u32>{output, 320});
        return result.ok() ? result.count : 0;
    }
};

struct SecondRegistration {
    SourceDocument document;
    u32 scanned;
};

// Another thread registers its own document while the first thread holds a registration.
u32 register_second(void* opaque) noexcept {
    auto& second = *static_cast<SecondRegistration*>(opaque);
    json_scan_source_set(Utf8View{second.document.text, 599}, ConstSlice<u32>{second.document.index, 2});
    second.scanned = second.document.scanned();
    json_scan_source_clear();
    return 0;
}

} // namespace

void test_json_scan() noexcept {
    // Runs of up to 24 backslashes before a quote at each offset of the first 64 bytes, across block edges.
    bool boundary_matrix_matches = true;
    for (u32 quote_offset = 1; quote_offset <= 63 && boundary_matrix_matches; ++quote_offset) {
        const u32 maximum_slashes = quote_offset - 1 < 24 ? quote_offset - 1 : 24;
        for (u32 slash_count = 0; slash_count <= maximum_slashes; ++slash_count) {
            char text[66]{};
            text[0] = '"';
            const u32 slash_begin = quote_offset - slash_count;
            for (u32 index = 1; index < slash_begin; ++index) text[index] = 'a';
            for (u32 index = slash_begin; index < quote_offset; ++index) text[index] = '\\';
            text[quote_offset] = '"';
            u32 text_bytes = quote_offset + 1;
            if ((slash_count & 1u) != 0) text[text_bytes++] = '"';
            if (!matches_reference(text, text_bytes, 200)) {
                boundary_matrix_matches = false;
                break;
            }
        }
    }
    expect(boundary_matrix_matches, "json_scan_escape_boundary_matrix");

    const JsonScanResult empty = json_scan_structurals_avx1(Utf8View{nullptr, 0}, Slice<u32>{nullptr, 0});
    expect(empty.ok() && empty.count == 0, "json_scan_empty");

    // Random quote/backslash/punctuation/control mixes across chunk boundaries, some into a small output, against
    // the reference: overflow, control characters and unterminated strings at their offsets included.
    constexpr char alphabet[] = {'"', '\\', '\\', '{', '}', '[', ']', ':', ',', 'a', ' ', '\x01', '\xC3', '"'};
    char text[320];
    u64 seed = 0x243F6A8885A308D3ull;
    bool differential = true;
    for (u32 round = 0; round < 6000 && differential; ++round) {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        const u32 bytes = static_cast<u32>(seed >> 33) % sizeof(text);
        const u32 controls = round % 4 == 0 ? 14u : 11u;
        for (u32 index = 0; index < bytes; ++index) {
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            const u32 pick = static_cast<u32>(seed >> 40) % 24;
            text[index] = pick < controls ? alphabet[pick] : 'a';
        }
        const u32 capacity = round % 3 == 0 ? static_cast<u32>(seed >> 20) % 48 : 200u;
        differential = matches_reference(text, bytes, capacity);
    }
    expect(differential, "json_scan_differential");

    // Every output capacity of a text whose every byte is structural (the most entries per 64-byte block) and of one
    // with quotes and commas around string edges.
    char dense[300], quotes[300];
    for (u32 index = 0; index < 300; ++index) {
        dense[index] = "[{,:"[index & 3];
        quotes[index] = index % 5 == 0 ? '"' : index % 5 == 3 ? ',' : 'x';
    }
    bool capacities = true;
    for (u32 capacity = 0; capacity <= 320 && capacities; ++capacity)
        capacities = matches_reference(dense, 300, capacity) && matches_reference(quotes, 300, capacity);
    expect(capacities, "json_scan_fills_every_output_capacity_exactly");

    // A registration belongs to one thread: a second thread's registration neither takes it nor changes it, and the
    // second thread's own scans run in full.
    SourceDocument first;
    first.fill();
    SecondRegistration second{};
    second.document.fill();
    json_scan_source_set(Utf8View{first.text, 599}, ConstSlice<u32>{first.index, 2});
    const u32 served = first.scanned();
    Thread* const thread = thread_start(register_second, &second, 64u * 1024u, nullptr);
    const bool joined = thread && thread_wait(thread, 0xFFFFFFFFu);
    if (thread) thread_close(thread);
    const u32 served_after = first.scanned();
    json_scan_source_clear();
    const u32 cleared = first.scanned();
    expect(joined && served == 2 && second.scanned == 300 && served_after == 2 && cleared == 300,
           "json_scan_source_belongs_to_one_thread");
}

// A visit of a validated value reads members from the structural index alone. It must give exactly what the
// full validation of the same text gives, whatever the whitespace, nesting, order of the lookups or rejections.
namespace {

struct Dump {
    char text[65536];
    u32 used;
    void put(char c) noexcept {
        if (used < sizeof(text)) text[used++] = c;
    }
    void put(const char* data, u32 bytes) noexcept {
        for (u32 i = 0; i < bytes; ++i) put(data[i]);
    }
    void number(u32 value) noexcept {
        char digits[10];
        u32 count = 0;
        do digits[count++] = static_cast<char>('0' + value % 10);
        while (value /= 10);
        while (count) put(digits[--count]);
    }
};

struct Walk {
    const JsonIndexedDocument* document;
    Dump* dump;
    bool trusted;
    u32 depth_limit;
    u32 reject_at;
    u32 calls;
};

bool walk_value(Walk* walk, JsonValue value) noexcept;

bool walk_member(void* context, JsonString name, JsonValue value) noexcept {
    auto* walk = static_cast<Walk*>(context);
    walk->dump->put(name.encoded.data, name.encoded.bytes);
    walk->dump->put(name.has_escapes ? '!' : '=');
    walk->dump->number(name.source_offset);
    return walk_value(walk, value);
}

bool walk_element(void* context, u32 index, JsonValue value) noexcept {
    auto* walk = static_cast<Walk*>(context);
    walk->dump->put('#');
    walk->dump->number(index);
    return walk_value(walk, value);
}

bool walk_value(Walk* walk, JsonValue value) noexcept {
    Dump& dump = *walk->dump;
    dump.number(static_cast<u32>(value.kind));
    dump.put(':');
    dump.number(value.source_offset);
    dump.put(':');
    dump.put(value.source.data, value.source.bytes);
    dump.put(';');
    if (walk->calls++ == walk->reject_at) return false;
    if (value.kind == JsonValueKind::object || value.kind == JsonValueKind::array) {
        // The trusted walk keeps the reader's own flag; the other revalidates every nested value.
        if (!walk->trusted) value.validated = false;
        const bool object = value.kind == JsonValueKind::object;
        dump.put(object ? '{' : '[');
        const JsonReadResult result = object ? json_visit_indexed_object(*walk->document, value, walk->depth_limit,
                                                                         walk_member, walk)
                                             : json_visit_indexed_array(*walk->document, value, walk->depth_limit,
                                                                        walk_element, walk);
        dump.put('(');
        dump.number(static_cast<u32>(result.error));
        dump.put(',');
        dump.number(result.member_count);
        dump.put(',');
        dump.number(result.error_offset);
        dump.put(')');
    }
    return true;
}

// The dump of the root object's whole tree, nested values read trusted or fully validated. table: the root
// visit writes the table of bracket ends and the trusted walk uses it.
bool walk_document(Utf8View text, bool trusted, u32 depth_limit, u32 reject_at, Dump* dump,
                   bool table = false) noexcept {
    static u32 index[8192], ends[8192];
    const JsonScanResult scan = json_scan_structurals_avx1(text, {index, 8192});
    if (!scan.ok()) return false;
    const JsonIndexedDocument document{text, {index, scan.count}, 0, table ? ends : nullptr};
    Walk walk{&document, dump, trusted, depth_limit, reject_at, 0};
    dump->used = 0;
    const JsonReadResult root = json_visit_root_object(text, document.structurals, depth_limit, walk_member, &walk,
                                                       table ? ends : nullptr);
    dump->put('(');
    dump->number(static_cast<u32>(root.error));
    dump->put(',');
    dump->number(root.member_count);
    dump->put(',');
    dump->number(root.error_offset);
    dump->put(')');
    return true;
}

bool same_dump(const Dump& left, const Dump& right) noexcept {
    return left.used == right.used && left.used < sizeof(left.text) &&
           bytes_equal(left.text, right.text, left.used);
}

bool agree(Utf8View text, u32 depth_limit, u32 reject_at) noexcept {
    static Dump trusted, checked, tabled;
    return walk_document(text, true, depth_limit, reject_at, &trusted) &&
           walk_document(text, false, depth_limit, reject_at, &checked) && same_dump(trusted, checked) &&
           walk_document(text, true, depth_limit, reject_at, &tabled, true) && same_dump(tabled, checked);
}

// The table that a checked visit writes pairs the brackets as the reference does, with levels that are not
// below the exact ones. The root's own brackets have no entries: nothing steps over the root.
bool ends_table() noexcept {
    static u32 index[256], ends[256], exact[256];
    const Utf8View text = utf8_literal(R"({"a":[{"b":[]},[[1]]],"c":{"d":{"e":[{}]}},"f":[],"g":{}})");
    const JsonScanResult scan = json_scan_structurals_avx1(text, {index, 256});
    if (!scan.ok() || !json_index_ends(text, {index, scan.count}, {exact, 256}) ||
        !json_visit_root_object(text, {index, scan.count}, 64, nullptr, nullptr, ends).ok())
        return false;
    u32 pairs = 0;
    for (u32 i = 1; i + 1 < scan.count; ++i) {
        const char c = text.data[index[i]];
        if (c == '{' || c == '[') {
            if (ends[i] != exact[i]) return false;
            ++pairs;
        } else if ((c == '}' || c == ']') && ends[i] < exact[i]) {
            return false;
        }
    }
    // The reference refuses brackets that do not pair.
    const Utf8View unpaired[]{utf8_literal("[1,2"), utf8_literal("1]"), utf8_literal("[{]}"), utf8_literal("{]")};
    for (const Utf8View bad : unpaired) {
        const JsonScanResult s = json_scan_structurals_avx1(bad, {index, 256});
        if (!s.ok() || json_index_ends(bad, {index, s.count}, {exact, 256})) return false;
    }
    return pairs == 11;
}

// A member list of `count` objects, each with a nested object and array.
u32 make_items(char* out, u32 items) noexcept {
    u32 used = 0;
    const auto put = [&](const char* text) noexcept {
        for (; *text; ++text) out[used++] = *text;
    };
    put("{\"items\":[");
    for (u32 i = 0; i < items; ++i) {
        if (i) put(",");
        put("{\"id\":\"");
        out[used++] = static_cast<char>('0' + i % 10);
        put("\",\"n\":[1,-2.5e3,true,false,null,{\"k\":\"v\\n\"}],\"o\":{\"p\":{\"q\":[]}},\"s\":\"\\u00e9\xc3\xa9\"}");
    }
    put("],\"tail\":0}");
    return used;
}

struct Collected {
    JsonValue values[200];
    u32 count;
};

bool collect_element(void* context, u32, JsonValue value) noexcept {
    auto* collected = static_cast<Collected*>(context);
    if (collected->count == 200) return false;
    collected->values[collected->count++] = value;
    return true;
}

bool find_items(void* context, JsonString name, JsonValue value) noexcept {
    if (json_string_equals_ascii(name, utf8_literal("items"))) *static_cast<JsonValue*>(context) = value;
    return true;
}

// Containers of a registered document scan exactly like the same text scanned alone, at every output capacity.
bool source_answers_like_scan() noexcept {
    static char doc[8192];
    static u32 index[2048], reference[2048 + 80], served[2048 + 80];
    const Utf8View text{doc, make_items(doc, 24)};
    const JsonScanResult whole = json_scan_structurals_avx1(text, {index, 2048});
    JsonValue list{};
    if (!whole.ok() || !json_visit_root_object(text, {index, whole.count}, 64, find_items, &list).ok()) return false;
    const Utf8View ranges[]{text, list.source};
    for (const Utf8View range : ranges) {
        json_scan_source_clear();
        const JsonScanResult full = json_scan_structurals_avx1(range, {reference, 2048});
        const u32 capacities[]{0, 1, 7, 64, full.count - 1, full.count, full.count + 70};
        for (const u32 capacity : capacities) {
            json_scan_source_clear();
            const JsonScanResult expected = json_scan_structurals_avx1(range, {reference, capacity});
            json_scan_source_set(text, {index, whole.count});
            const JsonScanResult actual = json_scan_structurals_avx1(range, {served, capacity});
            if (actual.count != expected.count || actual.error != expected.error) return false;
            // A short output holds the first `capacity` entries.
            const u32 stored = actual.ok() ? actual.count : capacity;
            for (u32 i = 0; i < stored; ++i)
                if (served[i] != reference[i]) return false;
        }
    }
    // Scanning into the index itself ends the registration and still gives the right entries.
    json_scan_source_set(text, {index, whole.count});
    const JsonScanResult over = json_scan_structurals_avx1(list.source, {index, 2048});
    json_scan_source_clear();
    return over.ok() && over.count == json_scan_structurals_avx1(list.source, {reference, 2048}).count;
}

} // namespace

void test_json_reader_visit(void (*check)(bool, const char*) noexcept) noexcept {
    const Utf8View documents[]{
        utf8_literal(R"({"a":1,"b":[true,false,null,-1.5e+3,"x\ny"],"c":{"d":{"e":[[],{}]}},"f":"\u00e9é"})"),
        utf8_literal("{ \"a\" : 1 , \"b\" : [ 1 , 2 ] , \"c\" : { } , \"d\" : [ ] , \"e\" : \"s\" }"),
        utf8_literal("{\t\"a\"\n:\r1\t,\n\"b\"\t:\n[\r1\n,\t2\r]\n,\t\"c\"\r:\t{\n\"x\"\r:\n[\t{\r}\n]\t}\r}"),
        utf8_literal(R"({"a":12 ,"b":true ,"c":null ,"d":"x" ,"e":[1 ,2 ,3 ] ,"f":{"g":-0 }})"),
        utf8_literal(R"({"":"","a":[""],"bb":{"":{}},"\u0061":1,"a\"b":2,"q\\":3})"),
        utf8_literal(R"({"a":{"b":{"c":{"d":{"e":{"f":{"g":{"h":[[[[[1]]]]]}}}}}}}})"),
        utf8_literal(R"({"list":[{"id":1},{"id":2},[3],"s",4,true,null,{"a":[{"b":{}}]}]})"),
    };
    for (const Utf8View text : documents) {
        check(agree(text, 64, ~0u), "json trusted visit agrees with full validation on nested values");
        for (u32 reject = 0; reject < 12; ++reject)
            check(agree(text, 64, reject), "json trusted visit reports a rejecting visitor like full validation");
        for (u32 depth = 1; depth <= 14; ++depth)
            check(agree(text, depth, ~0u), "json trusted visit applies the depth limit like full validation");
    }

    static char items[8192];
    const Utf8View big{items, make_items(items, 24)};
    check(agree(big, 64, ~0u) && agree(big, 5, ~0u) && agree(big, 6, 40), "json trusted visit agrees on a long list");

    // Lookups in reverse and shuffled order, after other visits moved the document's lookup hint.
    static u32 index[8192];
    const JsonScanResult scan = json_scan_structurals_avx1(big, {index, 8192});
    const JsonIndexedDocument document{big, {index, scan.count}};
    JsonValue list{};
    static Collected collected;
    collected.count = 0;
    bool ok = scan.ok() && json_visit_root_object(big, document.structurals, 64, find_items, &list).ok() &&
              json_visit_indexed_array(document, list, 64, collect_element, &collected).ok() &&
              collected.count == 24;
    u32 state = 12345;
    for (u32 round = 0; ok && round < 4; ++round) {
        for (u32 step = 0; ok && step < collected.count; ++step) {
            state = state * 1664525u + 1013904223u;
            const u32 pick = round == 0 ? collected.count - 1 - step : round == 1 ? step : (state >> 8) % collected.count;
            static Dump trusted, checked;
            JsonValue value = collected.values[pick];
            Walk first{&document, &trusted, true, 64, ~0u, 0};
            trusted.used = 0;
            const JsonReadResult a = json_visit_indexed_object(document, value, 64, walk_member, &first);
            value.validated = false;
            Walk second{&document, &checked, false, 64, ~0u, 0};
            checked.used = 0;
            const JsonReadResult b = json_visit_indexed_object(document, value, 64, walk_member, &second);
            ok = a.ok() && b.ok() && a.member_count == b.member_count && same_dump(trusted, checked);
        }
    }
    check(ok, "json indexed visits find values in any order of lookup");

    check(ends_table(), "json ends table pairs the brackets and counts the levels");
    check(source_answers_like_scan(), "json scan source answers container scans like the scanner");
    // A member that was never seen keeps a JsonValue{}: it is no object, array or scalar.
    const JsonValue absent{};
    check(absent.kind != JsonValueKind::object && absent.kind != JsonValueKind::array &&
              absent.kind != JsonValueKind::string && absent.kind != JsonValueKind::null_value,
          "json an absent value (JsonValue{}) has no kind");
}

// Differential coverage against the previous scalar implementation.
namespace json_string_probe {
bool reference_number(const JsonValue& value, u64* output) noexcept {
    if (value.kind != JsonValueKind::number || value.source.bytes == 0) return false;
    u64 result = 0;
    for (u32 offset = 0; offset < value.source.bytes; ++offset) {
        const char current = value.source.data[offset];
        if (current < '0' || current > '9') return false;
        const u64 digit = static_cast<u64>(current - '0');
        if (result > (~0ull - digit) / 10) return false;
        result = result * 10 + digit;
    }
    *output = result;
    return true;
}
bool compare_number(Utf8View source) noexcept {
    // Nonempty null views are outside JsonValue's parsed-source contract.
    if (!source.data && source.bytes) return true;
    for (u32 kind = 0; kind <= static_cast<u32>(JsonValueKind::null_value); ++kind) {
        const JsonValue value{source, 0, static_cast<JsonValueKind>(kind)};
        u64 before = 0xa537ed4f10382acbull, after = before;
        if (reference_number(value, &before) != json_value_to_u64(value, &after) || before != after) return false;
    }
    return true;
}
bool reference_integer(const JsonString& value, u64* output) noexcept {
    if (!value.encoded.data && value.encoded.bytes != 0) return false;
    u32 source_offset = 0, digits = 0;
    u64 result = 0;
    while (source_offset < value.encoded.bytes) {
        u32 codepoint = 0;
        if (!decode_string_scalar(value, &source_offset, &codepoint) || codepoint < '0' || codepoint > '9') return false;
        const u64 digit = codepoint - '0';
        if (result > (~0ull - digit) / 10) return false;
        result = result * 10 + digit;
        ++digits;
    }
    if (!digits) return false;
    *output = result;
    return true;
}
bool compare_integer(Utf8View source) noexcept {
    if (!compare_number(source)) return false;
    for (u32 flag = 0; flag < 2; ++flag) {
        u64 before = 0xa537ed4f10382acbull, after = before;
        const JsonString value{source, 0, flag != 0};
        if (reference_integer(value, &before) != json_string_to_u64(value, &after) || before != after) return false;
    }
    return true;
}
bool reference_ascii(const JsonString& value, const Utf8View& ascii) noexcept {
    if ((!value.encoded.data && value.encoded.bytes != 0) || (!ascii.data && ascii.bytes != 0)) return false;
    u32 source_offset = 0, ascii_offset = 0;
    while (source_offset < value.encoded.bytes) {
        u32 codepoint = 0;
        if (!decode_string_scalar(value, &source_offset, &codepoint) || ascii_offset >= ascii.bytes) return false;
        const u8 expected = static_cast<u8>(ascii.data[ascii_offset++]);
        if (expected >= 0x80 || codepoint != expected) return false;
    }
    return ascii_offset == ascii.bytes;
}
bool compare_ascii(Utf8View source, Utf8View text) noexcept {
    for (u32 flag = 0; flag < 2; ++flag) {
        const JsonString value{source, 0, flag != 0};
        if (reference_ascii(value, text) != json_string_equals_ascii(value, text)) return false;
    }
    return true;
}
JsonStringDecodeResult reference_decode(JsonString value, Slice<char> output) noexcept {
    if ((!value.encoded.data && value.encoded.bytes != 0) || (!output.data && output.count != 0))
        return JsonStringDecodeResult{0, JsonStringDecodeError::invalid_input};

    u32 source_offset = 0;
    u32 required = 0;
    while (source_offset < value.encoded.bytes) {
        u32 codepoint = 0;
        if (!decode_string_scalar(value, &source_offset, &codepoint))
            return JsonStringDecodeResult{0, JsonStringDecodeError::invalid_string};
        char encoded[4]{};
        const u8 bytes = utf8_encode(codepoint, encoded);
        if (bytes == 0 || required > ~0u - bytes)
            return JsonStringDecodeResult{0, JsonStringDecodeError::invalid_string};
        required += bytes;
    }
    if (required > output.count)
        return JsonStringDecodeResult{required, JsonStringDecodeError::output_too_small};

    source_offset = 0;
    u32 destination_offset = 0;
    while (source_offset < value.encoded.bytes) {
        u32 codepoint = 0;
        char encoded[4]{};
        if (!decode_string_scalar(value, &source_offset, &codepoint))
            return JsonStringDecodeResult{0, JsonStringDecodeError::invalid_string};
        const u8 bytes = utf8_encode(codepoint, encoded);
        for (u8 index = 0; index < bytes; ++index) output[destination_offset++] = encoded[index];
    }
    return JsonStringDecodeResult{required, JsonStringDecodeError::none};
}

bool compare(Utf8View source, u32 capacity, bool flag) noexcept {
    char before[258], after[258];
    for (u32 i = 0; i < sizeof(before); ++i) before[i] = after[i] = '\x5a';
    const JsonString value{source, 0, flag};
    const auto expected = reference_decode(value, {capacity ? before + 1 : nullptr, capacity});
    const auto actual = json_string_decode_utf8(value, {capacity ? after + 1 : nullptr, capacity});
    return actual.error == expected.error && actual.bytes == expected.bytes && bytes_equal(before, after, sizeof(before));
}
u32 random(u32& state) noexcept { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
}
void test_json_string_decode(void (*check)(bool, const char*) noexcept) noexcept {
    using namespace json_string_probe;
    const Utf8View integer_cases[]{ {}, utf8_literal("0"), utf8_literal("00"),
        utf8_literal("18446744073709551614"), utf8_literal("18446744073709551615"),
        utf8_literal("18446744073709551616"), utf8_literal("184467440737095516150"),
        utf8_literal("00000018446744073709551615"), utf8_literal("1844674407370955161"),
        utf8_literal("1844674407370955162"), utf8_literal("-1"), utf8_literal("+1"),
        utf8_literal(" 1"), utf8_literal("1 "), utf8_literal("1.0"), utf8_literal("1e1"),
        utf8_literal("\\u0031\\u0032"), utf8_literal("1844674407370955161\\u0035"),
        utf8_literal("1844674407370955161\\u0036"), utf8_literal("\\u0000"),
        utf8_literal("\\uff11"), utf8_literal("\\ud83d\\ude00"), utf8_literal("\\ud800"),
        utf8_literal("123\\u003"), utf8_literal("123\\x"), utf8_literal("123\\") };
    for (auto value : integer_cases) check(compare_integer(value), "JSON integer preserves boundaries, escapes and failed-output contents");
    char boundary[] = "18446744073709551610";
    bool boundary_valid = true;
    for (u32 byte = 0; byte < 256; ++byte) {
        boundary[sizeof(boundary) - 2] = static_cast<char>(byte);
        boundary_valid = boundary_valid && compare_integer({boundary, sizeof(boundary) - 1});
    }
    check(boundary_valid, "JSON numeric and quoted integers preserve every final byte at the overflow boundary");
    char integer_input[256]; u32 integer_state = 0x27fdeb91; bool integer_valid = true;
    for (u32 run = 0; integer_valid && run < 10000; ++run) {
        const u32 bytes = random(integer_state) % 129;
        for (u32 i = 0; i < bytes; ++i)
            integer_input[i] = run & 1 ? static_cast<char>('0' + random(integer_state) % 10) : static_cast<char>(random(integer_state));
        integer_valid = compare_integer({integer_input, bytes});
        const u64 number = (static_cast<u64>(random(integer_state)) << 32) | random(integer_state);
        u64 remaining = number; u32 start = sizeof(integer_input) - 1;
        do { integer_input[--start] = static_cast<char>('0' + remaining % 10); remaining /= 10; } while (remaining);
        u64 parsed = 0;
        integer_valid = integer_valid && json_string_to_u64({{integer_input + start, static_cast<u32>(sizeof(integer_input) - 1 - start)}, 0, false}, &parsed) && parsed == number;
        integer_valid = integer_valid && json_value_to_u64({{integer_input + start, static_cast<u32>(sizeof(integer_input) - 1 - start)}, 0, JsonValueKind::number}, &parsed) && parsed == number;
        integer_input[sizeof(integer_input) - 1] = static_cast<char>('0' + run % 10);
        integer_valid = integer_valid && compare_integer({integer_input + start, static_cast<u32>(sizeof(integer_input) - start)});
    }
    check(integer_valid, "JSON integer agrees with scalar reference on randomized inputs and u64 round trips");
    auto* integer_guard = static_cast<char*>(pages_reserve(8192));
    integer_valid = integer_guard && pages_commit(integer_guard, 4096);
    if (integer_valid) {
        for (u32 i = 0; i < 4096; ++i) integer_guard[i] = '0';
        for (u32 length = 0; integer_valid && length <= 128; ++length)
            integer_valid = compare_integer({integer_guard + 4096 - length, length});
        for (auto value : integer_cases) if (value.data) {
            copy_bytes(integer_guard + 4096 - value.bytes, value.data, value.bytes);
            integer_valid = integer_valid && compare_integer({integer_guard + 4096 - value.bytes, value.bytes});
        }
    }
    if (integer_guard) pages_release(integer_guard, 8192);
    check(integer_valid, "JSON integer respects exact page-end bounds, including truncated escapes");
    bool ascii_valid = true;
    // Equal, ASCII-mismatched and high-bit targets reach every comparison branch for each source byte.
    constexpr u32 ascii_flips[]{0, 1, 0x80};
    for (u32 source = 0; ascii_valid && source < 256; ++source) for (const u32 flip : ascii_flips) {
        const char a = static_cast<char>(source), b = static_cast<char>(source ^ flip);
        if (!compare_ascii({&a, 1}, {&b, 1})) { ascii_valid = false; break; }
    }
    check(ascii_valid, "JSON ASCII equality preserves every single-byte source comparison");
    const Utf8View ascii_cases[]{ {}, utf8_literal("id"), utf8_literal("identifier"),
        utf8_literal("\\u0069d"), utf8_literal("\\n"), utf8_literal("\n"), utf8_literal("\\\\"),
        utf8_literal("\\\""), utf8_literal("\""), utf8_literal("\\u0000"), {"\0", 1},
        utf8_literal("\\u00e9"), utf8_literal("\xc3\xa9"), utf8_literal("\\ud83d\\ude00"),
        utf8_literal("\\ud800"), utf8_literal("\\u123x"), utf8_literal("\\x"), utf8_literal("tail\\") };
    for (auto a : ascii_cases) for (auto b : ascii_cases)
        check(compare_ascii(a, b), "JSON ASCII equality preserves escapes, Unicode, malformed input and null views");
    char ascii_source[128], ascii_target[128]; u32 ascii_state = 0x683114u;
    ascii_valid = true;
    for (u32 run = 0; ascii_valid && run < 20000; ++run) {
        const u32 source_bytes = random(ascii_state) % 129;
        const u32 target_bytes = run & 1 ? source_bytes : random(ascii_state) % 129;
        for (u32 i = 0; i < 128; ++i) {
            ascii_source[i] = static_cast<char>(random(ascii_state) & (run & 2 ? 127 : 255));
            ascii_target[i] = run & 1 ? ascii_source[i] : static_cast<char>(random(ascii_state));
        }
        ascii_valid = compare_ascii({ascii_source, source_bytes}, {ascii_target, target_bytes});
    }
    check(ascii_valid, "JSON ASCII equality agrees with scalar reference on randomized strings");
    auto* guarded_ascii = static_cast<char*>(pages_reserve(8192));
    ascii_valid = guarded_ascii && pages_commit(guarded_ascii, 4096);
    if (ascii_valid) {
        for (u32 i = 0; i < 4096; ++i) guarded_ascii[i] = 'x';
        for (u32 length = 0; ascii_valid && length <= 128; ++length) {
            const Utf8View view{guarded_ascii + 4096 - length, length};
            ascii_valid = compare_ascii(view, view) && compare_ascii(view, utf8_literal("x")) &&
                          compare_ascii(utf8_literal("x"), view);
        }
    }
    if (guarded_ascii) pages_release(guarded_ascii, 8192);
    check(ascii_valid, "JSON ASCII comparison never reads past source or target view bounds");
    char input[256]; u32 state = 0x437a531fu; bool valid = true;
    // Arbitrary bytes include malformed UTF-8 and escapes, embedded NUL/control
    // bytes, and caller hints that disagree with the source. Preserve semantics.
    for (u32 run = 0; valid && run < 10'000; ++run) {
        const u32 length = random(state) % 257;
        for (u32 i = 0; i < length; ++i) input[i] = static_cast<char>(random(state) & ((run & 1) ? 0x7f : 0xff));
        valid = compare({input, length}, random(state) % 257, (run & 1) != 0);
    }
    check(valid, "json decoder preserves scalar results and untouched output for arbitrary bytes");
    const Utf8View cases[]{utf8_literal(""), utf8_literal("plain text"),
        utf8_literal("\\u0000\\t\\n\\r\\b\\f\\/\\\\\\\""), utf8_literal("\\u007f\\u0080\\u07ff\\u0800\\ud7ff\\ue000\\uffff"),
        utf8_literal("\\ud800\\udc00\\udbff\\udfff"), utf8_literal("\\uD800"),
        utf8_literal("\\udc00"), utf8_literal("\\u123x"), utf8_literal("tail\\"), utf8_literal("\\x")};
    for (const auto source : cases) for (u32 capacity = 0; capacity <= 80; ++capacity)
        check(compare(source, capacity, false) && compare(source, capacity, true),
              "json decoder preserves escape, surrogate, capacity and hint semantics");
    // Sample the Unicode range to exercise every UTF-8 width independently of escaping.
    valid = true;
    for (u32 scalar = 0; valid && scalar <= 0x10ffff; scalar += 97) {
        const u8 bytes = utf8_encode(scalar, input);
        if (!bytes) continue;
        valid = compare({input, bytes}, bytes, false) && compare({input, bytes}, bytes - 1, true);
    }
    check(valid, "json decoder preserves valid Unicode and tight output capacities");
    for (const auto source : cases) {
        char before[256], after[256];
        copy_bytes(before, source.data, source.bytes); copy_bytes(after, source.data, source.bytes);
        const auto expected = reference_decode({{before, source.bytes}, 0, false}, {before, sizeof(before)});
        const auto actual = json_string_decode_utf8({{after, source.bytes}, 0, false}, {after, sizeof(after)});
        check(actual.error == expected.error && actual.bytes == expected.bytes &&
              bytes_equal(before, after, source.bytes), "json decoder preserves in-place unescaping");
    }
    auto* source_pages = static_cast<char*>(pages_reserve(8192));
    auto* output_pages = static_cast<char*>(pages_reserve(8192));
    valid = source_pages && output_pages && pages_commit(source_pages, 4096) &&
            pages_commit(output_pages, 4096);
    for (u32 length = 1; valid && length <= 256; ++length) {
        char* source = source_pages + 4096 - length;
        char* destination = output_pages + 4096 - length;
        for (u32 i = 0; i < length; ++i) source[i] = 'a' + i % 26;
        const auto decoded = json_string_decode_utf8({{source, length}, 0, false}, {destination, length});
        valid = decoded.ok() && decoded.bytes == length && bytes_equal(source, destination, length);
    }
    check(valid, "json plain-string copies stay within exact page-boundary input and output");
    if (source_pages) pages_release(source_pages, 8192);
    if (output_pages) pages_release(output_pages, 8192);
}
}
