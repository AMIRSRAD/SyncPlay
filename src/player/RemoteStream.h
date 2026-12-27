#pragma once
struct mpv_handle;
// Teaches mpv to read films that are on the host's PC (src/session/RemoteFile.h).
void registerRemoteStream(mpv_handle* mpv);
// Wakes every read that waits for the host, so closing never hangs.
void cancelRemoteStreams();
