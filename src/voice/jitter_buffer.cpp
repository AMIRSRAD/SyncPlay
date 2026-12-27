#include "jitter_buffer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <opus/opus.h>

namespace {
constexpr int kMaxPackets = 100;       // 2 s; more is never played anyway
constexpr int kMaxOpusBytes = 1275;    // one Opus frame, by the standard
constexpr int kConcealOpus = 5;        // frames made up before giving silence
constexpr int kConcealPcm = 2;
constexpr double kHurry = 120.0;       // this far over the target, skip instead of shortening
constexpr double kSlack = 12.0;
constexpr int kOverlap = 240;          // 5 ms cross-fade
constexpr int kMinLag = 120, kMaxLag = 720; // pitch periods of 2.5-15 ms
}

void JitterBuffer::DecoderFree::operator()(OpusDecoder* d) const { opus_decoder_destroy(d); }

JitterBuffer::JitterBuffer(Codec codec) : m_codec(codec), m_history(kFrame * 2, 0.0f) {
    if (codec == Codec::Opus) {
        int error = 0;
        m_decoder.reset(opus_decoder_create(48000, 1, &error));
    }
    m_histogram[0] = 1.0f;
    m_pcm.reserve(kFrame * 4);
}

JitterBuffer::~JitterBuffer() = default;

double JitterBuffer::bufferedMs() const {
    return static_cast<double>(m_packets.size()) * kFrameMs + static_cast<double>(m_pcm.size() - m_pcmAt) / 48.0;
}

void JitterBuffer::push(uint16_t seq, const uint8_t* data, size_t size, double now) {
    if (!data || size == 0 || size > kMaxOpusBytes || m_codec != Codec::Opus)
        return;
    // Only what our own encoder makes: a single 20 ms frame. Anything else is junk or hostile.
    if (size > 2 && opus_packet_get_nb_samples(data, static_cast<opus_int32>(size), 48000) != kFrame)
        return;
    int64_t ext;
    if (m_highest < 0) {
        ext = 65536 + int64_t{seq};
    } else {
        const int diff = static_cast<int16_t>(static_cast<uint16_t>(seq - static_cast<uint16_t>(m_highest)));
        if (diff > 500 || diff < -500 || (m_state == State::Idle && diff < -100)) {
            // Their app started counting anew.
            m_packets.clear();
            m_state = State::Idle;
            m_next = m_burstEnd = -1;
            ext = 65536 + int64_t{seq};
            m_highest = ext;
        } else {
            ext = m_highest + diff;
        }
    }
    insert(ext, data, size, now);
}

void JitterBuffer::pushPcm(const uint8_t* data, size_t bytes, double now) {
    if (!data || m_codec != Codec::Pcm)
        return;
    bytes &= ~size_t{1}; // whole samples; an odd byte would turn the rest into noise
    constexpr size_t kBlock = kFrame * sizeof(int16_t), kMax = kBlock * 50;
    if (bytes > kMax) {
        data += bytes - kMax;
        bytes = kMax;
    }
    if (now - m_lastArrival > 200.0)
        m_pcmPart.clear(); // the tail of an earlier sentence
    m_pcmPart.insert(m_pcmPart.end(), data, data + bytes);
    size_t at = 0;
    for (; m_pcmPart.size() - at >= kBlock; at += kBlock)
        insert(m_pcmSeq++, m_pcmPart.data() + at, kBlock, now);
    m_pcmPart.erase(m_pcmPart.begin(), m_pcmPart.begin() + static_cast<std::ptrdiff_t>(at));
    m_lastArrival = now;
}

