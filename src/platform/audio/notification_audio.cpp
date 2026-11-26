#include "audio_support.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/win32_process.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/sys/wasapi.hpp"
#include "notification_audio_system.hpp"
#include "wasapi_endpoint_watch.hpp"

namespace maicord {
namespace {
using audio_detail::add;
using audio_detail::fail;
}

namespace {
struct Runtime {
    SRWLOCK lock{};NotificationAudioConfig config{};
    HANDLE thread{},command{},stop{},render{};
    NotificationAudioRequest requests[kNotificationAudioQueueCapacity]{};
    NotificationAudioMixer mixer{};
    NotificationAudioStatus status{},last_notified{};
    u32 head{},count{},reserved{};
    bool stopping{},wake_pending{};
    // Set under the lock with each failed request and at the worker's end; the status read clears it in its hold.
    volatile LONG attention{};
};
static_assert(sizeof(Runtime)+2*sizeof(PinnedEndpointNotify)<=16*1024,"notification audio metadata remains bounded");
struct Engine {
    IMMDeviceEnumerator* enumerator{};PinnedEndpointNotify* callback{};
    IAudioClient* client{};IAudioRenderClient* render{};u32 frames{};bool started{};
};
} // namespace

#include "notification_audio_shared.inc"

namespace {
HRESULT close_client(Engine& e) noexcept {
    HRESULT h=S_OK;
    if(e.client){if(e.started)h=e.client->Stop();const HRESULT reset=e.client->Reset();if(SUCCEEDED(h))h=reset;}
    e.started=false;e.frames=0;com_release(e.render);com_release(e.client);
    return h;
}
void close_stream(Runtime& r,Engine& e) noexcept {
    const u64 closed_epoch=r.mixer.epoch;
    const HRESULT h=close_client(e);
    if(FAILED(h)){AcquireSRWLockExclusive(&r.lock);
        if(notification_audio_record_stream_failure(&r.status,closed_epoch,static_cast<u32>(h)))notify_locked(r);
        ReleaseSRWLockExclusive(&r.lock);}
}
void close_engine(Runtime& r,Engine& e) noexcept {
    pinned_endpoint_close(e.enumerator,&e.callback);close_stream(r,e);com_release(e.enumerator);
}
// The default-role notification is advisory. Revalidate the actual render
// endpoint on the worker before disturbing an otherwise unchanged stream.
inline bool default_endpoint_changed(Engine& e) noexcept {return pinned_endpoint_default_changed(e.enumerator,e.callback);}
HRESULT open_engine(Runtime& r,Engine& e,u32 rate) noexcept {
    HRESULT h=S_OK;
    if(!e.enumerator){
        AcquireSRWLockExclusive(&r.lock);add(r.status.device_open_attempts);ReleaseSRWLockExclusive(&r.lock);
        h=notification_audio_system::create_enumerator(&e.enumerator);
        if(FAILED(h)){close_engine(r,e);return h;}
    }
    IMMDevice* device=nullptr;LPWSTR id=nullptr;
    AcquireSRWLockExclusive(&r.lock);add(r.status.stream_open_attempts);ReleaseSRWLockExclusive(&r.lock);
    h=e.enumerator->GetDefaultAudioEndpoint(eRender,eConsole,&device);
    if(SUCCEEDED(h))h=device->GetId(&id);
    if(SUCCEEDED(h))h=pinned_endpoint_refresh(e.enumerator,&e.callback,r.command,&id);
    CoTaskMemFree(id);
    if(SUCCEEDED(h))h=device->Activate(__uuidof(IAudioClient),CLSCTX_INPROC_SERVER,nullptr,reinterpret_cast<void**>(&e.client));
    const WAVEFORMATEX format{WAVE_FORMAT_PCM,2,rate,rate*4,4,16,0};
    if(SUCCEEDED(h))h=e.client->Initialize(AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_EVENTCALLBACK|AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        0,0,&format,nullptr);
    // Required even if a later service/buffer-size query fails during opening.
    if(SUCCEEDED(h))h=e.client->SetEventHandle(r.render);
    if(SUCCEEDED(h))h=e.client->GetBufferSize(&e.frames);
    if(SUCCEEDED(h)&&!e.frames)h=E_UNEXPECTED;
    if(SUCCEEDED(h))h=e.client->GetService(__uuidof(IAudioRenderClient),reinterpret_cast<void**>(&e.render));
    com_release(device);if(FAILED(h))close_stream(r,e);return h;
}
void failed_audio(Runtime& r,Engine (&engines)[2],NotificationAudioError error,HRESULT native) noexcept {
    for(auto& e:engines)close_stream(r,e);
    fail_queue(r,error,static_cast<u32>(native));
}
HRESULT render_audio(Runtime& r,Engine& e,u32 rate) noexcept {
    u32 padding{};HRESULT h=e.client->GetCurrentPadding(&padding);
    if(FAILED(h))return h;if(padding>e.frames)return E_UNEXPECTED;
    retire_played(r,padding,rate);
    const u32 frames=minimum(e.frames-padding,notification_audio_mixer_needed_rate(r.mixer,rate));
    if(!frames)return S_OK;
    BYTE* target=nullptr;h=e.render->GetBuffer(frames,&target);if(FAILED(h))return h;
    const u64 epoch=r.mixer.epoch;bool nonzero=false,canceled=false;u32 offset=0;
    while(offset<frames){
        if(!current(r,epoch)){canceled=true;break;}
        const u32 n=minimum(kNotificationAudioMixChunkFrames,frames-offset);
        nonzero=notification_audio_mixer_render_rate(&r.mixer,{reinterpret_cast<i16*>(target)+offset*2,n*2},rate)||nonzero;
        offset+=n;
    }
    if(!current(r,epoch))canceled=true;
    h=e.render->ReleaseBuffer(frames,(canceled||!nonzero)?AUDCLNT_BUFFERFLAGS_SILENT:0);
    if(SUCCEEDED(h)&&!canceled&&!e.started){h=e.client->Start();if(SUCCEEDED(h))e.started=true;}
    return h;
}
DWORD WINAPI worker_main(void* pointer) noexcept {
    auto& r=*static_cast<Runtime*>(pointer);Engine engines[2]{};
    static constexpr u32 rates[]{kNotificationAudioRate,kNotificationAudioAlternateRate};
    const HRESULT apartment=notification_audio_system::enter_apartment();
    if(FAILED(apartment))failed_audio(r,engines,NotificationAudioError::device,apartment);
    else {
        for(;;){
            AcquireSRWLockShared(&r.lock);const bool stopping=r.stopping;const u64 desired=r.status.desired_epoch;ReleaseSRWLockShared(&r.lock);
            if(stopping)break;
            if(r.mixer.epoch!=desired){
                const u32 old=r.mixer.count;for(auto& e:engines)close_stream(r,e);notification_audio_mixer_reset(&r.mixer,desired);
                AcquireSRWLockExclusive(&r.lock);r.reserved-=old;add(r.status.canceled,old);
                r.status.observed_epoch=desired;r.status.stream_open=false;ReleaseSRWLockExclusive(&r.lock);
            }
            for(u32 index=0;index<2;++index){auto& engine=engines[index];const u32 rate=rates[index];
                const LONG device_change=engine.callback&&ReadAcquire(&engine.callback->dirty)?InterlockedExchange(&engine.callback->dirty,0):0;
                if(device_change&&engine.client&&((device_change&2)||default_endpoint_changed(engine))){
                    u32 padding{};if(SUCCEEDED(engine.client->GetCurrentPadding(&padding)))retire_played(r,padding,rate);
                    notification_audio_mixer_rewind_rate(&r.mixer,rate);close_stream(r,engine);
                    AcquireSRWLockExclusive(&r.lock);add(r.status.switches);r.status.stream_open=false;ReleaseSRWLockExclusive(&r.lock);
                }
            }
            admit_requests(r);
            AcquireSRWLockShared(&r.lock);const bool epoch_changed=r.status.desired_epoch!=r.mixer.epoch||r.stopping;ReleaseSRWLockShared(&r.lock);
            if(epoch_changed){publish(r);continue;}
            for(u32 index=0;index<2;++index){auto& engine=engines[index];const u32 rate=rates[index];
                if(notification_audio_mixer_voices_rate(r.mixer,rate)&&!engine.client){
                    const HRESULT opened=open_engine(r,engine,rate);
                    if(FAILED(opened))failed_audio(r,engines,NotificationAudioError::device,opened);
                }
                if(engine.client){
                    const HRESULT rendered=render_audio(r,engine,rate);
                    if(FAILED(rendered))failed_audio(r,engines,NotificationAudioError::stream,rendered);
                    else if(!notification_audio_mixer_voices_rate(r.mixer,rate))close_stream(r,engine);
                }
            }
            const bool stream_open=engines[0].client||engines[1].client;
            AcquireSRWLockExclusive(&r.lock);r.status.stream_open=stream_open;ReleaseSRWLockExclusive(&r.lock);
            publish(r);
            HANDLE handles[]{r.stop,r.command,r.render};
            const u32 handle_count=(engines[0].client&&engines[0].started)||(engines[1].client&&engines[1].started)?3u:2u;
            const DWORD waited=notification_audio_system::wait(handle_count,handles);
            if(waited==WAIT_OBJECT_0)break;
            if(waited==WAIT_FAILED){failed_audio(r,engines,NotificationAudioError::wait,HRESULT_FROM_WIN32(thread_last_error()));break;}
        }
        for(auto& e:engines)close_engine(r,e);
        notification_audio_system::leave_apartment();
    }
    finish_worker(r);return 0;
}
void free_runtime(Runtime* r) noexcept {
    if(r->thread)CloseHandle(r->thread);if(r->command)CloseHandle(r->command);if(r->stop)CloseHandle(r->stop);if(r->render)CloseHandle(r->render);pages_release(r);
}
inline NotificationAudioResult launch(NotificationAudio& owner) noexcept {
    auto* r=commit_pages<Runtime>();
    if(!r)return fail(NotificationAudioError::memory,thread_last_error());
    // VirtualAlloc memory is zeroed; every queue and voice slot is written in full on insertion.
    r->config=owner.config;r->status.desired_epoch=owner.epoch;r->status.enabled=owner.enabled;
    r->command=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!r->command){const u32 error=thread_last_error();free_runtime(r);return fail(NotificationAudioError::event,error);}
    r->stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!r->stop){const u32 error=thread_last_error();free_runtime(r);return fail(NotificationAudioError::event,error);}
    r->render=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!r->render){const u32 error=thread_last_error();free_runtime(r);return fail(NotificationAudioError::event,error);}
    r->thread=CreateThread(nullptr,128*1024,worker_main,r,STACK_SIZE_PARAM_IS_A_RESERVATION,nullptr);
    if(!r->thread){const u32 error=thread_last_error();free_runtime(r);return fail(NotificationAudioError::thread,error);}
    owner.runtime=r;return {};
}
}
NotificationAudioResult notification_audio_submit(NotificationAudio* owner,const NotificationAudioRequest& request) noexcept {
    auto result=submit_check(*owner,request);
    if(result.ok()&&!owner->runtime)result=launch(*owner);
    return result.ok()?enqueue(*static_cast<Runtime*>(owner->runtime),request):result;
}
NotificationAudioResult notification_audio_release(NotificationAudio* owner,u32 timeout) noexcept {
    auto* r=static_cast<Runtime*>(owner->runtime);if(!r){reset_value(owner);return {};}
    AcquireSRWLockExclusive(&r->lock);r->stopping=true;r->status.enabled=false;owner->enabled=false;
    const bool signaled=SetEvent(r->stop)!=0;const u32 signal_error=signaled?0:thread_last_error();ReleaseSRWLockExclusive(&r->lock);
    if(!signaled)return fail(NotificationAudioError::event,signal_error);
    const DWORD wait=WaitForSingleObject(r->thread,timeout);
    if(wait!=WAIT_OBJECT_0)return fail(wait==WAIT_TIMEOUT?NotificationAudioError::join_pending:NotificationAudioError::wait,
        wait==WAIT_TIMEOUT?WAIT_TIMEOUT:thread_last_error());
    free_runtime(r);reset_value(owner);return {};
}
} // namespace maicord
