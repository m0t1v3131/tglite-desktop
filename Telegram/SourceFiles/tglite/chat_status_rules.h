/*
Plume — свои функции поверх Telegram Desktop.
Licensed under GNU GPL v. 3.
*/
#pragma once

namespace TgLite::details {

enum class BoardSection {
	New,
	Answered,
	Write,
	Work,
	Reply,
	Deal,
	Pause,
	None,
};

inline constexpr auto kBoardNewSeconds = 7 * 24 * 60 * 60;

constexpr BoardSection ResolveBoardSection(
		BoardSection status,
		bool personal,
		bool incoming,
		long long date,
		long long since,
		long long now) {
	if (status == BoardSection::Reply && incoming && date > since) {
		return BoardSection::Answered;
	} else if (status == BoardSection::None && personal && incoming
		&& date >= now - kBoardNewSeconds) {
		return BoardSection::New;
	}
	return status;
}

constexpr bool NeedsBoardAttention(BoardSection section) {
	return section == BoardSection::New
		|| section == BoardSection::Answered
		|| section == BoardSection::Write;
}

} // namespace TgLite::details
