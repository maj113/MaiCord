#include <stddef.h>
#include "../chat/composer/attachments_state.hpp"
#include "../shell/state.hpp"
#include "maicord/app/media/attachment_media_probe.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/ui/chat/composer/attachment_strip.hpp"
#include "maicord/os/file.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/platform/window/window.hpp"

namespace maicord::app_detail {
namespace {
inline constexpr u32 kProbeSlots = 12;
struct Probe {
    Thread* work;
    u64 draft_id;
    u64 profile;
    FileSnapshot snapshot;
    // Clipboard file contents (no path); retained while the probe runs.
    UploadSource content;
    // The window whose loop the probe wakes when it finishes (the attachments pump reads `done` in each turn).
    Window window;
    volatile LONG done;
    u32 duration_ms;
    bool occupied;
    // Last, so that retire clears the fields above it and never touches the path's pages.
    wchar_t path[kNativeFilePickerMaximumPathUnits + 1];
};
struct ProbeOwner {
    Probe probes[kProbeSlots];
};
ProbeOwner* owner;

bool read_file(void* context, u64 offset, Slice<u8> output) noexcept {
    u32 read = 0;
    return file_read_at(static_cast<HANDLE>(context), offset, output.data, output.count, &read) && read == output.count;
}
bool read_content(void* context, u64 offset, Slice<u8> output) noexcept {
    const auto& source = *static_cast<const UploadSource*>(context);
    u32 done = 0;
    while (done < output.count) {
        const auto part = source.ops->read(source.context, offset + done, {output.data + done, output.count - done});
        if (!part.count || part.count > output.count - done) return false;
        if (part.data != output.data + done) copy_bytes(output.data + done, part.data, part.count);
        done += part.count;
    }
    return true;
}
u32 run(void* context) noexcept {
    auto* probe = static_cast<Probe*>(context);
    u32 duration = 0;
    if (probe->content.context) {
        // Upload sources read on MTA worker threads only.
        if (thread_com_enter()) {
            attachment_mp4_duration(probe->content.bytes, read_content, &probe->content, &duration);
            thread_com_leave();
        }
    } else {
        const HANDLE file = file_open(probe->path, {FileAccess::read, FileCreate::existing,
                                                    kFileShareRead | kFileShareWrite, kFileRandom});
        if (file != INVALID_HANDLE_VALUE) {
            FileSnapshot found{};
            // The draft uploads this exact file identity; a replaced file is not probed.
            if (file_snapshot_read(file, &found) && found.bytes == probe->snapshot.bytes &&
                file_identity_equal(found.identity, probe->snapshot.identity))
                attachment_mp4_duration(found.bytes, read_file, file, &duration);
            file_close(file);
        }
    }
    probe->duration_ms = duration;
    InterlockedExchange(&probe->done, 1);
    // The UI joins this thread before it reuses the probe, so the slot stays valid until the return.
    if (probe->window) window_wake(probe->window);
    return 0;
}
bool probeable(Utf8View filename) noexcept {
    char extension[8];
    const Utf8View ext{extension, ui_attachment_file_extension(filename, {extension, 8})};
    return utf8_equal(ext, utf8_literal("mp4")) || utf8_equal(ext, utf8_literal("m4v")) ||
           utf8_equal(ext, utf8_literal("mov"));
}
// The path stays: a new probe writes it before it reads it, and clearing it would make all of its 64 KiB
// resident.
void retire(Probe& probe) noexcept {
    if (probe.work) {
        thread_wait(probe.work, INFINITE);
        thread_close(probe.work);
    }
    upload_source_release(probe.content);
    SecureZeroMemory(&probe, offsetof(Probe, path));
}
}

bool application_attachment_probe_synchronize() noexcept {
    const auto* state = g_app.attachments;
    bool changed = false;
    if (owner)
        for (auto& probe : owner->probes) {
            if (!probe.occupied) continue;
            const auto* record = state ? message_attachment_drafts_get(&state->drafts, probe.draft_id) : nullptr;
            const bool live = record && state->profile_id == probe.profile && !state->closing;
            if (!live) {
                retire(probe);
                continue;
            }
            if (probe.done == 1 && probe.work) {
                thread_wait(probe.work, INFINITE);
                thread_close(probe.work);
                probe.work = nullptr;
                probe.done = 2;
                changed = changed || probe.duration_ms != 0;
            }
        }
    if (!state || state->closing) return changed;
    for (u32 i = 0; i < state->drafts.count; ++i) {
        const u32 slot = state->drafts.order[i];
        const auto& record = state->drafts.records[slot];
        const u64 id = (static_cast<u64>(record.generation) << 32) | (slot + 1);
        if (!record.occupied || record.phase == MessageAttachmentDraftPhase::queued ||
            !probeable(message_attachment_drafts_filename(&state->drafts, id)))
            continue;
        bool known = false;
        if (owner)
            for (const auto& probe : owner->probes)
                known = known || (probe.occupied && probe.draft_id == id);
        if (known) continue;
        if (!owner) {
            owner = commit_pages<ProbeOwner>();
            if (!owner) return changed;
        }
        Probe* probe = nullptr;
        for (auto& candidate : owner->probes)
            if (!candidate.occupied) {
                probe = &candidate;
                break;
            }
        const auto path = record.content.context ? ConstSlice<wchar_t>{}
                                                 : message_attachment_drafts_path(&state->drafts, id);
        if (!probe || (!record.content.context && (!path.count || path.count > kNativeFilePickerMaximumPathUnits)) ||
            (record.content.context && !upload_source_valid(record.content)))
            continue;
        probe->occupied = true;
        probe->draft_id = id;
        probe->profile = state->profile_id;
        probe->snapshot = record.source;
        probe->window = g_app.window;
        if (record.content.context) {
            // Pasted file contents keep their source alive until retirement.
            probe->content = record.content;
            upload_source_retain(probe->content);
        } else {
            copy_bytes(probe->path, path.data, path.count * sizeof(wchar_t));
            probe->path[path.count] = 0;
        }
        probe->work = thread_start(run, probe, 512 * 1024, nullptr);
        if (!probe->work) probe->done = 2;
    }
    return changed;
}

u32 application_attachment_probe_duration(u64 draft_id) noexcept {
    if (owner && draft_id)
        for (const auto& probe : owner->probes)
            if (probe.occupied && probe.draft_id == draft_id && probe.done == 2) return probe.duration_ms;
    return 0;
}

void application_attachment_probe_release() noexcept {
    if (!owner) return;
    for (auto& probe : owner->probes)
        if (probe.occupied) retire(probe);
    pages_release(owner);
    owner = nullptr;
}
}
