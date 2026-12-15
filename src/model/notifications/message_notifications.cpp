#include "maicord/model/notifications/message_notifications.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/heap_sort.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/stable_storage.hpp"
#include "maicord/model/chat/sorted_search.hpp"
namespace maicord {
namespace {
#if defined(MAICORD_TOUCH_SHELL)
constexpr u16 all_fields = 1023;
bool valid(const MessageNotificationSetting& s) noexcept {
    return !(s.fields & ~all_fields) && static_cast<u8>(s.level) <= 3 && s.notify_highlights <= 2;
}
#else
constexpr u16 all_fields = 255;
bool valid(const MessageNotificationSetting& s) noexcept {
    return !(s.fields & ~all_fields) && static_cast<u8>(s.level) <= 3;
}
#endif
MessageNotificationSetting baseline() noexcept {
    MessageNotificationSetting s{}; s.fields=all_fields; s.level=MessageNotificationLevel::inherit;
    s.mobile_push=true; return s;
}
MessageNotificationSetting merge(MessageNotificationSetting a, const MessageNotificationSetting& b) noexcept {
    if(b.fields&notification_level)a.level=b.level;
    if(b.fields&notification_muted)a.muted=b.muted;
    if(b.fields&notification_mute_end)a.mute_end_ms=b.mute_end_ms;
    if(b.fields&notification_suppress_everyone)a.suppress_everyone=b.suppress_everyone;
    if(b.fields&notification_suppress_roles)a.suppress_roles=b.suppress_roles;
    if(b.fields&notification_mobile_push)a.mobile_push=b.mobile_push;
    if(b.fields&notification_flags)a.flags=b.flags;
    if(b.fields&notification_hide_muted)a.hide_muted_channels=b.hide_muted_channels;
#if defined(MAICORD_TOUCH_SHELL)
    if(b.fields&notification_highlights)a.notify_highlights=b.notify_highlights;
    if(b.fields&notification_mute_events)a.mute_scheduled_events=b.mute_scheduled_events;
#endif
    a.fields|=b.fields; return a;
}
bool has_guild(ConstSlice<MessageNotificationGuildSetting> s,u64 id) noexcept {
    for(u32 i=0;i<s.count;++i)if(s[i].guild_id==id)return true;return false;
}
// Direct messages (guild 0) have no server default: without their own row
// they use the baseline, so an incomplete marker elsewhere never silences them.
bool settings_known(const MessageNotificationStore& s,const MessageNotificationGuildSetting* g,u64 guild) noexcept {
    return g?!g->incomplete:(s.complete||!guild);
}
bool private_type(u8 type) noexcept {return type==1||type==3;}
// Guild rows sort by guild ID and override rows by guild and channel ID, so that each lookup is a binary search.
// apply_settings sorts both after each write. remove_guild keeps the order.
bool override_before(const MessageNotificationOverride& o,u64 guild,u64 channel) noexcept {
    return o.guild_id!=guild?o.guild_id<guild:o.channel_id<channel;
}
// The banks back the first g, o and t rows; a zero count asks for nothing.
bool reserve(MessageNotificationStore* s,u32 g,u32 o,u32 t) noexcept {
    const u32 counts[]{g,o,t};
    for(u32 i=0;i<3&&s->banks;++i)if(counts[i]&&!stable_storage_reserve(&s->banks[i],counts[i]))return false;
    return true;
}
}
void message_notifications_initialize(MessageNotificationStore* s,Slice<MessageNotificationGuildSetting>g,
    Slice<MessageNotificationOverride>o,Slice<MessageNotificationThreadSetting>t,StableStorage* banks) noexcept {
    reset_value(s);s->guilds=g;s->overrides=o;s->threads=t;s->banks=banks;
}
const MessageNotificationGuildSetting* message_notifications_guild(const MessageNotificationStore&s,u64 id) noexcept {
    const u32 at=sorted_lower_bound(s.guild_count,[&](u32 i) noexcept {return s.guilds[i].guild_id<id;});
    return at<s.guild_count&&s.guilds[at].guild_id==id?&s.guilds[at]:nullptr;
}
const MessageNotificationOverride* message_notifications_override(const MessageNotificationStore&s,u64 g,u64 id) noexcept {
    const u32 at=sorted_lower_bound(s.override_count,[&](u32 i) noexcept {return override_before(s.overrides[i],g,id);});
    return at<s.override_count&&s.overrides[at].guild_id==g&&s.overrides[at].channel_id==id?&s.overrides[at]:nullptr;
}
const MessageNotificationThreadSetting* message_notifications_thread(const MessageNotificationStore&s,u64 id) noexcept {
    for(u32 i=0;i<s.thread_count;++i)if(s.threads[i].thread_id==id)return &s.threads[i];return nullptr;
}
MessageNotificationApplyError message_notifications_apply_settings(MessageNotificationStore*s,
    ConstSlice<MessageNotificationGuildSetting>g,ConstSlice<MessageNotificationOverride>o,bool partial,u64 version) noexcept {
    using E=MessageNotificationApplyError;
    if(version<s->version)return E::stale;
    for(u32 i=0;i<g.count;++i){if(!valid(g[i].setting))return E::input;
        for(u32 j=0;j<i;++j)if(g[j].guild_id==g[i].guild_id)return E::duplicate;}
    for(u32 i=0;i<o.count;++i){if(!o[i].channel_id||!valid(o[i].setting)||!has_guild(g,o[i].guild_id))return E::input;
        for(u32 j=0;j<i;++j)if(o[j].guild_id==o[i].guild_id&&o[j].channel_id==o[i].channel_id)return E::duplicate;}
    u32 ng=g.count,no=o.count;
    if(partial){for(u32 i=0;i<s->guild_count;++i)if(!has_guild(g,s->guilds[i].guild_id))++ng;
        for(u32 i=0;i<s->override_count;++i)if(!has_guild(g,s->overrides[i].guild_id))++no;}
    if(ng>s->guilds.count||no>s->overrides.count)return E::capacity;
    if(!reserve(s,ng,no,s->thread_count))return E::capacity;
    // Guild values must merge before old rows are compacted; every incoming ID
    // appears exactly once and there are no remaining failure paths.
    if(!partial){s->guild_count=0;s->override_count=0;}
    else {u32 n=0;for(u32 i=0;i<s->override_count;++i)if(!has_guild(g,s->overrides[i].guild_id))s->overrides[n++]=s->overrides[i];s->override_count=n;}
    for(u32 i=0;i<g.count;++i){u32 at=0;while(at<s->guild_count&&s->guilds[at].guild_id!=g[i].guild_id)++at;
        const auto old=at<s->guild_count?s->guilds[at].setting:baseline();
        if(at==s->guild_count)++s->guild_count;s->guilds[at]={g[i].guild_id,merge(old,g[i].setting)};}
    for(u32 i=0;i<o.count;++i)s->overrides[s->override_count++]={o[i].guild_id,o[i].channel_id,merge(baseline(),o[i].setting)};
    // Settings updates are rare: the shared sort body costs less code than two inlined sorts.
    heap_sort_shared(s->guilds.data,s->guild_count,[](const MessageNotificationGuildSetting& a,const MessageNotificationGuildSetting& b) noexcept {
        return a.guild_id<b.guild_id;});
    heap_sort_shared(s->overrides.data,s->override_count,[](const MessageNotificationOverride& a,const MessageNotificationOverride& b) noexcept {
        return override_before(a,b.guild_id,b.channel_id);});
    s->version=version;s->complete=s->complete||!partial;++s->revision;return E::none;
}
MessageNotificationApplyError message_notifications_upsert_thread(MessageNotificationStore*s,const MessageNotificationThreadSetting&t) noexcept {
    using E=MessageNotificationApplyError;if(!t.thread_id||!t.guild_id||!valid(t.setting))return E::input;
    u32 at=0;while(at<s->thread_count&&s->threads[at].thread_id!=t.thread_id)++at;
    if(at==s->thread_count){if(at>=s->threads.count||
        !reserve(s,s->guild_count,s->override_count,at+1))return E::capacity;
        s->threads[at]={t.guild_id,t.thread_id,{}};++s->thread_count;}
    s->threads[at].guild_id=t.guild_id;s->threads[at].setting=merge(s->threads[at].setting,t.setting);++s->revision;return E::none;
}
void message_notifications_remove_thread(MessageNotificationStore*s,u64 id) noexcept {
    for(u32 i=0;i<s->thread_count;++i)if(s->threads[i].thread_id==id){s->threads[i]=s->threads[--s->thread_count];++s->revision;return;}}
void message_notifications_remove_guild(MessageNotificationStore*s,u64 id) noexcept {
    u32 n=0;for(u32 i=0;i<s->guild_count;++i)if(s->guilds[i].guild_id!=id)s->guilds[n++]=s->guilds[i];s->guild_count=n;
    n=0;for(u32 i=0;i<s->override_count;++i)if(s->overrides[i].guild_id!=id)s->overrides[n++]=s->overrides[i];s->override_count=n;
    n=0;for(u32 i=0;i<s->thread_count;++i)if(s->threads[i].guild_id!=id)s->threads[n++]=s->threads[i];s->thread_count=n;++s->revision;
}
void message_notifications_clear(MessageNotificationStore*s) noexcept {s->guild_count=s->override_count=s->thread_count=0;s->complete=false;s->version=0;++s->revision;}
void message_notifications_mark_incomplete(MessageNotificationStore*s,u64 id) noexcept {
    for(u32 n=0;n<s->guild_count;++n)if(s->guilds[n].guild_id==id){s->guilds[n].incomplete=true;++s->revision;return;}
    s->complete=false;++s->revision;
}
bool message_notification_muted(const MessageNotificationSetting&s,u64 now) noexcept {return s.muted&&(!s.mute_end_ms||s.mute_end_ms>=now);}
bool message_notifications_guild_muted(const MessageNotificationStore&s,u64 guild,u64 now) noexcept {
    const auto*g=guild?message_notifications_guild(s,guild):nullptr;return g&&message_notification_muted(g->setting,now);}
bool message_notifications_override_muted(const MessageNotificationStore&s,u64 guild,u64 channel,u64 now) noexcept {
    const auto*o=channel?message_notifications_override(s,guild,channel):nullptr;return o&&message_notification_muted(o->setting,now);}
u64 message_notifications_next_mute_expiry(const MessageNotificationStore&s,u64 now) noexcept {
    u64 next=0;const auto consider=[&](const MessageNotificationSetting&v) noexcept {
        if(v.muted&&v.mute_end_ms>=now)next=earliest_deadline(next,v.mute_end_ms);};
    for(u32 i=0;i<s.guild_count;++i)consider(s.guilds[i].setting);
    for(u32 i=0;i<s.override_count;++i)consider(s.overrides[i].setting);
    for(u32 i=0;i<s.thread_count;++i)consider(s.threads[i].setting);
    return next;
}
bool message_notifications_unreads_mentions_only(const MessageNotificationStore&s,u64 guild,u64 channel,u64 category,
    MessageNotificationLevel guild_default) noexcept {
    using L=MessageNotificationLevel;
    const auto*g=message_notifications_guild(s,guild);
    const auto*c=message_notifications_override(s,guild,channel);
    const auto*p=category?message_notifications_override(s,guild,category):nullptr;
    // UNREADS_ALL_MESSAGES wins over UNREADS_ONLY_MENTIONS: a channel's 1 << 10 and 1 << 9, a server's 1 << 11 and 1 << 12.
    if(c&&(c->setting.flags&1536))return !(c->setting.flags&1024);
    if(p&&(p->setting.flags&1536))return !(p->setting.flags&1024);
    if(g&&(g->setting.flags&6144))return !(g->setting.flags&2048);
    L level=c?c->setting.level:L::inherit;if(level==L::inherit&&p)level=p->setting.level;
    if(level==L::inherit&&g)level=g->setting.level;if(level==L::inherit)level=guild_default;
    return level!=L::all;
}
void message_notifications_apply_global(MessageNotificationGlobal*a,const MessageNotificationGlobal&b,bool partial) noexcept {
    if(!partial)*a={0,0,15,false,MessageNotificationStatus::unknown};
    if(b.fields&notification_quiet)a->quiet=b.quiet;
    if(b.fields&notification_focus_expiry)a->focus_expires_ms=b.focus_expires_ms;
    if(b.fields&notification_status)a->status=b.status;
    if(b.fields&notification_status_expiry)a->status_expires_ms=b.status_expires_ms;a->fields|=b.fields;
#if defined(MAICORD_TOUCH_SHELL)
    if(b.reactions!=MessageNotificationReactions::unknown)a->reactions=b.reactions;
#endif
}
MessageNotificationGlobal message_notification_effective_global(const MessageNotificationGlobal& value,u64 now,bool connected) noexcept {
    auto g=value;
    if(!connected)return g;
    const bool status_valid=static_cast<u8>(g.status)<=static_cast<u8>(MessageNotificationStatus::offline);
    if((g.fields&notification_status)&&status_valid) {
        if(g.status==MessageNotificationStatus::unknown)g.status=MessageNotificationStatus::online;
        if((g.fields&notification_status_expiry)&&g.status_expires_ms&&g.status_expires_ms<=now)
            g.status=MessageNotificationStatus::online;
    }
    if((g.fields&(notification_quiet|notification_focus_expiry))==(notification_quiet|notification_focus_expiry)&&
        g.focus_expires_ms&&g.focus_expires_ms<=now)g.quiet=false;
    return g;
}
MessageNotificationScope message_notification_scope_resolve(const MessageNotificationPolicyInput&i,MessageNotificationScopeMode mode) noexcept {
    using R=MessageNotificationReason;using L=MessageNotificationLevel;
    const auto fail=[](R reason) noexcept {return MessageNotificationScope{reason,L::inherit,false,false};};
    if(!i.channel_id)return fail(R::unknown);
    const auto*g=message_notifications_guild(*i.settings,i.guild_id);
    if(!settings_known(*i.settings,g,i.guild_id))return fail(R::unknown);
    auto gs=g?g->setting:baseline();
    const auto*c=message_notifications_override(*i.settings,i.guild_id,i.channel_id);
    // A conversation notifies for every message unless it is muted.
    if(!i.guild_id&&private_type(i.channel_type))
        return (message_notification_muted(gs,i.now_ms)||(c&&message_notification_muted(c->setting,i.now_ms)))?
            fail(R::muted):MessageNotificationScope{R::eligible,L::all,false,false};
    const auto*p=message_notifications_override(*i.settings,i.guild_id,i.parent_id);
    const bool thread=i.channel_type==10||i.channel_type==11||i.channel_type==12||i.channel_type==19;
    if(message_notification_muted(gs,i.now_ms)||(c&&message_notification_muted(c->setting,i.now_ms))||
       (p&&message_notification_muted(p->setting,i.now_ms)))return fail(R::muted);
    L level=c?c->setting.level:L::inherit;if(level==L::inherit&&p)level=p->setting.level;
    if(level==L::inherit)level=gs.level;
    if(level==L::inherit){if(!i.guild_default_known)return fail(R::unknown);level=i.guild_default;}
    if(level==L::inherit)return fail(R::unknown);
    if(level==L::none)return fail(R::nothing);
    if(i.guild_id&&(gs.flags&16384)&&!(c&&(c->setting.flags&4096))&&!(p&&(p->setting.flags&4096)))return fail(R::not_opted_in);
    bool se=gs.suppress_everyone,sr=gs.suppress_roles;
    if(thread&&mode==MessageNotificationScopeMode::message_thread){
        const auto*t=message_notifications_thread(*i.settings,i.channel_id);if(!t)return fail(R::not_joined);
        if(t->guild_id!=i.guild_id||(t->setting.fields&(notification_flags|notification_muted))!=(notification_flags|notification_muted))return fail(R::unknown);
        if(message_notification_muted(t->setting,i.now_ms))return fail(R::muted);
        const u32 f=t->setting.flags;if(f&2)level=L::all;else if(f&4)level=L::mentions;else if(f&8)level=L::none;
        else {if(!i.parent_id)return fail(R::unknown);
            const auto*cat=message_notifications_override(*i.settings,i.guild_id,i.category_id);
            if(cat&&message_notification_muted(cat->setting,i.now_ms))return fail(R::muted);
            level=p?p->setting.level:L::inherit;
            if(level==L::inherit&&cat)level=cat->setting.level;
            if(level==L::inherit)level=gs.level;if(level==L::inherit){if(!i.guild_default_known)return fail(R::unknown);level=i.guild_default;}}
        se=sr=false;
    }
    if(level==L::inherit)return fail(R::unknown);
    if(level==L::none)return fail(R::nothing);
    return {R::eligible,level,se,sr};
}
MessageNotificationReason message_notification_admit(const MessageNotificationPolicyInput&i,u32 required_gates) noexcept {
    using R=MessageNotificationReason;using L=MessageNotificationLevel;
    if(!i.live)return R::not_live;if(i.duplicate)return R::duplicate;
    if(i.message_flags&4096)return R::silent;
    if(!i.ready||!i.identities_known||!i.self_id||!i.author_id||!i.type_known)return R::unknown;
    if(i.author_id==i.self_id&&!i.self_mentionable_system)return R::self;
    if((i.known_gates&required_gates)!=required_gates)return R::unknown;
    if(i.gates&required_gates)return R::special;
    if(i.channel_type==3&&i.message_type==2)return R::special;
    const auto global=message_notification_effective_global(i.global,i.now_ms,i.ready&&i.live);
    if((global.fields&~15u)||!(global.fields&notification_status)||!(global.fields&notification_quiet)||
        static_cast<u8>(global.status)>static_cast<u8>(MessageNotificationStatus::offline))return R::unknown;
    if(global.status==MessageNotificationStatus::dnd)return R::dnd;
    if(global.quiet)return R::quiet;
    const auto scope=message_notification_scope_resolve(i);
    if(scope.reason!=R::eligible)return scope.reason;
    if(i.focused&&(i.selected||i.sidebar_selected))return R::selected;
    const bool vocal=i.channel_type==2||i.channel_type==13;
    if(scope.level==L::all&&(!vocal||i.current_voice_channel))return R::eligible;
    bool mentioned=i.direct_mention||(i.everyone_mention&&!scope.suppress_everyone);
    if(!mentioned&&!scope.suppress_roles&&i.role_mention){if(!i.roles_known)return R::unknown;mentioned=i.self_role_mention;}
    if(mentioned)return R::eligible;
    return R::not_mentioned;
}
MessageReadBadge message_read_badge(const MessageNotificationPolicyInput& i,
                                    bool mention_on_all_messages) noexcept {
    using B=MessageReadBadge;using L=MessageNotificationLevel;
    constexpr u32 relationships=notification_gate_blocked|notification_gate_ignored;
    if(!i.channel_id||!i.self_id||!i.author_id||
       (i.author_id==i.self_id&&i.message_type!=46)||
       (i.known_gates&relationships)!=relationships||(i.gates&relationships))return B::none;
    const auto* guild=message_notifications_guild(*i.settings,i.guild_id);
    const bool known=settings_known(*i.settings,guild,i.guild_id);
    const auto* channel=message_notifications_override(*i.settings,i.guild_id,i.channel_id);
    const auto* parent=message_notifications_override(*i.settings,i.guild_id,i.parent_id);
    const auto* category=message_notifications_override(*i.settings,i.guild_id,i.category_id);
    const auto* thread=message_notifications_thread(*i.settings,i.channel_id);
    bool mentioned=i.direct_mention;
    if(known){
        const bool suppress_everyone=guild&&guild->setting.suppress_everyone;
        const bool suppress_roles=guild&&guild->setting.suppress_roles;
        mentioned|=i.everyone_mention&&!suppress_everyone;
        if(!suppress_roles&&i.roles_known)mentioned|=i.self_role_mention;
    }
    const bool scope_muted=(guild&&message_notification_muted(guild->setting,i.now_ms))||
        (parent&&message_notification_muted(parent->setting,i.now_ms))||
        (category&&message_notification_muted(category->setting,i.now_ms));
    const bool muted=scope_muted||(channel&&message_notification_muted(channel->setting,i.now_ms));
    // Every message in an unmuted conversation counts as a mention; a muted
    // one counts real mentions only. Recipient removals never count.
    const bool private_channel=i.channel_type==1||i.channel_type==3||i.channel_type==18;
    if(private_channel){
        if(i.message_type==2)return B::none;
        if((known&&!muted)||mentioned)return B::mention;
    }else if(mentioned)return B::mention;
    if(!mention_on_all_messages||i.channel_type==2||i.channel_type==13)return B::none;
    const bool is_thread=i.channel_type==10||i.channel_type==11||i.channel_type==12||i.channel_type==19;
    if(is_thread){
        // Explicit thread flags resolve before ancestor mute/default settings.
        // An absent self-thread setting is not inherited notification consent.
        if(!thread||thread->guild_id!=i.guild_id||!(thread->setting.fields&notification_flags))return B::none;
        if(thread->setting.flags&2u)return B::low_importance;
        if(thread->setting.flags&(4u|8u))return B::none;
        if(!i.parent_id||scope_muted)return B::none;
    }else if(muted)return B::none;
    if(!known)return B::none;
    L level=!is_thread&&channel?channel->setting.level:L::inherit;
    if(level==L::inherit&&parent)level=parent->setting.level;
    if(level==L::inherit&&category)level=category->setting.level;
    if(level==L::inherit&&guild)level=guild->setting.level;
    if(level==L::inherit&&i.guild_default_known)level=i.guild_default;
    return level==L::all?B::low_importance:B::none;
}
} // namespace maicord
