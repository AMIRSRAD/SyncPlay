#include "app_state.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>
#include <nlohmann/json.hpp>

#include "../core/json_utils.h"
#include "../core/logging.h"
#include "../core/sha1.h"
#include "../core/utf.h"

using nlohmann::json;

std::filesystem::path config_path() {
    // Wide: the narrow variable turns user names outside the ANSI code page into
    // '?', which is not a valid path, and the app then failed to start.
    wchar_t* appdata = nullptr;
    size_t len = 0;
    _wdupenv_s(&appdata, &len, L"APPDATA");
    std::filesystem::path base =
        appdata ? std::filesystem::path(appdata) : std::filesystem::current_path();
    if (appdata)
        free(appdata);
    std::filesystem::path dir = base / "SyncPlay";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir / "config.json";
}

static void get_str(const json& j, const char* key, char* dst, size_t dstSize) {
    if (!j.contains(key))
        return;
    const std::string value = JsonValue(j, key, std::string());
    std::snprintf(dst, dstSize, "%s", value.c_str());
}

static void get_color3(const json& j, const char* key, float out[3]) {
    if (!j.contains(key))
        return;
    const json& value = j.at(key);
    if (!value.is_array() || value.size() < 3)
        return;
    for (size_t i = 0; i < 3; ++i) {
        if (value[i].is_number()) {
            const float v = value[i].get<float>();
            out[i] = std::clamp(v, 0.0f, 1.0f);
        }
    }
}

static void get_str_array(const json& j, const char* key, std::vector<std::string>& out) {
    if (!j.contains(key))
        return;
    const json& value = j.at(key);
    if (!value.is_array())
        return;
    out.clear();
    for (const auto& item : value) {
        if (item.is_string())
            out.push_back(item.get<std::string>());
    }
}

