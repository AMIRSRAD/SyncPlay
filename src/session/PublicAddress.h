#pragma once

#include <string>

// This PC's address as the internet sees it, asked from a web service (as 1.3.2 did, was
// core/public_ip). Only when somebody wants a link that needs it. Not for tests: see OldInvite.
namespace PublicAddress {
void lookUp(); // on a thread of its own; again while it runs does nothing
bool lookingUp();
std::string found(); // empty = not known
} // namespace PublicAddress
