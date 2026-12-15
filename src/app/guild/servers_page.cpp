#include "servers_page.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "lifecycle.hpp"
#include "../account/account_access.hpp"
#include "../shell/content_page.hpp"
#include "../shell/state.hpp"
#include "maicord/ui/shell/navigation_view.hpp"
#include "maicord/ui/widgets/icon.hpp"
#if defined(__ANDROID__)
#include "../shell/touch_shell.hpp"
#endif

namespace maicord::app_detail {
namespace {
enum : u32 { action_create = 1, action_join };

struct Kind {
    UiIcon icon;
    Utf8View title, description;
};
constexpr Kind kKinds[]{
    {UiIcon::heart, utf8_literal("To hang out"),
     utf8_literal("A private space for you and the people you choose.")},
    {UiIcon::controller, utf8_literal("To play games"),
     utf8_literal("A place for your team to meet, share clips and plan.")},
};

void build(UiStoreBuilder& b, float width) noexcept {
    b.node().gap = 24;
    auto& intro = b.open(UiStoreKind::column);
    intro.gap = 4;
    b.text("Create a server", UiStoreType::heading, UiStoreInk::strong, ui_store_wrap);
    b.text("Your own place to talk with friends.", UiStoreType::body,
           UiStoreInk::subtle, ui_store_wrap);
    b.close();
    b.row(12).flags = 0;
    const float card = (width - 12) * .5f;
    for (const auto& kind : kKinds) {
        auto& plate = b.open(UiStoreKind::card);
        plate.action = action_create;
        plate.pad_x = plate.pad_y = 16;
        plate.gap = 8;
        plate.rw = card;
        b.tile(kind.icon, 48, UiStoreTone::brand);
        b.text(kind.title, UiStoreType::body_bold, UiStoreInk::strong, ui_store_wrap);
        b.text(kind.description, UiStoreType::small, UiStoreInk::subtle, ui_store_wrap);
        b.close();
    }
    b.close();
    auto& buttons = b.open(UiStoreKind::column);
    buttons.gap = 12;
    b.button("Create a server", UiStoreButton::primary, action_create, UiIcon::count, true).flags = ui_store_stretch;
    b.button("I have an invite", UiStoreButton::secondary, action_join, UiIcon::count, true).flags =
        ui_store_stretch;
    b.close();
}

void activate(u32 action, const UiRect&) noexcept {
    if (action == action_create) application_guild_lifecycle_open_create();
    else if (action == action_join) application_guild_lifecycle_open_join();
}

const UiSettingsAvatarMedia* media(u32) noexcept { return nullptr; }

// Nothing on the page follows the account's data; another account closes it.
u64 account_scope;
bool stale() noexcept {
    if (!application_account_available() || account_scope != g_app.plugin_account_scope_serial)
        application_content_page_close();
    return false;
}

constexpr ContentPageOwner kServersPage{kNavigationServersRowId, build, activate, media, stale, 1e9f, 16};
}

bool application_guild_servers_open() noexcept {
    if (!application_account_available() || !g_app.renderer_ready) return false;
    account_scope = g_app.plugin_account_scope_serial;
    if (!application_content_page_open(&kServersPage)) return false;
#if defined(__ANDROID__)
    // The page takes the chat's column, which the chat page holds on a phone.
    application_touch_shell_open_chat(clock_now_microseconds());
#endif
    return true;
}
}
#endif
