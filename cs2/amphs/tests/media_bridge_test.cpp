#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Playback.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <atomic>
#include <iostream>
#include <string>
#include <utilities/media/media.cpp>

static void require(bool ok,const char* message) {if(!ok){media::shutdown();std::cerr<<message<<'\n';std::exit(1);}}
int main() {
    using namespace winrt;
    using namespace Windows::Media;
    init_apartment(apartment_type::multi_threaded);
    Windows::Media::Playback::MediaPlayer player;
    // Activate a real playback session with a silent, muted PCM fixture.
    std::vector<std::uint8_t> wav(44+16000,0);
    auto word=[&](int at,std::uint32_t value,int n){for(int i=0;i<n;++i)wav[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
    memcpy(wav.data(),"RIFF",4);word(4,wav.size()-8,4);memcpy(wav.data()+8,"WAVEfmt ",8);
    word(16,16,4);word(20,1,2);word(22,1,2);word(24,8000,4);word(28,16000,4);word(32,2,2);word(34,16,2);
    memcpy(wav.data()+36,"data",4);word(40,16000,4);
    Windows::Storage::Streams::InMemoryRandomAccessStream audio;
    Windows::Storage::Streams::DataWriter audio_writer(audio);audio_writer.WriteBytes(wav);audio_writer.StoreAsync().get();audio_writer.DetachStream();audio.Seek(0);
    player.Volume(0);player.Source(Windows::Media::Core::MediaSource::CreateFromStream(audio,L"audio/wav"));
    player.Play();Sleep(300);player.Pause();
    player.CommandManager().IsEnabled(false);
    auto controls=player.SystemMediaTransportControls();
    controls.IsEnabled(true);controls.IsPlayEnabled(true);controls.IsPauseEnabled(true);
    controls.IsNextEnabled(true);controls.IsPreviousEnabled(true);
    std::atomic<int> play{},pause{},next{},previous{};
    auto token=controls.ButtonPressed([&](auto const&,auto const& args){
        switch(args.Button()) {
            case SystemMediaTransportControlsButton::Play: ++play;controls.PlaybackStatus(MediaPlaybackStatus::Playing);break;
            case SystemMediaTransportControlsButton::Pause: ++pause;controls.PlaybackStatus(MediaPlaybackStatus::Paused);break;
            case SystemMediaTransportControlsButton::Next: ++next;break;
            case SystemMediaTransportControlsButton::Previous: ++previous;break;
            default:break;
        }
    });
    auto updater=controls.DisplayUpdater();updater.Type(MediaPlaybackType::Music);
    updater.MusicProperties().Title(L"Amphs media test");updater.MusicProperties().Artist(L"Fixture artist");
    updater.MusicProperties().AlbumTitle(L"Fixture album");
    // A small real BMP tests decode, transport and artwork publication.
    unsigned char bmp[70]{'B','M',70,0,0,0,0,0,0,0,54,0,0,0,40,0,0,0,2,0,0,0,2,0,0,0,1,0,24};
    for(int i=54;i<70;++i)bmp[i]=i%3==0?220:65;
    Windows::Storage::Streams::InMemoryRandomAccessStream stream;
    Windows::Storage::Streams::DataWriter writer(stream);
    writer.WriteBytes(bmp);writer.StoreAsync().get();writer.DetachStream();stream.Seek(0);
    updater.Thumbnail(Windows::Storage::Streams::RandomAccessStreamReference::CreateFromStream(stream));
    updater.Update();controls.PlaybackStatus(MediaPlaybackStatus::Paused);
    SystemMediaTransportControlsTimelineProperties timeline;
    timeline.StartTime(std::chrono::seconds(0));timeline.EndTime(std::chrono::seconds(180));
    timeline.Position(std::chrono::seconds(45));controls.UpdateTimelineProperties(timeline);
    auto until=[&](auto condition) {
        const auto start=GetTickCount64();
        while(GetTickCount64()-start<8000) {auto const& state=media::poll(true,"media_bridge_test.exe");if(condition(state))return true;Sleep(30);}
        auto const& last=media::poll(true,"media_bridge_test.exe"); DWORD code=0;if(media::process)GetExitCodeProcess(media::process,&code);std::cerr<<"process="<<media::process<<" exit="<<code<<" shared="<<(media::shared?media::shared->track.title:"none")<<" pref="<<(media::shared?media::shared->preferred_source:"none")<<" updated="<<(media::shared?media::shared->track.updated:0)<<" now="<<GetTickCount64()<<" ";std::cerr<<"last available="<<last.available<<" title="<<last.title<<" error="<<std::hex<<last.error<<std::dec<<'\n';return false;
    };
    require(until([](auto const& s){return s.available&&std::string(s.title)=="Amphs media test";}),"Synthetic Windows media session was not discovered");
    auto state=media::poll(true,"media_bridge_test.exe");
    require(std::string(state.artist)=="Fixture artist"&&state.has_art&&state.duration==180,"Metadata, decoded cover and timeline must cross the real process bridge");
    media::send(media::command::toggle,state.identity);
    require(until([&](auto const& s){return play>0&&s.playing;}),"Play command must reach the selected session");
    media::send(media::command::toggle,media::poll(true,"media_bridge_test.exe").identity);
    require(until([&](auto const& s){return pause>0&&!s.playing;}),"Pause command must reach the selected session");
    media::send(media::command::next,media::poll(true,"media_bridge_test.exe").identity);
    require(until([&](auto const&){return next>0;}),"Next command");
    media::send(media::command::previous,media::poll(true,"media_bridge_test.exe").identity);
    require(until([&](auto const&){return previous>0;}),"Previous command");
    const auto count=next.load();
    media::send(media::command::next,media::poll(true,"media_bridge_test.exe").identity+100);
    for(int i=0;i<20;++i){media::poll(true,"media_bridge_test.exe");Sleep(30);}
    require(next==count,"Stale session click must not control another session");
    require(!media::poll(false).available,"Disable clears cached media");
    require(until([](auto const& s){return s.available;}),"Bridge restarts after toggling off/on");
    // Only terminate the helper created by this test; user media applications stay running.
    require(media::process && TerminateProcess(media::process,23),"Simulate isolated helper failure");
    for(int i=0;i<20;++i){media::poll(true,"media_bridge_test.exe");Sleep(30);}
    require(until([](auto const& s){return s.available && std::string(s.title)=="Amphs media test";}),"Helper failure must recover without restarting the HUD");
    require(WaitForSingleObject(media::mutex,100)==WAIT_OBJECT_0,"Lock fixture state");
    media::shared->track.updated=GetTickCount64()-7000;
    ReleaseMutex(media::mutex);
    require(!media::poll(true,"media_bridge_test.exe").available && !media::process,"Stale helper must be stopped without a render-thread RPC wait");
    require(until([](auto const& s){return s.available;}),"Watchdog recovery");
    controls.ButtonPressed(token);controls.IsEnabled(false);player.Close();
    require(until([](auto const& s){return !s.available || std::string(s.title)!="Amphs media test";}),"Closed session must clear old title/cover");
    media::shutdown();
    std::cout<<"PASS: real Windows session, title/artist/cover/timeline, play/pause/next/previous, stale clicks, disable/restart, helper crash/watchdog recovery and session close\n";
}
