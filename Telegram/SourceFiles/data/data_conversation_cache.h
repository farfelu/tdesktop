/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "data/data_peer_id.h"
#include "storage/cache/storage_cache_types.h"

namespace Data {

[[nodiscard]] inline Storage::Cache::Key ConversationCacheKey(
		PeerId peer,
		bool account) {
	return { 0x0000050000000000ULL | uint64(account), SerializePeerId(peer) };
}

[[nodiscard]] inline std::string ConversationCheckpointKey(
		PeerId peer,
		bool account) {
	return (account ? "stats_account_" : "stats_chat_")
		+ std::to_string(SerializePeerId(peer));
}

} // namespace Data
