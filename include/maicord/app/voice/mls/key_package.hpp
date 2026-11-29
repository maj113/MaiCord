#pragma once
#include "maicord/app/voice/mls/signature.hpp"
#include "maicord/protocol/voice/mls_objects.hpp"

namespace maicord {
// The DAVE profile of a LeafNode, for KeyPackages and ratchet-tree leaves:
// Basic eight-byte identity (big-endian snowflake, returned), required
// version/suite/credential capabilities, no default listings and advertised,
// unique leaf extensions. No signature or key validation.
bool mls_leaf_check_dave(const MlsLeafView& leaf, u64* user_id) noexcept;
// The DAVE profile of KeyPackage extensions: unique and advertised by the leaf
// (unknown extension contents are ignored; DAVE members do not validate the
// package lifetime).
bool mls_key_package_extensions_dave(const MlsKeyPackageView& package) noexcept;
} // namespace maicord
