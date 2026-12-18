#include "state.hpp"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <thread>
#include <atomic>

using namespace winrt;
using namespace Windows::Media::Control;

static std::atomic<int> g_pendingMediaAction{-1};

void MediaAction(int action) {
    g_pendingMediaAction.store(action);
}

static void MediaWorker() {
    init_apartment(apartment_type::multi_threaded);
    auto manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();

    while (true) {
        try {
            auto sessions = manager.GetSessions();
            GlobalSystemMediaTransportControlsSession spotifySession{nullptr};

            for (uint32_t i = 0; i < sessions.Size(); ++i) {
                auto s = sessions.GetAt(i);
                std::wstring id = s.SourceAppUserModelId().c_str();
                if (id.find(L"Spotify") != std::wstring::npos || id.find(L"spotify") != std::wstring::npos) {
                    spotifySession = s;
                    break;
                }
            }

            if (spotifySession) {
                int act = g_pendingMediaAction.exchange(-1);
                if (act == 0) spotifySession.TrySkipPreviousAsync().get();
                else if (act == 1) spotifySession.TryTogglePlayPauseAsync().get();
                else if (act == 2) spotifySession.TrySkipNextAsync().get();

                auto props = spotifySession.TryGetMediaPropertiesAsync().get();
                auto playback = spotifySession.GetPlaybackInfo();

                std::wstring title = props.Title().c_str();
                std::wstring artist = props.Artist().c_str();
                std::wstring full = title;
                if (!artist.empty()) full += L" \u2013 " + artist;

                std::lock_guard<std::mutex> lock(g_stateMutex);
                g_state.hasSpotify = !title.empty();
                g_state.isPlaying = (playback.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing);
                g_state.trackText = full;
            } else {
                std::lock_guard<std::mutex> lock(g_stateMutex);
                g_state.hasSpotify = false;
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(g_stateMutex);
            g_state.hasSpotify = false;
        }
        Sleep(400);
    }
}

void StartMediaThread() {
    std::thread(MediaWorker).detach();
}
