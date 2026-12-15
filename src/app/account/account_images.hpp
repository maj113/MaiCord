#pragma once

#include "maicord/app/account/account_image.hpp"
#include "maicord/app/gateway/client_event.hpp"

namespace maicord::app_detail {

// The account image (account_image.hpp) of the selected account, beside its startup shell: the startup shell's owner
// (application_startup_shell.cpp) runs these with its own key on its pool work, so the files are read and written in
// the same job as the shell (Android and the tests; MAICORD_ACCOUNT_IMAGE).

// Pool work, after the shell's read: opens the model and the pages for profile_id.
void application_account_images_load(const wchar_t* shell_path, u64 profile_id, u64 now_unix_ms,
                                     const StartupShellKey& key) noexcept;
// Account UI attach, after the shell's apply: the model replaces the stores the shell filled, the pages refill the
// retained chat pages and the touch shell opens the page the user left. Releases what was read. True when the model
// was applied.
bool application_account_images_apply() noexcept;
// UI thread, with the shell's capture: copies the model and the pages into staging memory (no system call but the
// staging commit).
bool application_account_images_capture() noexcept;
// Pool work, after the shell's write: seals and writes what was captured beside a written shell (null: the shell was
// not written, so neither is the image), then releases it.
void application_account_images_save(const wchar_t* shell_path, const StartupShellKey& key) noexcept;
// Every popped Gateway event, before it applies: the sequence the stores applied last, and READY's private channel
// sweep (READY keeps them; at its end those it did not list go).
void application_account_images_observe(const GatewayClientEvent& event) noexcept;
// True once after a RESUMED of the image's session: the account pump ends the provisional start as READY does.
bool application_account_images_take_resumed() noexcept;
// Drops anything read, captured or swept and not yet used (UI thread).
void application_account_images_release() noexcept;

}
