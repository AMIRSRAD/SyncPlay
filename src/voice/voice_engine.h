#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class VoiceIo;

// Microphone -> echo and noise removal -> Opus, and Opus from many people -> one mix.
// No Qt, no network. Frames are 20 ms, 48 kHz mono.
//
// Packets: `seq` counts packets, not time, so a gap is a loss and never a pause. A burst of
// speech ends with a packet of 1-2 bytes; nothing is sent until the next one begins.
//
// All methods are thread-safe. start() and stop() wait for sound devices (up to a second or
// so): do not call them from a UI thread. The callbacks must not call start() or stop().
class VoiceEngine {
public:
    struct Device { std::string id, label; };
    struct Options {
        std::string microphone;      // "" = Windows default (follows it when it changes)
        std::string output;          // speaker for the voices, "" = Windows default (same)
        double volume = 0.7;         // friends' voices, 0..1
        double threshold = 0.0;      // open the mic only above this level, 0 = automatic
        bool noiseSuppression = true;
        bool echoCancellation = true;
        bool automaticGain = true;
    };
    struct Speaker { std::string id; float level = 0.0f; bool talking = false; };

    VoiceEngine();
    explicit VoiceEngine(std::unique_ptr<VoiceIo> io); // tests: pretend devices
    ~VoiceEngine();

    // Speaker and microphone. False with error() set when neither opens; if only the
    // microphone fails the call still works for listening (micMissing()).
    bool start(const Options& options);
    void stop();
    bool running() const;
    void setOptions(const Options& options); // live
    void setMuted(bool muted);
    void setListenOnly(bool on);             // meter for the settings page, nothing is sent
    bool micMissing() const;                 // keeps trying meanwhile: plugging one in is enough
    bool speakerMissing() const;
    std::string error() const;               // sentence, "" when all is well

    // Encoded packets to send; called on an audio worker thread. Nothing during silence (DTX).
    void setPacketCallback(std::function<void(std::vector<uint8_t> packet, uint16_t seq)> cb);
    void pushPacket(const std::string& speaker, uint16_t seq, const uint8_t* data, size_t size);
    // 1.x peers: raw s16 48 kHz mono in and out.
    void setPcmCallback(std::function<void(std::vector<uint8_t> pcm)> cb);
    void pushPcm(const std::string& speaker, const std::vector<uint8_t>& pcm);
    void removeSpeaker(const std::string& speaker);

    float micLevel() const;                  // 0..1
    bool talking() const;                    // my voice is going out
    std::vector<Speaker> speakers() const;
    static std::vector<Device> microphones(); // slow: asks the system

    struct Diagnostics {
        double echoDelayMs = 0.0, clockDriftPpm = 0.0;
        bool echoHeard = false;              // the microphone hears the speaker
        bool filmInReference = false;        // echo is measured against everything the PC plays
        double worstDelayMs = 0.0;           // longest wait of any speaker's voice right now
        double workMsPerSecond = 0.0;        // processor time of the voice worker
        int deviceStarts = 0;
    };
    Diagnostics diagnostics() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
