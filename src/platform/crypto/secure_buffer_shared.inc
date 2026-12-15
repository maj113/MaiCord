// The parts of secure_buffer.hpp that are the same on both systems, included by src/platform/crypto/secure_buffer.cpp
// (Windows) and src/platform/crypto/linux/secure_buffer.cpp. Each defines invalid_input and no_memory, the results
// that carry its system's error number for a malformed argument and for exhausted memory.

namespace maicord {
namespace {

SecureBufferResult success(u32 bytes = 0) noexcept {
    return SecureBufferResult{bytes, 0, SecureBufferError::none};
}

SecureBufferResult failure(SecureBufferError error, u32 native_error = 0, u32 bytes = 0) noexcept {
    return SecureBufferResult{bytes, native_error, error};
}

SecureBufferResult invalid_input() noexcept;
SecureBufferResult no_memory() noexcept;

} // namespace

// A block of the process heap, zeroed. Every caller asks for a nonzero capacity.
SecureBufferResult secure_buffer_initialize(SecureBuffer* buffer, u32 capacity) noexcept {
    reset_value<SecureBuffer>(buffer);
    auto* allocation = static_cast<u8*>(heap_allocate(capacity, true));
    if (!allocation) return no_memory();
    buffer->data = allocation;
    buffer->capacity = capacity;
    return success();
}

void secure_buffer_release(SecureBuffer* buffer) noexcept {
    if (buffer->data) {
        secure_clear_bytes(buffer->data, buffer->capacity);
        heap_free(buffer->data);
    }
    reset_value<SecureBuffer>(buffer);
}

SecureBufferResult secure_buffer_assign(SecureBuffer* buffer, ConstSlice<u8> value) noexcept {
    // An uninitialized output buffer stays refused (its callers come through continuations).
    if (!buffer->data) return invalid_input();
    if (value.count > buffer->capacity) return failure(SecureBufferError::output_too_small, 0, value.count);
    secure_clear_bytes(buffer->data, buffer->capacity);
    copy_bytes(buffer->data, value.data, value.count);
    buffer->bytes = value.count;
    return success(value.count);
}

bool secure_buffer_transfer(SecureBuffer* destination, SecureBuffer* source) noexcept {
    if (!destination || !source || destination->data || !source->data || source->capacity == 0 ||
        source->bytes == 0)
        return false;
    *destination = *source;
    reset_value<SecureBuffer>(source);
    return true;
}

void secure_buffer_clear(SecureBuffer* buffer) noexcept {
    if (buffer && buffer->data) {
        secure_clear_bytes(buffer->data, buffer->capacity);
        buffer->bytes = 0;
    }
}

} // namespace maicord