void JitterBuffer::insert(int64_t seq, const uint8_t* data, size_t size, double now) {
    const bool endMark = m_codec == Codec::Opus && size <= 2;
    if (m_state == State::Idle) {
        if (seq < m_next || (endMark && seq >= m_highest)) {
            m_highest = std::max(m_highest, seq);
            if (endMark)
                m_next = std::max(m_next, seq + 1);
            else
                ++m_stats.late;
            return;
        }
        beginBurst(seq, now);
        m_transitCount = m_transitAt = 0;
        m_burstEnd = -1;
        ++m_burst;
    } else if (seq < m_next) {
        if (m_state == State::Playing || m_next - seq > 10) {
            noteArrival(seq, now); // too late to be heard, but it says how late packets get
            ++m_stats.late;
            return;
        }
        m_next = seq; // overtaken before we began
    }

    // The first packet after an end mark starts a new clock: the pause in between was not sent.
    if (m_burstEnd >= 0 && seq > m_burstEnd) {
        m_transitCount = m_transitAt = 0;
        m_burstEnd = -1;
        ++m_burst;
    }
    m_highest = std::max(m_highest, seq);
    if (endMark)
        m_burstEnd = seq;
    else
        noteArrival(seq, now);

    auto it = m_packets.end();
    while (it != m_packets.begin() && std::prev(it)->seq >= seq) {
        --it;
        if (it->seq == seq)
            return; // twice
    }
    m_packets.insert(it, Packet{seq, now, m_burst, std::vector<uint8_t>(data, data + size)});
    if (m_packets.size() > kMaxPackets) {
        m_packets.pop_front();
        m_next = m_packets.front().seq;
        ++m_stats.skipped;
    }
}

void JitterBuffer::beginBurst(int64_t firstSeq, double since) {
    m_state = State::Filling;
    m_next = firstSeq;
    m_fillSince = since;
    m_missing = 0;
    m_fadeIn = true;
    m_delay = -1.0;
}

double JitterBuffer::baseTransit() const {
    double base = 1e18;
    for (int i = 0; i < m_transitCount; ++i)
        base = std::min(base, m_transit[static_cast<size_t>(i)]);
    return base;
}

void JitterBuffer::noteArrival(int64_t seq, double now) {
    const double transit = now - static_cast<double>(seq) * kFrameMs;
    m_transit[static_cast<size_t>(m_transitAt)] = transit;
    m_transitAt = (m_transitAt + 1) % static_cast<int>(m_transit.size());
    m_transitCount = std::min(m_transitCount + 1, static_cast<int>(m_transit.size()));
    // How much later than the quickest recent packet.
    const double lateness = transit - baseTransit();
    const size_t bucket = std::min(m_histogram.size() - 1, static_cast<size_t>(lateness / 10.0));
    for (auto& h : m_histogram)
        h *= 0.99f;
    m_histogram[bucket] += 0.01f;
    float sum = 0.0f;
    size_t b = 0;
    for (; b + 1 < m_histogram.size(); ++b) {
        sum += m_histogram[b];
        if (sum >= 0.95f)
            break;
    }
    m_jitter = static_cast<double>(b + 1) * 10.0 + 20.0;
    aim();
}

void JitterBuffer::aim() {
    m_target = std::clamp(m_jitter + (m_loss > 0.02 ? kFrameMs : 0.0), kMinDelay, kMaxDelay);
}

void JitterBuffer::append(const float* pcm, int n) {
    if (m_pcmAt > 0) {
        m_pcm.erase(m_pcm.begin(), m_pcm.begin() + static_cast<std::ptrdiff_t>(m_pcmAt));
        m_pcmAt = 0;
    }
    const size_t at = m_pcm.size();
    m_pcm.insert(m_pcm.end(), pcm, pcm + n);
    if (m_fadeIn) {
        m_fadeIn = false;
        for (int i = 0; i < std::min(n, kOverlap / 2); ++i)
            m_pcm[at + static_cast<size_t>(i)] *= static_cast<float>(i) / (kOverlap / 2);
    }
    for (size_t i = 0; i < m_blend.size(); ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(m_blend.size());
        m_pcm[at + i] = m_pcm[at + i] * t + m_blend[i] * (1.0f - t);
    }
    m_blend.clear();
}

