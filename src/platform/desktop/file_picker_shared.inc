// The parts of the native file picker that are the same on both systems, included inside namespace maicord by
// src/platform/desktop/file_picker.cpp (Windows) and src/platform/desktop/linux/file_picker.cpp after their Runtime,
// initialize, launch, destroy and drop_worker.

NativeFilePickerError native_file_picker_take_drop(NativeFilePicker* picker, DroppedFiles* drop,
                                                   u32 maximum_files) noexcept {
    const auto initialized = initialize(picker, maximum_files);
    if (initialized != NativeFilePickerError::none) return initialized;
    auto* runtime = static_cast<Runtime*>(picker->runtime);
    runtime->drop = drop;
    if (!launch(picker, drop_worker)) {
        runtime->drop = nullptr;
        destroy(picker);
        return NativeFilePickerError::thread;
    }
    return NativeFilePickerError::none;
}

#include "file_picker_accessors.inc"

ConstSlice<wchar_t> native_file_picker_path(const NativeFilePicker* picker, u32 index) noexcept {
    const auto status = native_file_picker_status(picker);
    if (!status.ok() || index >= status.count) return {};
    return static_cast<const Runtime*>(picker->runtime)->selected[index];
}

bool native_file_picker_snapshot(const NativeFilePicker* picker, u32 index, FileSnapshot* output) noexcept {
    const auto status = native_file_picker_status(picker);
    if (!status.ok() || index >= status.count) return false;
    *output = static_cast<const Runtime*>(picker->runtime)->snapshots[index];
    return true;
}
