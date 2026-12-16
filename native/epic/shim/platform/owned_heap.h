// SPDX-License-Identifier: GPL-3.0-or-later
// OrbisDesk stand-in for Playden's platform/owned_heap.h: the vendored installer only logs the PS5 owned heap's live
// bytes. OrbisDesk has no such heap, so there is nothing to log.
#pragma once

#include <cstddef>
#include <optional>

namespace playden::platform {

inline std::optional<std::size_t> OwnedHeapLiveBytes() { return std::nullopt; }

}  // namespace playden::platform
