#include "maicord/app/voice/mls/group.hpp"
#include "../../../support/test_output.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;
#include "../../../data/dave_package_policy_vectors.hpp"
MlsStatus parse(KdfSha256Workspace& workspace, ConstSlice<u8> input, MlsKeyPackage* package,
                u32* consumed) noexcept {
    return mls_key_package_parse(workspace, input, true, package, consumed);
}
void guard(Check check, KdfSha256Workspace& workspace, ConstSlice<u8> input) noexcept {
    Win32SystemInfo system{};
    GetSystemInfo(system.native());
    const u32 page = system.dwPageSize;
    auto* memory =
        static_cast<u8*>(VirtualAlloc(nullptr, page * 4, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(memory != nullptr && input.count < page, "DAVE profile guard allocation");
    if (!memory)
        return;
    auto* source = memory + page - input.count;
    copy_bytes(source, input.data, input.count);
    auto* output = reinterpret_cast<MlsKeyPackage*>(memory + page * 3 - sizeof(MlsKeyPackage));
    DWORD old = 0;
    check(VirtualProtect(memory, page, PAGE_READONLY, &old) &&
              VirtualProtect(memory + page, page, PAGE_NOACCESS, &old) &&
              VirtualProtect(memory + page * 3, page, PAGE_NOACCESS, &old),
          "DAVE profile immutable input and exact output guards");
    u32 consumed = 0;
    check(parse(workspace, {source, input.count}, output, &consumed) == MlsStatus::ok &&
              consumed == input.count && output->leaf_node.data > source &&
              output->leaf_node.data < source + input.count,
          "DAVE profile/crypto checks preserve borrowed input at guard boundaries");
    VirtualFree(memory, 0, MEM_RELEASE);
}
} // namespace
void test_dave_package_policy(Check check) noexcept {
    KdfSha256Workspace workspace{};
    check(kdf_sha256_initialize(&workspace).ok(), "DAVE policy workspace");
    auto* buffer = static_cast<u8*>(VirtualAlloc(nullptr, 16384, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(buffer != nullptr, "DAVE policy fixture buffer");
    if (!buffer) {
        kdf_sha256_release(&workspace);
        return;
    }
    // Every fixture is validly signed (tools/dave_package_policy_vectors.py, removed in 5d2c32982, verified each
    // signature), so a rejection is the profile's; tests/protocol/voice/mls_objects.cpp checks the reference against an
    // independent hash. The signed credential is user 42; the proposal layer matches it to the recognized users.
    for (const auto& fixture : dave_policy_vectors) {
        const u32 count = test_unhex(fixture.wire, buffer);
        MlsKeyPackage package{};
        u32 consumed = 0;
        const auto status = parse(workspace, {buffer, count}, &package, &consumed);
        check(fixture.outcome == DavePolicyOutcome::refused
                  ? status == MlsStatus::malformed
                  : status == MlsStatus::ok && consumed == count &&
                        (package.user_id == 42) == (fixture.outcome == DavePolicyOutcome::accepted),
              fixture.name);
        if (fixture.outcome == DavePolicyOutcome::accepted) {
            buffer[count - 1] ^= 1;
            check(parse(workspace, {buffer, count}, &package, &consumed) == MlsStatus::crypto_failure,
                  "A valid DAVE profile never bypasses signature verification");
            buffer[count - 1] ^= 1;
        } else if (fixture.outcome == DavePolicyOutcome::refused) {
            const u32 capacity = workspace.storage.capacity;
            workspace.storage.capacity = 1; // A crypto operation would fail with crypto_failure.
            check(parse(workspace, {buffer, count}, &package, &consumed) == MlsStatus::malformed,
                  "DAVE profile rejection precedes crypto provider work");
            workspace.storage.capacity = capacity;
        }
    }
    const u32 count = test_unhex(dave_policy_vectors[0].wire, buffer);
    MlsKeyPackage package{};
    u32 consumed = 0;
    const u32 capacity = workspace.storage.capacity;
    workspace.storage.capacity = 1;
    check(parse(workspace, {buffer, count}, &package, &consumed) == MlsStatus::crypto_failure,
          "DAVE accepted profile still propagates provider failure");
    workspace.storage.capacity = capacity;
    guard(check, workspace, {buffer, count});
    VirtualFree(buffer, 0, MEM_RELEASE);
    kdf_sha256_release(&workspace);
}
} // namespace maicord
