#include "maicord/protocol/voice/mls_objects.hpp"
#include "maicord/protocol/voice/mls_reader.hpp"
#include "maicord/protocol/voice/mls_encoding.hpp"
#include "maicord/app/voice/mls/group.hpp"
#include "../../support/mls_fixture_digest.hpp"
#include "../../support/test_output.hpp"
#include "maicord/core/byte_order.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;
#include "../../data/mls_object_vectors.hpp"
bool filled(const void* data, u32 count, u8 value = 0xa5) noexcept {
    return test_filled(static_cast<const u8*>(data), count, value);
}
// A corpus GroupContext as the client meets one, at the head of a GroupInfo: the context's n bytes, then an empty
// extension list and confirmation tag, signer 0 and an empty signature. Every truncation fails atomically and the
// context view covers exactly the n bytes.
MlsGroupContextView group_context(Check check, u8* data, u32 n) noexcept {
    constexpr u8 trailer[]{0, 0, 0, 0, 0, 0, 0};
    copy_bytes(data + n, trailer, sizeof(trailer));
    const u32 bytes = n + sizeof(trailer);
    MlsGroupInfoView view{};
    check(mls_group_info_decode({data, bytes}, &view).ok() && view.context.serialized.data == data &&
              view.context.serialized.count == n && !view.extensions.count && !view.signer,
          "MLS published/independent group context decodes at the head of a GroupInfo");
    MlsGroupInfoView unchanged;
    memset(&unchanged, 0xa5, sizeof(unchanged));
    for (u32 cut = 0; cut != bytes; ++cut) {
        const auto failed = mls_group_info_decode({data, cut}, &unchanged);
        check(!failed.ok() && !failed.bytes && filled(&unchanged, sizeof(unchanged)),
              "MLS every group context truncation preserves output");
    }
    return view.context;
}
template <typename T> void exercise_tbs(Check check, T view, u8* encoded) noexcept {
    view.signature = {nullptr, 1}; // Excluded outer signature must not be read.
    memset(encoded, 0xa5, 16384);
    auto result = mls_encode_tbs(view, {encoded, 16384});
    check(result.ok() && result.bytes == view.tbs.count &&
              bytes_equal(encoded, view.tbs.data, result.bytes) &&
              filled(encoded + result.bytes, 16384 - result.bytes),
          "MLS TBS writer reproduces independent signed bytes and ignores excluded signature");
    memset(encoded, 0xa5, 16384);
    result = mls_encode_tbs(view, {encoded, view.tbs.count - 1});
    check(result.error == MlsWireError::output_capacity && !result.bytes && filled(encoded, 16384),
          "MLS TBS insufficient capacity preserves entire output");
}
template <typename T, MlsDecodeResult (*Prefix)(ConstSlice<u8>, T*) noexcept>
T exercise(Check check, u8* data, u32 n) noexcept {
    T view{};
    const auto result = Prefix({data, n}, &view);
    check(result.ok() && result.bytes == n, "MLS published/independent object decode");
    u8 encoded[16384];
    exercise_tbs(check, view, encoded);
    T unchanged;
    memset(&unchanged, 0xa5, sizeof(unchanged));
    for (u32 cut = 0; cut != n; ++cut) {
        const auto failed = Prefix({data, cut}, &unchanged);
        check(!failed.ok() && !failed.bytes && filled(&unchanged, sizeof(unchanged)),
              "MLS every object truncation preserves output");
    }
    data[n] = 0xaa;
    check(Prefix({data, n + 1}, &unchanged).bytes == n, "MLS prefix consumes exactly one nested object");
    return view;
}
void write_failures(Check check) noexcept {
    u8 output[128];
    MlsLeafView leaf{};
    leaf.credential.type = 1;
    leaf.source = MlsLeafSource::update;
    // Building fields directly must not depend on a previously decoded object.
    leaf.serialized = {nullptr, 42};
    leaf.tbs = {nullptr, 42};
    const u8 expected[]{0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 2, 0};
    auto result = mls_encode_tbs(leaf, {output, sizeof(output)});
    check(result.ok() && result.bytes == sizeof(expected) &&
              bytes_equal(output, expected, sizeof(expected)),
          "MLS serialize newly constructed fields without cached wire bytes");
    auto reject = [&](MlsWireError error) noexcept {
        memset(output, 0xa5, sizeof(output));
        const auto encoded = mls_encode_tbs(leaf, {output, sizeof(output)});
        check(encoded.error == error && !encoded.bytes && filled(output, sizeof(output)),
              "MLS invalid serialization fields rejected atomically");
    };
    leaf.encryption_key = {nullptr, 0x40000000};
    reject(MlsWireError::size_overflow);
    leaf.encryption_key = {};
    leaf.credential.type = 0;
    reject(MlsWireError::unsupported_credential);
    leaf.credential.type = 1;
    leaf.source = static_cast<MlsLeafSource>(0);
    reject(MlsWireError::invalid_leaf_source);
    leaf.source = MlsLeafSource::update;
    leaf.capabilities.versions = {expected, 1};
    reject(MlsWireError::malformed);
    leaf.capabilities.versions = {};
    const u8 bad_extension[]{0, 1, 0x40, 0};
    leaf.extensions = {bad_extension, sizeof(bad_extension)};
    reject(MlsWireError::noncanonical_length);
    leaf.extensions = {bad_extension, 1};
    reject(MlsWireError::truncated);
    leaf.extensions = {};
    leaf.credential.type = 2;
    const u8 bad_certificate[]{2, 0};
    leaf.credential.certificates = {bad_certificate, sizeof(bad_certificate)};
    reject(MlsWireError::truncated);
}
void write_boundaries(Check check) noexcept {
    constexpr u32 capacity = 32768;
    auto* storage =
        static_cast<u8*>(VirtualAlloc(nullptr, capacity * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(storage != nullptr, "MLS writer boundary allocation");
    if (!storage) return;
    for (u32 i = 0; i != capacity; ++i) storage[i] = static_cast<u8>(i);
    const u32 counts[]{0, 1, 63, 64, 16383, 16384};
    for (const auto count : counts) {
        MlsKeyPackageView package{};
        package.version = 0xffff;
        package.cipher_suite = 0xabcd;
        package.init_key = {storage, count};
        package.leaf.credential.type = 1;
        package.leaf.source = MlsLeafSource::key_package;
        package.leaf.not_after = ~u64{0};
        u8* wire = storage + capacity;
        const auto encoded = mls_encode_tbs(package, {wire, capacity - 1});
        u8 prefix[4];
        const u32 prefix_bytes = mls_vector_length(count, prefix);
        // Header 4, minimal key-package leaf 29, package extensions 1.
        check(encoded.ok() && encoded.bytes == count + prefix_bytes + 34 &&
                  bytes_equal(wire + 4, prefix, prefix_bytes),
              "MLS writer size and canonical vector prefixes across length boundaries");
        wire[encoded.bytes] = 0; // Empty package signature completes the object.
        MlsKeyPackageView decoded{};
        check(encoded.ok() &&
                  mls_key_package_decode_prefix({wire, encoded.bytes + 1}, &decoded).bytes == encoded.bytes + 1 &&
                  decoded.version == package.version && decoded.cipher_suite == package.cipher_suite &&
                  decoded.leaf.not_after == package.leaf.not_after && decoded.init_key.count == count &&
                  bytes_equal(decoded.init_key.data, storage, count),
              "MLS writer preserves scalar endianness and vector payloads at boundaries");
    }
    VirtualFree(storage, 0, MEM_RELEASE);
}
void corpus(Check check, u8* buffer) noexcept {
    void* hash = nullptr;
    check(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0) >= 0,
          "MLS object corpus hash init");
    if (!hash) return;
    for (const auto& v : mls_object_vectors) {
        const u32 n = test_unhex(v.hex, buffer);
        MlsFixtureDigest d{check, hash, {buffer, n}};
        if (v.kind == 1) {
            d.package(exercise<MlsKeyPackageView, mls_key_package_decode_prefix>(check, buffer, n));
        } else if (v.kind == 2) d.leaf(exercise<MlsLeafView, mls_leaf_decode_prefix>(check, buffer, n));
        else d.group(group_context(check, buffer, n));
    }
    u8 actual[32], expected[32];
    test_unhex(mls_object_digest, expected);
    check(BCryptFinishHash(hash, actual, 32, 0) >= 0 && bytes_equal(actual, expected, 32),
          "All 903 object views match independent normalized corpus");
    BCryptDestroyHash(hash);
}
void lengths(Check check) noexcept {
    struct V {
        const char* hex;
        u32 value;
    };
    const V values[]{{"00", 0},
                     {"3f", 63},
                     {"4040", 64},
                     {"7fff", 16383},
                     {"80004000", 16384},
                     {"bfffffff", 0x3fffffff},
                     {"9d7f3e7d", 494878333},
                     {"7bbd", 15293},
                     {"25", 37}};
    for (const auto& v : values) {
        u8 b[4], encoded[4];
        const u32 n = test_unhex(v.hex, b);
        MlsReader r{{b, n}};
        check(r.length() == v.value && r.result().ok() && r.used == n,
              "MLS canonical length independent/RFC answer");
        check(mls_vector_length(v.value, encoded) == n && bytes_equal(b, encoded, n),
              "MLS shared writer canonical bytes");
        for (u32 cut = 0; cut != n; ++cut) {
            MlsReader short_reader{{b, cut}};
            short_reader.length();
            check(!short_reader.result().ok(), "MLS length truncation rejected");
        }
    }
    const char* invalid[]{"4000", "403f", "80000000", "80003fff", "c0", "ff"};
    for (auto hex : invalid) {
        u8 b[4];
        const u32 n = test_unhex(hex, b);
        MlsReader r{{b, n}};
        r.length();
        const auto first = r.result();
        check(!first.ok(), "MLS rejects overlong or reserved length");
        r.integer(8);
        r.vector();
        check(r.result().error == first.error,
              "MLS reader first error remains stable");
    }
    MlsReader empty{{}};
    check(!empty.take(0).count && empty.result().ok(), "MLS null empty span avoids pointer arithmetic");
    u8 huge[]{0xbf, 0xff, 0xff, 0xff};
    MlsReader no_payload{{huge, 4}};
    no_payload.vector();
    check(no_payload.result().error == MlsWireError::truncated,
          "MLS maximum vector cannot overrun supplied input");
    u8 minimal[32]{};
    minimal[3] = 1;  // Basic credential; all vectors empty.
    minimal[10] = 1; // KeyPackage source, with a 16-byte lifetime.
    MlsLeafView output;
    memset(&output, 0xa5, sizeof(output));
    minimal[5] = 1; // Odd-length version capability vector.
    check(mls_leaf_decode_prefix({minimal, 29}, &output).error == MlsWireError::malformed &&
              filled(&output, sizeof(output)),
          "MLS rejects partial u16 capability elements");
    minimal[5] = 0;
    minimal[3] = 3;
    check(mls_leaf_decode_prefix({minimal, 29}, &output).error == MlsWireError::unsupported_credential &&
              filled(&output, sizeof(output)),
          "MLS does not guess unknown credential union framing");
    minimal[3] = 1;
    minimal[10] = 4;
    check(mls_leaf_decode_prefix({minimal, 29}, &output).error == MlsWireError::invalid_leaf_source &&
              filled(&output, sizeof(output)),
          "MLS rejects unknown leaf source union");
    minimal[10] = 1;
    minimal[27] = 3;
    minimal[28] = 0;
    minimal[29] = 10;
    minimal[30] = 0x40;
    const auto extension_error = mls_leaf_decode_prefix({minimal, 32}, &output);
    check(extension_error.error == MlsWireError::truncated && filled(&output, sizeof(output)),
          "MLS nested extension errors fail the leaf");
}
// The signed vectors' Basic credential (tools/mls_objects_oracle.py, removed in 5d2c32982), which the DAVE profile
// requires.
constexpr u64 kSignedUser = 0x0102030405060708;
// The client's KeyPackage check over a whole input.
MlsStatus parse(KdfSha256Workspace& workspace, ConstSlice<u8> input, MlsKeyPackage* package) noexcept {
    u32 consumed = 0;
    const auto status = mls_key_package_parse(workspace, input, true, package, &consumed);
    return status == MlsStatus::ok && consumed != input.count ? MlsStatus::malformed : status;
}
void crypto(Check check, u8* buffer) noexcept {
    KdfSha256Workspace workspace{};
    check(kdf_sha256_initialize(&workspace).ok(), "MLS package crypto workspace");
    if (!workspace.storage.data) return;
    for (const auto& v : mls_signed_vectors) {
        const u32 n = test_unhex(v.package, buffer);
        u8 ref[32];
        test_unhex(v.reference, ref);
        MlsKeyPackage output{}, rejected{};
        check(parse(workspace, {buffer, n}, &output) == MlsStatus::ok && bytes_equal(output.reference, ref, 32) &&
                  output.user_id == kSignedUser,
              "Independent signed KeyPackage verifies both signatures and reference, including unknown "
              "extensions");
        for (u32 i = 0; i != n; ++i) {
            buffer[i] ^= 1;
            check(parse(workspace, {buffer, n}, &rejected) != MlsStatus::ok,
                  "MLS rejects every single-byte signed package tamper");
            buffer[i] ^= 1;
        }
        const u32 capacity = workspace.storage.capacity;
        workspace.storage.capacity = 1;
        check(parse(workspace, {buffer, n}, &rejected) == MlsStatus::crypto_failure,
              "MLS package hash provider failure");
        workspace.storage.capacity = capacity;
        check(parse(workspace, {buffer, n}, &output) == MlsStatus::ok, "MLS package retry after provider failure");
        const u8* points[]{output.init_key, output.leaf_encryption_key, output.signature_key};
        for (const u8* point : points) {
            u8 saved_point[65];
            auto* target = buffer + (point - buffer);
            copy_bytes(saved_point, target, 65);
            memset(target + 1, 0, 64);
            check(parse(workspace, {buffer, n}, &rejected) == MlsStatus::crypto_failure,
                  "MLS validates each curve point");
            copy_bytes(target, saved_point, 65);
        }
        // Distinct valid init/leaf keys are checked before signatures; copying
        // the leaf key into init must not be accepted despite both being valid.
        const u32 offset = static_cast<u32>(output.init_key - buffer);
        u8 saved[65];
        copy_bytes(saved, buffer + offset, 65);
        copy_bytes(buffer + offset, output.leaf_encryption_key, 65);
        check(parse(workspace, {buffer, n}, &rejected) == MlsStatus::malformed, "MLS rejects init/leaf key reuse");
        copy_bytes(buffer + offset, saved, 65);
    }
    check(filled(workspace.storage.data, workspace.storage.capacity, 0),
          "MLS package crypto workspace erased");
    kdf_sha256_release(&workspace);
}
void guards(Check check, u8* buffer) noexcept {
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const u32 page = system.dwPageSize;
    auto* mem = static_cast<u8*>(VirtualAlloc(nullptr, page * 4, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(mem != nullptr, "MLS object guards allocation");
    if (!mem) return;
    const u32 n = test_unhex(mls_signed_vectors[0].package, buffer);
    auto* input = mem + page - n;
    auto* end = mem + page * 3;
    copy_bytes(input, buffer, n);
    DWORD old = 0;
    check(VirtualProtect(mem, page, PAGE_READONLY, &old) &&
              VirtualProtect(mem + page, page, PAGE_NOACCESS, &old) &&
              VirtualProtect(end, page, PAGE_NOACCESS, &old),
          "MLS object immutable and inaccessible pages");
    auto* view = reinterpret_cast<MlsKeyPackageView*>(end - sizeof(MlsKeyPackageView));
    check(mls_key_package_decode_prefix({input, n}, view).bytes == n && view->serialized.data == input,
          "MLS exact input and view output guard");
    const auto encode_view = *view;
    const u32 tbs_bytes = encode_view.tbs.count;
    const auto encoded = mls_encode_tbs(encode_view, {end - tbs_bytes, tbs_bytes});
    check(encoded.ok() && encoded.bytes == tbs_bytes && bytes_equal(end - tbs_bytes, input, tbs_bytes),
          "MLS signed package TBS exact output guard and read-only source");
    KdfSha256Workspace workspace{};
    check(kdf_sha256_initialize(&workspace).ok(), "MLS crypto guard workspace");
    check(parse(workspace, {input, n}, reinterpret_cast<MlsKeyPackage*>(end - sizeof(MlsKeyPackage))) ==
              MlsStatus::ok,
          "MLS exact signed candidate guard");
    kdf_sha256_release(&workspace);
    // Every encoded prefix length ends at a guard, rather than merely shortening
    // a readable allocation. Even the one-byte header case must not over-read.
    const u32 cuts[]{0, 1, 2, 3, 4, 63, 64, 65, n - 1};
    for (auto cut : cuts) {
        check(VirtualProtect(mem, page, PAGE_READWRITE, &old) != 0, "MLS guard rewrite");
        copy_bytes(mem + page - cut, buffer, cut);
        check(VirtualProtect(mem, page, PAGE_READONLY, &old) != 0, "MLS guard read-only");
        memset(view, 0xa5, sizeof(*view));
        check(!mls_key_package_decode_prefix({mem + page - cut, cut}, view).ok() && filled(view, sizeof(*view)),
              "MLS truncated input guard preserves prior view");
    }
    VirtualFree(mem, 0, MEM_RELEASE);
}
} // namespace
void test_mls_objects(Check check) noexcept {
    lengths(check);
    write_failures(check);
    write_boundaries(check);
    auto* buffer = static_cast<u8*>(VirtualAlloc(nullptr, 16384, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(buffer != nullptr, "MLS object fixture buffer");
    if (!buffer) return;
    corpus(check, buffer);
    crypto(check, buffer);
    guards(check, buffer);
    VirtualFree(buffer, 0, MEM_RELEASE);
}

namespace {
// The join messages: a Welcome and a GroupInfo, each decoded whole.
namespace join {
#include "../../data/mls_join_message_vectors.hpp"
constexpr u32 capacity = 32768;
template <typename T, MlsDecodeResult (*Exact)(ConstSlice<u8>, T*) noexcept>
T exercise(Check check, u8* data, u32 n) noexcept {
    T view{};
    check(Exact({data, n}, &view).ok(), "MLS independent join object decode");
    T unchanged;
    memset(&unchanged, 0xa5, sizeof(unchanged));
    for (u32 cut = 0; cut != n; ++cut) {
        const auto short_read = Exact({data, cut}, &unchanged);
        check(!short_read.ok() && !short_read.bytes &&
                  filled(&unchanged, sizeof(unchanged)),
              "MLS every join object truncation is atomic");
    }
    data[n] = 0xaa;
    check(Exact({data, n + 1}, &unchanged).error == MlsWireError::trailing_data &&
              filled(&unchanged, sizeof(unchanged)),
          "MLS join exact decoder rejects trailing bytes");
    return view;
}
// MLSMessage envelope: version(2) wire_format(2), then the Welcome (3) or
// GroupInfo (4) body.
void corpus(Check check, u8* data) noexcept {
    void* hash = nullptr;
    check(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0) >= 0,
          "MLS join corpus digest init");
    if (!hash) return;
    for (const auto* hex : mls_join_message_vectors) {
        const u32 n = test_unhex(hex, data);
        const u16 version = byte_load_be16(data), format = byte_load_be16(data + 2);
        check(n > 4 && version == 1 && (format == 3 || format == 4), "MLS join envelope is a Welcome or GroupInfo");
        MlsFixtureDigest digest{check, hash, {data, n},
            "MLS join fields borrow only supplied wire", "MLS join normalized field size", "MLS join normalized field payload"};
        digest.number(version, 2);
        digest.number(format, 2);
        if (format == 3) {
            auto raw = exercise<MlsWelcomeView, mls_welcome_decode>(check, data + 4, n - 4);
            check(raw.serialized.data == data + 4, "MLS Welcome body excludes header");
            digest.number(raw.cipher_suite, 2);
            digest.field(raw.secrets);
            u32 used = 0;
            while (used < raw.secrets.count) {
                MlsEncryptedGroupSecretsView entry{};
                const auto result = mls_encrypted_group_secrets_decode_prefix(
                    {raw.secrets.data + used, raw.secrets.count - used}, &entry);
                check(result.ok() && result.bytes > 0, "MLS Welcome member entry iteration");
                if (!result.ok() || !result.bytes) break;
                digest.field(entry.new_member);
                digest.field(entry.kem_output);
                digest.field(entry.ciphertext);
                digest.field(entry.serialized);
                used += result.bytes;
            }
            digest.field(raw.encrypted_group_info);
            digest.field(raw.serialized);
        } else {
            auto raw = exercise<MlsGroupInfoView, mls_group_info_decode>(check, data + 4, n - 4);
            check(raw.context.serialized.data == data + 4 && raw.tbs.data == data + 4,
                  "MLS nested GroupInfo signed context excludes message header");
            digest.group(raw.context);
            digest.field(raw.extensions);
            digest.field(raw.confirmation_tag);
            digest.number(raw.signer, 4);
            digest.field(raw.signature);
            digest.field(raw.serialized);
            digest.field(raw.tbs);
        }
        digest.field({data, n});
    }
    u8 expected[32], actual[32];
    test_unhex(mls_join_message_digest, expected);
    check(BCryptFinishHash(hash, actual, 32, 0) >= 0 && bytes_equal(expected, actual, 32),
          "All 604 MLS join messages match independent normalized fields");
    BCryptDestroyHash(hash);
}
void malformed(Check check) noexcept {
    const u8 bad_welcome[]{0, 2, 2, 0, 0, 0};
    MlsWelcomeView unchanged;
    memset(&unchanged, 0xa5, sizeof(unchanged));
    const auto bad = mls_welcome_decode({bad_welcome, sizeof(bad_welcome)}, &unchanged);
    check(bad.error == MlsWireError::truncated && filled(&unchanged, sizeof(unchanged)),
          "MLS Welcome nested entry failures fail the Welcome");
}
// Decodes a body that ends at an inaccessible page into a view that ends at
// another one, from read-only input.
template <typename T, MlsDecodeResult (*Exact)(ConstSlice<u8>, T*) noexcept>
void guard_case(Check check, u8* memory, u32 page, const u8* body, u32 n) noexcept {
    DWORD old = 0;
    auto* output = reinterpret_cast<T*>(memory + page * 3 - sizeof(T));
    check(VirtualProtect(memory, page, PAGE_READWRITE, &old) != 0, "MLS join guard input write");
    copy_bytes(memory + page - n, body, n);
    check(VirtualProtect(memory, page, PAGE_READONLY, &old) != 0, "MLS join immutable wire input");
    check(Exact({memory + page - n, n}, output).ok(), "MLS join exact view output guard");
    const u32 cuts[]{0, 1, 2, 3, 4, 5, n - 1};
    for (const auto cut : cuts) {
        check(VirtualProtect(memory, page, PAGE_READWRITE, &old) != 0, "MLS join guard prefix write");
        copy_bytes(memory + page - cut, body, cut);
        check(VirtualProtect(memory, page, PAGE_READONLY, &old) != 0, "MLS join guard prefix read-only");
        memset(output, 0xa5, sizeof(*output));
        check(!Exact({memory + page - cut, cut}, output).ok() && filled(output, sizeof(*output)),
              "MLS truncated join input guard preserves output");
    }
}
void guards(Check check, u8* buffer) noexcept {
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const u32 page = system.dwPageSize;
    auto* memory =
        static_cast<u8*>(VirtualAlloc(nullptr, page * 4, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(memory != nullptr, "MLS join guard allocation");
    if (!memory) return;
    DWORD old = 0;
    check(VirtualProtect(memory + page, page, PAGE_NOACCESS, &old) &&
              VirtualProtect(memory + page * 3, page, PAGE_NOACCESS, &old),
          "MLS join inaccessible boundaries");
    u32 n = test_unhex(mls_join_message_vectors[0], buffer); // Welcome
    guard_case<MlsWelcomeView, mls_welcome_decode>(check, memory, page, buffer + 4, n - 4);
    n = test_unhex(mls_join_message_vectors[1], buffer); // GroupInfo
    guard_case<MlsGroupInfoView, mls_group_info_decode>(check, memory, page, buffer + 4, n - 4);
    VirtualFree(memory, 0, MEM_RELEASE);
}
} // namespace join
} // namespace
void test_mls_join_messages(Check check) noexcept {
    auto* storage = static_cast<u8*>(VirtualAlloc(nullptr, join::capacity, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(storage != nullptr, "MLS join test buffers");
    if (!storage) return;
    join::corpus(check, storage);
    join::malformed(check);
    join::guards(check, storage);
    VirtualFree(storage, 0, MEM_RELEASE);
}
} // namespace maicord
