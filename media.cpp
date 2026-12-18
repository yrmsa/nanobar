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
            GlobalSystemMediaTransportControlsSession mediaSession{nullptr};
            GlobalSystemMediaTransportControlsSession fallbackSession{nullptr};

            // Prefer the session that is currently playing. If nothing is
            // playing, keep the first session with usable metadata so the
            // paused track and its controls remain visible.
            for (uint32_t i = 0; i < sessions.Size(); ++i) {
                auto session = sessions.GetAt(i);
                auto props = session.TryGetMediaPropertiesAsync().get();
                if (props.Title().empty()) continue;

                if (!fallbackSession) fallbackSession = session;
                auto playback = session.GetPlaybackInfo();
                if (playback.PlaybackStatus() ==
                    GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {
                    mediaSession = session;
                    break;
                }
            }

            if (!mediaSession) mediaSession = fallbackSession;

            if (mediaSession) {
                int act = g_pendingMediaAction.exchange(-1);
                if (act == 0) mediaSession.TrySkipPreviousAsync().get();
                else if (act == 1) mediaSession.TryTogglePlayPauseAsync().get();
                else if (act == 2) mediaSession.TrySkipNextAsync().get();

                auto props = mediaSession.TryGetMediaPropertiesAsync().get();
                auto playback = mediaSession.GetPlaybackInfo();

                std::wstring title = props.Title().c_str();
                std::wstring artist = props.Artist().c_str();
                std::wstring full = title;
                if (!artist.empty()) full += L" \u2013 " + artist;

                std::lock_guard<std::mutex> lock(g_stateMutex);
                g_state.hasMedia = !title.empty();
                g_state.isPlaying = (playback.PlaybackStatus() ==
                    GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing);
                g_state.trackText = full;
            } else {
                std::lock_guard<std::mutex> lock(g_stateMutex);
                g_state.hasMedia = false;
                g_state.trackText.clear();
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(g_stateMutex);
            g_state.hasMedia = false;
            g_state.trackText.clear();
        }
        Sleep(400);
    }
}

void StartMediaThread() {
    std::thread(MediaWorker).detach();
}
