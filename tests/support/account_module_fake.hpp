#pragma once

#include "maicord/app/account/account_module_api.hpp"

namespace maicord {

// The account module for the tests that link application code (tests/support/account_module_fake.cpp defines every entry
// of account_module_api.hpp): an entry runs the hook a test sets here and answers as the module does without an
// instance (invalid input) while it is null. A test sets the hooks it reads and restores them.
struct AccountFake {
    decltype(&account_module_start) start;
    decltype(&account_module_pump) pump;
    decltype(&account_module_notification_handles) notification_handles;
    decltype(&account_module_gateway_source) gateway_source;
    decltype(&account_module_gateway_pop) gateway_pop;
    decltype(&account_module_guild_subscribe) guild_subscribe;
    decltype(&account_module_gateway_refresh) gateway_refresh;
#if defined(MAICORD_ACCOUNT_IMAGE)
    decltype(&account_module_gateway_session) gateway_session;
    decltype(&account_module_gateway_connect_now) gateway_connect_now;
    decltype(&account_module_gateway_park) gateway_park;
#endif
    decltype(&account_module_private_conversation) private_conversation;
    decltype(&account_module_attachment_upload) attachment_upload;
    decltype(&account_module_upload) upload;
    decltype(&account_module_history_submit) history_submit;
    decltype(&account_module_message_submit) message_submit;
    decltype(&account_module_message_delete) message_delete;
    decltype(&account_module_message_edit) message_edit;
    decltype(&account_module_message_reaction) message_reaction;
    decltype(&account_module_reaction_users) reaction_users;
    decltype(&account_module_message_typing) message_typing;
    decltype(&account_module_media_url_refresh) media_url_refresh;
    decltype(&account_module_rest_take) rest_take;
    decltype(&account_module_media_request) media_request;
    decltype(&account_module_media_guild_icon_request) media_guild_icon_request;
    decltype(&account_module_media_attachment_request) media_attachment_request;
    decltype(&account_module_media_advance) media_advance;
    decltype(&account_module_media_take) media_take;
    decltype(&account_module_stop) stop;
    decltype(&account_module_login_start) login_start;
    decltype(&account_module_login_submit_password) login_submit_password;
    decltype(&account_module_login_submit_mfa) login_submit_mfa;
    decltype(&account_module_login_send_sms) login_send_sms;
    decltype(&account_module_login_start_remote_auth) login_start_remote_auth;
    decltype(&account_module_login_copy_remote_auth_qr) login_copy_remote_auth_qr;
    decltype(&account_module_login_copy_remote_auth_user) login_copy_remote_auth_user;
    decltype(&account_module_login_cancel_remote_auth) login_cancel_remote_auth;
    decltype(&account_module_login_pump) login_pump;
    decltype(&account_module_login_copy_webauthn_challenge) login_copy_webauthn_challenge;
    decltype(&account_module_login_notification_handle) login_notification_handle;
    decltype(&account_module_login_stop) login_stop;
    decltype(&account_module_profile_get) profile_get;
    decltype(&account_module_application_command) application_command;
    decltype(&account_module_login_submit_verification) login_submit_verification;
    decltype(&account_module_relationships) relationships;
    decltype(&account_module_message_ack) message_ack;
    decltype(&account_module_login_submit_recovery) login_submit_recovery;
    decltype(&account_module_login_start_reset) login_start_reset;
    decltype(&account_module_login_submit_reset) login_submit_reset;
    decltype(&account_module_login_submit_phone_verify) login_submit_phone_verify;
    decltype(&account_module_login_submit_phone_resend) login_submit_phone_resend;
    decltype(&account_module_login_take_phone_reset_token) login_take_phone_reset_token;
    decltype(&account_module_video_select) video_select;
    decltype(&account_module_video_control) video_control;
    decltype(&account_module_video_status) video_status;
    decltype(&account_module_video_take) video_take;
    decltype(&account_module_video_acknowledge) video_acknowledge;
    decltype(&account_module_message_search) message_search;
    decltype(&account_module_login_start_browser) login_start_browser;
    decltype(&account_module_login_copy_browser_url) login_copy_browser_url;
    decltype(&account_module_self_status_snapshot) self_status_snapshot;
    decltype(&account_module_self_status_observe) self_status_observe;
    decltype(&account_module_media_catalog) media_catalog;
    decltype(&account_module_catalog_preview_request) catalog_preview_request;
    decltype(&account_module_frecency_settings) frecency_settings;
    decltype(&account_module_channel_overview) channel_overview;
    decltype(&account_module_guild_members_request) guild_members_request;
    decltype(&account_module_pinned_messages) pinned_messages;
    decltype(&account_module_message_forward) message_forward;
    decltype(&account_module_download) download;
    decltype(&account_module_thread_action) thread_action;
    decltype(&account_module_thread_browser) thread_browser;
    decltype(&account_module_thread_creation) thread_creation;
    decltype(&account_module_forum_post) forum_post;
    decltype(&account_module_media_local_preview) media_local_preview;
    decltype(&account_module_logout) logout;
    decltype(&account_module_bulk_message_ack) bulk_message_ack;
    decltype(&account_module_poll) poll;
    decltype(&account_module_guild_admin) guild_admin;
    decltype(&account_module_voice_request) voice_request;
    decltype(&account_module_voice_snapshot) voice_snapshot;
    decltype(&account_module_voice_revision) voice_revision;
    decltype(&account_module_login_start_captcha_bridge) login_start_captcha_bridge;
    decltype(&account_module_login_captcha_bridge_status) login_captcha_bridge_status;
    decltype(&account_module_login_copy_captcha_bridge_url) login_copy_captcha_bridge_url;
    decltype(&account_module_login_cancel_captcha_bridge) login_cancel_captcha_bridge;
    decltype(&account_module_voice_user_audio) voice_user_audio;
    decltype(&account_module_voice_audio_configure) voice_audio_configure;
    decltype(&account_module_voice_audio_status) voice_audio_status;
    decltype(&account_module_guild_invite) guild_invite;
    decltype(&account_module_account_settings) account_settings;
    decltype(&account_module_action_captcha) action_captcha;
    decltype(&account_module_poll_create) poll_create;
    decltype(&account_module_private_channel) private_channel;
#if defined(MAICORD_TOUCH_SHELL)
    decltype(&account_module_preload_messages) preload_messages;
    decltype(&account_module_remote_auth) remote_auth;
    decltype(&account_module_saved_messages) saved_messages;
#endif
    decltype(&account_module_guild_settings) guild_settings;
    decltype(&account_module_mentions) mentions;
    decltype(&account_module_guild_assets) guild_assets;
    decltype(&account_module_voice_video_snapshot) voice_video_snapshot;
    decltype(&account_module_voice_video_wanted) voice_video_wanted;
    decltype(&account_module_voice_video_device) voice_video_device;
    decltype(&account_module_voice_video_frame) voice_video_frame;
    decltype(&account_module_stream_watch) stream_watch;
    decltype(&account_module_stream_snapshot) stream_snapshot;
    decltype(&account_module_stream_volume) stream_volume;
    decltype(&account_module_stream_preview) stream_preview;
    decltype(&account_module_stage) stage;
    decltype(&account_module_message_interaction) message_interaction;
    decltype(&account_module_user_social) user_social;
    decltype(&account_module_guild_community) guild_community;
    decltype(&account_module_local_presence) local_presence;
    decltype(&account_module_soundboard) soundboard;
    decltype(&account_module_soundboard_audio) soundboard_audio;
    decltype(&account_module_voice_message) voice_message;
    decltype(&account_module_profile_edit) profile_edit;
    decltype(&account_module_profile_image) profile_image;
    decltype(&account_module_guild_moderation) guild_moderation;
    decltype(&account_module_guild_members_query_cancel) guild_members_query_cancel;
    decltype(&account_module_channel_info) channel_info;
    decltype(&account_module_collection_title) collection_title;
    decltype(&account_module_client_focus) client_focus;
    decltype(&account_module_voice_video_notification) voice_video_notification;
    decltype(&account_module_media_vp8_cpu) media_vp8_cpu;
    decltype(&account_module_media_release_videos) media_release_videos;
    decltype(&account_module_guild_automation) guild_automation;
    decltype(&account_module_credential_replace) credential_replace;
    decltype(&account_module_go_live) go_live;
    decltype(&account_module_go_live_snapshot) go_live_snapshot;
    decltype(&account_module_go_live_preview) go_live_preview;
#if defined(MAICORD_CAMERA_SEND)
    decltype(&account_module_camera) camera;
    decltype(&account_module_camera_state) camera_state;
    decltype(&account_module_camera_preview) camera_preview;
    decltype(&account_module_camera_zoom) camera_zoom;
#endif
};
inline AccountFake g_account_fake;

} // namespace maicord