void load_config(AppState& app, float* volume, float* speed) {
    const auto path = config_path();
    if (!std::filesystem::exists(path))
        return;
    std::ifstream in(path);
    if (!in)
        return;
    json j;
    try {
        in >> j;
    } catch (...) {
        return;
    }
    get_str(j, "nickname", app.nickname, sizeof(app.nickname));
    get_str(j, "sessionPassword", app.sessionPassword, sizeof(app.sessionPassword));
    get_str(j, "joinCode", app.joinCode, sizeof(app.joinCode));
    get_str(j, "serverUrl", app.serverUrl, sizeof(app.serverUrl));
    get_str(j, "preferredInterface", app.preferredInterface, sizeof(app.preferredInterface));
    get_str(j, "openWithExePath", app.openWithExePath, sizeof(app.openWithExePath));
    get_color3(j, "accentColor", app.accentColor);

    // Older versions saved 0 (= a different port every session), which can never
    // be forwarded on a router.
    app.signalingPort = JsonValue(j, "signalingPort", app.signalingPort);
    if (app.signalingPort <= 0 || app.signalingPort > 65535)
        app.signalingPort = AppState{}.signalingPort;
    app.autoPromote = JsonValue(j, "autoPromote", app.autoPromote);
    app.allowGuestControl = JsonValue(j, "allowGuestControl", app.allowGuestControl);
    app.sidePanels = JsonValue(j, "sidePanels", app.sidePanels);
    app.glassPanels = JsonValue(j, "glassPanels", app.glassPanels);
    app.dynamicAccent = JsonValue(j, "dynamicAccent", app.dynamicAccent);
    app.useSystemProxy = JsonValue(j, "useSystemProxy", app.useSystemProxy);
    if (j.contains("recentMedia") && j["recentMedia"].is_array()) {
        app.recentMedia.clear();
        for (const auto& e : j["recentMedia"]) {
            if (!e.is_object())
                continue;
            RecentMedia r;
            r.path = JsonValue(e, "path", std::string());
            r.position = JsonValue(e, "position", 0.0);
            r.duration = JsonValue(e, "duration", 0.0);
            r.lastWatched = JsonValue(e, "lastWatched", static_cast<int64_t>(0));
            r.title = JsonValue(e, "title", std::string());
            if (!r.path.empty())
                app.recentMedia.push_back(std::move(r));
            if (app.recentMedia.size() >= 8)
                break;
        }
    }
    app.chatPos[0] = JsonValue(j, "chatPosX", app.chatPos[0]);
    app.chatPos[1] = JsonValue(j, "chatPosY", app.chatPos[1]);
    app.chatSize[0] = JsonValue(j, "chatSizeW", app.chatSize[0]);
    app.chatSize[1] = JsonValue(j, "chatSizeH", app.chatSize[1]);
    app.dockPanelW = JsonValue(j, "dockPanelW", app.dockPanelW);
    app.showSubs = JsonValue(j, "showSubs", app.showSubs);
    app.subsDocked = JsonValue(j, "subsDocked", app.subsDocked);
    app.subsPos[0] = JsonValue(j, "subsPosX", app.subsPos[0]);
    app.subsPos[1] = JsonValue(j, "subsPosY", app.subsPos[1]);
    app.subsSize[0] = JsonValue(j, "subsSizeW", app.subsSize[0]);
    app.subsSize[1] = JsonValue(j, "subsSizeH", app.subsSize[1]);
    app.subsDockedH = JsonValue(j, "subsDockedH", app.subsDockedH);
    app.subtitleTrack = JsonValue(j, "subtitleTrack", app.subtitleTrack);
    app.audioTrack = JsonValue(j, "audioTrack", app.audioTrack);
    app.subtitleOffset = JsonValue(j, "subtitleOffset", app.subtitleOffset);
    app.subtitleDelay = JsonValue(j, "subtitleDelay", app.subtitleDelay);
    app.subtitlesEnabled = JsonValue(j, "subtitlesEnabled", app.subtitlesEnabled);
    get_str(j, "subtitleFont", app.subtitleFont, sizeof(app.subtitleFont));
    get_str(j, "openSubsApiKey", app.openSubsApiKey, sizeof(app.openSubsApiKey));
    get_str(j, "openSubsLangs", app.openSubsLangs, sizeof(app.openSubsLangs));
    app.subtitleFontSize = JsonValue(j, "subtitleFontSize", app.subtitleFontSize);
    get_color3(j, "subtitleColor", app.subtitleColor);
    app.subtitleOpacity = JsonValue(j, "subtitleOpacity", app.subtitleOpacity);
    app.subtitleBorderSize = JsonValue(j, "subtitleBorderSize", app.subtitleBorderSize);
    app.subtitleShadowOffset = JsonValue(j, "subtitleShadowOffset", app.subtitleShadowOffset);
    app.subtitleSpacing = JsonValue(j, "subtitleSpacing", app.subtitleSpacing);
    app.subtitlePos = JsonValue(j, "subtitlePos", app.subtitlePos);
    app.subtitleMarginX = JsonValue(j, "subtitleMarginX", app.subtitleMarginX);
    app.subtitleMarginY = JsonValue(j, "subtitleMarginY", app.subtitleMarginY);
    app.subtitleAlignX = JsonValue(j, "subtitleAlignX", app.subtitleAlignX);
    app.subtitleAlignY = JsonValue(j, "subtitleAlignY", app.subtitleAlignY);
    app.subtitleBold = JsonValue(j, "subtitleBold", app.subtitleBold);
    app.subtitleItalic = JsonValue(j, "subtitleItalic", app.subtitleItalic);
    app.voiceVolume = JsonValue(j, "voiceVolume", app.voiceVolume);
    app.voiceInputThreshold = JsonValue(j, "voiceInputThreshold", app.voiceInputThreshold);
    app.voiceCaptureDeviceIndex = JsonValue(j, "voiceCaptureDeviceIndex", app.voiceCaptureDeviceIndex);
    app.voiceEnabled = JsonValue(j, "voiceEnabled", app.voiceEnabled);
    app.openWithRegistered = JsonValue(j, "openWithRegistered", app.openWithRegistered);
    app.fileLoggingEnabled = JsonValue(j, "fileLoggingEnabled", app.fileLoggingEnabled);
    app.videoBrightness = JsonValue(j, "videoBrightness", app.videoBrightness);
    app.videoContrast = JsonValue(j, "videoContrast", app.videoContrast);
    app.videoSaturation = JsonValue(j, "videoSaturation", app.videoSaturation);
    app.videoGamma = JsonValue(j, "videoGamma", app.videoGamma);
    app.videoHue = JsonValue(j, "videoHue", app.videoHue);
    app.videoToneMapping = JsonValue(j, "videoToneMapping", app.videoToneMapping);
    app.videoToneMappingParam = JsonValue(j, "videoToneMappingParam", app.videoToneMappingParam);
    app.videoTargetPeak = JsonValue(j, "videoTargetPeak", app.videoTargetPeak);
    get_str_array(j, "videoShaders", app.videoShaders);
    if (volume)
        *volume = JsonValue(j, "volume", *volume);
    if (speed)
        *speed = JsonValue(j, "speed", *speed);
}