void JitterBuffer::decode(const std::vector<uint8_t>& data, bool fec) {
    float pcm[kFrame];
    if (m_codec == Codec::Pcm) {
        if (m_missing > 0)
            blendNext();
        for (int i = 0; i < kFrame; ++i) {
            const auto lo = data[static_cast<size_t>(i) * 2], hi = data[static_cast<size_t>(i) * 2 + 1];
            pcm[i] = static_cast<float>(static_cast<int16_t>(lo | (hi << 8))) / 32768.0f;
        }
    } else if (!m_decoder || opus_decode_float(m_decoder.get(), data.data(), static_cast<opus_int32>(data.size()),
                                               pcm, kFrame, fec ? 1 : 0) != kFrame) {
        conceal();
        return;
    } else {
        for (float& x : pcm) // a damaged packet can come out thousands of times too loud
            x = std::clamp(x, -1.0f, 1.0f);
    }
    append(pcm, kFrame);
}

void JitterBuffer::madeUp(float* out) {
    if (m_codec == Codec::Opus) {
        if (!m_decoder || opus_decode_float(m_decoder.get(), nullptr, 0, out, kFrame, 0) != kFrame)
            std::fill(out, out + kFrame, 0.0f);
        return;
    }
    // Repeat the last pitch period, getting quieter.
    std::vector<float> past(m_history);
    past.insert(past.end(), m_pcm.begin() + static_cast<std::ptrdiff_t>(m_pcmAt), m_pcm.end());
    const float* end = past.data() + past.size();
    const int lag = bestLag(end - (kOverlap * 2 + kMaxLag), kMinLag, kMaxLag, kOverlap * 2, nullptr);
    for (int i = 0; i < kFrame; ++i)
        out[i] = end[i % lag - lag] * (1.0f - 0.5f * static_cast<float>(i) / kFrame);
}

void JitterBuffer::blendNext() {
    float pcm[kFrame];
    madeUp(pcm);
    m_blend.assign(pcm, pcm + kOverlap);
}

void JitterBuffer::conceal() {
    float pcm[kFrame];
    madeUp(pcm);
    ++m_stats.concealed;
    if (++m_missing >= (m_codec == Codec::Opus ? kConcealOpus : kConcealPcm)) // the last one ends in silence
        for (int i = 0; i < kFrame; ++i)
            pcm[i] *= 1.0f - static_cast<float>(i + 1) / kFrame;
    append(pcm, kFrame);
}

