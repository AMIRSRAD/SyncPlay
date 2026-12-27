#pragma once

// Writes crash-YYYYMMDD-HHMMSS.dmp into `folder` when the app dies, whatever the way:
// access violation, abort(), a C++ exception nobody caught. Keeps the newest five.
void installCrashDumps(const wchar_t* folder);
