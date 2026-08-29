#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include "imgui.h"

struct mpv_handle;
struct AppState;
class SyncSession;

// Per-frame bundle of everything the right-side panels need from the main loop.
// Constructed fresh each frame (reference members bind to the current loop locals).
// Each Draw*Panel function aliases these back to local names so the panel body
// can be moved out of wWinMain verbatim.
struct PanelContext {
    AppState& app;
    SyncSession& session;
    mpv_handle* mpv;

    // In/out chrome feedback (written by panels, read later in the frame).
    bool& uiHovered;
    bool& panelRectHovered;
    bool& nextPanelHeaderValid;
    ImVec2& nextPanelHeaderMin;
    ImVec2& nextPanelHeaderMax;

    // Per-frame geometry.
    float panelAreaLeft;
    float panelAreaTop;
    float panelAreaW;
    float panelAreaH;
    float panelHeaderH;
    float panelFade;
    ImVec2 basePad;
    ImGuiHoveredFlags hoverFlags;

    // Fonts (may change on a live DPI rebuild).
    ImFont* font10;
    ImFont* font12;
    ImFont* font14;
    ImFont* font16;
    ImFont* font18;
    ImFont* font22;
    ImFont* fontChat;
    ImFont* fontIcons;
    ImFont* fontIconsSmall;
    ImFont* fontIconsLarge;
    ImFont* fontIconsTiny;

    ImVec4 accent;

    // Callbacks into main-loop logic.
    std::function<ImVec2(float, float, float, float)> centeredSheetSize;
    std::function<float(float)> tune;
    std::function<void()> applyVideoColor;
    std::function<void()> applyToneMapping;
    std::function<void()> applyVideoShaders;
    std::function<void(const float*)> applyAccent;
    std::function<void()> applySubtitleStyle;
    std::function<void()> openSubtitles;

    // Chat-panel extras.
    std::size_t chatUnreadCount;
    std::size_t& chatSeenCount;
    bool& chatInputActive;
    std::function<void(const std::string&)> openFolder;
    std::function<void()> browseShareFile;
    std::string iconOpen;
    std::string iconChat;
    std::string iconOverlay;
    std::string iconSidebar;
    std::string iconEmoji;

    // Open a URL in the user's default browser (used by the About section).
    std::function<void(const std::string&)> openUrl;
    // Play a URL as a network stream (chat "Stream" chips on media links).
    std::function<void(const std::string&)> openStreamUrl;
    // Seek the session to an absolute time (chat timestamp chips). Guests send
    // an intent, so a chip click moves everyone.
    std::function<void(double)> seekToTime;
    // Builds the syncplay:// invite deep link for the active session ("" if none).
    std::function<std::string()> buildInviteLink;
    // Copies an invite link using the public (WAN) address, resolving it first if
    // needed. Separate from buildInviteLink because the lookup is asynchronous and
    // deliberately on demand (it discloses the IP to a third-party echo service).
    std::function<void()> copyInternetInviteLink;
    // Load a local file as the current media (loadfile + local-file identity +
    // scrub reset). Used by the playlist panel when the queue is empty.
    std::function<void(const std::wstring&)> playLocalFile;
};

void DrawSettingsPanel(PanelContext& ctx);
void DrawSessionPanel(PanelContext& ctx);
void DrawPlaylistPanel(PanelContext& ctx);
void DrawCallPanel(PanelContext& ctx);
void DrawSubsPanel(PanelContext& ctx);
void DrawChatPanel(PanelContext& ctx, const ImVec2& panelPos, const ImVec2& panelSize,
                   bool chatDockedSidebar);
