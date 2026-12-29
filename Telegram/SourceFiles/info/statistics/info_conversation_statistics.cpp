/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "info/statistics/info_conversation_statistics.h"

#include "core/application.h"
#include "core/cached_webview_availability.h"
#include "core/file_utilities.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_chat_participant_status.h"
#include "data/data_conversation_cache.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_session.h"
#include "mtproto/sender.h"
#include "storage/cache/storage_cache_database.h"
#include "storage/file_download.h"
#include "storage/storage_account.h"
#include "ui/chat/chat_style.h"
#include "ui/image/image.h"
#include "webview/webview_data_stream_memory.h"
#include "webview/webview_embed.h"
#include "ui/widgets/buttons.h"
#include "ui/toast/toast.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/rp_window.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_info.h"
#include "styles/style_widgets.h"

#include <QtCore/QBuffer>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QTimeZone>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtGui/QShortcut>
#include <QtWidgets/QApplication>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QTextBrowser>

namespace Info::Statistics {
namespace {

constexpr auto kPageSize = 100;
constexpr auto kRankLimit = 5;
constexpr auto kStickerLimit = 10;
constexpr auto kStickerColumns = 5;

struct Counts {
	int64 total = 0;
	int64 sent = 0;

	void add(bool outgoing) {
		++total;
		sent += outgoing;
	}
};

struct Chat {
	not_null<PeerData*> peer;
	int top = 0;
	Counts counts;
	QDate first;
	QDate last;

	void add(QDate date, Counts part) {
		counts.total += part.total;
		counts.sent += part.sent;
		if (!first.isValid() || date < first) {
			first = date;
		}
		if (!last.isValid() || date > last) {
			last = date;
		}
	}

	[[nodiscard]] int64 span() const {
		return counts.total ? first.daysTo(last) + 1 : 0;
	}
};

struct Activity {
	QString name;
	uint8 color = 0;
	std::map<QDate, Counts> days;
	int64 starts = 0;
	std::map<int, int> replies;

