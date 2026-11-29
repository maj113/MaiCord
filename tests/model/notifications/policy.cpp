#include "../../support/test_output.hpp"
#include "maicord/model/notifications/message_notifications.hpp"
#include "maicord/core/stable_storage.hpp"
#include "maicord/core/win32_kernel.hpp"
namespace maicord {
extern u32 g_stable_storage_reserve_limit; // tests/support/stable_storage_reserve_fake.cpp
namespace {
MessageNotificationPolicyInput input(const MessageNotificationStore&s) noexcept {
    MessageNotificationPolicyInput i{};i.settings=&s;i.self_id=1;i.author_id=2;i.guild_id=10;i.channel_id=20;
    i.ready=i.live=i.identities_known=i.type_known=i.guild_default_known=true;
    i.guild_default=MessageNotificationLevel::all;i.global.fields=notification_status|notification_quiet;
    i.global.status=MessageNotificationStatus::online;return i;
}
bool eligible(const MessageNotificationPolicyInput& i,u32 required_gates=0) noexcept {
    return message_notification_admit(i,required_gates)==MessageNotificationReason::eligible;
}
}
void test_notification_policy(void(*check)(bool,const char*)noexcept) noexcept {
    using E=MessageNotificationApplyError;using R=MessageNotificationReason;using L=MessageNotificationLevel;
    MessageNotificationGuildSetting gs[4]{};MessageNotificationOverride os[6]{};MessageNotificationThreadSetting ts[4]{};
    MessageNotificationStore s{};message_notifications_initialize(&s,{gs,4},{os,6},{ts,4});
    auto i=input(s);check(message_notification_admit(i,0)==R::unknown,"unknown READY policy does not invent ALL");
    check(message_notifications_apply_settings(&s,{}, {},false,4)==E::none,"empty full READY establishes implicit defaults");
    check(eligible(i),"ALL defaults admit unrelated live message");
    i.role_mention=true;i.roles_known=false;
    check(eligible(i),"ALL admits role mention without unresolved role membership blocking unconditional eligibility");i.role_mention=false;
    i.focused=i.selected=true;check(message_notification_admit(i,0)==R::selected,"focused selected suppresses");
    i.focused=false;check(eligible(i),"unfocused selected can notify");i.selected=false;
    i.message_flags=4096;check(message_notification_admit(i,0)==R::silent,"suppress notifications flag");i.message_flags=0;
    i.author_id=1;check(message_notification_admit(i,0)==R::self,"self messages suppressed");i.author_id=2;
    i.global.status=MessageNotificationStatus::dnd;check(message_notification_admit(i,0)==R::dnd,"DND suppresses");i.global.status=MessageNotificationStatus::online;
    i.global.quiet=true;check(message_notification_admit(i,0)==R::quiet,"quiet mode independent");i.global.quiet=false;
    check(message_notification_admit(i,notification_gate_request)==R::unknown,"unknown request classification fails closed");
    i.known_gates=i.gates=notification_gate_request;check(message_notification_admit(i,notification_gate_request)==R::special,"known message request suppressed");i.known_gates=i.gates=0;
    MessageNotificationGuildSetting guild{};guild.guild_id=10;guild.setting.fields=notification_level|notification_suppress_everyone|notification_suppress_roles;
    guild.setting.level=L::mentions;guild.setting.suppress_everyone=guild.setting.suppress_roles=true;
    check(message_notifications_apply_settings(&s,{&guild,1},{},true,5)==E::none,"partial READY entry");
    i.everyone_mention=true;check(message_notification_admit(i,0)==R::not_mentioned,"suppressed everyone");
    i.direct_mention=true;check(eligible(i),"direct mention survives suppress toggles");i.direct_mention=i.everyone_mention=false;
    i.role_mention=i.self_role_mention=true;i.roles_known=true;
    check(message_notification_admit(i,0)==R::not_mentioned,"suppressed roles");guild.setting.suppress_roles=false;
    check(message_notifications_apply_settings(&s,{&guild,1},{},true,6)==E::none,"role suppression change");check(eligible(i),"self role mention");
    guild.setting.fields=notification_muted|notification_mute_end;guild.setting.muted=true;guild.setting.mute_end_ms=100;
    check(message_notifications_apply_settings(&s,{&guild,1},{},true,7)==E::none,"temporary mute");i.now_ms=100;i.direct_mention=true;
    check(message_notification_admit(i,0)==R::muted,"mute includes direct mentions and inclusive endpoint");i.now_ms=101;check(eligible(i),"mute expires without changing stored fields");
    MessageNotificationOverride override{};override.guild_id=10;override.channel_id=21;override.setting.fields=notification_level;override.setting.level=L::none;
    guild.setting.fields=0;check(message_notifications_apply_settings(&s,{&guild,1},{&override,1},true,8)==E::none,"parent override stored");i.parent_id=21;
    check(message_notification_admit(i,0)==R::nothing,"parent NONE suppresses direct mention");
    check(message_notifications_apply_settings(&s,{&guild,1},{},true,9)==E::none&&s.override_count==0,"full entry replaces old override set");
    const u32 before_stale=s.revision;
    check(message_notifications_apply_settings(&s,{&guild,1},{&override,1},true,8)==E::stale&&s.version==9&&s.revision==before_stale&&s.override_count==0,
        "stale complete-store entry preserves version and override authority");
    s.complete=false;
    check(message_notifications_apply_settings(&s,{&guild,1},{&override,1},true,8)==E::stale&&s.version==9&&s.revision==before_stale&&s.override_count==0,
        "known partial-store version rejects stale entry before publication");
    s.complete=true;
    i.channel_type=11;i.channel_id=30;check(message_notification_admit(i,0)==R::not_joined,"unjoined thread cannot notify");
    MessageNotificationThreadSetting thread{};thread.guild_id=10;thread.thread_id=30;thread.setting.fields=notification_flags|notification_muted;thread.setting.flags=4;
    check(message_notifications_upsert_thread(&s,thread)==E::none,"all joined threads independent of selected participant cache");
    i.direct_mention=false;i.everyone_mention=true;check(eligible(i),"thread mention predicate ignores guild everyone suppression");
    thread.setting.fields=notification_flags;thread.setting.flags=8;check(message_notifications_upsert_thread(&s,thread)==E::none,"sparse thread update preserves muted field");check(message_notification_admit(i,0)==R::nothing,"thread explicit NONE");
    const u32 revision=s.revision;StableStorage refused[3]{};s.banks=refused;g_stable_storage_reserve_limit=0;
    check(message_notifications_apply_settings(&s,{&guild,1},{},true,10)==E::capacity&&s.revision==revision,"reserve rejection publishes nothing");
    s.banks=nullptr;g_stable_storage_reserve_limit=~0u;
    MessageNotificationGuildSetting duplicates[2]={guild,guild};check(message_notifications_apply_settings(&s,{duplicates,2},{},true,10)==E::duplicate&&s.revision==revision,"duplicate preflight leaves active projection intact");
    message_notifications_mark_incomplete(&s,10);check(message_notification_admit(i,0)==R::unknown,"scope incomplete suppression");
    message_notifications_remove_guild(&s,10);check(s.thread_count==0,"guild deletion clears self thread state");
    MessageNotificationGlobal global{100,200,15,true,MessageNotificationStatus::dnd},partial{};partial.fields=notification_quiet;partial.quiet=false;
    message_notifications_apply_global(&global,partial,true);check(!global.quiet&&global.status==MessageNotificationStatus::dnd&&global.focus_expires_ms==100,"global partial preserves status and expiry");
    message_notifications_apply_global(&global,partial,false);check(global.status==MessageNotificationStatus::unknown&&global.focus_expires_ms==0,"global full resets omitted proto subset");
    MessageNotificationGuildSetting order_guilds[3]{};MessageNotificationOverride order_overrides[5]{};MessageNotificationThreadSetting order_threads[1]{};
    MessageNotificationStore order{};message_notifications_initialize(&order,{order_guilds,3},{order_overrides,5},{order_threads,1});
    MessageNotificationGuildSetting order_input[3]{};MessageNotificationOverride order_rows[5]{};
    const u64 order_ids[3]{30,10,20};
    const u64 row_keys[5][2]{{30,301},{10,102},{20,201},{10,101},{30,300}};
    for(u32 g=0;g<3;++g){order_input[g].guild_id=order_ids[g];order_input[g].setting.fields=notification_level;order_input[g].setting.level=L::mentions;}
    for(u32 r=0;r<5;++r){order_rows[r].guild_id=row_keys[r][0];order_rows[r].channel_id=row_keys[r][1];
        order_rows[r].setting.fields=notification_level;order_rows[r].setting.level=L::none;}
    bool found=message_notifications_apply_settings(&order,{order_input,3},{order_rows,5},false,1)==E::none;
    for(u32 r=0;r<5;++r){const auto* row=message_notifications_override(order,row_keys[r][0],row_keys[r][1]);
        found=found&&row&&row->guild_id==row_keys[r][0]&&row->channel_id==row_keys[r][1];}
    for(u32 g=0;g<3;++g){const auto* row=message_notifications_guild(order,order_ids[g]);found=found&&row&&row->guild_id==order_ids[g];}
    found=found&&!message_notifications_override(order,10,201)&&!message_notifications_override(order,20,102)&&
        !message_notifications_guild(order,40);
    check(found,"lookups find each guild and override row that arrived out of order, and no other row");
    MessageNotificationOverride replacement{};replacement.guild_id=10;replacement.channel_id=100;
    replacement.setting.fields=notification_level;replacement.setting.level=L::all;
    found=message_notifications_apply_settings(&order,{&order_input[1],1},{&replacement,1},true,2)==E::none&&
        message_notifications_override(order,10,100)&&!message_notifications_override(order,10,101)&&
        !message_notifications_override(order,10,102)&&message_notifications_override(order,30,300)&&
        message_notifications_override(order,20,201);
    message_notifications_remove_guild(&order,30);
    found=found&&!message_notifications_override(order,30,301)&&!message_notifications_guild(order,30)&&
        message_notifications_override(order,20,201)&&message_notifications_override(order,10,100)&&
        message_notifications_guild(order,20)&&message_notifications_guild(order,10);
    check(found,"lookups find the rows after a partial update and a guild removal");
    MessageNotificationGuildSetting age_guilds[2]{};MessageNotificationOverride age_overrides[3]{};MessageNotificationThreadSetting age_threads[2]{};
    MessageNotificationStore age_store{};message_notifications_initialize(&age_store,{age_guilds,2},{age_overrides,3},{age_threads,2});
    MessageNotificationGuildSetting clear_guild{};clear_guild.guild_id=10;clear_guild.setting.fields=notification_level;clear_guild.setting.level=L::all;
    MessageNotificationOverride muted_category{};muted_category.guild_id=10;muted_category.channel_id=22;
    muted_category.setting.fields=notification_muted;muted_category.setting.muted=true;
    check(message_notifications_apply_settings(&age_store,{&clear_guild,1},{&muted_category,1},false,1)==E::none,"thread category fixture admitted");
    auto edge=input(age_store);edge.channel_id=30;edge.parent_id=21;edge.category_id=22;edge.channel_type=19;
    check(message_notification_admit(edge,0)==R::not_joined,"MEDIA_THREAD19 uses joined thread admission");
    thread.setting.fields=notification_flags|notification_muted;thread.setting.flags=2;thread.setting.muted=false;
    message_notifications_upsert_thread(&age_store,thread);
    check(eligible(edge),"explicit thread ALL resolves before grandparent category mute");
    thread.setting.flags=1;message_notifications_upsert_thread(&age_store,thread);
    check(message_notification_admit(edge,0)==R::muted,"inherited thread level checks parent category mute");
    edge.channel_type=18;edge.category_id=0;
    check(eligible(edge),"DM_SDK18 does not require thread membership or flags");
    constexpr u32 sensitive=notification_gate_age_access|notification_gate_interaction_relationship;
    check(message_notification_admit(edge,sensitive)==R::unknown,"missing age and interaction relationship knowledge fails closed");
    edge.known_gates=sensitive;edge.gates=notification_gate_age_access;
    check(message_notification_admit(edge,sensitive)==R::special,"known sensitive age scope suppresses without fabricated consent");
    edge.gates=notification_gate_interaction_relationship;
    check(message_notification_admit(edge,sensitive)==R::special,"known interaction relationship suppresses independently of author");

    MessageNotificationGuildSetting badge_guilds[2]{};MessageNotificationOverride badge_overrides[3]{};
    MessageNotificationThreadSetting badge_threads[2]{};MessageNotificationStore badge_settings{};
    message_notifications_initialize(&badge_settings,{badge_guilds,2},{badge_overrides,3},{badge_threads,2});
    check(message_notifications_apply_settings(&badge_settings,{},{},false,1)==E::none,
        "read badge: complete empty settings establish private defaults");
    auto badge=input(badge_settings);badge.guild_id=0;badge.channel_type=1;
    badge.known_gates=notification_gate_blocked|notification_gate_ignored;
    badge.global.quiet=true;badge.global.status=MessageNotificationStatus::dnd;
    badge.message_flags=4096;badge.focused=badge.selected=true;
    using B=MessageReadBadge;
    check(message_read_badge(badge,false)==B::mention&&message_notification_admit(badge,0)==R::silent,
        "read badge: private messages count independently of silent, DND, quiet and focus");
    MessageNotificationGuildSetting badge_guild{};badge_guild.guild_id=0;
    badge_guild.setting.fields=notification_muted;badge_guild.setting.muted=true;
    check(message_notifications_apply_settings(&badge_settings,{&badge_guild,1},{},true,2)==E::none&&
        message_read_badge(badge,false)==B::none,"read badge: muted private messages do not count by default");
    badge.direct_mention=true;
    check(message_read_badge(badge,false)==B::mention,"read badge: explicit mention survives private mute");
    badge.message_type=2;
    check(message_read_badge(badge,true)==B::none,"read badge: private recipient removal never invents a mention");
    badge.message_type=0;badge.gates=notification_gate_blocked;
    check(message_read_badge(badge,false)==B::none,"read badge: blocked author cannot count a direct mention");
    badge.gates=notification_gate_ignored;
    check(message_read_badge(badge,false)==B::none,"read badge: ignored author cannot count a direct mention");
    badge.gates=0;badge.known_gates=0;
    check(message_read_badge(badge,false)==B::none,"read badge: unknown relationship authority does not fabricate counts");
    badge.known_gates=notification_gate_blocked|notification_gate_ignored;
    badge.guild_id=10;badge.channel_type=0;badge.direct_mention=false;badge.everyone_mention=true;
    badge_guild.guild_id=10;badge_guild.setting.fields=notification_level|notification_muted|notification_suppress_everyone|notification_suppress_roles;
    badge_guild.setting.level=L::none;badge_guild.setting.muted=true;
    badge_guild.setting.suppress_everyone=badge_guild.setting.suppress_roles=true;
    check(message_notifications_apply_settings(&badge_settings,{&badge_guild,1},{},true,3)==E::none&&
        message_read_badge(badge,false)==B::none,"read badge: suppressed everyone does not count");
    badge.everyone_mention=false;badge.role_mention=badge.self_role_mention=true;badge.roles_known=true;
    check(message_read_badge(badge,false)==B::none,"read badge: suppressed matching role does not count");
    badge.direct_mention=true;
    check(message_read_badge(badge,false)==B::mention,"read badge: guild direct mention survives mute and notification NONE");
    badge.direct_mention=false;badge_guild.setting.suppress_roles=false;
    check(message_notifications_apply_settings(&badge_settings,{&badge_guild,1},{},true,4)==E::none&&
        message_read_badge(badge,false)==B::mention,"read badge: unsuppressed matching role survives mute and NONE");
    badge.role_mention=badge.self_role_mention=false;badge_guild.setting.muted=false;badge_guild.setting.level=L::all;
    check(message_notifications_apply_settings(&badge_settings,{&badge_guild,1},{},true,5)==E::none&&
        message_read_badge(badge,false)==B::none&&message_read_badge(badge,true)==B::low_importance,
        "read badge: all-message count requires explicit account setting and is low importance");
    badge.channel_type=2;
    check(message_read_badge(badge,true)==B::none,"read badge: voice all-message mode does not add non-ping counts");
    badge.channel_type=13;
    check(message_read_badge(badge,true)==B::none,"read badge: stage all-message mode does not add non-ping counts");
    badge.channel_type=0;badge.author_id=1;
    check(message_read_badge(badge,true)==B::none,"read badge: ordinary own messages do not badge themselves");
    badge.author_id=2;badge.channel_type=11;badge.channel_id=30;badge.parent_id=20;
    check(message_read_badge(badge,true)==B::none,"read badge: missing self-thread setting does not inherit ALL");
    MessageNotificationThreadSetting badge_thread{};badge_thread.guild_id=10;badge_thread.thread_id=30;
    badge_thread.setting.fields=notification_flags|notification_muted;badge_thread.setting.flags=8;
    check(message_notifications_upsert_thread(&badge_settings,badge_thread)==E::none&&
        message_read_badge(badge,true)==B::none,"read badge: thread NONE overrides inherited ALL for ordinary messages");
    badge_thread.setting.flags=2;badge_guild.setting.level=L::mentions;
    check(message_notifications_upsert_thread(&badge_settings,badge_thread)==E::none&&
        message_notifications_apply_settings(&badge_settings,{&badge_guild,1},{},true,6)==E::none&&
        message_read_badge(badge,true)==B::low_importance,"read badge: explicit thread ALL overrides inherited mentions");
    badge_guild.setting.muted=true;
    check(message_notifications_apply_settings(&badge_settings,{&badge_guild,1},{},true,7)==E::none&&
        message_read_badge(badge,true)==B::low_importance,"read badge: explicit thread ALL resolves before ancestor mute");
    badge_thread.setting.flags=4;
    check(message_notifications_upsert_thread(&badge_settings,badge_thread)==E::none&&
        message_read_badge(badge,true)==B::none,"read badge: thread mentions mode excludes ordinary messages");
    badge.direct_mention=true;badge_thread.setting.flags=8;
    check(message_notifications_upsert_thread(&badge_settings,badge_thread)==E::none&&
        message_read_badge(badge,true)==B::mention,"read badge: direct thread mention survives thread NONE");

    // Conversations default to every message and only their own mute applies.
    MessageNotificationGuildSetting dm_guilds[2]{};MessageNotificationOverride dm_overrides[2]{};
    MessageNotificationThreadSetting dm_threads[1]{};MessageNotificationStore dm_settings{};
    message_notifications_initialize(&dm_settings,{dm_guilds,2},{dm_overrides,2},{dm_threads,1});
    check(message_notifications_apply_settings(&dm_settings,{},{},false,1)==E::none,"conversation settings initialize");
    message_notifications_mark_incomplete(&dm_settings,10);
    auto dm=input(dm_settings);dm.guild_id=0;dm.channel_id=40;dm.channel_type=3;dm.guild_default_known=false;
    constexpr u32 dm_gates=notification_gate_blocked|notification_gate_ignored;dm.known_gates=dm_gates;
    check(!dm_settings.complete&&eligible(dm,dm_gates)&&message_read_badge(dm,false)==B::mention,
        "a server's incomplete settings leave conversations notifying and counting");
    MessageNotificationGuildSetting dm_row{};dm_row.guild_id=0;dm_row.setting.fields=notification_level;
    dm_row.setting.level=L::mentions;
    check(message_notifications_apply_settings(&dm_settings,{&dm_row,1},{},true,2)==E::none&&eligible(dm,dm_gates),
        "conversations notify every message whatever the DM row's level");
    MessageNotificationOverride dm_mute{0,40,{}};dm_mute.setting.fields=notification_muted;dm_mute.setting.muted=true;
    check(message_notifications_apply_settings(&dm_settings,{&dm_row,1},{&dm_mute,1},true,3)==E::none&&
        message_notification_admit(dm,dm_gates)==R::muted&&message_read_badge(dm,false)==B::none,
        "a muted conversation neither notifies nor counts ordinary messages");
    dm.direct_mention=true;
    check(message_notification_admit(dm,dm_gates)==R::muted&&message_read_badge(dm,false)==B::mention,
        "a ping in a muted conversation counts without notifying");
}
} // namespace maicord


