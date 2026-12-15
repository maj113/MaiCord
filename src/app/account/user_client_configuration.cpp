#include "maicord/core/win32_process.hpp"
#include "maicord/app/account/user_client_configuration.hpp"
#include "maicord/core/ascii.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/protocol/http/client_user_agent.hpp"

#include "maicord/platform/crypto/random.hpp"
#if defined(_WIN32)
#include "maicord/os/text.hpp"
#include "maicord/sys/registry.hpp"
#elif defined(__ANDROID__)
#include "maicord/app/account/client_identity_android.hpp"
#else
#include "maicord/app/account/client_identity_linux.hpp"
#endif

#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {

// Wipes the partly built storage.
inline UserClientConfigurationResult fail(UserClientConfigurationStorage* storage, UserClientConfigurationError error,
                                   u32 native_error = 0) noexcept {
    SecureZeroMemory(storage, sizeof(*storage));
    return UserClientConfigurationResult{native_error, error};
}

SRWLOCK launch_lock = SRWLOCK_INIT;
char launch_id[kGatewayUserLaunchIdBytes + 1]{};
char launch_signature[kGatewayUserLaunchIdBytes + 1]{};

// The launch signature's bits that flag detected client mods, all clear for
// an unmodified client (docs.discord.food, Client Properties).
constexpr u8 kLaunchSignatureModBits[] = {119, 108, 100, 91, 84, 75, 61, 55, 48, 38, 24, 11};

// The locales the desktop host ships (its locales\*.pak).
constexpr char kHostLocales[] =
    "af\0am\0ar\0bg\0bn\0ca\0cs\0da\0de\0el\0en-GB\0en-US\0es-419\0es\0et\0fa\0fi\0fil\0fr\0gu\0he\0hi\0hr\0hu\0id\0it\0"
    "ja\0kn\0ko\0lt\0lv\0ml\0mr\0ms\0nb\0nl\0pl\0pt-BR\0pt-PT\0ro\0ru\0sk\0sl\0sr\0sv\0sw\0ta\0te\0th\0tr\0uk\0ur\0vi\0"
    "zh-CN\0zh-TW\0";
// Discord's enabled interface locales, in its list order.
constexpr char kDiscordLocales[] =
    "en-US\0en-GB\0zh-CN\0zh-TW\0cs\0da\0nl\0fr\0de\0el\0hu\0it\0ja\0ko\0pl\0pt-BR\0ru\0es-419\0es-ES\0sv-SE\0tr\0bg\0uk\0"
    "fi\0no\0hr\0ro\0lt\0th\0vi\0hi\0";

Utf8View language_of(Utf8View locale) noexcept {
    u32 end = 0;
    while (end < locale.bytes && locale.data[end] != '-' && locale.data[end] != '_') ++end;
    return {locale.data, end};
}

u32 emit(const Utf8View& value, const Slice<char>& output) noexcept {
    if (value.bytes > output.count) return 0;
    copy_bytes(output.data, value.data, value.bytes);
    return value.bytes;
}

// A shipped locale equal to candidate, ignoring case; empty when none.
Utf8View host_locale_named(Utf8View candidate) noexcept {
    for (NameList list{kHostLocales}; list; list.next())
        if (ascii_equal_ignore_case(list.name(), candidate)) return list.name();
    return {};
}

} // namespace