	[[nodiscard]] QString medianMinutes() const {
		auto total = 0;
		for (const auto &[seconds, count] : replies) {
			total += count;
		}
		if (!total) {
			return u"—"_q;
		}
		auto position = 0;
		auto first = -1;
		for (const auto &[seconds, count] : replies) {
			position += count;
			if (first < 0 && position > (total - 1) / 2) {
				first = seconds;
			}
			if (position > total / 2) {
				return QLocale().toString((first + seconds) / 120., 'f', 1);
			}
		}
		Unexpected("Missing median.");
	}
};

struct Sticker {
	Counts counts;
	MTPDocument document;
	QString emoji;
	std::shared_ptr<Data::DocumentMedia> media;
};

struct Summary {
	int top = 0;
	int serverCount = 0;
	PeerId latestSender = 0;
	TimeId latestTime = 0;
	std::map<PeerId, Activity> activity;
	std::array<int64, 24> hours = {};
	int64 photos = 0;
	int64 videos = 0;
	int64 gifs = 0;
	int64 files = 0;
	int64 voices = 0;
	int64 voiceSeconds = 0;
	int64 stickerCount = 0;
	int64 forwarded = 0;
	int64 edited = 0;
	std::map<DocumentId, Sticker> stickers;
};

[[nodiscard]] QByteArray Encode(const Summary &summary) {
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_15);
	stream << quint32(1) << QTimeZone::systemTimeZoneId()
		<< summary.top << summary.serverCount
		<< SerializePeerId(summary.latestSender) << summary.latestTime
		<< summary.photos << summary.videos << summary.gifs << summary.files
		<< summary.voices << summary.voiceSeconds << summary.stickerCount
		<< summary.forwarded << summary.edited;
	for (const auto count : summary.hours) {
		stream << count;
	}
	stream << quint32(summary.activity.size());
	for (const auto &[id, activity] : summary.activity) {
		stream << SerializePeerId(id) << activity.name << activity.color
			<< activity.starts << quint32(activity.days.size());
		for (const auto &[date, counts] : activity.days) {
			stream << date << counts.total << counts.sent;
		}
		stream << quint32(activity.replies.size());
		for (const auto &[seconds, count] : activity.replies) {
			stream << seconds << count;
		}
	}
	stream << quint32(summary.stickers.size());
	for (const auto &[id, sticker] : summary.stickers) {
		auto buffer = mtpBuffer();
		sticker.document.write(buffer);
		stream << sticker.counts.total << sticker.counts.sent << sticker.emoji
			<< QByteArray::fromRawData(
				reinterpret_cast<const char*>(buffer.data()),
				buffer.size() * sizeof(mtpPrime));
	}
	return (stream.status() == QDataStream::Ok)
		? qCompress(result, 1)
		: QByteArray();
}

[[nodiscard]] Summary Decode(const QByteArray &bytes) {
	if (bytes.isEmpty()) {
		return {};
	}
	auto stream = QDataStream(qUncompress(bytes));
	stream.setVersion(QDataStream::Qt_5_15);
	auto result = Summary();
	auto version = quint32();
	auto zone = QByteArray();
	auto latest = quint64();
	stream >> version >> zone >> result.top >> result.serverCount
		>> latest >> result.latestTime
		>> result.photos >> result.videos >> result.gifs >> result.files
		>> result.voices >> result.voiceSeconds >> result.stickerCount
		>> result.forwarded >> result.edited;
	if (version != 1 || zone != QTimeZone::systemTimeZoneId() || result.top <= 0) {
		return {};
	}
	result.latestSender = DeserializePeerId(latest);
	for (auto &count : result.hours) {
		stream >> count;
	}
	auto size = quint32();
	stream >> size;
	while (size-- && stream.status() == QDataStream::Ok) {
		auto id = quint64();
		stream >> id;
		auto &activity = result.activity[DeserializePeerId(id)];
		auto entries = quint32();
		stream >> activity.name >> activity.color >> activity.starts >> entries;
		while (entries-- && stream.status() == QDataStream::Ok) {
			auto date = QDate();
			auto counts = Counts();
			stream >> date >> counts.total >> counts.sent;
			activity.days.emplace(date, counts);
		}
		stream >> entries;
		while (entries-- && stream.status() == QDataStream::Ok) {
			auto seconds = 0;
			auto count = 0;
			stream >> seconds >> count;
			activity.replies.emplace(seconds, count);
		}
	}
	stream >> size;
	while (size-- && stream.status() == QDataStream::Ok) {
		auto sticker = Sticker();
		auto buffer = QByteArray();
		stream >> sticker.counts.total >> sticker.counts.sent >> sticker.emoji
			>> buffer;
		auto from = reinterpret_cast<const mtpPrime*>(buffer.constData());
		const auto till = from + buffer.size() / sizeof(mtpPrime);
		if (!sticker.document.read(from, till)
			|| from != till
			|| sticker.document.type() != mtpc_document) {
			return {};
		}
		const auto id = sticker.document.c_document().vid().v;
		result.stickers.emplace(id, std::move(sticker));
	}
	if (stream.status() != QDataStream::Ok || !stream.atEnd()) {
		return {};
	}
	return result;
}

[[nodiscard]] QString Name(not_null<PeerData*> peer) {
	return peer->isSelf()
		? tr::lng_saved_messages(tr::now)
		: peer->name().isEmpty()
		? tr::lng_deleted(tr::now)
		: peer->name();
}

[[nodiscard]] QColor PhotoColor(const QImage &photo, PeerId id) {
	struct Sample {
		int weight = 0;
		int red = 0;
		int green = 0;
		int blue = 0;
	};
	constexpr auto kGrid = 32;
	constexpr auto kHues = 16;
	auto samples = std::array<Sample, kHues>();
	auto colorful = 0;
	for (auto y = 0; y != kGrid; ++y) {
		for (auto x = 0; x != kGrid; ++x) {
			const auto dx = 2 * x + 1 - kGrid;
			const auto dy = 2 * y + 1 - kGrid;
			if (dx * dx + dy * dy > kGrid * kGrid) {
				continue;
			}
			const auto color = photo.pixelColor(
				(2 * x + 1) * photo.width() / (2 * kGrid),
				(2 * y + 1) * photo.height() / (2 * kGrid));
			const auto weight = color.value() - std::min({
				color.red(),
				color.green(),
				color.blue() });
			if (weight < 32) {
				continue;
			}
			++colorful;
			const auto index = color.hslHue() * kHues / 360;
			auto &sample = samples[index];
			sample.weight += weight;
			sample.red += weight * color.red();
			sample.green += weight * color.green();
			sample.blue += weight * color.blue();
		}
	}
	if (colorful < kGrid * kGrid / 20) {
		const auto hue = int(SerializePeerId(id) % 360 * 137 % 360);
		return QColor::fromHsl(hue, 170, 130);
	}
	const auto &best = *std::ranges::max_element(samples, {}, &Sample::weight);
	const auto color = QColor(
		best.red / best.weight,
		best.green / best.weight,
		best.blue / best.weight);
	return QColor::fromHsl(
		color.hslHue(),
		std::max(color.hslSaturation(), 145),
		std::clamp(color.lightness(), 100, 160));
}

[[nodiscard]] QString Number(int64 value) {
	return QLocale().toString(value);
}

[[nodiscard]] QString Date(QDate date) {
	return QLocale().toString(date, QLocale::ShortFormat);
}

[[nodiscard]] QString Heading(const QString &title) {
	return u"<h2>"_q + title.toHtmlEscaped() + u"</h2>"_q;
}

[[nodiscard]] QString Paragraph(const QString &text) {
	return u"<p>"_q + text.toHtmlEscaped() + u"</p>"_q;
}

[[nodiscard]] QString Table(const QString &rows) {
	return u"<table width='100%' cellspacing='0'>"_q + rows + u"</table>"_q;
}

[[nodiscard]] QString Row(const QString &label, int64 value) {
	return u"<tr><td valign='middle'>"_q
		+ label.toHtmlEscaped()
		+ u"</td><td align='right' valign='middle'><b>"_q + Number(value)
		+ u"</b></td></tr>"_q;
}

template <typename Range, typename Value>
[[nodiscard]] auto TopEntries(Range &range, Value value, int limit) {
	auto top = std::vector<typename Range::value_type*>();
	for (auto &item : range) {
		if (value(item) > 0) {
			top.push_back(&item);
		}
	}
	const auto count = std::min(int(top.size()), limit);
	std::partial_sort(top.begin(), top.begin() + count, top.end(), [&](
			const auto a,
			const auto b) {
		return value(*a) > value(*b);
	});
	top.resize(count);
	return top;
}

template <typename Range, typename Value, typename Render>
[[nodiscard]] QString Ranking(
		const QString &title,
		Range &range,
		Value value,
		Render render,
		const QString &subtitle = {}) {
	const auto top = TopEntries(range, value, kRankLimit);
	if (top.empty()) {
		return {};
	}
	auto rows = QString();
	for (const auto item : top) {
		rows += render(*item, value(*item));
	}
	return Heading(title)
		+ (subtitle.isEmpty() ? QString() : Paragraph(subtitle))
		+ Table(rows);
}

[[nodiscard]] QString Resource(const QString &name) {
	auto file = QFile(u":/export/statistics."_q + name);
	return file.open(QIODevice::ReadOnly)
		? QString::fromUtf8(file.readAll())
		: QString();
}

[[nodiscard]] QJsonObject Labels() {
	return {
		{ u"daily"_q, tr::lng_schedule_repeat_daily(tr::now) },
		{ u"weekly"_q, tr::lng_schedule_repeat_weekly(tr::now) },
		{ u"monthly"_q, tr::lng_schedule_repeat_monthly(tr::now) },
		{ u"yearly"_q, tr::lng_schedule_repeat_yearly(tr::now) },
		{ u"overview"_q, tr::lng_stats_overview_title(tr::now) },
		{ u"activity"_q, tr::lng_sr_chat_column_activity(tr::now) },
		{ u"media"_q, tr::lng_media_type_media(tr::now) },
		{ u"stickers"_q, tr::lng_switch_stickers(tr::now) },
		{ u"bots"_q, tr::lng_filters_include_bots(tr::now) },
		{ u"saved"_q, tr::lng_saved_messages(tr::now) },
		{ u"sent"_q, tr::lng_sr_chat_sent(tr::now) },
		{ u"received"_q, tr::lng_sr_chat_received(tr::now) },
		{ u"other"_q, tr::lng_report_reason_other(tr::now) },
		{ u"empty"_q, tr::lng_conversation_stats_empty(tr::now) },
		{ u"distribution"_q, tr::lng_conversation_stats_distribution(tr::now) },
		{ u"range"_q, tr::lng_conversation_stats_range(tr::now) },
		{ u"year"_q, tr::lng_conversation_stats_year(tr::now) },
		{ u"last"_q, tr::lng_conversation_stats_last(tr::now) },
		{ u"rolling"_q, tr::lng_conversation_stats_rolling(tr::now) },
		{ u"calendar"_q, tr::lng_conversation_stats_calendar(tr::now) },
		{ u"hours"_q, tr::lng_conversation_stats_hours(tr::now) },
		{ u"streak"_q, tr::lng_conversation_stats_streak(tr::now) },
		{ u"records"_q, tr::lng_conversation_stats_records(tr::now) },
		{ u"rate"_q, tr::lng_conversation_stats_rate(tr::now) },
		{ u"previous"_q, tr::lng_conversation_stats_previous(tr::now) },
		{ u"next"_q, tr::lng_conversation_stats_next(tr::now) },
		{ u"byChat"_q, tr::lng_conversation_stats_bychat(tr::now) },
		{ u"bySender"_q, tr::lng_conversation_stats_bysender(tr::now) },
		{ u"people"_q, tr::lng_conversation_stats_people(tr::now) },
		{ u"type"_q, tr::lng_conversation_stats_type(tr::now) },
		{ u"direction"_q, tr::lng_conversation_stats_direction(tr::now) },
		{ u"top"_q, tr::lng_conversation_stats_top(tr::now) },
		{ u"period"_q, tr::lng_conversation_stats_period(tr::now) },
		{ u"groups"_q, tr::lng_conversation_stats_groups(tr::now) },
		{ u"contacts"_q, tr::lng_conversation_stats_contacts(tr::now) },
		{ u"both"_q, tr::lng_conversation_stats_both(tr::now) },
		{ u"all"_q, tr::lng_conversation_stats_all(tr::now) },
		{ u"custom"_q, tr::lng_conversation_stats_custom(tr::now) },
		{ u"chat"_q, tr::lng_conversation_stats_chat(tr::now) },
		{ u"peak"_q, tr::lng_conversation_stats_peak(tr::now) },
		{ u"balance"_q, tr::lng_conversation_stats_balance(tr::now) },
		{ u"responses"_q, tr::lng_conversation_stats_responses(tr::now) },
		{ u"mutual"_q, tr::lng_conversation_stats_mutual(tr::now) },
		{ u"start"_q, tr::lng_conversation_stats_start(tr::now) },
		{ u"end"_q, tr::lng_conversation_stats_end(tr::now) },
	};
}

class Conversation final : public Ui::RpWidget {
public:
	Conversation(
		not_null<Ui::RpWidget*> parent,
		not_null<Main::Session*> session,
		PeerData *peer,
		bool rebuild);

private:
	void requestDialogs(int date, int id, MTPInputPeer offset);
	void startHistory();
	void beginScan();
	void connectMessages(PeerId sender, TimeId time);
	void mergeChat();
	void requestHistory();
	void nextHistory();
	void count(const MTPDmessage &message);
	void countDocument(const MTPDocument &document, bool outgoing);
	void finish(bool partial);
	void updatePhotos();
	void render();
	void showDashboard();
	[[nodiscard]] QString dashboardData() const;
	void save();