namespace maicord {
void test_notification_settings_wire(void (*)(bool, const char*) noexcept) noexcept;
void test_desktop_notification_queue(void (*)(bool, const char*) noexcept) noexcept;
void test_notification_sound_policy(void (*)(bool, const char*) noexcept) noexcept;
void test_notification_sound_admission(void (*)(bool, const char*) noexcept) noexcept;
void test_notification_controls(void (*)(bool, const char*) noexcept) noexcept;
void test_notification_rules(void (*)(bool, const char*) noexcept) noexcept;
namespace notifications_entry {
u32 failures;
void check(bool passed, const char* message) noexcept {
    test_check(&failures, passed, message);
}
}
}
extern "C" __declspec(noreturn) void WINAPI maicord_notifications_tests_entry() noexcept {
    maicord::test_notification_policy(maicord::notifications_entry::check);
    maicord::test_notification_settings_wire(maicord::notifications_entry::check);
    maicord::test_desktop_notification_queue(maicord::notifications_entry::check);
    maicord::test_notification_sound_policy(maicord::notifications_entry::check);
    maicord::test_notification_sound_admission(maicord::notifications_entry::check);
    maicord::test_notification_controls(maicord::notifications_entry::check);
    maicord::test_notification_rules(maicord::notifications_entry::check);
    maicord::test_process_exit(maicord::notifications_entry::failures ? 1 : 0);
}
