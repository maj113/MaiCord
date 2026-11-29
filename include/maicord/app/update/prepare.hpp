#pragma once

#include "maicord/app/update/acceptance.hpp"
#include "maicord/app/update/artifact.hpp"

namespace maicord {

// Zero initialize, caller-owned and noncopyable by contract. A failed preparation
// may still hold the acceptance lock or verified artifact. Release explicitly;
// neither this context nor the result has automatic destructors.
struct UpdatePreparationContext {
    UpdateAcceptanceTransaction acceptance;
    UpdateArtifact artifact;
};
enum class UpdatePreparationError : u8 { none, acceptance = 2, artifact };
enum class UpdatePreparationPhase : u8 {
    none, acceptance_begin = 2, acceptance_commit, artifact_verify,
    release_artifact, release_acceptance,
};
struct UpdatePreparationResult {
    UpdatePreparationError error;
    UpdatePreparationPhase phase;
    UpdateAcceptanceResult acceptance;
    UpdateArtifactResult artifact;
    constexpr bool ok() const noexcept { return error == UpdatePreparationError::none; }
};

// Backend only: begin (a missing record is first use) -> durable acceptance of
// the authenticated manifest -> artifact hash. No download, unpack, install or
// UI. Success leaves the acceptance lock and the verified artifact (a read-only
// handle denying writers and deletion) in context for update_package_extract.
// Context must be fresh (zero initialized). The two paths may share backing
// storage; context and policy are disjoint from them. Paths and freshness
// policy are trusted caller configuration.
// A failed artifact verification (error artifact) keeps the advancement of the
// durable record and policy. Retrying the same signed document is permitted
// after releasing the context.
// No auto-close: the caller keeps the recoverable context.
UpdatePreparationResult update_prepare_artifact(UpdatePreparationContext* context, ConstSlice<wchar_t> acceptance_path,
    ConstSlice<wchar_t> artifact_path, const UpdateManifest& authenticated, UpdateManifestPolicy* trusted_policy) noexcept;

// Closes artifact before acceptance lock. Stops on a failed release, keeping
// that handle and the acceptance lock handle for retry.
UpdatePreparationResult update_preparation_release(UpdatePreparationContext* context) noexcept;

} // namespace maicord
