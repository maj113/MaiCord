/* An ABI-6 plugin for the action and disable tests (tests/app/plugins/plugin_ui.cpp): a context menu item,
   slash commands that open links, copy, toast and open channels and profiles, a banner and a modal. It records
   the status of each call in its state block, which the test reads. */
#include "maicord/sdk/maicord_plugin.h"

#define OWNER 0x4D43525455494658ull

typedef struct state_block {
    int32_t banner_status, modal_status, url_status, copy_status, channel_status, profile_status, bad_status;
    int32_t toast_status, toast_flags_status;
    uint32_t completions;
} state_block;

/* ---- Menus -------------------------------------------------------------------------------------------------- */

static mc_status MC_CALL select_inspect(mc_ctx* ctx, const mc_menu_target* t) {
    (void)ctx;
    (void)t;
    return MC_OK;
}

static const mc_menu_def menus[] = {
    {MC_S("Inspect"), MC_MENU_USER | MC_MENU_MESSAGE, 0, 0, 0, 0, select_inspect},
};

/* ---- Commands ------------------------------------------------------------------------------------------------ */

static void finish(mc_command_call* call) {
    call->reply_kind = MC_REPLY_NONE;
    call->reply_tone = 0;
    call->reply_bytes = 0;
}

static mc_status MC_CALL run_ping(mc_ctx* ctx, mc_command_call* call) {
    (void)ctx;
    finish(call);
    return MC_OK;
}

static mc_status MC_CALL run_banner(mc_ctx* ctx, mc_command_call* call) {
    state_block* s = (state_block*)ctx->state;
    mc_banner banner = {MC_TONE_WARNING, 0, 77, MC_S("Plugin banner"), MC_S("Something needs a look"), MC_S("Look")};
    s->banner_status = ctx->api->banner(ctx, &banner);
    finish(call);
    return MC_OK;
}

static mc_status MC_CALL run_confirm(mc_ctx* ctx, mc_command_call* call) {
    state_block* s = (state_block*)ctx->state;
    mc_modal modal = {0};
    modal.flags = MC_MODAL_DANGER;
    modal.title = (mc_str)MC_S("Delete everything?");
    modal.body = (mc_str)MC_S("This cannot be undone.");
    modal.accept = (mc_str)MC_S("Delete");
    s->modal_status = ctx->api->modal(ctx, &modal, 501);
    finish(call);
    return MC_OK;
}

static mc_status MC_CALL run_link(mc_ctx* ctx, mc_command_call* call) {
    state_block* s = (state_block*)ctx->state;
    s->url_status = ctx->api->open_url(ctx, call->args[0].text);
    finish(call);
    return MC_OK;
}
static mc_status MC_CALL run_copy(mc_ctx* ctx, mc_command_call* call) {
    state_block* s = (state_block*)ctx->state;
    s->copy_status = ctx->api->copy_text(ctx, call->args[0].text);
    s->toast_status = ctx->api->toast(ctx, call->args[0].text, MC_TONE_ACCENT, 0);
    s->toast_flags_status = ctx->api->toast(ctx, call->args[0].text, MC_TONE_ACCENT, 1);
    finish(call);
    return MC_OK;
}
static mc_status MC_CALL run_goto(mc_ctx* ctx, mc_command_call* call) {
    state_block* s = (state_block*)ctx->state;
    s->channel_status = ctx->api->open(ctx, MC_OPEN_CHANNEL, call->args[0].id, 0);
    s->profile_status = ctx->api->open(ctx, MC_OPEN_PROFILE, call->args[1].id, 55);
    s->bad_status = ctx->api->open(ctx, 9, 1, 0);
    finish(call);
    return MC_OK;
}

static const mc_arg_def text_args[] = {
    {MC_S("text"), MC_S("The text"), MC_ARG_TEXT, MC_ARG_REQUIRED, 0, 0, 0, 0, 0},
};
static const mc_arg_def goto_args[] = {
    {MC_S("where"), MC_S("A channel"), MC_ARG_CHANNEL, MC_ARG_REQUIRED, 0, 0, 0, 0, 0},
    {MC_S("who"), MC_S("A person"), MC_ARG_USER, MC_ARG_REQUIRED, 0, 0, 0, 0, 0},
};

static const mc_command_def commands[] = {
    {MC_S("ping"), MC_S("Does nothing"), 0, 0, 0, run_ping},
    {MC_S("banner"), MC_S("Shows a banner"), 0, 0, 0, run_banner},
    {MC_S("confirm"), MC_S("Asks to confirm"), 0, 0, 0, run_confirm},
    {MC_S("link"), MC_S("Opens a link"), text_args, 1, 0, run_link},
    {MC_S("copy"), MC_S("Copies text"), text_args, 1, 0, run_copy},
    {MC_S("goto"), MC_S("Opens a channel and a profile"), goto_args, 2, 0, run_goto},
};

/* ---- Hooks --------------------------------------------------------------------------------------------------- */

/* A plugin that shows a banner or a modal needs a completion hook for the answers (include/maicord/sdk/README.md). */
static void MC_CALL completed(mc_ctx* ctx, const mc_completion* c) {
    state_block* s = (state_block*)ctx->state;
    (void)c;
    ++s->completions;
}

static const mc_hook hooks[] = {
    {MC_HOOK_COMPLETION, 0, 0, {.completion = completed}},
};

MC_EXPORT const mc_descriptor MC_DESCRIPTOR_SYMBOL = {
    .size = sizeof(mc_descriptor),
    .abi = MC_ABI,
    .api_level = MC_API_LEVEL,
    .owner_id = OWNER,
    .name = MC_S("UI fixture"),
    .version = MC_S("1.0.0"),
    .summary = MC_S("Actions, a banner and a modal for the runtime tests."),
    .author = MC_S("MaiCord"),
    .permissions = MC_PERM_MESSAGE_SEND | MC_PERM_CLIPBOARD,
    .state_bytes = sizeof(state_block),
    .state_align = 8,
    .hook_count = 1,
    .hooks = hooks,
    .commands = commands,
    .command_count = sizeof(commands) / sizeof(commands[0]),
    .menu_count = sizeof(menus) / sizeof(menus[0]),
    .menus = menus,
};