u32 client_host_locale(Utf8View locale, Slice<char> output) noexcept {
    if (const Utf8View exact = host_locale_named(locale); exact.data) return emit(exact, output);
    const Utf8View language = language_of(locale);
    if (language.bytes && language.bytes < locale.bytes) {
        const Utf8View region{locale.data + language.bytes + 1, locale.bytes - language.bytes - 1};
        const auto is = [](Utf8View value, Utf8View name) noexcept {
            return ascii_equal_ignore_case(value, name);
        };
        // Chromium's regional fallbacks, then the bare language.
        Utf8View mapped = language;
        if (is(language, utf8_literal("es")) && !is(region, utf8_literal("es")))
            mapped = utf8_literal("es-419");
        else if (is(language, utf8_literal("pt"))) mapped = utf8_literal("pt-PT");
        else if (is(language, utf8_literal("zh")))
            mapped = is(region, utf8_literal("hk")) || is(region, utf8_literal("mo"))
                         ? utf8_literal("zh-TW")
                         : utf8_literal("zh-CN");
        else if (is(language, utf8_literal("en")))
            mapped = is(region, utf8_literal("lr")) || is(region, utf8_literal("ph"))
                         ? utf8_literal("en-US")
                         : utf8_literal("en-GB");
        if (const Utf8View resolved = host_locale_named(mapped); resolved.data)
            return emit(resolved, output);
    }
    // The languages that stand for another shipped locale, and that locale of each, in step.
    for (NameList from{"en\0iw\0no\0pt\0tl\0zh\0"}, to{"en-US\0he\0nb\0pt-BR\0fil\0zh-CN\0"}; from; from.next(), to.next())
        if (ascii_equal_ignore_case(language, from.name())) return emit(to.name(), output);
    return emit(utf8_literal("en-US"), output);
}

u32 client_discord_locale(Utf8View host_locale, Slice<char> output) noexcept {
    for (NameList list{kDiscordLocales}; list; list.next())
        if (utf8_equal(list.name(), host_locale)) return emit(list.name(), output);
    const Utf8View language = language_of(host_locale);
    for (NameList list{kDiscordLocales}; list; list.next())
        if (utf8_equal(list.name(), language)) return emit(list.name(), output);
    if (utf8_equal(language, utf8_literal("zh")) && host_locale.bytes > 3 &&
        utf8_equal(language_of({host_locale.data + 3, host_locale.bytes - 3}), utf8_literal("Hant")))
        return emit(utf8_literal("zh-TW"), output);
    for (NameList list{kDiscordLocales}; list; list.next())
        if (utf8_equal(language_of(list.name()), language)) return emit(list.name(), output);
    return emit(utf8_literal("en-US"), output);
}

namespace {

// Appends one preferred language to the Accept-Language list at output[*used], weighted *weight (0.9 down to 0.1):
// skipped when it is no tag (or longer than a locale) or is the host locale, false when it does not fit.
inline bool accept_language_add(Utf8View name, Utf8View host_locale, Slice<char> output, u32* used, u32* weight) noexcept {
    bool tag = name.bytes != 0 && name.bytes < kGatewayUserMaximumLocaleBytes;
    for (u32 index = 0; index < name.bytes; ++index)
        tag = tag && (ascii_is_alnum(name.data[index]) || name.data[index] == '-');
    if (!tag || utf8_equal(name, host_locale)) return true;
    const u32 required = 1 + name.bytes + 6;
    if (*used + required > output.count) return false;
    output.data[(*used)++] = ',';
    *used += emit(name, {output.data + *used, output.count - *used});
    copy_bytes(output.data + *used, ";q=0.", 5);
    *used += 5;
    output.data[(*used)++] = static_cast<char>('0' + *weight);
    if (*weight > 1) --*weight;
    return true;
}

} // namespace

u32 client_accept_language(Utf8View host_locale, Utf8View preferred, Slice<char> output) noexcept {
    u32 used = emit(host_locale, output);
    if (!used) return 0;
    u32 weight = 9;
    // The list ends with its bytes or with an empty entry (the final NUL of a REG_MULTI_SZ).
    for (u32 at = 0; at < preferred.bytes && preferred.data[at];) {
        u32 end = at;
        while (end < preferred.bytes && preferred.data[end]) ++end;
        if (!accept_language_add({preferred.data + at, end - at}, host_locale, output, &used, &weight))
            break;
        at = end + 1;
    }
    return used;
}

