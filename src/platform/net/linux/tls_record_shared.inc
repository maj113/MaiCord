// The TLS record header check and the host name of a connection, the same over the system OpenSSL and over Android's
// Conscrypt (src/platform/net/android/tls_client.cpp): included by both inside their anonymous namespace, after the
// kMaximumRecordBody, kHostCapacity and record_length that each file defines.

bool record_header_valid(const u8* header) noexcept {
    return header[0] >= 20 && header[0] <= 23 && header[1] == 3 && record_length(header) <= kMaximumRecordBody;
}

// The host name as ASCII (IDNs arrive punycoded from URL parsing). False for an empty, long or non-ASCII name.
bool narrow_host(const wchar_t* name, char (&host)[kHostCapacity]) noexcept {
    u32 length = 0;
    for (; name[length]; ++length) {
        if (length + 1 >= kHostCapacity || name[length] < 0x21 || name[length] > 0x7e) return false;
        host[length] = static_cast<char>(name[length]);
    }
    host[length] = 0;
    return length != 0;
}
