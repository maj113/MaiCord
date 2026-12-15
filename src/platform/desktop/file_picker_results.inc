// The parts of the native file picker's result handling that are the same on both systems, included inside namespace
// maicord::(anonymous) by src/platform/desktop/file_picker.cpp (Windows) and src/platform/desktop/linux/file_picker.cpp
// after their Runtime (paths, selected, snapshots, result, cancelled) and cancelled().

// One selected file's size, time and identity in *snapshot, or the refusal in *outcome (a path the file layer reads
// as another file, or a file that cannot be opened or read).
bool snapshot_path(ConstSlice<wchar_t> path, FileSnapshot* snapshot, NativeFilePickerResult* outcome) noexcept {
    if (!native_file_picker_valid_path(path)) {
        outcome->error = NativeFilePickerError::path;
        return false;
    }
    const FileHandle file = file_open(path.data, {FileAccess::attributes, FileCreate::existing,
                                                  kFileShareRead | kFileShareWrite | kFileShareDelete, 0});
    if (file == INVALID_HANDLE_VALUE) {
        outcome->error = NativeFilePickerError::path;
        outcome->native_error = thread_last_error();
        return false;
    }
    const bool ok = file_snapshot_read(file, snapshot, &outcome->native_error);
    file_close(file);
    if (!ok) outcome->error = NativeFilePickerError::path;
    return ok;
}

// Publishes the outcome to the caller: a cancel or an error erases what was collected, then the phase turns to
// complete and the notification fires.
void publish(NativeFilePicker* picker, NativeFilePickerResult outcome) noexcept {
    auto* runtime = static_cast<Runtime*>(picker->runtime);
    if (cancelled(runtime)) {
        outcome.count = 0;
        outcome.error = NativeFilePickerError::cancelled;
    }
    if (outcome.error != NativeFilePickerError::none) {
        outcome.count = 0;
        arena_reset(&runtime->paths, ArenaRewindMode::erase);
        SecureZeroMemory(runtime->selected, sizeof(runtime->selected));
        SecureZeroMemory(runtime->snapshots, sizeof(runtime->snapshots));
    }
    outcome.phase = NativeFilePickerPhase::complete;
    runtime->result = outcome;
    // Release: native_file_picker_status reads `result` only after it reads the complete phase.
    write_release(&picker->phase, static_cast<LONG>(NativeFilePickerPhase::complete));
    event_set(picker->notification);
}