bool user_client_random_uuid(char* output) noexcept {
    u8 uuid[16];
    if (!secure_random_fill(Slice<u8>{uuid, sizeof(uuid)}).ok()) return false;
    uuid4_write(uuid, output);
    output[kGatewayUserLaunchIdBytes] = 0;
    SecureZeroMemory(uuid, sizeof(uuid));
    return true;
}

UserClientConfigurationResult user_client_configuration_initialize(
    UserClientConfigurationStorage* storage) noexcept {
    SecureZeroMemory(storage, sizeof(*storage));

    AcquireSRWLockExclusive(&launch_lock);
    if (!launch_id[0]) {
        u8 uuid[32];
        const SecureRandomResult random = secure_random_fill(Slice<u8>{uuid, sizeof(uuid)});
        if (!random.ok()) {
            SecureZeroMemory(uuid, sizeof(uuid));
            ReleaseSRWLockExclusive(&launch_lock);
            return UserClientConfigurationResult{static_cast<u32>(random.platform_status),
                                                 UserClientConfigurationError::random};
        }
        u8* signature = uuid + 16;
        // Bit n of the big-endian 128-bit value. None is a version or variant bit, which uuid4_write sets.
        for (const u8 bit : kLaunchSignatureModBits)
            signature[15 - bit / 8] = static_cast<u8>(signature[15 - bit / 8] & ~(1u << (bit % 8)));
        // The zero-initialized ids end in their NUL already.
        uuid4_write(uuid, launch_id);
        uuid4_write(signature, launch_signature);
        SecureZeroMemory(uuid, sizeof(uuid));
    }
    copy_bytes(storage->client_launch_id, launch_id, sizeof(launch_id));
    copy_bytes(storage->launch_signature, launch_signature, sizeof(launch_signature));
    ReleaseSRWLockExclusive(&launch_lock);
    // Built in place: the storage is zero, as the configuration's unset fields must be.
    GatewayUserClientConfiguration& configuration = storage->configuration;

#if defined(_WIN32)
    // The host takes its locale from ICU's default, the user's format locale.
    wchar_t locale_wide[LOCALE_NAME_MAX_LENGTH];
    const int locale_characters = GetUserDefaultLocaleName(locale_wide, LOCALE_NAME_MAX_LENGTH);
    if (locale_characters <= 1)
        return fail(storage, UserClientConfigurationError::locale, thread_last_error());
    char system_locale[kGatewayUserMaximumLocaleBytes];
    const u32 system_bytes =
        utf16_to_utf8(locale_wide, static_cast<u32>(locale_characters - 1), system_locale, sizeof(system_locale), true);
    if (!system_bytes) return fail(storage, UserClientConfigurationError::locale, thread_last_error());
    const u32 locale_bytes = client_host_locale({system_locale, system_bytes},
                                                {storage->locale, kGatewayUserMaximumLocaleBytes});
    const Utf8View host_locale{storage->locale, locale_bytes};
    storage->discord_locale_bytes =
        client_discord_locale(host_locale, {storage->discord_locale, kGatewayUserMaximumLocaleBytes});
    // navigator.languages: the host locale, then the Windows language list.
    wchar_t preferred[512]{};
    DWORD preferred_bytes = sizeof(preferred) - 2 * sizeof(wchar_t);
    char languages[sizeof(preferred) / sizeof(wchar_t) * 3];
    const u32 language_bytes =
        RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\International\\User Profile", L"Languages",
                     RRF_RT_REG_MULTI_SZ, nullptr, preferred, &preferred_bytes) == ERROR_SUCCESS
            ? utf16_to_utf8(preferred, preferred_bytes / sizeof(wchar_t), languages, sizeof(languages), false)
            : 0;
    storage->accept_language_bytes = client_accept_language(
        host_locale, {languages, language_bytes}, {storage->accept_language, kRestUserAcceptLanguageMaximumBytes});
    storage->timezone_bytes = host_iana_timezone({storage->timezone, sizeof(storage->timezone)});

    // os_version is major.minor.build, and the SDK version is its build.
    const WindowsVersion version = windows_version();
    char* const os_version = storage->os_version;
    u32 sdk_offset = decimal_write(os_version, version.major);
    os_version[sdk_offset++] = '.';
    sdk_offset += decimal_write(os_version + sdk_offset, version.minor);
    os_version[sdk_offset++] = '.';
    const u32 os_version_bytes = sdk_offset + decimal_write(os_version + sdk_offset, version.build);
    os_version[os_version_bytes] = 0;
    configuration.properties = GatewayUserProperties{
        utf8_literal("Windows"),
        utf8_literal(kClientBrowser),
        utf8_literal("stable"),
        utf8_literal(kClientVersion),
        Utf8View{storage->os_version, os_version_bytes},
        utf8_literal("x64"),
        utf8_literal("x64"),
        host_locale,
        Utf8View{storage->client_launch_id, kGatewayUserLaunchIdBytes},
        utf8_literal(kClientUserAgent),
        utf8_literal(kClientElectronVersion),
        Utf8View{storage->os_version + sdk_offset, os_version_bytes - sdk_offset},
        kClientBuildNumber,
        kClientNativeBuildNumber,
        Utf8View{storage->launch_signature, kGatewayUserLaunchIdBytes},
    };
    // os_build_revision: the update build revision (UBR) the desktop client
    // reports as os.buildRevision.
    DWORD revision = 0;
    DWORD revision_bytes = sizeof(revision);
    u32 revision_digits = 0;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR",
                     RRF_RT_REG_DWORD, nullptr, &revision, &revision_bytes) == ERROR_SUCCESS)
        revision_digits = decimal_write(storage->os_build_revision, revision);
    configuration.properties.os_build_revision = Utf8View{storage->os_build_revision, revision_digits};
