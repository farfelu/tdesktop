/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Info::Statistics {

[[nodiscard]] bool CanShowConversation(not_null<PeerData*> peer);
void ShowConversation(not_null<Main::Session*> session, PeerData *peer = nullptr);

} // namespace Info::Statistics
