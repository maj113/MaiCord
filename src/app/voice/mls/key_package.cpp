#include "maicord/app/voice/mls/key_package.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/protocol/voice/mls_reader.hpp"

namespace maicord {
namespace {
bool includes(ConstSlice<u8> values, u16 value) noexcept {
    for (u32 i = 0; i < values.count; i += 2)
        if (byte_load_be16(values.data + i) == value)
            return true;
    return false;
}
bool lists_defaults(ConstSlice<u8> values, u16 last_default) noexcept {
    for (u32 i = 0; i < values.count; i += 2) {
        const u16 value = byte_load_be16(values.data + i);
        if (value >= 1 && value <= last_default)
            return true;
    }
    return false;
}
// One bit per wire codepoint prevents repeated capability searches or quadratic
// duplicate scans. Only nonempty extension lists take this 8 KiB scratch.
// Consuming an allowed bit checks advertisement and uniqueness in one operation.
__declspec(noinline) bool extensions_valid(ConstSlice<u8> data, ConstSlice<u8> capabilities,
                                           bool leaf) noexcept {
    u64 allowed[1024]{};
    for (u32 i = 0; i < capabilities.count; i += 2) {
        const u16 id = byte_load_be16(capabilities.data + i);
        allowed[id >> 6] |= u64{1} << (id & 63);
    }
    if (leaf)
        allowed[0] |= u64{1} << 1; // application_id is implicitly supported.
    MlsReader reader{data};
    while (reader.used < data.count) {
        const auto id = static_cast<u16>(reader.integer(2));
        const auto value = reader.vector();
        if (reader.error != MlsWireError::none)
            return false;
        // RFC 9420 default extension locations: only application_id is valid
        // in a leaf; the remaining defaults belong to GroupInfo/GroupContext.
        if (id >= 1 && id <= 5 && !(leaf && id == 1))
            return false;
        const u64 bit = u64{1} << (id & 63);
        if (!(allowed[id >> 6] & bit))
            return false;
        allowed[id >> 6] &= ~bit;
        if (id == 1) {
            MlsReader application{value};
            application.vector();
            if (!application.result().ok() || application.used != value.count)
                return false;
        }
    }
    return true;
}
} // namespace
bool mls_leaf_check_dave(const MlsLeafView& leaf, u64* user_id) noexcept {
    const auto& caps = leaf.capabilities;
    if (leaf.credential.type != 1 || leaf.credential.identity.count != 8 || !includes(caps.versions, 1) ||
        !includes(caps.cipher_suites, 2) || !includes(caps.credentials, 1) || lists_defaults(caps.extensions, 5) ||
        lists_defaults(caps.proposals, 7) ||
        (leaf.extensions.count && !extensions_valid(leaf.extensions, caps.extensions, true)))
        return false;
    *user_id = byte_load_be64(leaf.credential.identity.data);
    return true;
}
bool mls_key_package_extensions_dave(const MlsKeyPackageView& package) noexcept {
    return !package.extensions.count ||
           extensions_valid(package.extensions, package.leaf.capabilities.extensions, false);
}
} // namespace maicord