// Gives at least one more frame in m_pcm, or ends the burst (state Idle).
void JitterBuffer::decodeNext(double now) {
    if (m_packets.empty()) {
        // Late or lost, nobody knows yet: fill in and keep waiting for the same packet.
        if (m_missing >= (m_codec == Codec::Opus ? kConcealOpus : kConcealPcm)) {
            m_state = State::Idle;
            // Such a gap is worth remembering, whatever comes after it. 1.x peers send no
            // end marks, so there it is most likely just a pause.
            if (m_codec == Codec::Opus)
                m_histogram[12] += 0.15f;
            return;
        }
        conceal();
        return;
    }

    const int64_t gap = m_packets.front().seq - m_next;
    if (gap > 0) {
        // The missing ones will not come in time any more. What was already filled in counts.
        const int64_t left = gap - m_missing;
        if (left <= 0 || gap > kConcealOpus) {
            if (left > 0)
                blendNext();
            m_next = m_packets.front().seq;
        } else {
            ++m_next;
            m_loss += 0.02 * (1.0 - m_loss);
            if (left == 1 && m_codec == Codec::Opus && m_packets.front().data.size() > 2) {
                const int missing = m_missing;
                decode(m_packets.front().data, true); // a coarse copy travels in the next packet
                m_missing = missing;
                ++m_stats.recovered;
            } else {
                conceal();
                --m_missing; // accounted for by m_next
            }
            return;
        }
    }

    Packet packet = std::move(m_packets.front());
    m_packets.pop_front();
    m_next = packet.seq + 1;
    if (m_codec == Codec::Opus && packet.data.size() <= 2) {
        // End of the burst. The next one, if already here, begins like any other.
        if (m_packets.empty())
            m_state = State::Idle;
        else
            beginBurst(m_packets.front().seq, m_packets.front().arrival);
        return;
    }

    double wait = bufferedMs() + kFrameMs;
    if (packet.burst == m_burst && m_transitCount > 0) {
        const double ahead = static_cast<double>(m_pcm.size() - m_pcmAt) / 48.0;
        wait = now + ahead - static_cast<double>(packet.seq) * kFrameMs - baseTransit();
        m_delay = m_delay < 0.0 ? wait : m_delay + 0.15 * (wait - m_delay);
    }
    if (wait > m_target + kHurry && m_packets.size() > 2) {
        // A hiccup is over and everything arrives at once. Playing it all would keep the
        // call that far behind for good.
        const uint64_t before = m_stats.skipped;
        skipTo(wait - m_target);
        if (m_stats.skipped != before && !m_packets.empty() && m_packets.front().data.size() > 2) {
            ++m_stats.skipped;
            blendNext();
            packet = std::move(m_packets.front());
            m_packets.pop_front();
            m_next = packet.seq + 1;
            m_delay = -1.0;
        }
    }
    decode(packet.data, false);
    m_missing = 0;
    m_loss *= 0.98;
    ++m_stats.played;
}

// Leaves out whole packets, but never so many that the buffer runs dry.
void JitterBuffer::skipTo(double excessMs) {
    int drop = static_cast<int>(excessMs / kFrameMs);
    while (drop-- > 0 && m_packets.size() > 2 && m_packets[1].data.size() > 2) {
        m_packets.pop_front();
        ++m_stats.skipped;
    }
}

// The shift at which the signal repeats itself best: its pitch period.
int JitterBuffer::bestLag(const float* p, int minLag, int maxLag, int window, float* score) const {
    int best = minLag;
    float bestScore = -2.0f;
    const auto at = [&](int lag) {
        float xy = 0.0f, xx = 1e-9f, yy = 1e-9f;
        for (int i = 0; i < window; i += 2) {
            const float x = p[i], y = p[i + lag];
            xy += x * y; xx += x * x; yy += y * y;
        }
        return xy / std::sqrt(xx * yy);
    };
    for (int lag = minLag; lag <= maxLag; lag += 6)
        if (const float s = at(lag); s > bestScore) { bestScore = s; best = lag; }
    const int centre = best;
    for (int lag = std::max(minLag, centre - 5); lag <= std::min(maxLag, centre + 5); ++lag)
        if (const float s = at(lag); s > bestScore) { bestScore = s; best = lag; }
    if (score)
        *score = bestScore;
    return best;
}

// One pitch period less. False when it would be heard.
bool JitterBuffer::shorten() {
    const size_t have = m_pcm.size() - m_pcmAt;
    if (have < kFrame * 2)
        return false;
    float* p = m_pcm.data() + m_pcmAt;
    float energy = 0.0f;
    for (int i = 0; i < kFrame * 2; ++i)
        energy += p[i] * p[i];
    int lag = kMaxLag;
    if (energy / (kFrame * 2) > 1e-6f) { // quieter than -60 dB: any cut will do
        float score = 0.0f;
        lag = bestLag(p, kMinLag, kMaxLag, kOverlap * 2, &score);
        if (score < 0.6f && ++m_sinceStretch < 12)
            return false;
    }
    m_sinceStretch = 0;
    float head[kOverlap];
    std::copy_n(p, kOverlap, head); // the two ranges may overlap
    for (int i = 0; i < kOverlap; ++i) {
        const float t = static_cast<float>(i) / kOverlap;
        p[i + lag] = head[i] * (1.0f - t) + p[i + lag] * t;
    }
    m_pcmAt += static_cast<size_t>(lag);
    m_delay -= lag / 48.0;
    ++m_stats.shortened;
    return true;
}

