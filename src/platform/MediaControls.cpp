#include "MediaControls.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <cmath>

#undef emit
#undef slots
#undef signals
#include <systemmediatransportcontrolsinterop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Storage.Streams.h>

using namespace winrt;
using namespace winrt::Windows::Media;
using namespace winrt::Windows::Storage::Streams;
using winrt::Windows::Foundation::TimeSpan;

struct MediaControls::Private {
    MediaControls* owner = nullptr; // null once closed; GUI thread only
    SystemMediaTransportControls smtc{nullptr};
    event_token button{}, seek{};
    State state;
    QByteArray picture;
    bool labels = false; // title and picture need sending
    double sentPosition = -1;
    QElapsedTimer sent;

    static TimeSpan span(double seconds) {
        return std::chrono::duration_cast<TimeSpan>(std::chrono::duration<double>(std::isfinite(seconds) ? std::max(0.0, seconds) : 0));
    }

    void sendLabels() {
        labels = false;
        auto u = smtc.DisplayUpdater();
        u.ClearAll();
        if (state.media) {
            u.Type(state.video ? MediaPlaybackType::Video : MediaPlaybackType::Music);
            const hstring title(state.title.toStdWString()), subtitle(state.subtitle.toStdWString());
            if (state.video) {
                u.VideoProperties().Title(title);
                u.VideoProperties().Subtitle(subtitle);
            } else {
                u.MusicProperties().Title(title);
                u.MusicProperties().Artist(subtitle);
            }
            if (!picture.isEmpty()) {
                InMemoryRandomAccessStream stream;
                DataWriter writer(stream);
                const auto* p = reinterpret_cast<const uint8_t*>(picture.constData());
                writer.WriteBytes({p, p + picture.size()});
                writer.StoreAsync().get(); // memory only: done at once
                writer.DetachStream();
                stream.Seek(0);
                u.Thumbnail(RandomAccessStreamReference::CreateFromStream(stream));
            }
        }
        u.Update();
    }

    void sendTimeline() {
        SystemMediaTransportControlsTimelineProperties t;
        if (state.media && state.duration > 0) {
            t.StartTime(span(0));
            t.MinSeekTime(span(0));
            t.EndTime(span(state.duration));
            t.MaxSeekTime(span(state.duration));
            t.Position(span(std::min(state.position, state.duration)));
        }
        smtc.UpdateTimelineProperties(t);
        sentPosition = state.position;
        sent.start();
    }
};

MediaControls::MediaControls() : d(std::make_shared<Private>()) { d->owner = this; }

MediaControls::~MediaControls() {
    d->owner = nullptr;
    if (d->smtc) {
        try {
            d->smtc.ButtonPressed(d->button);
            d->smtc.PlaybackPositionChangeRequested(d->seek);
            d->smtc.DisplayUpdater().ClearAll();
            d->smtc.IsEnabled(false);
        } catch (const hresult_error&) {}
    }
}

bool MediaControls::attach(HWND window) try {
    const auto interop = get_activation_factory<SystemMediaTransportControls, ISystemMediaTransportControlsInterop>();
    check_hresult(interop->GetForWindow(window, guid_of<SystemMediaTransportControls>(), put_abi(d->smtc)));
    // Windows calls from its own threads.
    std::weak_ptr<Private> weak = d;
    const auto later = [weak](auto f) {
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(app, [weak, f] {
                if (const auto p = weak.lock(); p && p->owner)
                    f(*p->owner);
            }, Qt::QueuedConnection);
    };
    d->button = d->smtc.ButtonPressed([later](auto&&, const SystemMediaTransportControlsButtonPressedEventArgs& e) {
        Command c;
        switch (e.Button()) {
        case SystemMediaTransportControlsButton::Play: c = Command::Play; break;
        case SystemMediaTransportControlsButton::Pause: c = Command::Pause; break;
        case SystemMediaTransportControlsButton::Next: c = Command::Next; break;
        case SystemMediaTransportControlsButton::Previous: c = Command::Previous; break;
        case SystemMediaTransportControlsButton::Stop: c = Command::Stop; break;
        default: return;
        }
        later([c](MediaControls& m) { if (m.onCommand) m.onCommand(c); });
    });
    d->seek = d->smtc.PlaybackPositionChangeRequested([later](auto&&, const PlaybackPositionChangeRequestedEventArgs& e) {
        const double to = std::chrono::duration<double>(e.RequestedPlaybackPosition()).count();
        later([to](MediaControls& m) { if (m.onSeek) m.onSeek(to); });
    });
    d->smtc.IsEnabled(false);
    return true;
} catch (const hresult_error&) {
    d->smtc = nullptr;
    return false;
}

void MediaControls::update(const State& s) {
    if (!d->smtc)
        return;
    const State old = std::exchange(d->state, s);
    try {
        if (s.media != old.media) {
            d->smtc.IsEnabled(s.media);
            d->smtc.IsPlayEnabled(s.media);
            d->smtc.IsPauseEnabled(s.media);
            d->smtc.IsStopEnabled(s.media);
        }
        if (s.hasNext != old.hasNext)
            d->smtc.IsNextEnabled(s.hasNext);
        if (s.hasPrevious != old.hasPrevious)
            d->smtc.IsPreviousEnabled(s.hasPrevious);
        if (s.media != old.media || s.playing != old.playing)
            d->smtc.PlaybackStatus(!s.media    ? MediaPlaybackStatus::Closed
                                   : s.playing ? MediaPlaybackStatus::Playing
                                               : MediaPlaybackStatus::Paused);
        if (s.speed != old.speed && s.speed > 0)
            d->smtc.PlaybackRate(s.speed);
        if (d->labels || s.media != old.media || s.title != old.title || s.subtitle != old.subtitle || s.video != old.video)
            d->sendLabels();
        // Windows moves its own clock on; correct it on jumps and every five seconds.
        const double expected = d->sentPosition + (old.playing && d->sent.isValid() ? d->sent.elapsed() / 1000.0 * old.speed : 0);
        if (!d->sent.isValid() || s.media != old.media || s.playing != old.playing || s.speed != old.speed || s.duration != old.duration ||
            std::abs(s.position - expected) > 1.5 || (s.playing && d->sent.elapsed() > 5000))
            d->sendTimeline();
    } catch (const hresult_error&) {} // the media service restarted; the next change tries again
}

void MediaControls::setPicture(const QByteArray& jpeg) {
    if (jpeg == d->picture)
        return;
    d->picture = jpeg;
    d->labels = true;
    if (d->smtc && d->state.media)
        update(State(d->state));
}
