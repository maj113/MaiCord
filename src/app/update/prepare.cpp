#include "maicord/app/update/prepare.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {

UpdatePreparationResult update_prepare_artifact(UpdatePreparationContext* context, ConstSlice<wchar_t> acceptance_path,
    ConstSlice<wchar_t> artifact_path, const UpdateManifest& manifest, UpdateManifestPolicy* policy) noexcept {
    UpdatePreparationResult result{};
    result.acceptance = update_acceptance_begin(acceptance_path, &context->acceptance, true);
    if (!result.acceptance.ok()) {
        result.error = UpdatePreparationError::acceptance;
        result.phase = UpdatePreparationPhase::acceptance_begin;
        return result;
    }
    result.acceptance = update_acceptance_commit(&context->acceptance, manifest, policy);
    if (!result.acceptance.ok()) {
        result.error = UpdatePreparationError::acceptance;
        result.phase = UpdatePreparationPhase::acceptance_commit;
        return result;
    }
    result.artifact = update_artifact_verify(artifact_path, manifest, &context->artifact);
    if (!result.artifact.ok()) {
        result.error = UpdatePreparationError::artifact;
        result.phase = UpdatePreparationPhase::artifact_verify;
    }
    return result;
}

UpdatePreparationResult update_preparation_release(UpdatePreparationContext* context) noexcept {
    UpdatePreparationResult result{};
    result.artifact = update_artifact_release(&context->artifact);
    if (!result.artifact.ok()) {
        result.error = UpdatePreparationError::artifact;
        result.phase = UpdatePreparationPhase::release_artifact;
        return result;
    }
    result.acceptance = update_acceptance_release(&context->acceptance);
    if (!result.acceptance.ok()) {
        result.error = UpdatePreparationError::acceptance;
        result.phase = UpdatePreparationPhase::release_acceptance;
        return result;
    }
    secure_clear_bytes(context, sizeof(*context));
    return result;
}
} // namespace maicord