#elif defined(__ANDROID__)
    AndroidClientDevice device;
    android_client_device_read(&device);
    char vendor_id[kGatewayUserLaunchIdBytes + 1];
    if (!android_client_vendor_id(vendor_id)) return fail(storage, UserClientConfigurationError::random);
    const UserClientConfigurationResult host =
        android_client_identity_build(device, {vendor_id, kGatewayUserLaunchIdBytes}, storage,
                                      &configuration.properties);
    if (!host.ok()) return fail(storage, host.error, host.native_error);
    configuration.properties.client_launch_id = Utf8View{storage->client_launch_id, kGatewayUserLaunchIdBytes};
    configuration.properties.launch_signature = Utf8View{storage->launch_signature, kGatewayUserLaunchIdBytes};
#else
    LinuxClientEnvironmentBuffer environment_buffer;
    const LinuxClientEnvironment environment = linux_client_environment_read(&environment_buffer);
    const UserClientConfigurationResult host =
        linux_client_identity_build(environment, storage, &configuration.properties);
    if (!host.ok()) return fail(storage, host.error, host.native_error);
    configuration.properties.client_launch_id = Utf8View{storage->client_launch_id, kGatewayUserLaunchIdBytes};
    configuration.properties.launch_signature = Utf8View{storage->launch_signature, kGatewayUserLaunchIdBytes};
#endif
    configuration.status = GatewayUserStatus::online;
    // The writer only writes the scratch, which is wiped either way.
    u8 validation[kGatewayUserMaximumCommandBytes];
    const auto valid = gateway_write_user_identify({utf8_literal("metadata"), configuration.properties,
                                                    configuration.since_ms, configuration.status,
                                                    configuration.has_since, configuration.afk},
                                                   {validation, sizeof(validation)});
    SecureZeroMemory(validation, sizeof(validation));
    if (!valid.ok()) return fail(storage, UserClientConfigurationError::validation);
    return UserClientConfigurationResult{0, UserClientConfigurationError::none};
}

} // namespace maicord