	[[nodiscard]] QString stickerTile(
		DocumentId id,
		Sticker &sticker,
		int64 value);

	const not_null<Main::Session*> _session;
	const bool _account;
	const bool _rebuild;
	bool _failed = false;
	bool _finished = false;
	bool _usedCache = false;
	int _boundary = 0;
	int _added = 0;
	int _previousCount = 0;
	int _scanned = 0;
	PeerId _previousSender = 0;
	TimeId _previousTime = 0;
	Summary _batch;
	const QString _title;
	QTextBrowser *_view = nullptr;
	Ui::RoundButton *_action = nullptr;
	std::vector<Chat> _chats;
	base::flat_set<PeerId> _seen;
	int _index = 0;
	int _offset = 0;
	PeerData *_current = nullptr;
	ChatData *_migrated = nullptr;
	bool _partial = false;
	Counts _counts;
	std::map<QDate, int64> _days;
	std::map<PeerId, int64> _senders;
	std::map<PeerId, Activity> _activity;
	std::array<int64, 24> _hours = {};
	PeerId _newerSender = 0;
	TimeId _newerTime = 0;
	int64 _photos = 0;
	int64 _videos = 0;
	int64 _gifs = 0;
	int64 _files = 0;
	int64 _voices = 0;
	int64 _voiceSeconds = 0;
	int64 _stickerCount = 0;
	int64 _forwarded = 0;
	int64 _edited = 0;
	std::map<DocumentId, Sticker> _stickers;
	std::vector<Sticker*> _pending;
	std::vector<PeerData*> _series;
	std::map<int, std::shared_ptr<QImage>> _pendingPhotos;
	std::map<int, QColor> _photoColors;
	QString _html;
	QString _dashboard;
	std::unique_ptr<Webview::Window> _web;
	MTP::Sender _api;
	mtpRequestId _requestId = 0;

};

Conversation::Conversation(
	not_null<Ui::RpWidget*> parent,
	not_null<Main::Session*> session,
	PeerData *peer,
	bool rebuild)
: RpWidget(parent)
, _session(session)
, _account(!peer)
, _rebuild(rebuild)
, _title(peer ? Name(peer) : session->user()->name())
, _view(new QTextBrowser(this))
, _action(Ui::CreateChild<Ui::RoundButton>(
	this,
	tr::lng_conversation_stats_stop(),
	st::defaultActiveButton))
, _api(&session->mtp()) {
	auto colors = _view->palette();
	colors.setColor(QPalette::Base, st::windowBg->c);
	colors.setColor(QPalette::Text, st::windowFg->c);
	_view->setPalette(colors);
	_view->setFont(st::normalFont->f);
	_view->setFrameShape(QFrame::NoFrame);
	_view->setOpenLinks(false);
	_view->document()->setDocumentMargin(st::conversationStatsPadding);
	const auto menu = Ui::CreateChild<Ui::IconButton>(this, st::separatePanelMenu);
	menu->setClickedCallback([=] {
		const auto popup = new Ui::PopupMenu(this, st::popupMenuWithIcons);
		popup->addAction(tr::lng_conversation_stats_rebuild(tr::now), [=] {
			crl::on_main(this, [=] {
				hide();
				deleteLater();
				(new Conversation(parent, session, peer, true))->show();
			});
		}, &st::menuIconRestore);
		popup->popup(menu->mapToGlobal(menu->rect().topRight()));
	});
	_action->setClickedCallback([=] {
		_api.request(_requestId).cancel();
		finish(true);
	});
	paintRequest() | rpl::on_next([=](QRect clip) {
		QPainter(this).fillRect(clip, st::windowBg);
	}, lifetime());
	parent->sizeValue() | rpl::on_next([=](QSize size) {
		resize(size);
		const auto skip = st::conversationStatsPadding;
		const auto height = std::max(menu->height(), _action->height());
		const auto top = size.height() - height - skip;
		_action->setFullWidth(size.width() - 3 * skip - menu->width());
		_action->moveToLeft(skip, top + (height - _action->height()) / 2);
		menu->moveToRight(skip, top + (height - menu->height()) / 2);
		_view->resize(size.width(), top - skip);
		if (_web && _web->widget()) {
			_web->widget()->setGeometry(_view->geometry());
		}
	}, lifetime());

	if (peer) {
		_chats.push_back({ peer });
		startHistory();
	} else {
		_view->setHtml(Heading(tr::lng_conversation_stats_dialogs(tr::now))
			+ Paragraph(tr::lng_conversation_stats_wait(tr::now)));
		requestDialogs(0, 0, MTP_inputPeerEmpty());
	}
}

[[nodiscard]] bool IncludeInAccount(not_null<PeerData*> peer) {
	return CanShowConversation(peer)
		&& (peer->isUser()
			|| ((peer->isChat() || peer->isMegagroup())
				&& Data::CanSendTexts(peer, false)));
}

void Conversation::requestDialogs(int date, int id, MTPInputPeer offset) {
	using Flag = MTPmessages_GetDialogs::Flag;
	_requestId = _api.request(MTPmessages_GetDialogs(
		MTP_flags(Flag::f_folder_id
			| (date ? Flag::f_exclude_pinned : Flag(0))),
		MTP_int(0),
		MTP_int(date),
		MTP_int(id),
		offset,
		MTP_int(kPageSize),
		MTP_long(0)
	)).done([=](const MTPmessages_Dialogs &result) {
		PeerData *last = nullptr;
		auto lastDate = 0;
		auto lastId = 0;
		const auto before = _seen.size();
		result.match([&](const MTPDmessages_dialogsNotModified &) {
			_partial = true;
		}, [&](const auto &data) {
			_session->data().processUsers(data.vusers());
			_session->data().processChats(data.vchats());
			for (const auto &entry : data.vdialogs().v) {
				if (entry.type() != mtpc_dialog) {
					continue;
				}
				const auto &dialog = entry.c_dialog();
				const auto peer = _session->data().peer(
					peerFromMTP(dialog.vpeer()));
				if (_seen.emplace(peer->id).second
					&& !dialog.vfolder_id().value_or_empty()
					&& IncludeInAccount(peer)) {
					_chats.push_back({ peer, dialog.vtop_message().v });
				}
				if (dialog.is_pinned()) {
					continue;
				}
				for (const auto &message : data.vmessages().v) {
					if (IdFromMessage(message) == dialog.vtop_message().v
						&& PeerFromMessage(message) == peer->id
						&& DateFromMessage(message)) {
						last = peer;
						lastDate = DateFromMessage(message);
						lastId = dialog.vtop_message().v;
						break;
					}
				}
			}
			if (result.type() == mtpc_messages_dialogsSlice
				&& !data.vdialogs().v.isEmpty()
				&& (!last || before == _seen.size())) {
				_partial = true;
			}
		});
		if (result.type() == mtpc_messages_dialogsSlice && last && !_partial) {
			requestDialogs(lastDate, lastId, last->input());
		} else {
			startHistory();
		}
	}).fail([=] {
		_partial = true;
		startHistory();
	}).send();
}

void Conversation::startHistory() {
	if (_index == _chats.size()) {
		finish(false);
		return;
	}
	_current = _chats[_index].peer;
	_failed = false;
	_scanned = 0;
	if (_rebuild) {
		beginScan();
		return;
	}
	const auto key = Data::ConversationCacheKey(_current->id, _account);
	const auto weak = base::make_weak(this);
	_session->data().cache().get(key, [=](QByteArray &&bytes) {
		auto summary = Decode(bytes);
		crl::on_main(weak, [=, summary = std::move(summary)]() mutable {
			if (_finished) {
				return;
			}
			const auto top = _chats[_index].top;
			if (summary.top && (!_account || top >= summary.top)) {
				_batch = std::move(summary);
				if (_account && top == _batch.top) {
					_usedCache = true;
					mergeChat();
					++_index;
					startHistory();
					return;
				}
			}
			beginScan();
		});
	});
}

void Conversation::beginScan() {
	_boundary = _batch.top;
	_previousCount = _batch.serverCount;
	_previousSender = _batch.latestSender;
	_previousTime = _batch.latestTime;
	_newerSender = 0;
	_newerTime = 0;
	_added = 0;
	_offset = 0;
	_migrated = _boundary ? nullptr : _current->migrateFrom();
	requestHistory();
}

void Conversation::requestHistory() {
	_view->setHtml(Heading(Name(_chats[_index].peer))
		+ Paragraph(tr::lng_conversation_stats_progress(
			tr::now,
			lt_index, Number(_index + 1),
			lt_total, Number(_chats.size()),
			lt_amount, Number(_counts.total + _scanned)))
		+ Paragraph(tr::lng_conversation_stats_wait(tr::now)));
	_requestId = _api.request(MTPmessages_GetHistory(
		_current->input(),
		MTP_int(_offset),
		MTP_int(0),
		MTP_int(0),
		MTP_int(kPageSize),
		MTP_int(0),
		MTP_int(0),
		MTP_long(0)
	)).done([=](const MTPmessages_Messages &result) {
		auto next = 0;
		auto reached = false;
		result.match([&](const MTPDmessages_messagesNotModified &) {
			_failed = true;
		}, [&](const auto &data) {
			if (!_account) {
				_session->data().processUsers(data.vusers());
				_session->data().processChats(data.vchats());
			}
			if (!_current->allowsForwarding()) {
				_failed = true;
				return;
			}
			const auto primary = (_current == _chats[_index].peer);
			if (primary && !_offset) {
				if constexpr (requires { data.vcount(); }) {
					_batch.serverCount = data.is_inexact() ? 0 : data.vcount().v;
				} else {
					_batch.serverCount = int(data.vmessages().v.size());
				}
			}
			for (const auto &message : data.vmessages().v) {
				const auto id = int(IdFromMessage(message).bare);
				if (id <= 0 || (_offset && id >= _offset)) {
					continue;
				} else if (id <= _boundary) {
					reached = (id == _boundary);
					next = 0;
					break;
				}
				if (primary) {
					_batch.top = std::max(_batch.top, id);
					++_added;
				}
				if (!next || id < next) {
					next = id;
				}
				if (message.type() == mtpc_message) {
					count(message.c_message());
				} else if (message.type() == mtpc_messageService && !_boundary) {
					const auto &action = message.c_messageService().vaction();
					if (action.type() == mtpc_messageActionChannelMigrateFrom) {
						const auto &data = action.c_messageActionChannelMigrateFrom();
						_migrated = _session->data().chat(data.vchat_id().v);
					}
				}
			}
			if (!_boundary && !next && !data.vmessages().v.isEmpty()) {
				_failed = true;
			}
		});
		if (next > 1 && result.type() != mtpc_messages_messages) {
			_offset = next;
			requestHistory();
		} else if (_boundary && !_failed && (!reached
			|| (_previousCount && _batch.serverCount
				&& _batch.serverCount != _previousCount + _added))) {
			_batch = {};
			_scanned = 0;
			beginScan();
		} else {
			nextHistory();
		}
	}).fail([=] {
		_failed = true;
		nextHistory();
	}).send();
}

void Conversation::nextHistory() {
	if (_migrated && _migrated->allowsForwarding()) {
		_current = base::take(_migrated);
		_offset = 0;
		requestHistory();
		return;
	}
	_partial |= _failed;
	_usedCache |= (_boundary != 0);
	if (!_failed) {
		if (_newerTime) {
			if (_previousTime) {
				connectMessages(_previousSender, _previousTime);
			} else {
				++_batch.activity[_newerSender].starts;
			}
		}
		if (_batch.top && (!_boundary || _added)) {
			const auto key = Data::ConversationCacheKey(
				_chats[_index].peer->id,
				_account);
			auto bytes = Encode(_batch);
			if (!bytes.isEmpty() && bytes.size() <= Storage::kMaxFileInMemory) {
				_session->data().cache().put(key, std::move(bytes));
			}
		}
	}
	mergeChat();
	++_index;
	startHistory();
}

void Conversation::connectMessages(PeerId sender, TimeId time) {
	constexpr auto kBreak = 8 * 60 * 60;
	const auto gap = _newerTime - time;
	if (gap >= kBreak) {
		++_batch.activity[_newerSender].starts;
	} else if (gap >= 0 && sender != _newerSender) {
		++_batch.activity[_newerSender].replies[gap];
	}
}

void Conversation::mergeChat() {
	auto &chat = _chats[_index];
	for (const auto &[id, activity] : _batch.activity) {
		for (const auto &[date, counts] : activity.days) {
			chat.add(date, counts);
			_counts.total += counts.total;
			_counts.sent += counts.sent;
			_days[date] += counts.total;
			if (!_account) {
				_senders[id] += counts.total;
			}
		}
	}
	_activity.merge(_batch.activity);
	for (auto i = 0; i != _hours.size(); ++i) {
		_hours[i] += _batch.hours[i];
	}
	_photos += _batch.photos;
	_videos += _batch.videos;
	_gifs += _batch.gifs;
	_files += _batch.files;
	_voices += _batch.voices;
	_voiceSeconds += _batch.voiceSeconds;
	_stickerCount += _batch.stickerCount;
	_forwarded += _batch.forwarded;
	_edited += _batch.edited;
	_stickers.merge(_batch.stickers);
	for (const auto &[id, sticker] : _batch.stickers) {
		auto &counts = _stickers[id].counts;
		counts.total += sticker.counts.total;
		counts.sent += sticker.counts.sent;
	}
	_batch = {};
}

void Conversation::count(const MTPDmessage &message) {
	if (message.is_noforwards()) {
		return;
	}
	const auto outgoing = message.is_out() || _current->isSelf();
	const auto time = message.vdate().v;
	const auto local = QDateTime::fromSecsSinceEpoch(time);
	const auto date = local.date();
	++_batch.hours[local.time().hour()];
	_batch.forwarded += message.vfwd_from() ? 1 : 0;
	_batch.edited += message.vedit_date() ? 1 : 0;
	++_scanned;
	if (_account) {
		_batch.activity[_chats[_index].peer->id].days[date].add(outgoing);
	} else {
		const auto sender = message.vfrom_id()
			? peerFromMTP(*message.vfrom_id())
			: outgoing
			? _session->userPeerId()
			: _current->id;
		auto &activity = _batch.activity[sender];
		if (activity.name.isEmpty()) {
			const auto author = _session->data().peer(sender);
			activity.name = Name(author);
			activity.color = author->colorIndex();
		}
		activity.days[date].add(outgoing);
		if (_newerTime) {
			connectMessages(sender, time);
		} else {
			_batch.latestSender = sender;
			_batch.latestTime = time;
		}
		_newerSender = sender;
		_newerTime = time;
	}
	const auto media = message.vmedia();
	if (!media) {
		return;
	} else if (media->type() == mtpc_messageMediaPhoto) {
		++_batch.photos;
	} else if (media->type() == mtpc_messageMediaDocument) {
		if (const auto document = media->c_messageMediaDocument().vdocument()) {
			countDocument(*document, outgoing);
		}
	}
}

void Conversation::countDocument(const MTPDocument &document, bool outgoing) {
	if (document.type() != mtpc_document) {
		return;
	}
	const auto &data = document.c_document();
	auto animated = false;
	auto video = false;
	for (const auto &attribute : data.vattributes().v) {
		if (attribute.type() == mtpc_documentAttributeAudio
			&& attribute.c_documentAttributeAudio().is_voice()) {
			++_batch.voices;
			_batch.voiceSeconds += attribute.c_documentAttributeAudio().vduration().v;
			return;
		}
		animated |= (attribute.type() == mtpc_documentAttributeAnimated);
		video |= (attribute.type() == mtpc_documentAttributeVideo);
		if (attribute.type() == mtpc_documentAttributeSticker) {
			++_batch.stickerCount;
			auto &sticker = _batch.stickers[data.vid().v];
			if (!sticker.counts.total) {
				sticker.document = document;
				sticker.emoji = qs(attribute.c_documentAttributeSticker().valt());
			}
			sticker.counts.add(outgoing);
			return;
		}
	}
	if (animated) {
		++_batch.gifs;
	} else if (video) {
		++_batch.videos;
	} else {
		++_batch.files;
	}
}

void Conversation::finish(bool partial) {
	_finished = true;
	_partial |= partial;
	if (partial && _index < _chats.size()) {
		mergeChat();
	}
	for (const auto &[id, activity] : _activity) {
		const auto peer = _session->data().peer(id);
		const auto photo = peer->activeUserpicView().cloud;
		if (photo && !photo->isNull()) {
			_photoColors.emplace(int(_series.size()), PhotoColor(*photo, id));
		}
		_series.push_back(peer);
	}
	_dashboard = dashboardData();
	_action->setText(tr::lng_conversation_stats_export());
	_action->setClickedCallback([=] { save(); });
	render();
	showDashboard();
	style::PaletteChanged() | rpl::on_next([=] {
		_dashboard = dashboardData();
		render();
		if (_web && _web->widget()) {
			_web->reload();
		}
	}, lifetime());
	_session->downloaderTaskFinished(
	) | rpl::on_next([=] {
		updatePhotos();
		if (std::erase_if(_pending, [](Sticker *sticker) {
			return sticker->media->thumbnail() != nullptr;
		})) {
			render();
		}
	}, lifetime());
}

void Conversation::updatePhotos() {
	auto changes = QJsonObject();
	std::erase_if(_pendingPhotos, [&](const auto &entry) {
		const auto &[index, photo] = entry;
		if (photo->isNull()) {
			return false;
		}
		const auto color = PhotoColor(*photo, _series[index]->id);
		_photoColors.emplace(index, color);
		changes.insert(QString::number(index), color.name());
		return true;
	});
	if (!changes.isEmpty()) {
		_web->eval("window.updateProfileColors?.("
			+ QJsonDocument(changes).toJson(QJsonDocument::Compact) + ")");
	}
}

QString Conversation::stickerTile(
		DocumentId id,
		Sticker &sticker,
		int64 value) {
	if (!sticker.media) {
		const auto document = _session->data().processDocument(sticker.document);
		sticker.media = document->createMediaView();
		if (document->hasThumbnail() && !sticker.media->thumbnail()) {
			sticker.media->thumbnailWanted(document->stickerSetOrigin());
			_pending.push_back(&sticker);
		}
	}
	auto image = QString();
	if (const auto thumb = sticker.media->thumbnail()) {
		const auto size = st::conversationStatsSticker;
		const auto scaled = thumb->original().scaled(
			size,
			size,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
		auto buffer = QBuffer();
		if (buffer.open(QIODevice::WriteOnly) && scaled.save(&buffer, "PNG")) {
			image = u"<img src='data:image/png;base64,"_q
				+ QString::fromLatin1(buffer.data().toBase64())
				+ u"' alt='"_q + sticker.emoji.toHtmlEscaped() + u"'>"_q;
		}
	}
	if (image.isEmpty()) {
		image = sticker.emoji.isEmpty()
			? u"#"_q + QString::number(id)
			: sticker.emoji.toHtmlEscaped();
	}
	return u"<td width='20%' align='center' valign='bottom'><span>"_q
		+ image + u"</span><br><b>"_q + Number(value) + u"</b></td>"_q;
}

QString Conversation::dashboardData() const {
	const auto style = Ui::ChatStyle(_session->colorIndicesValue());
	auto series = QJsonArray();
	for (const auto &[id, activity] : _activity) {
		const auto peer = _session->data().peer(id);
		const auto fallback = peer->name().isEmpty() && !activity.name.isEmpty();
		const auto photo = _photoColors.find(int(series.size()));
		const auto color = (photo != _photoColors.end())
			? photo->second
			: Ui::FromNameFg(
				&style,
				false,
				fallback ? activity.color : peer->colorIndex(),
				peer->colorCollectible());
		auto days = QJsonArray();
		for (const auto &[date, counts] : activity.days) {
			days.append(QJsonArray{
				date.toString(Qt::ISODate),
				counts.total,
				counts.sent,
			});
		}
		series.append(QJsonObject{
			{ u"name"_q, (!_account && peer->isSelf())
				? tr::lng_from_you(tr::now)
				: fallback ? activity.name : Name(peer) },
			{ u"color"_q, color.name() },
			{ u"type"_q, peer->isSelf()
				? u"saved"_q
				: peer->isBot()
				? u"bots"_q
				: peer->isUser()
				? u"contacts"_q
				: u"groups"_q },
			{ u"days"_q, days },
			{ u"starts"_q, activity.starts },
			{ u"median"_q, activity.medianMinutes() },
		});
	}
	auto hours = QJsonArray();
	for (const auto count : _hours) {
		hours.append(count);
	}
	const auto data = QJsonObject{
		{ u"account"_q, _account },
		{ u"series"_q, series },
		{ u"hours"_q, hours },
		{ u"labels"_q, Labels() },
		{ u"theme"_q, QJsonObject{
			{ u"bg"_q, st::windowBg->c.name() },
			{ u"fg"_q, st::windowFg->c.name() },
			{ u"muted"_q, st::windowSubTextFg->c.name() },
			{ u"accent"_q, st::windowActiveTextFg->c.name() },
			{ u"hover"_q, st::windowBgOver->c.name() },
			{ u"dark"_q, st::windowBg->c.lightnessF() < 0.5 },
		} },
	};
	return QString::fromUtf8(QJsonDocument(data).toJson(
		QJsonDocument::Compact)).replace(u"<"_q, u"\\u003c"_q);
}

void Conversation::showDashboard() {
	if (!Core::CachedWebviewAvailability().customSchemeRequests) {
		return;
	}
	_web = std::make_unique<Webview::Window>(this, Webview::WindowConfig{
		.opaqueBg = st::windowBg->c,
		.storageId = _session->local().resolveStorageIdOther(),
		.safe = true,
	});
	const auto widget = _web->widget();
	if (!widget) {
		_web = nullptr;
		return;
	}
	_web->setMessageHandler([=](const QJsonDocument &message) {
		crl::on_main(this, [=] {
			for (const auto &value : message.array()) {
				const auto index = value.toInt(-1);
				if (index < 0
					|| index >= int(_series.size())
					|| _photoColors.contains(index)
					|| _pendingPhotos.contains(index)) {
					continue;
				}
				if (auto photo = _series[index]->createUserpicView().cloud) {
					_pendingPhotos.emplace(index, std::move(photo));
				}
			}
			updatePhotos();
		});
	});
	_web->setNavigationDoneHandler([=](bool success) {
		if (!success && _web && _web->widget()) {
			_web->widget()->hide();
		}
	});
	_web->setDataRequestHandler([=](Webview::DataRequest request) {
		if (request.id != "statistics/index.html") {
			return Webview::DataResult::Failed;
		}
		request.done({
			.stream = std::make_unique<Webview::DataStreamFromMemory>(
				_html.toUtf8(),
				"text/html; charset=utf-8"),
		});
		return Webview::DataResult::Done;
	});
	widget->setGeometry(_view->geometry());
	widget->show();
	_web->navigateToData(u"statistics/index.html"_q);
}

void Conversation::render() {
	const auto title = _account
		? tr::lng_conversation_stats_account(tr::now)
		: tr::lng_conversation_stats_title(tr::now);
	auto body = u"<h1>"_q + _title.toHtmlEscaped() + u"</h1>"_q;
	if (_partial) {
		body += Paragraph(tr::lng_conversation_stats_partial(tr::now));
	}
	if (_usedCache) {
		body += Paragraph(tr::lng_conversation_stats_cached(tr::now));
	}
	if (_days.empty()) {
		body += Paragraph(tr::lng_conversation_stats_empty(tr::now));
	} else {
		body += Paragraph(Date(_days.begin()->first)
			+ u" – "_q + Date(_days.rbegin()->first));
		auto rows = Row(tr::lng_stats_overview_messages(tr::now), _counts.total)
			+ Row(tr::lng_conversation_stats_sent(tr::now), _counts.sent)
			+ Row(tr::lng_conversation_stats_others(tr::now),
				_counts.total - _counts.sent)
			+ Row(tr::lng_conversation_stats_days(tr::now), _days.size());
		if (_account) {
			rows += Row(tr::lng_conversation_stats_chats(tr::now),
				ranges::count_if(_chats, [](const Chat &chat) {
					return chat.counts.total > 0;
				}));
		}
		body += Table(rows);
	}
	body += u"<div id='people'>"_q;
	if (_account) {
		const auto chatRow = [](const Chat &chat, int64 value) {
			return Row(Name(chat.peer), value);
		};
		body += Ranking(tr::lng_conversation_stats_longest(tr::now),
			_chats,
			[](const Chat &chat) { return chat.span(); },
			[](const Chat &chat, int64 value) {
				return Row(Name(chat.peer) + u" · "_q
					+ Date(chat.first) + u" – "_q + Date(chat.last), value);
			},
			tr::lng_conversation_stats_span(tr::now));
		body += Ranking(tr::lng_conversation_stats_volume(tr::now),
			_chats,
			[](const Chat &chat) { return chat.counts.total; },
			chatRow);
		body += Ranking(tr::lng_conversation_stats_outgoing(tr::now),
			_chats,
			[](const Chat &chat) { return chat.counts.sent; },
			chatRow);
	} else {
		body += Ranking(tr::lng_conversation_stats_senders(tr::now),
			_senders,
			[](const auto &entry) { return entry.second; },
			[&](const auto &entry, int64 value) {
				const auto peer = _session->data().peer(entry.first);
				return Row(peer->isSelf()
					? tr::lng_from_you(tr::now)
					: peer->name().isEmpty()
					? _activity.at(entry.first).name
					: Name(peer), value);
			});
	}
	body += u"</div><div id='activity'>"_q;
	auto peak = int64(0);
	body += Ranking(tr::lng_conversation_stats_dates(tr::now),
		_days,
		[](const auto &entry) { return entry.second; },
		[&](const auto &entry, int64 value) {
			peak = std::max(peak, value);
			const auto width = std::max(int64(1), value * 100 / peak);
			return u"<tr><td>"_q + Date(entry.first).toHtmlEscaped()
				+ u"</td><td width='52%' valign='middle'>"
					u"<table width='100%' cellspacing='0'><tr>"
					u"<td bgcolor='#279bd5' width='"_q
				+ QString::number(width)
				+ u"%'>&nbsp;</td><td></td></tr></table></td>"
					u"<td align='right'><b>"_q
				+ Number(value) + u"</b></td></tr>"_q;
		});
	body += u"</div><div id='media'>"_q
		+ Heading(tr::lng_media_type_media(tr::now))
		+ Table(Row(tr::lng_media_type_photos(tr::now), _photos)
			+ Row(tr::lng_media_type_videos(tr::now), _videos)
			+ Row(tr::lng_media_type_gifs(tr::now), _gifs)
			+ Row(tr::lng_media_type_audios(tr::now), _voices)
			+ Row(tr::lng_conversation_stats_voices(tr::now), _voiceSeconds / 60)
			+ Row(tr::lng_media_type_files(tr::now), _files)
			+ Row(tr::lng_switch_stickers(tr::now), _stickerCount)
			+ Row(tr::lng_settings_forwards_privacy(tr::now), _forwarded)
			+ Row(tr::lng_admin_log_filter_messages_edited(tr::now), _edited))
		+ u"</div>"_q;
	const auto grid = [&](const QString &title, auto value) {
		const auto top = TopEntries(_stickers, value, kStickerLimit);
		if (top.empty()) {
			return QString();
		}
		auto result = Heading(title)
			+ u"<table class='sticker-grid' role='presentation' width='100%'>"_q;
		for (auto i = 0; i < int(top.size()); ++i) {
			if (!(i % kStickerColumns)) {
				result += i ? u"</tr><tr>"_q : u"<tr>"_q;
			}
			const auto entry = top[i];
			result += stickerTile(entry->first, entry->second, value(*entry));
		}
		return result + u"</tr></table>"_q;
	};
	auto stickers = grid(tr::lng_conversation_stats_stickers(tr::now),
		[](const auto &entry) { return entry.second.counts.total; });
	stickers += grid(tr::lng_conversation_stats_favorites(tr::now),
		[](const auto &entry) { return entry.second.counts.sent; });
	if (stickers.isEmpty()) {
		stickers = Paragraph(tr::lng_switch_stickers(tr::now) + u" · 0"_q);
	}
	body += u"<div id='stickers'>"_q + stickers + u"</div>"_q;
	body += Paragraph(tr::lng_conversation_stats_scope(tr::now));
	body += Paragraph(tr::lng_conversation_stats_notice(tr::now));

	_html = u"<!doctype html><html><head><meta charset='utf-8'>"
		"<meta http-equiv=\"Content-Security-Policy\" content=\""
		"default-src 'none'; img-src data:; style-src 'unsafe-inline'; "
		"script-src 'unsafe-inline'\">"
		"<meta name='viewport' content='width=device-width, initial-scale=1'>"
		"<title>"_q + title.toHtmlEscaped() + u"</title>"
		"<style>main{font-family:system-ui,sans-serif;max-width:42em;"
		"margin:auto;padding:1em;overflow-wrap:anywhere}"
		"html{color-scheme:light dark}h1,h2,b{color:#1979aa}"
		"h2{font-size:large}td{padding:0.35em}"
		"table table td{padding:0}img{vertical-align:middle}"
		"@media(prefers-color-scheme:dark){h1,h2,b{color:#69c6f7}}"_q
		+ Resource(u"css"_q)
		+ u"</style></head><body><main>"_q
		+ body + u"</main><script type='application/json' id='data'>"_q
		+ _dashboard + u"</script><script>"_q + Resource(u"js"_q)
		+ u"</script></body></html>"_q;
	if (_web && _web->widget()) {
		const auto encoded = QJsonDocument(QJsonArray{ stickers })
			.toJson(QJsonDocument::Compact);
		_web->eval("document.getElementById('stickers').innerHTML="
			+ encoded + "[0]");
		return;
	}
	const auto scroll = _view->verticalScrollBar();
	const auto position = scroll->value();
	_view->setHtml(body);
	scroll->setValue(position);
}

void Conversation::save() {
	FileDialog::GetWritePath(
		window(),
		tr::lng_conversation_stats_export(tr::now),
		u"HTML (*.html)"_q,
		u"conversation-statistics-"_q
			+ QDate::currentDate().toString(Qt::ISODate) + u".html"_q,
		crl::guard(this, [=](QString &&path) {
			_dashboard = dashboardData();
			render();
			const auto bytes = _html.toUtf8();
			auto file = QSaveFile(path);
			if (!file.open(QIODevice::WriteOnly)
				|| file.write(bytes) != bytes.size()
				|| !file.commit()) {
				Ui::Toast::Show(this, tr::lng_stats_export_error(tr::now));
				return;
			}
			Ui::Toast::Show(this, tr::lng_stats_export_done(
				tr::now,
				lt_file,
				QFileInfo(path).fileName()));
		}));
}

} // namespace

bool CanShowConversation(not_null<PeerData*> peer) {
	const auto channel = peer->asChannel();
	return !peer->isRepliesChat()
		&& !peer->isVerifyCodes()
		&& !peer->migrateTo()
		&& peer->allowsForwarding()
		&& (!channel || channel->amParticipant() || !channel->invitePeekExpires());
}

void ShowConversation(not_null<Main::Session*> session, PeerData *peer) {
	const auto panel = new Ui::RpWindow();
	panel->setAttribute(Qt::WA_DeleteOnClose);
	panel->setWindowIcon(QApplication::windowIcon());
	(peer
		? tr::lng_conversation_stats_title()
		: tr::lng_conversation_stats_account()
	) | rpl::on_next([=](const QString &title) {
		panel->setTitle(title);
		panel->setWindowTitle(title);
	}, panel->lifetime());
	const auto active = QApplication::activeWindow();
	const auto screen = active ? active->screen() : panel->screen();
	const auto available = screen->availableGeometry();
	const auto size = st::conversationStatsSize.boundedTo(available.size());
	auto rect = QRect(QPoint(), size);
	rect.moveCenter(available.center());
	panel->setMinimumSize(st::conversationStatsSize / 2);
	panel->setGeometry(rect);
	new QShortcut(Qt::Key_Escape, panel, [=] { panel->close(); });
	Core::App().passcodeLockChanges() | rpl::on_next([=](bool locked) {
		if (locked) {
			panel->hide();
			panel->deleteLater();
		}
	}, panel->lifetime());
	session->account().sessionChanges() | rpl::on_next([=] {
		delete panel;
	}, panel->lifetime());
	new Conversation(panel->body(), session, peer, false);
	panel->show();
	panel->activateWindow();
}

} // namespace Info::Statistics
