#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <string>
#include <cstdio>
#include <cctype>
#include "../../project/utilities/media/protocol.hpp"

using namespace winrt;
using namespace Windows::Media::Control;
using namespace Windows::Graphics::Imaging;
using namespace Windows::Storage::Streams;

template<class T> auto bounded(T const& op) {
    const auto start = GetTickCount64();
    while (op.Status() == Windows::Foundation::AsyncStatus::Started) {
        if (GetTickCount64() - start > 1500) { op.Cancel(); throw hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT)); }
        Sleep(10);
    }
    return op.GetResults();
}
template<size_t N> void utf8(char (&out)[N], hstring const& value) {
    auto s = to_string(value);
    auto count = std::min(s.size(), N - 1);
    // Do not split a UTF-8 code point at the buffer boundary.
    if (count < s.size()) while (count && (static_cast<unsigned char>(s[count]) & 0xc0) == 0x80) --count;
    memcpy(out, s.data(), count); out[count] = 0;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    const DWORD pid = wcstoul(argv[2], nullptr, 10);
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, pid);
    HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, argv[1]);
    const std::wstring mutex_name = std::wstring(argv[1]) + L"-mutex";
    HANDLE mutex = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, mutex_name.c_str());
    if (!parent || !mapping || !mutex) return 3;
    auto shared = static_cast<media::shared_state*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(media::shared_state)));
    if (!shared) return 4;
    try {
        init_apartment(apartment_type::multi_threaded);
        GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
        GlobalSystemMediaTransportControlsSession selected{nullptr};
        media::snapshot current{};
        std::wstring track_key;
        std::uint64_t identity{}, art_revision{};
        std::uint64_t last_art_try{};
        unsigned art_attempts{};
        while (WaitForSingleObject(parent, 0) == WAIT_TIMEOUT) {
            media::command pending{};
            std::uint64_t command_identity{};
            std::string preferred;
            const auto lock = WaitForSingleObject(mutex, 100);
            if (lock != WAIT_OBJECT_0 && lock != WAIT_ABANDONED) continue;
            const bool exit = shared->version != media::protocol_version || GetTickCount64() - shared->heartbeat > 5000;
            pending = shared->pending; command_identity = shared->command_identity;
            preferred=shared->preferred_source;
            shared->pending = media::command::none;
            ReleaseMutex(mutex);
            if (exit) break;
            try {
                if (!manager) manager = bounded(GlobalSystemMediaTransportControlsSessionManager::RequestAsync());
                auto session = manager.GetCurrentSession();
                if (!preferred.empty()) session=nullptr;
                if (!session) {
                    for (auto const& candidate : manager.GetSessions()) {
                        auto source=to_string(candidate.SourceAppUserModelId());
                        std::transform(source.begin(),source.end(),source.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
                        const bool match=preferred.empty() || (preferred=="browser"
                            ? source.find("chrome")!=std::string::npos || source.find("msedge")!=std::string::npos || source.find("firefox")!=std::string::npos || source.find("brave")!=std::string::npos || source.find("opera")!=std::string::npos
                            : source.find(preferred)!=std::string::npos);
                        if(!match)continue;
                        if (!session) session = candidate;
                        if (candidate.GetPlaybackInfo().PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {session = candidate; break;}
                    }
                }
                if (session != selected) { selected = session; ++identity; track_key.clear(); current = {}; }
                if (!session) { current = {}; }
                else {
                    auto info = session.GetPlaybackInfo();
                    auto controls = info.Controls();
                    // A click belongs to the displayed session, never to a newly selected one.
                    if (command_identity == identity) {
                        if (pending == media::command::previous && controls.IsPreviousEnabled()) bounded(session.TrySkipPreviousAsync());
                        if (pending == media::command::toggle && controls.IsPlayPauseToggleEnabled()) bounded(session.TryTogglePlayPauseAsync());
                        if (pending == media::command::next && controls.IsNextEnabled()) bounded(session.TrySkipNextAsync());
                    }
                    const auto props = bounded(session.TryGetMediaPropertiesAsync());
                    auto key = std::wstring(session.SourceAppUserModelId()) + L"\n" + std::wstring(props.Title()) + L"\n" + std::wstring(props.Artist()) + L"\n" + std::wstring(props.AlbumTitle());
                    if (key != track_key) {
                        track_key = key; current.has_art = false; current.art_revision = ++art_revision;
                        art_attempts=0;last_art_try=0;
                    }
                    if(!current.has_art && art_attempts<3 && GetTickCount64()-last_art_try>1500) {
                        ++art_attempts;last_art_try=GetTickCount64();
                        try {
                            if (auto thumbnail = props.Thumbnail()) {
                                auto stream = bounded(thumbnail.OpenReadAsync());
                                if (stream.Size() && stream.Size() <= 8 * 1024 * 1024) {
                                    auto decoder = bounded(BitmapDecoder::CreateAsync(stream));
                                    if (decoder.PixelWidth() <= 8192 && decoder.PixelHeight() <= 8192) {
                                        BitmapTransform transform;
                                        transform.ScaledWidth(media::cover_size); transform.ScaledHeight(media::cover_size);
                                        auto data = bounded(decoder.GetPixelDataAsync(BitmapPixelFormat::Rgba8, BitmapAlphaMode::Straight, transform, ExifOrientationMode::IgnoreExifOrientation, ColorManagementMode::DoNotColorManage));
                                        auto bytes = data.DetachPixelData();
                                        if (bytes.size() == sizeof(current.cover)) { memcpy(current.cover, bytes.data(), bytes.size()); current.has_art = true;current.art_revision=++art_revision; }
                                    }
                                }
                            }
                        } catch (...) { current.has_art = false; }
                    }
                    utf8(current.title, props.Title()); utf8(current.artist, props.Artist()); utf8(current.source, session.SourceAppUserModelId());
                    info = session.GetPlaybackInfo(); controls = info.Controls();
                    current.available = true; current.identity = identity;
                    current.playing = info.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
                    current.previous = controls.IsPreviousEnabled(); current.toggle = controls.IsPlayPauseToggleEnabled(); current.next = controls.IsNextEnabled();
                    auto timeline = session.GetTimelineProperties();
                    current.duration = std::max(0.0, (timeline.EndTime() - timeline.StartTime()).count() / 1.e7);
                    current.position = std::clamp((timeline.Position() - timeline.StartTime()).count() / 1.e7, 0.0, current.duration);
                }
            } catch (...) { const auto error=to_hresult();current = {};current.error=error; selected = nullptr; manager = nullptr; track_key.clear(); }
            current.updated = GetTickCount64();
            const auto publish = WaitForSingleObject(mutex, 100);
            if (publish == WAIT_OBJECT_0 || publish == WAIT_ABANDONED) { if(preferred==shared->preferred_source)shared->track = current; ReleaseMutex(mutex); }
            Sleep(150);
        }
    } catch (...) {}
    UnmapViewOfFile(shared); CloseHandle(mutex); CloseHandle(mapping); CloseHandle(parent);
    return 0;
}
