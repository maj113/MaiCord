#include "maicord/media/image/qr_decode.hpp"
#include "maicord/ui/widgets/qr_code.hpp"
#include "../../support/test_check.hpp"

namespace maicord::qr_decode_test {
namespace {

// segno.make(text, version, error, mode, boost_error=False).matrix, bit y * size + x from each byte's lowest bit.
// '01234567890123456789': version 1, level L, mask 0, numeric
constexpr char kLowNumeric[] =
    "7fda3fc809766ddd2ea5db457583a0e05ff507d800f76f449308a1573a9e61e41c0501d2d3df130cea3d5dc9b8cb18755dc6a023f237"
    "1501";
// 'HTTPS://DISCORD.COM/RA/ $%*+-.': version 2, level L, mask 5, alphanumeric
constexpr char kLowAlphanumeric[] =
    "7f78fd83cc0976c1d5ed8aa5db35483708b3e05f557f008600e36a316e65f99c132b0e9c36d1b669ef515c4475779e84e7e7458a5f01"
    "66e3fd2d560f9a89d765fda98b286b9767dca0241e7f67c901";
// 'https://discord.com/ra/0123456789abcdefghijklmnopqrstuvwxyzABCDEFG': version 6, level Q, mask 6, byte
constexpr char kQuartileBytes[] =
    "7fd87e60fc83ee9243097671de43d7edca430ca4db35e9455e37484d59a6e05f5555557f8071bba3007ac71ea5b62061b49c315d6b57"
    "f14899ec246b4f39b75d15542840ffc114225b0a77ea53de714028f56a111c1a23127800d8670843103ffede1d9e1784f63661b37487"
    "6173147f43560f3fde9dc4bc8a541c6024a59d8d1db2083dba8fcdcb29dedca576cd14f73ccaa89c2221c93da0c37ba8b4e4cc5b2f95"
    "4f2a6b1c15a47f01165515e2fc11f0abd7089a27978fd5f528bffea3ab389d0945172e55ffdea034f446ba7f82b70b5100";
// 'https://discord.com/ra/HighLevelSymbolOfVersionSeven': version 7, level H, mask 4, byte
constexpr char kHighVersion7[] =
    "7f303676d23f68bdc1300976911b8521dd2e8478d4acdbc5ffffcf7583e6381280e05f555555f50748ab288e00f024fa39c76853ef9b"
    "2d5f75a9608d8b3ed34fa68c0c0d0412cff14f6c1cccfeb51173e60518dadaa0429cb1c06330ce618732669ed14a9a107bf75d063dc5"
    "234fef58acff0eff701f30fe395236925722d5cbd6ba68d318f708f395f289f3f5730cd32cd759efc364d1bac2cffe822464578f6277"
    "7e7f3b7f9364395038188cea726c2f37bb1b4bf9b33a054471d5ce64f7410b40ddaf2bcf693eb2099485c99f3bbf00322e8a36de5f52"
    "d483d60a5a9a488bd85d93f621f5b94bd930756c74a98ad9938d206a851148f0479551c60801";
// 'MAICORD 2026 https://discord.com/ra/Mixed-Segments_0123456789012345678901234567890123': version 9, level Q,
// mask 2, byte
constexpr char kQuartileVersion9[] =
    "7fe9b9de2ac63f886ccd8eca0976d198e9a826dd2eca14cb08abdbd5fefab37074837adda3f389e05f55555555f507a0378b2fd800fe"
    "aec83f9e8e71805e8faad1f5b75b4ef5ca63345766a3e9316e91fe408f876d7673e1f388c4b8e3fb58eb1ea44ca151b67a49f447ed75"
    "6d99360ba734c3fa56b0a0fd53ab09dfac0ec17e5ca838f2f0a5e1fdae4c7e7a7a3299c74841b1f7e59c23df0a14a002cc1801f6dd23"
    "bfd0f82b22b62b0243e341f5f254dd57558ecafb688b8aef7f71f3a36e1f5178205a453a6f9a0b6d08b38d7af4185b426d5b6acb2cc3"
    "13c0981214df64d028dedd8cdf5797224450554296ab111c8f116443f152a7e868093c7f3a4fd8887eeae148b99add4c1a4a51ee76b8"
    "b6c701c5765dd36fef17cc31a2a90643b750fc46aa89543bf9e3137f01feb4e3193be2df284ad5cad6093a238e5883485d4bde9fd2f4"
    "a7ab2ce7328e297455a8305b8a83a0ce7d9c4e25f487706f6e136a00";

constexpr char kSignInLink[] = "https://discord.com/ra/w8KKbDHp4hUdW0Q9yQbVo_0ZFlDDJ2bqcIs5Nr9mpTE";

struct Symbol {
    u8 modules[kQrCodeMaximumSize * kQrCodeMaximumSize]; // 1 dark, one byte each
    u32 size;
};

Symbol unpack(const u8* bits, u32 size) noexcept {
    Symbol s{};
    s.size = size;
    for (u32 i = 0; i < size * size; ++i) s.modules[i] = (bits[i >> 3] >> (i & 7)) & 1;
    return s;
}

Symbol encoded(ConstSlice<u8> payload, u32 version) noexcept {
    QrCodeLarge code{};
    check(qr_code_encode_m(payload, version, &code) && code.size == 17 + 4 * version, "the encoder takes the version");
    return unpack(code.modules, code.size);
}

Symbol fixture(const char* hex, u32 version) noexcept {
    u8 bits[(kQrCodeMaximumSize * kQrCodeMaximumSize + 7) / 8]{};
    test_unhex(hex, bits);
    return unpack(bits, 17 + 4 * version);
}

struct Quad {
    float x[4], y[4];
};

Quad placed(float cx, float cy, float side, float c, float s, float tilt) noexcept {
    const float h = side / 2, top = h * (1 - tilt);
    const float lx[4]{-top, top, h, -h}, ly[4]{-h, -h, h, h};
    Quad q;
    for (u32 i = 0; i < 4; ++i) {
        q.x[i] = cx + c * lx[i] - s * ly[i];
        q.y[i] = cy + s * lx[i] + c * ly[i];
    }
    return q;
}

constexpr u32 kWidth = 1280, kHeight = 720;
u8 g_pixels[kWidth * kHeight];
QrDecoder g_decoder;

struct Light {
    u32 noise;
    bool uneven;
};

QrFrame render(const Symbol& symbol, const Quad& q, u32 width, u32 height, Light light) noexcept {
    const float dx3 = q.x[0] - q.x[1] + q.x[2] - q.x[3], dy3 = q.y[0] - q.y[1] + q.y[2] - q.y[3];
    const float dx1 = q.x[1] - q.x[2], dx2 = q.x[3] - q.x[2], dy1 = q.y[1] - q.y[2], dy2 = q.y[3] - q.y[2];
    const float den = dx1 * dy2 - dx2 * dy1;
    const float g = (dx3 * dy2 - dx2 * dy3) / den, h = (dx1 * dy3 - dx3 * dy1) / den;
    const float m[9]{q.x[1] - q.x[0] + g * q.x[1], q.x[3] - q.x[0] + h * q.x[3], q.x[0],
                     q.y[1] - q.y[0] + g * q.y[1], q.y[3] - q.y[0] + h * q.y[3], q.y[0],
                     g,                            h,                            1};
    const float a[9]{m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
                     m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
                     m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
    u32 seed = 12345;
    const float size = static_cast<float>(symbol.size);
    for (u32 y = 0; y < height; ++y)
        for (u32 x = 0; x < width; ++x) {
            u32 dark = 0;
            for (u32 sample = 0; sample < 4; ++sample) {
                const float px = static_cast<float>(x) + 0.25f + 0.5f * static_cast<float>(sample & 1);
                const float py = static_cast<float>(y) + 0.25f + 0.5f * static_cast<float>(sample >> 1);
                const float w = a[6] * px + a[7] * py + a[8];
                const float u = (a[0] * px + a[1] * py + a[2]) / w * size, v = (a[3] * px + a[4] * py + a[5]) / w * size;
                if (u >= 0 && v >= 0 && u < size && v < size)
                    dark += symbol.modules[static_cast<u32>(v) * symbol.size + static_cast<u32>(u)];
            }
            const float lit = light.uneven ? 0.55f + 0.45f * static_cast<float>(x) / static_cast<float>(width) : 1;
            const float level = (215 - 42.5f * static_cast<float>(dark)) * lit;
            seed = seed * 1664525u + 1013904223u;
            const i32 noise = light.noise ? static_cast<i32>((seed >> 16) % (2 * light.noise + 1)) -
                                                static_cast<i32>(light.noise)
                                          : 0;
            g_pixels[y * width + x] = static_cast<u8>(clamp_value(static_cast<i32>(level) + noise, 0, 255));
        }
    return {g_pixels, width == 1280 ? QrFrameSize::hd : QrFrameSize::vga, 0};
}

bool reads(const QrFrame& frame, ConstSlice<u8> expected) noexcept {
    u8 payload[400];
    const QrDecodeResult result = qr_decode(&g_decoder, frame, {payload, sizeof(payload)});
    return result.ok() && result.bytes == expected.count && bytes_equal(payload, expected.data, expected.count);
}

ConstSlice<u8> text(const char* value) noexcept {
    return {reinterpret_cast<const u8*>(value), c_string_length(value)};
}

constexpr float kUpright[2]{1, 0};

void versions() noexcept {
    constexpr u32 kCapacity[10]{14, 26, 42, 62, 84, 106, 122, 152, 180, 213};
    u8 payload[213];
    for (u32 i = 0; i < sizeof(payload); ++i) payload[i] = static_cast<u8>(i * 37 + 11);
    for (u32 version = 1; version <= 10; ++version) {
        const ConstSlice<u8> bytes{payload, kCapacity[version - 1]};
        const Symbol symbol = encoded(bytes, version);
        const QrFrame frame = render(symbol, placed(320, 240, 300, kUpright[0], kUpright[1], 0), 640, 480, {6, false});
        if (!reads(frame, bytes)) {
            test_write_metric("version=", version);
            check(false, "qr: each version from 1 to 10 at level M reads back its full payload");
        }
    }
}

void turns() noexcept {
    const Symbol symbol = encoded(text(kSignInLink), 5);
    constexpr float kTurns[6][2]{{0.98480775f, 0.17364818f}, {0.8660254f, 0.5f}, {0.70710678f, 0.70710678f},
                                 {0, 1},                     {-1, 0},            {0, -1}};
    for (const auto& turn : kTurns)
        check(reads(render(symbol, placed(320, 240, 250, turn[0], turn[1], 0), 640, 480, {8, false}), text(kSignInLink)),
              "qr: the sign-in link reads at 10, 30, 45, 90, 180 and 270 degrees");
    check(reads(render(symbol, placed(320, 240, 300, 0.93969262f, 0.34202014f, 0.25f), 640, 480, {8, false}),
                text(kSignInLink)),
          "qr: the sign-in link reads turned 20 degrees and in perspective");
    check(reads(render(symbol, placed(320, 240, 90, 0.70710678f, 0.70710678f, 0), 640, 480, {8, false}),
                text(kSignInLink)),
          "qr: the sign-in link reads at 2.4 pixels a module turned 45 degrees");
    check(reads(render(symbol, placed(320, 240, 400, kUpright[0], kUpright[1], 0), 640, 480, {60, false}),
                text(kSignInLink)),
          "qr: the sign-in link reads at 10.8 pixels a module under noise of +-60");
    check(reads(render(symbol, placed(700, 330, 216, 0.9961947f, -0.08715574f, 0.1f), kWidth, kHeight, {20, true}),
                text(kSignInLink)),
          "qr: the sign-in link reads in an unevenly lit, noisy 1280 x 720 camera frame");
}

void levels() noexcept {
    struct Case {
        const char* hex;
        u32 version;
        const char* payload;
    };
    constexpr Case kCases[]{
        {kLowNumeric, 1, "01234567890123456789"},
        {kLowAlphanumeric, 2, "HTTPS://DISCORD.COM/RA/ $%*+-."},
        {kQuartileBytes, 6, "https://discord.com/ra/0123456789abcdefghijklmnopqrstuvwxyzABCDEFG"},
        {kHighVersion7, 7, "https://discord.com/ra/HighLevelSymbolOfVersionSeven"},
        {kQuartileVersion9, 9, "MAICORD 2026 https://discord.com/ra/Mixed-Segments_0123456789012345678901234567890123"},
    };
    for (const Case& c : kCases)
        check(reads(render(fixture(c.hex, c.version), placed(320, 240, 320, kUpright[0], kUpright[1], 0), 640, 480,
                           {6, true}),
                    text(c.payload)),
              "qr: levels L, Q and H in numeric, alphanumeric and byte mode read back (segno's symbols)");
    check(reads(render(fixture(kHighVersion7, 7), placed(320, 240, 340, 0, 1, 0.2f), 640, 480, {6, false}),
                text(kCases[3].payload)),
          "qr: version 7-H reads turned a quarter and in perspective");
}

void damage() noexcept {
    Symbol symbol = encoded(text(kSignInLink), 5);
    for (u32 y = 18; y < 22; ++y)
        for (u32 x = 20; x < 24; ++x)
            symbol.modules[y * symbol.size + x] ^= 1;
    check(reads(render(symbol, placed(320, 240, 300, kUpright[0], kUpright[1], 0), 640, 480, {6, false}),
                text(kSignInLink)),
          "qr: Reed-Solomon repairs a 4 x 4 blot in the data");
    for (u32 y = 9; y < 27; ++y)
        for (u32 x = 9; x < 27; ++x)
            symbol.modules[y * symbol.size + x] = (x * 7 + y * 3) % 5 < 2;
    u8 payload[100];
    const QrDecodeResult spoiled = qr_decode(
        &g_decoder, render(symbol, placed(320, 240, 300, kUpright[0], kUpright[1], 0), 640, 480, {6, false}),
        {payload, sizeof(payload)});
    check(spoiled.error == QrDecodeError::unreadable && !spoiled.bytes,
          "qr: a symbol with more damage than its error codewords repair is unreadable");
}

void refusals() noexcept {
    u8 payload[100];
    u32 seed = 7;
    for (u32 y = 0; y < 480; ++y)
        for (u32 x = 0; x < 640; ++x) {
            const u32 tile = (y / 16) * 40 + x / 16;
            const u32 level = 60 + (tile * 2654435761u >> 24) % 150;
            seed = seed * 1664525u + 1013904223u;
            g_pixels[y * 640 + x] = static_cast<u8>(level * (55 + 45 * x / 640) / 100 + (seed >> 16) % 41 - 20);
        }
    const QrDecodeResult scene = qr_decode(&g_decoder, {g_pixels, QrFrameSize::vga, 0}, {payload, sizeof(payload)});
    check(scene.error == QrDecodeError::no_symbol && !scene.bytes, "qr: a camera frame without a symbol has none");
    for (u32 i = 0; i < 640 * 480; ++i) {
        seed = seed * 1664525u + 1013904223u;
        g_pixels[i] = static_cast<u8>(seed >> 24);
    }
    const QrDecodeResult noise = qr_decode(&g_decoder, {g_pixels, QrFrameSize::vga, 0}, {payload, sizeof(payload)});
    check(!noise.ok() && !noise.bytes, "qr: no symbol reads from white noise");
    const QrFrame frame = render(encoded(text(kSignInLink), 5), placed(320, 240, 300, kUpright[0], kUpright[1], 0), 640,
                                480, {0, false});
    const QrDecodeResult short_output = qr_decode(&g_decoder, frame, {payload, 65});
    check(short_output.error == QrDecodeError::output_too_small && !short_output.bytes,
          "qr: a payload one byte longer than the output is output_too_small");
}

} // namespace
} // namespace maicord::qr_decode_test

MAICORD_TEST_ENTRY(maicord_qr_decode_tests_entry) {
    maicord::qr_decode_test::versions();
    maicord::qr_decode_test::turns();
    maicord::qr_decode_test::levels();
    maicord::qr_decode_test::damage();
    maicord::qr_decode_test::refusals();
    maicord::test_exit(maicord::g_failures, "maicord_qr_decode");
}