// One pitch period twice.
bool JitterBuffer::stretch() {
    const size_t have = m_pcm.size() - m_pcmAt;
    if (have < kFrame)
        return false;
    std::vector<float> two(kFrame * 2, 0.0f);
    std::copy_n(m_pcm.begin() + static_cast<std::ptrdiff_t>(m_pcmAt), std::min(have, two.size()), two.begin());
    float energy = 0.0f;
    for (int i = 0; i < kFrame; ++i)
        energy += two[static_cast<size_t>(i)] * two[static_cast<size_t>(i)];
    constexpr int kLongest = kFrame - kOverlap - 1;
    int lag = 480;
    if (energy / kFrame > 1e-6f) {
        float score = 0.0f;
        lag = bestLag(two.data(), kMinLag, std::min(kMaxLag, kLongest), kOverlap, &score);
        if (score < 0.6f && ++m_sinceStretch < 12)
            return false;
    }
    m_sinceStretch = 0;
    std::vector<float> extra(two.begin(), two.begin() + lag);
    float* p = m_pcm.data() + m_pcmAt;
    for (int i = 0; i < kOverlap; ++i) {
        const float t = static_cast<float>(i) / kOverlap;
        p[i] = two[static_cast<size_t>(i + lag)] * (1.0f - t) + p[i] * t;
    }
    m_pcm.insert(m_pcm.begin() + static_cast<std::ptrdiff_t>(m_pcmAt), extra.begin(), extra.end());
    m_delay += lag / 48.0;
    ++m_stats.stretched;
    return true;
}

bool JitterBuffer::pull(float* out, double now) {
    if (m_state == State::Filling) {
        const bool complete = m_burstEnd >= 0; // a short word, all of it is here
        if (static_cast<double>(m_packets.size()) * kFrameMs >= m_target || now - m_fillSince >= m_target || complete)
            m_state = State::Playing;
    }
    if (m_state != State::Playing) {
        // The rest of a burst that just ended may still be here.
        const size_t left = std::min<size_t>(m_pcm.size() - m_pcmAt, kFrame);
        std::copy_n(m_pcm.begin() + static_cast<std::ptrdiff_t>(m_pcmAt), left, out);
        std::fill(out + left, out + kFrame, 0.0f);
        m_pcmAt += left;
        if (m_pcmAt == m_pcm.size()) {
            m_pcm.clear();
            m_pcmAt = 0;
        }
        return left > 0;
    }

    while (m_state == State::Playing && m_pcm.size() - m_pcmAt < kFrame)
        decodeNext(now);
    if (m_state == State::Playing && m_delay >= 0.0) {
        if (m_delay > m_target + kSlack && !m_packets.empty() && m_packets.front().seq == m_next &&
            m_packets.front().data.size() > 2) {
            if (m_pcm.size() - m_pcmAt < kFrame * 2)
                decodeNext(now);
            shorten();
            while (m_state == State::Playing && m_pcm.size() - m_pcmAt < kFrame)
                decodeNext(now);
        } else if (m_delay < m_target - kSlack) {
            stretch();
        }
    }

    const size_t give = std::min<size_t>(m_pcm.size() - m_pcmAt, kFrame);
    std::copy_n(m_pcm.begin() + static_cast<std::ptrdiff_t>(m_pcmAt), give, out);
    std::fill(out + give, out + kFrame, 0.0f);
    m_pcmAt += give;
    if (m_codec == Codec::Pcm) {
        std::move(m_history.begin() + kFrame, m_history.end(), m_history.begin());
        std::copy(out, out + kFrame, m_history.end() - kFrame);
    }
    return true;
}