void save_config(const AppState& app, float volume, float speed) {
    json j;
    j["nickname"] = app.nickname;
    j["sessionPassword"] = app.sessionPassword;
    j["joinCode"] = app.joinCode;
    j["serverUrl"] = app.serverUrl;
    j["preferredInterface"] = app.preferredInterface;
    j["openWithExePath"] = app.openWithExePath;
    j["signalingPort"] = app.signalingPort;
    j["autoPromote"] = app.autoPromote;
    j["allowGuestControl"] = app.allowGuestControl;
    j["sidePanels"] = app.sidePanels;
    j["glassPanels"] = app.glassPanels;
    j["dynamicAccent"] = app.dynamicAccent;
    j["useSystemProxy"] = app.useSystemProxy;
    {
        nlohmann::json recents = nlohmann::json::array();
        for (const auto& r : app.recentMedia) {
            recents.push_back({{"path", r.path},
                               {"position", r.position},
                               {"duration", r.duration},
                               {"lastWatched", r.lastWatched},
                               {"title", r.title}});
        }
        j["recentMedia"] = recents;
    }
    j["chatPosX"] = app.chatPos[0];
    j["chatPosY"] = app.chatPos[1];
    j["chatSizeW"] = app.chatSize[0];
    j["chatSizeH"] = app.chatSize[1];
    j["dockPanelW"] = app.dockPanelW;
    j["showSubs"] = app.showSubs;
    j["subsDocked"] = app.subsDocked;
    j["subsPosX"] = app.subsPos[0];
    j["subsPosY"] = app.subsPos[1];
    j["subsSizeW"] = app.subsSize[0];
    j["subsSizeH"] = app.subsSize[1];
    j["subsDockedH"] = app.subsDockedH;
    j["subtitleTrack"] = app.subtitleTrack;
    j["audioTrack"] = app.audioTrack;
    j["subtitleOffset"] = app.subtitleOffset;
    j["subtitleDelay"] = app.subtitleDelay;
    j["subtitlesEnabled"] = app.subtitlesEnabled;
    j["subtitleFont"] = app.subtitleFont;
    j["openSubsApiKey"] = app.openSubsApiKey;
    j["openSubsLangs"] = app.openSubsLangs;
    j["subtitleFontSize"] = app.subtitleFontSize;
    j["subtitleColor"] = {app.subtitleColor[0], app.subtitleColor[1], app.subtitleColor[2]};
    j["subtitleOpacity"] = app.subtitleOpacity;
    j["subtitleBorderSize"] = app.subtitleBorderSize;
    j["subtitleShadowOffset"] = app.subtitleShadowOffset;
    j["subtitleSpacing"] = app.subtitleSpacing;
    j["subtitlePos"] = app.subtitlePos;
    j["subtitleMarginX"] = app.subtitleMarginX;
    j["subtitleMarginY"] = app.subtitleMarginY;
    j["subtitleAlignX"] = app.subtitleAlignX;
    j["subtitleAlignY"] = app.subtitleAlignY;
    j["subtitleBold"] = app.subtitleBold;
    j["subtitleItalic"] = app.subtitleItalic;
    j["voiceVolume"] = app.voiceVolume;
    j["voiceInputThreshold"] = app.voiceInputThreshold;
    j["voiceCaptureDeviceIndex"] = app.voiceCaptureDeviceIndex;
    j["voiceEnabled"] = app.voiceEnabled;
    j["openWithRegistered"] = app.openWithRegistered;
    j["fileLoggingEnabled"] = app.fileLoggingEnabled;
    j["videoBrightness"] = app.videoBrightness;
    j["videoContrast"] = app.videoContrast;
    j["videoSaturation"] = app.videoSaturation;
    j["videoGamma"] = app.videoGamma;
    j["videoHue"] = app.videoHue;
    j["videoToneMapping"] = app.videoToneMapping;
    j["videoToneMappingParam"] = app.videoToneMappingParam;
    j["videoTargetPeak"] = app.videoTargetPeak;
    j["videoShaders"] = app.videoShaders;
    j["accentColor"] = {app.accentColor[0], app.accentColor[1], app.accentColor[2]};
    j["volume"] = volume;
    j["speed"] = speed;

    const auto path = config_path();
    // Write a sibling file and swap it in, so a crash, power cut or full disk
    // part-way through can never leave an empty config behind.
    const std::string text = DumpJson(j, 2);
    std::filesystem::path temp = path;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (!out) {
            LogWarn("config") << "Could not write settings; keeping the previous file" << std::endl;
            return;
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec)
        LogWarn("config") << "Could not replace settings file: " << ec.message() << std::endl;
}

std::string computePartialHashHexUtf8(const std::string& path) {
#ifdef _WIN32
    // Open via a wide path so UTF-8 (non-ASCII) media paths hash correctly;
    // a narrow std::ifstream interprets the bytes in the active code page.
    std::ifstream file(WideFromUtf8(path).c_str(), std::ios::binary);
#else
    std::ifstream file(path, std::ios::binary);
#endif
    if (!file)
        return {};
    constexpr size_t kRead = 2 * 1024 * 1024;
    std::vector<uint8_t> data;
    data.resize(kRead);
    file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    const std::streamsize readBytes = file.gcount();
    if (readBytes <= 0)
        return {};
    data.resize(static_cast<size_t>(readBytes));
    return Sha1Hex(data);
}

std::string format_time(double seconds) {
    int s = static_cast<int>(std::max(0.0, seconds));
    int h = s / 3600;
    int m = (s % 3600) / 60;
    int sec = s % 60;
    auto pad = [](int v) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%02d", v);
        return std::string(buf);
    };
    if (h > 0) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%d:%s:%s", h, pad(m).c_str(), pad(sec).c_str());
        return buf;
    }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%d:%s", m, pad(sec).c_str());
    return buf;
}
