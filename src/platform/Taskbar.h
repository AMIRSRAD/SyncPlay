#pragma once

#include <functional>
#include <windows.h>

struct ITaskbarList3;

// Progress on the taskbar button and Previous / Play / Next under its preview.
class Taskbar {
public:
    enum class Command { Previous, Toggle, Next };
    struct State {
        bool media = false, playing = false, hasNext = false, hasPrevious = false;
        double position = 0, duration = 0;
    };

    std::function<void(Command)> onCommand;

    ~Taskbar();
    void attach(HWND window) { m_window = window; }
    void update(const State& s); // cheap when nothing visible changed
    // Window messages; true when it was one of ours.
    bool message(UINT msg, WPARAM wp, LPARAM lp);

private:
    void addButtons();
    void setButtons(bool add);

    HWND m_window = nullptr;
    ITaskbarList3* m_list = nullptr;
    HICON m_icons[4]{}; // previous, play, pause, next
    State m_state;
    int m_progress = -1, m_progressState = -1;
    bool m_added = false;
};
