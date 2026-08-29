#pragma once

#include <string>

// Public (WAN) IP discovery for internet invite links.
//
// The relay advertises a private LAN address, which is correct for the common
// case but useless to someone off the network. Discovering the public address
// needs an outside observer, so this asks a plain-text IP echo service over
// HTTPS (honouring the app proxy). That reveals the user's IP to that service,
// so the lookup is **on demand only** — never at startup.
//
// A public IP alone is not sufficient for a guest to connect: inbound TCP on
// the signaling port must also reach this machine (port forwarding or UPnP).
// Callers must say so in the UI rather than implying the link will just work.

// Kick off a background lookup if one is not already running or cached.
// Safe to call repeatedly.
void StartPublicIpLookup();

// The discovered address ("203.0.113.4"), or empty while pending/failed.
std::string PublicIpAddress();

// True while a lookup is in flight (for "Detecting..." feedback).
bool PublicIpLookupInProgress();

// True once a lookup finished and failed (offline, blocked, service down).
bool PublicIpLookupFailed();
