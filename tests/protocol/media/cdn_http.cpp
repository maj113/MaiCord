// The requests MaiCord sends to Discord's CDN and media proxy (protocol/media/cdn_url.hpp, cdn_http.hpp): the exact
// targets of icons, avatars, emojis, stickers and signed attachments; the origins a URL may name; the credential-free
// request head, its injection bounds and the redirects it follows; and the responses it admits.
#include "../../support/test_main_shared.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/model/user/store.hpp"
#include "maicord/protocol/media/cdn_http.hpp"
#include "maicord/protocol/media/cdn_url.hpp"

namespace maicord {

void test_cdn_targets() noexcept {
    u8 output[128]{};
    constexpr Utf8View guild_icon_hash = utf8_literal("0123456789abcdef0123456789abcdef");
    const CdnTargetResult guild_icon =
        write_guild_icon_cdn_target(123, guild_icon_hash, 64, Slice<u8>{output, sizeof(output)});
    expect(guild_icon.ok() && guild_icon.host == CdnHost::cdn &&
               cdn_guild_icon_variant(guild_icon_hash) != 0 &&
               utf8_equal(Utf8View{reinterpret_cast<const char*>(output), guild_icon.bytes},
                          utf8_literal("/icons/123/0123456789abcdef0123456789abcdef.webp?size=64")),
           "cdn_guild_icon_webp_target");
    expect(write_guild_icon_cdn_target(123, utf8_literal("../../invalid"), 64,
                                       Slice<u8>{output, sizeof(output)})
                   .error == CdnTargetError::invalid_input,
           "cdn_guild_icon_hash_rejects_path_material");
    const CdnTargetResult avatar =
        write_user_avatar_cdn_target(456, guild_icon_hash, 32, Slice<u8>{output, sizeof(output)});
    expect(avatar.ok() && avatar.host == CdnHost::cdn &&
               utf8_equal(Utf8View{reinterpret_cast<const char*>(output), avatar.bytes},
                          utf8_literal("/avatars/456/0123456789abcdef0123456789abcdef.webp?size=32")),
           "cdn_user_avatar_webp_target");
    constexpr Utf8View animated_hash = utf8_literal("a_0123456789abcdef0123456789abcdef");
    const CdnTargetResult animated_avatar =
        write_user_avatar_cdn_target(456, animated_hash, 128, Slice<u8>{output, sizeof(output)});
    expect(animated_avatar.ok() &&
               utf8_equal(
                   Utf8View{reinterpret_cast<const char*>(output), animated_avatar.bytes},
                   utf8_literal(
                       "/avatars/456/a_0123456789abcdef0123456789abcdef.webp?size=128&animated=true")),
           "cdn_animated_avatar_requests_animated_webp");
    const CdnTargetResult animated_guild_icon =
        write_guild_icon_cdn_target(123, animated_hash, 128, Slice<u8>{output, sizeof(output)});
    expect(
        animated_guild_icon.ok() &&
            utf8_equal(
                Utf8View{reinterpret_cast<const char*>(output), animated_guild_icon.bytes},
                utf8_literal("/icons/123/a_0123456789abcdef0123456789abcdef.webp?size=128&animated=true")),
        "cdn_animated_guild_icon_requests_animated_webp");
    // A guild icon request that may not animate: the same path is the CDN's still.
    const CdnTargetResult still_guild_icon =
        write_guild_icon_cdn_target(123, animated_hash, 128, Slice<u8>{output, sizeof(output)}, false);
    expect(still_guild_icon.ok() &&
               utf8_equal(Utf8View{reinterpret_cast<const char*>(output), still_guild_icon.bytes},
                          utf8_literal("/icons/123/a_0123456789abcdef0123456789abcdef.webp?size=128")),
           "cdn_animated_guild_icon_still_omits_animated");
    const CdnTargetResult channel_icon =
        write_channel_icon_cdn_target(789, guild_icon_hash, 64, Slice<u8>{output, sizeof(output)});
    expect(channel_icon.ok() && channel_icon.host == CdnHost::cdn &&
               utf8_equal(Utf8View{reinterpret_cast<const char*>(output), channel_icon.bytes},
                          utf8_literal("/channel-icons/789/0123456789abcdef0123456789abcdef.webp?size=64")) &&
               write_channel_icon_cdn_target(789, utf8_literal("../x"), 64, Slice<u8>{output, sizeof(output)})
                       .error == CdnTargetError::invalid_input &&
               write_channel_icon_cdn_target(789, guild_icon_hash, 48, Slice<u8>{output, sizeof(output)})
                       .error == CdnTargetError::invalid_input &&
               write_channel_icon_cdn_target(0, guild_icon_hash, 64, Slice<u8>{output, sizeof(output)})
                       .error == CdnTargetError::invalid_input,
           "cdn_group_dm_channel_icon_target_and_validation");
    const MediaAssetKey channel_icon_key = media_asset_channel_icon(789, user_avatar_variant(guild_icon_hash), false);
    expect(media_asset_key_valid(channel_icon_key) &&
               !media_asset_key_valid(media_asset_channel_icon(789, 0, false)) &&
               !media_asset_key_equal(channel_icon_key,
                                      media_asset_user_avatar(789, user_avatar_variant(guild_icon_hash), false)),
           "media_asset_channel_icon_identity");
    // Shared avatar/icon identities: the CDN size covers the 40-DIP display
    // extent at the DPI, as a power of two, never above the 128px default.
    expect(cdn_image_size(kCdnIdentityDisplayDips, 96) == 64 &&
               cdn_image_size(kCdnIdentityDisplayDips, 144) == 64 &&
               cdn_image_size(kCdnIdentityDisplayDips, 168) == 128 &&
               cdn_image_size(kCdnIdentityDisplayDips, 288) == 128 &&
               cdn_image_size(16, 96) == 16 && cdn_image_size(24, 96) == 32 &&
               cdn_image_size(32, 96) == 32 && cdn_image_size(33, 96) == 64 &&
               cdn_image_size(40, 0) == 64 && cdn_image_size(300, 96) == 128 &&
               cdn_image_size(1, 96) == 16,
           "cdn_identity_size_matches_display_extent_times_dpi");
    const CdnTargetResult emoji =
        write_custom_emoji_cdn_target(44, true, 128, Slice<u8>{output, sizeof(output)});
    expect(emoji.ok() && emoji.host == CdnHost::cdn &&
               utf8_equal(Utf8View{reinterpret_cast<const char*>(output), emoji.bytes},
                          utf8_literal("/emojis/44.webp?size=128&animated=true")) &&
               utf8_equal(cdn_host_name(emoji.host), utf8_literal("cdn.discordapp.com")),
           "cdn_animated_emoji_webp_target");

    const CdnTargetResult static_emoji =
        write_custom_emoji_cdn_target(45, false, 16, Slice<u8>{output, sizeof(output)});
    expect(static_emoji.ok() &&
               utf8_equal(Utf8View{reinterpret_cast<const char*>(output), static_emoji.bytes},
                          utf8_literal("/emojis/45.webp?size=16")),
           "cdn_static_emoji_webp_target");

    const CdnTargetResult png = write_sticker_cdn_target(88, 2, Slice<u8>{output, sizeof(output)});
    const bool png_target_ok = png.ok() && png.host == CdnHost::cdn &&
                               utf8_equal(Utf8View{reinterpret_cast<const char*>(output), png.bytes},
                                          utf8_literal("/stickers/88.png"));
    const CdnTargetResult lottie = write_sticker_cdn_target(89, 3, Slice<u8>{output, sizeof(output)});
    expect(png_target_ok && lottie.ok() && lottie.host == CdnHost::cdn &&
               utf8_equal(Utf8View{reinterpret_cast<const char*>(output), lottie.bytes},
                          utf8_literal("/stickers/89.json")),
           "cdn_png_apng_lottie_targets");
    const CdnTargetResult gif = write_sticker_cdn_target(90, 4, Slice<u8>{output, sizeof(output)});
    expect(gif.ok() && gif.host == CdnHost::media &&
               utf8_equal(cdn_host_name(gif.host), utf8_literal("media.discordapp.net")) &&
               utf8_equal(Utf8View{reinterpret_cast<const char*>(output), gif.bytes},
                          utf8_literal("/stickers/90.gif")),
           "cdn_gif_sticker_media_host");

    expect(write_sticker_cdn_target(1, 5, Slice<u8>{output, sizeof(output)}).error ==
                   CdnTargetError::unsupported_format &&
               write_sticker_cdn_target(0, 1, Slice<u8>{output, sizeof(output)}).error ==
                   CdnTargetError::invalid_input,
           "cdn_sticker_target_formats_and_identity");

    u8 proxy_target[256]{};
    constexpr Utf8View proxy_url =
        utf8_literal("https://media.discordapp.net/external/fixture/image.png?width=640&height=360");
    const MediaUrlResult proxy = parse_media_url(proxy_url, Slice<u8>{proxy_target, sizeof(proxy_target)});
    u8 images_ext_parse_target[256]{};
    const MediaUrlResult images_ext_proxy =
        parse_media_url(utf8_literal("https://images-ext-1.discordapp.net/external/token/https/"
                                     "example.com/image"),
                        Slice<u8>{images_ext_parse_target, sizeof(images_ext_parse_target)});
    u8 images_ext_target[256]{};
    const CdnTargetResult images_ext_bounded =
        images_ext_proxy.ok() ? write_media_proxy_target(
                                    ConstSlice<u8>{images_ext_parse_target, images_ext_proxy.target_bytes},
                                    images_ext_proxy.host, 320, 180, CdnMediaFormat::png,
                                    Slice<u8>{images_ext_target, sizeof(images_ext_target)})
                              : CdnTargetResult{};
    expect(proxy.ok() && proxy.host == CdnHost::media &&
               bytes_equal(ConstSlice<u8>{proxy_target, proxy.target_bytes},
                           byte_literal("/external/fixture/image.png?width=640&height=360")) &&
               parse_media_url(utf8_literal("https://cdn.discordapp.com/embed/avatars/0.png"),
                               Slice<u8>{proxy_target, sizeof(proxy_target)})
                       .host == CdnHost::cdn,
           "cdn_embed_proxy_exact_target");
    expect(images_ext_proxy.ok() && images_ext_proxy.host == CdnHost::images_ext_1 &&
               images_ext_bounded.ok() && images_ext_bounded.host == CdnHost::media &&
               bytes_equal(ConstSlice<u8>{images_ext_target, images_ext_bounded.bytes},
                           byte_literal("/external/token/https/example.com/image"
                                        "?width=320&height=180&format=png")) &&
               parse_media_url(utf8_literal("https://images-ext-2.discordapp.net/external/a"),
                               Slice<u8>{proxy_target, sizeof(proxy_target)})
                       .host == CdnHost::images_ext_2,
           "cdn_images_ext_proxy_is_allowlisted_and_bounded");
    expect(parse_media_url(utf8_literal("https://media.discordapp.net.evil.test/external/a.png"),
                           Slice<u8>{proxy_target, sizeof(proxy_target)})
                       .error == MediaUrlError::invalid_host &&
               parse_media_url(utf8_literal("http://media.discordapp.net/external/a.png"),
                               Slice<u8>{proxy_target, sizeof(proxy_target)})
                       .error == MediaUrlError::invalid_scheme &&
               parse_media_url(utf8_literal("https://media.discordapp.net/external/a%2.png"),
                               Slice<u8>{proxy_target, sizeof(proxy_target)})
                       .error == MediaUrlError::invalid_target,
           "cdn_embed_proxy_origin_and_encoding_reject");

    u8 attachment_target[kCdnMaximumTargetBytes]{};
    constexpr auto signed_attachment =
        utf8_literal("https://cdn.discordapp.com/attachments/123/456/image%20one.jpg"
                     "?ex=66d3ef00&is=66d3ee00&hm="
                     "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef&");
    const AttachmentUrlResult attachment = parse_signed_attachment_url(
        signed_attachment, 456, Slice<u8>{attachment_target, sizeof(attachment_target)});
    expect(
        attachment.ok() && attachment.host == CdnHost::cdn && !attachment.ephemeral &&
            attachment.expires_at_seconds == 0x66d3ef00ull &&
            bytes_equal(ConstSlice<u8>{attachment_target, attachment.target_bytes},
                        byte_literal("/attachments/123/456/image%20one.jpg"
                                     "?ex=66d3ef00&is=66d3ee00&hm="
                                     "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef&")),
        "cdn_signed_attachment_exact_target");
    constexpr auto supplied_media_attachment =
        utf8_literal("https://media.discordapp.net/attachments/1212343456567878909/"
                     "1414213562373095048/IntroPicture.png"
                     "?ex=6f000000&is=6e000000&hm="
                     "a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5"
                     "&=&format=webp&quality=lossless");
    const AttachmentUrlResult supplied_media =
        parse_signed_attachment_url(supplied_media_attachment, 1'414'213'562'373'095'048ull,
                                    Slice<u8>{attachment_target, sizeof(attachment_target)});
    u8 bounded_target[kCdnMaximumTargetBytes]{};
    const CdnTargetResult bounded =
        supplied_media.ok()
            ? write_media_proxy_target(
                  ConstSlice<u8>{attachment_target, supplied_media.target_bytes}, supplied_media.host, 512,
                  375, CdnMediaFormat::png, Slice<u8>{bounded_target, sizeof(bounded_target)})
            : CdnTargetResult{};
    expect(supplied_media.ok() && supplied_media.host == CdnHost::media && bounded.ok() &&
               bounded.host == CdnHost::media &&
               bytes_equal(ConstSlice<u8>{bounded_target, bounded.bytes},
                           byte_literal("/attachments/1212343456567878909/"
                                        "1414213562373095048/IntroPicture.png"
                                        "?ex=6f000000&is=6e000000&hm="
                                        "a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5"
                                        "&width=512&height=375&format=png")),
           "cdn_supplied_media_attachment_is_canonicalized_and_bounded");
    constexpr auto avatar_media = utf8_literal("https://cdn.discordapp.com/avatars/400000000000000042/"
                                               "fedcba9876543210fedcba9876543210.png?size=1024");
    const MediaUrlResult avatar_parsed =
        parse_media_url(avatar_media, Slice<u8>{attachment_target, sizeof(attachment_target)});
    const CdnTargetResult avatar_bounded =
        avatar_parsed.ok()
            ? write_media_proxy_target(
                  ConstSlice<u8>{attachment_target, avatar_parsed.target_bytes}, avatar_parsed.host, 512,
                  512, CdnMediaFormat::png, Slice<u8>{bounded_target, sizeof(bounded_target)})
            : CdnTargetResult{};
    expect(avatar_bounded.ok() && avatar_bounded.host == CdnHost::cdn &&
               bytes_equal(ConstSlice<u8>{bounded_target, avatar_bounded.bytes},
                           byte_literal("/avatars/400000000000000042/"
                                        "fedcba9876543210fedcba9876543210.png?size=512")),
           "cdn_avatar_uses_native_size_without_128px_fallback");
    constexpr auto unsigned_attachment =
        utf8_literal("https://cdn.discordapp.com/attachments/1618033988749894848/"
                     "1732050807568877293/picture.png");
    const AttachmentUrlResult unsigned_parsed =
        parse_signed_attachment_url(unsigned_attachment, 1'732'050'807'568'877'293ull,
                                    Slice<u8>{attachment_target, sizeof(attachment_target)});
    expect(unsigned_parsed.ok() && unsigned_parsed.expires_at_seconds == 0 &&
               bytes_equal(ConstSlice<u8>{attachment_target, unsigned_parsed.target_bytes},
                           byte_literal("/attachments/1618033988749894848/"
                                        "1732050807568877293/picture.png")),
           "cdn_unsigned_attachment_is_validated_refresh_identity");
    u8 short_attachment_target[16]{};
    guard_fill(short_attachment_target, sizeof(short_attachment_target));
    const AttachmentUrlResult attachment_short = parse_signed_attachment_url(
        signed_attachment, 456, Slice<u8>{short_attachment_target, sizeof(short_attachment_target)});
    const bool attachment_short_unchanged =
        guard_intact(short_attachment_target, sizeof(short_attachment_target));
    expect(attachment_short.error == AttachmentUrlError::output_capacity &&
               attachment_short_unchanged,
           "cdn_signed_attachment_transactional_capacity");

    constexpr auto ephemeral_attachment =
        utf8_literal("https://cdn.discordapp.com/ephemeral-attachments/123/456/a.jpg"
                     "?hm=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                     "&is=1&ex=2");
    const AttachmentUrlResult ephemeral = parse_signed_attachment_url(
        ephemeral_attachment, 456, Slice<u8>{attachment_target, sizeof(attachment_target)});
    expect(ephemeral.ok() && ephemeral.ephemeral && ephemeral.expires_at_seconds == 2,
           "cdn_signed_ephemeral_attachment");

    const auto refused = [&](Utf8View url, AttachmentUrlError error) noexcept {
        return parse_signed_attachment_url(url, 456, Slice<u8>{attachment_target, sizeof(attachment_target)}).error ==
               error;
    };
    expect(refused(utf8_literal("https://cdn.discordapp.com.evil.test/attachments/123/456/a.jpg"
                                "?ex=2&is=1&hm=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                   AttachmentUrlError::invalid_host) &&
               refused(utf8_literal("https://cdn.discordapp.com/attachments/123/457/a.jpg"
                                    "?ex=2&is=1&hm=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                       AttachmentUrlError::attachment_mismatch) &&
               refused(utf8_literal("https://cdn.discordapp.com/attachments/123/456/a%2.jpg"
                                    "?ex=2&is=1&hm=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                       AttachmentUrlError::invalid_path),
           "cdn_signed_attachment_origin_identity_and_encoding");

    expect(refused(utf8_literal("https://cdn.discordapp.com/attachments/123/456/a.jpg"
                                "?ex=2&ex=3&is=1&hm=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                   AttachmentUrlError::invalid_query) &&
               refused(utf8_literal("https://cdn.discordapp.com/attachments/123/456/a.jpg"
                                    "?ex=1&is=2&hm=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                       AttachmentUrlError::invalid_timestamp) &&
               refused(utf8_literal("https://cdn.discordapp.com/attachments/123/456/a.jpg?ex=2&is=1&hm=aaaaaaaa"),
                       AttachmentUrlError::invalid_signature) &&
               refused(utf8_literal("https://cdn.discordapp.com/attachments/123/456/a.jpg"
                                    "?ex=2&is=1&hm=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa&&"),
                       AttachmentUrlError::invalid_query) &&
               refused(utf8_literal("https://cdn.discordapp.com/attachments/0123/456/a.jpg"
                                    "?ex=2&is=1&hm=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                       AttachmentUrlError::invalid_path) &&
               refused(utf8_literal("https://cdn.discordapp.com/attachments/123/0456/a.jpg"
                                    "?ex=2&is=1&hm=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                       AttachmentUrlError::invalid_path),
           "cdn_signed_attachment_query_contract");
}

void test_cdn_http_policy() noexcept {
    u8 request[1024]{};
    const CdnRequestResult unconditional = write_static_cdn_get_request(CdnImageType::png, CdnHost::cdn, byte_literal("/stickers/88.png"), {}, Slice<u8>{request, sizeof(request)});
    expect(unconditional.ok() && bytes_equal(ConstSlice<u8>{request, unconditional.bytes},
                                             byte_literal("GET /stickers/88.png HTTP/1.1\r\n"
                                                          "Host: cdn.discordapp.com\r\n"
                                                          "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) discord/1.0.9267 Chrome/152.0.7977.169 Electron/44.10.0 Safari/537.36\r\n"
                                                          "Accept: image/png\r\n"
                                                          "Accept-Encoding: identity\r\n"
                                                          "Connection: keep-alive\r\n\r\n")),
           "cdn_credential_free_request_head");

    const CdnRequestResult conditional = write_static_cdn_get_request(CdnImageType::png, CdnHost::media, byte_literal("/stickers/90.png"), byte_literal("W/\"asset-1\""),
        Slice<u8>{request, sizeof(request)});
    expect(conditional.ok() && bytes_equal(ConstSlice<u8>{request, conditional.bytes},
                                           byte_literal("GET /stickers/90.png HTTP/1.1\r\n"
                                                        "Host: media.discordapp.net\r\n"
                                                        "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) discord/1.0.9267 Chrome/152.0.7977.169 Electron/44.10.0 Safari/537.36\r\n"
                                                        "Accept: image/png\r\n"
                                                        "Accept-Encoding: identity\r\n"
                                                        "Connection: keep-alive\r\n"
                                                        "If-None-Match: W/\"asset-1\"\r\n\r\n")),
           "cdn_bounded_conditional_request");

    // The other formats differ from the PNG head only in host, target and Accept; the User-Agent is pinned above.
    const auto head_is = [&](CdnImageType type, CdnHost host, ConstSlice<u8> target, ConstSlice<u8> host_line,
                             ConstSlice<u8> accept_line) noexcept {
        const CdnRequestResult written =
            write_static_cdn_get_request(type, host, target, {}, Slice<u8>{request, sizeof(request)});
        u32 at = 0;
        const auto take = [&](ConstSlice<u8> part) noexcept {
            const bool same = at + part.count <= written.bytes && bytes_equal(request + at, part.data, part.count);
            at += part.count;
            return same;
        };
        if (!written.ok() || !take(byte_literal("GET ")) || !take(target) || !take(byte_literal(" HTTP/1.1\r\n")) ||
            !take(host_line) || !take(byte_literal("User-Agent: ")))
            return false;
        while (at < written.bytes && request[at] != '\r') ++at;
        return take(byte_literal("\r\n")) && take(accept_line) &&
               take(byte_literal("Accept-Encoding: identity\r\nConnection: keep-alive\r\n\r\n")) && at == written.bytes;
    };
    expect(head_is(CdnImageType::webp, CdnHost::cdn, byte_literal("/emojis/45.webp?size=64"),
                   byte_literal("Host: cdn.discordapp.com\r\n"), byte_literal("Accept: image/webp\r\n")) &&
               head_is(CdnImageType::gif, CdnHost::media, byte_literal("/stickers/90.gif"),
                       byte_literal("Host: media.discordapp.net\r\n"), byte_literal("Accept: image/gif\r\n")) &&
               head_is(CdnImageType::jpeg, CdnHost::cdn,
                       byte_literal("/attachments/123/456/a.jpg?ex=2&is=1&hm="
                                    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"),
                       byte_literal("Host: cdn.discordapp.com\r\n"), byte_literal("Accept: image/jpeg\r\n")) &&
               head_is(CdnImageType::mp4, CdnHost::images_ext_1,
                       byte_literal("/external/hash/https/media.tenor.com/clip.mp4"),
                       byte_literal("Host: images-ext-1.discordapp.net\r\n"), byte_literal("Accept: video/mp4\r\n")),
           "cdn_webp_gif_jpeg_mp4_credential_free_request_heads");

    // A connected account's logo: discord.com/assets/<16 hex digits>.png as a PNG, nothing else on that host.
    const CdnRequestResult web_asset_request = write_static_cdn_get_request(
        CdnImageType::png, CdnHost::web_asset, byte_literal("/assets/1cc92a6d139af44d.png"), {},
        Slice<u8>{request, sizeof(request)});
    const auto web_asset_head = byte_literal("GET /assets/1cc92a6d139af44d.png HTTP/1.1\r\nHost: discord.com\r\n");
    const auto web_asset_refused = [&](CdnImageType type, ConstSlice<u8> target) noexcept {
        return !write_static_cdn_get_request(type, CdnHost::web_asset, target, {}, Slice<u8>{request, sizeof(request)})
                    .ok();
    };
    expect(web_asset_request.ok() && web_asset_request.bytes > web_asset_head.count &&
               bytes_equal(ConstSlice<u8>{request, web_asset_head.count}, web_asset_head) &&
               utf8_equal(cdn_host_name(CdnHost::web_asset), utf8_literal("discord.com")) &&
               web_asset_target_valid(byte_literal("/assets/1cc92a6d139af44d.png")) &&
               !web_asset_target_valid(byte_literal("/assets/1CC92a6d139af44d.png")) &&
               !web_asset_target_valid(byte_literal("/assets/1cc92a6d139af44.png")) &&
               !web_asset_target_valid(byte_literal("/assets/1cc92a6d139af44d.svg")) &&
               !web_asset_target_valid(byte_literal("/assets/../1cc92a6d139af44d.png")) &&
               web_asset_refused(CdnImageType::png, byte_literal("/api/v9/users/@me")) &&
               web_asset_refused(CdnImageType::png, byte_literal("/assets/1cc92a6d139af44d.png?x=1")) &&
               web_asset_refused(CdnImageType::webp, byte_literal("/assets/1cc92a6d139af44d.png")),
           "cdn_web_asset_host_serves_only_hashed_png_assets");
    // A YouTube video's picture: i.ytimg.com/vi/<id>/mqdefault.jpg, /maxresdefault.jpg or (a live stream's)
    // /hqdefault_live.jpg as a JPEG, nothing else on that host.
    const CdnRequestResult track_art_request = write_static_cdn_get_request(
        CdnImageType::jpeg, CdnHost::track_art, byte_literal("/vi/CZQdi1sxd30/mqdefault.jpg"), {},
        Slice<u8>{request, sizeof(request)});
    const auto track_art_head = byte_literal("GET /vi/CZQdi1sxd30/mqdefault.jpg HTTP/1.1\r\nHost: i.ytimg.com\r\n");
    const auto track_art_refused = [&](CdnImageType type, ConstSlice<u8> target) noexcept {
        return !write_static_cdn_get_request(type, CdnHost::track_art, target, {}, Slice<u8>{request, sizeof(request)})
                    .ok();
    };
    char small_url[kTrackArtUrlBytes], large_url[kTrackArtUrlBytes];
    const Utf8View small_art{small_url, track_art_url("CZQdi1sxd30", false, small_url)},
        large_art{large_url, track_art_url("CZQdi1sxd30", true, large_url)};
    expect(track_art_request.ok() && bytes_equal(ConstSlice<u8>{request, track_art_head.count}, track_art_head) &&
               track_art_target_valid(byte_literal("/vi/a-_b0123456/mqdefault.jpg")) &&
               !track_art_target_valid(byte_literal("/vi/CZQdi1sxd3/mqdefault.jpg")) &&
               !track_art_target_valid(byte_literal("/vi/CZQdi1sxd3./mqdefault.jpg")) &&
               track_art_target_valid(byte_literal("/vi/CZQdi1sxd30/maxresdefault.jpg")) &&
               !track_art_target_valid(byte_literal("/vi/CZQdi1sxd3/maxresdefault.jpg")) &&
               !track_art_target_valid(byte_literal("/vi/CZQdi1sxd30/maxresdefault.png")) &&
               track_art_target_valid(byte_literal("/vi/CZQdi1sxd30/hqdefault_live.jpg")) &&
               !track_art_target_valid(byte_literal("/vi/CZQdi1sxd3/hqdefault_live.jpg")) &&
               !track_art_target_valid(byte_literal("/vi/CZQdi1sxd30/hqdefault.jpg")) &&
               !track_art_target_valid(byte_literal("/vi/CZQdi1sxd30/sddefault.jpg")) &&
               utf8_equal(small_art, utf8_literal("https://i.ytimg.com/vi/CZQdi1sxd30/mqdefault.jpg")) &&
               utf8_equal(large_art, utf8_literal("https://i.ytimg.com/vi/CZQdi1sxd30/maxresdefault.jpg")) &&
               large_art.bytes == kTrackArtUrlBytes &&
               track_art_refused(CdnImageType::jpeg, byte_literal("/generate_204")) &&
               track_art_refused(CdnImageType::png, byte_literal("/vi/CZQdi1sxd30/mqdefault.jpg")),
           "cdn_track_art_host_serves_only_video_thumbnails");
    // A Twitch stream's preview: static-cdn.jtvnw.net/previews-ttv/live_user_<login>-<width>x<height>.jpg as a JPEG,
    // nothing else on that host.
    const CdnRequestResult twitch_art_request = write_static_cdn_get_request(
        CdnImageType::jpeg, CdnHost::twitch_art, byte_literal("/previews-ttv/live_user_some_one-256x256.jpg"), {},
        Slice<u8>{request, sizeof(request)});
    const auto twitch_art_head = byte_literal(
        "GET /previews-ttv/live_user_some_one-256x256.jpg HTTP/1.1\r\nHost: static-cdn.jtvnw.net\r\n");
    const auto twitch_art_refused = [&](CdnImageType type, ConstSlice<u8> target) noexcept {
        return !write_static_cdn_get_request(type, CdnHost::twitch_art, target, {}, Slice<u8>{request, sizeof(request)})
                    .ok();
    };
    expect(twitch_art_request.ok() && bytes_equal(ConstSlice<u8>{request, twitch_art_head.count}, twitch_art_head) &&
               utf8_equal(cdn_host_name(CdnHost::twitch_art), utf8_literal("static-cdn.jtvnw.net")) &&
               twitch_art_target_valid(byte_literal("/previews-ttv/live_user_A1_-160x160.jpg")) &&
               twitch_art_target_valid(byte_literal("/previews-ttv/live_user_x-1x1.jpg")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_-160x160.jpg")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_a.b-160x160.jpg")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_a-160.jpg")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_a-x160.jpg")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_a-160x.jpg")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_a-160x160x1.jpg")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_a-16000x160.jpg")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_a-160x160.png")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_a-160x160.jpg?x=1")) &&
               !twitch_art_target_valid(byte_literal("/previews-ttv/live_user_abcdefghijklmnopqrstuvwxyz-160x160.jpg")) &&
               twitch_art_refused(CdnImageType::jpeg, byte_literal("/ttv-static/404_preview-160x160.jpg")) &&
               twitch_art_refused(CdnImageType::png, byte_literal("/previews-ttv/live_user_a-160x160.jpg")),
           "cdn_twitch_art_host_serves_only_stream_previews");

    u8 long_target[1'500]{};
    long_target[0] = '/';
    for (u32 index = 1; index < sizeof(long_target); ++index) long_target[index] = 'a';
    u8 long_request[kCdnMaximumRequestHeadBytes]{};
    const CdnRequestResult long_written = write_static_cdn_get_request(
        CdnImageType::jpeg, CdnHost::cdn, ConstSlice<u8>{long_target, sizeof(long_target)},
        {}, Slice<u8>{long_request, sizeof(long_request)});
    expect(long_written.ok() && long_written.bytes > sizeof(long_target) &&
               bytes_equal(ConstSlice<u8>{long_request, 5}, byte_literal("GET /")),
           "cdn_long_signed_target_request_capacity");

    expect(write_static_cdn_get_request(CdnImageType::png, CdnHost::cdn,
                                                byte_literal("/stickers/1.png\r\nCookie:x"), {},
                                                Slice<u8>{request, sizeof(request)})
                       .error == CdnHttpError::invalid_target &&
               write_static_cdn_get_request(CdnImageType::png, CdnHost::cdn, byte_literal("/stickers/1.png"),
                   byte_literal("\"x\"\r\nAuthorization:x"), Slice<u8>{request, sizeof(request)})
                       .error == CdnHttpError::invalid_etag,
           "cdn_request_injection_bounds");

    u8 redirect_target[512]{};
    const CdnRedirectResult cross_origin = parse_cdn_redirect(
        CdnHost::cdn, byte_literal("https://media.discordapp.net/stickers/90.gif?size=160"),
        Slice<u8>{redirect_target, sizeof(redirect_target)});
    expect(cross_origin.ok() && cross_origin.host == CdnHost::media &&
               bytes_equal(ConstSlice<u8>{redirect_target, cross_origin.target_bytes},
                           byte_literal("/stickers/90.gif?size=160")) &&
               parse_cdn_redirect(CdnHost::cdn, byte_literal("/stickers/2.png"),
                                  Slice<u8>{redirect_target, sizeof(redirect_target)})
                   .ok(),
           "cdn_redirect_allowlisted_origins");
    expect(parse_cdn_redirect(CdnHost::cdn,
                              byte_literal("https://cdn.discordapp.com.evil.test/a.png"),
                              Slice<u8>{redirect_target, sizeof(redirect_target)})
                       .error == CdnHttpError::invalid_location &&
               parse_cdn_redirect(CdnHost::cdn,
                                  byte_literal("https://cdn.discordapp.com:443/a.png"),
                                  Slice<u8>{redirect_target, sizeof(redirect_target)})
                       .error == CdnHttpError::invalid_location &&
               parse_cdn_redirect(CdnHost::cdn,
                                  byte_literal("https://cdn.discordapp.com/a.png#fragment"),
                                  Slice<u8>{redirect_target, sizeof(redirect_target)})
                       .error == CdnHttpError::invalid_location,
           "cdn_redirect_authority_and_fragment_reject");

    const CdnResponseResult accepted =
        validate_static_image_response(CdnImageType::png, byte_literal("HTTP/1.1 200 OK\r\n"
                                                  "Content-Type: image/png\r\n"
                                                  "Content-Length: 8\r\n"
                                                  "ETag: \"asset-1\"\r\n"
                                                  "Cache-Control: public, max-age=120\r\n"
                                                  "Age: 20\r\n\r\n"),
                                     8, 1'000);
    expect(accepted.ok() && accepted.disposition == CdnResponseDisposition::accept_body &&
               accepted.store_allowed && !accepted.must_revalidate &&
               accepted.expires_at_seconds == 1'100 &&
               bytes_equal(accepted.etag, byte_literal("\"asset-1\"")),
           "cdn_png_mime_and_freshness_admission");

    struct MimeCase {
        CdnImageType type;
        ConstSlice<u8> own;
        ConstSlice<u8> other;
    };
    const MimeCase mime_cases[]{
        {CdnImageType::webp,
         byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/webp\r\nContent-Length: 8\r\n"
                      "Cache-Control: max-age=30\r\n\r\n"),
         byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: 8\r\n\r\n")},
        {CdnImageType::gif,
         byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/gif\r\nContent-Length: 8\r\n"
                      "Cache-Control: max-age=30\r\n\r\n"),
         byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: 8\r\n\r\n")},
        {CdnImageType::jpeg,
         byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: 8\r\n"
                      "Cache-Control: max-age=30\r\n\r\n"),
         byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: 8\r\n\r\n")},
        {CdnImageType::mp4,
         byte_literal("HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nContent-Length: 8\r\n"
                      "Cache-Control: max-age=30\r\n\r\n"),
         byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/webp\r\nContent-Length: 8\r\n\r\n")},
    };
    bool exact_mime = true;
    for (const MimeCase& mime : mime_cases) {
        const CdnResponseResult admitted = validate_static_image_response(mime.type, mime.own, 8, 1'000);
        exact_mime = exact_mime && admitted.ok() && admitted.disposition == CdnResponseDisposition::accept_body &&
                     admitted.expires_at_seconds == 1'030 &&
                     validate_static_image_response(mime.type, mime.other, 8, 0).error ==
                         CdnHttpError::invalid_content_type;
    }
    expect(exact_mime, "cdn_webp_gif_jpeg_mp4_exact_mime_admission");

    const CdnResponseResult no_store =
        validate_static_image_response(CdnImageType::png, byte_literal("HTTP/1.1 200 OK\r\n"
                                                  "Content-Type: image/png\r\n"
                                                  "Content-Length: 4\r\n"
                                                  "Cache-Control: no-store, no-cache\r\n\r\n"),
                                     4, 200);
    const CdnResponseResult not_modified =
        validate_static_image_response(CdnImageType::png, byte_literal("HTTP/1.1 304 Not Modified\r\n"
                                                  "Cache-Control: max-age=60\r\n\r\n"),
                                     0, 500);
    expect(no_store.ok() && !no_store.store_allowed && no_store.must_revalidate && not_modified.ok() &&
               not_modified.disposition == CdnResponseDisposition::not_modified &&
               not_modified.expires_at_seconds == 560,
           "cdn_no_store_and_304_policy");

    const CdnResponseResult redirect = validate_static_image_response(CdnImageType::png, byte_literal("HTTP/1.1 302 Found\r\n"
                     "Location: https://cdn.discordapp.com/stickers/8.png\r\n"
                     "Content-Length: 0\r\n\r\n"),
        0, 0);
    expect(redirect.ok() && redirect.disposition == CdnResponseDisposition::redirect &&
               bytes_equal(redirect.location, byte_literal("https://cdn.discordapp.com/stickers/8.png")),
           "cdn_redirect_response_admission");

    expect(
        validate_static_image_response(CdnImageType::png, byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/webp\r\n"
                                                  "Content-Length: 4\r\n\r\n"),
                                     4, 0)
                    .error == CdnHttpError::invalid_content_type &&
            validate_static_image_response(CdnImageType::png, byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n"
                             "Content-Encoding: gzip\r\nContent-Length: 4\r\n\r\n"),
                4, 0)
                    .error == CdnHttpError::invalid_content_encoding &&
            validate_static_image_response(CdnImageType::png, byte_literal("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n"
                             "Content-Length: 5\r\n\r\n"),
                4, 0)
                    .error == CdnHttpError::body_size_mismatch,
        "cdn_mime_encoding_and_length_reject");
}

} // namespace maicord
