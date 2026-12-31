/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "info/statistics/info_conversation_statistics.h"

#include "base/call_delayed.h"
#include "core/application.h"
#include "core/cached_webview_availability.h"
#include "core/file_utilities.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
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
#include "storage/storage_account.h"
#include "ui/emoji_config.h"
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
#include <QtCore/QRegularExpression>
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
constexpr auto kLanguageLimit = 20;
constexpr auto kVocabularyLimit = 32768;
constexpr auto kMaxWordLength = 32;
constexpr auto kStickerColumns = 5;
constexpr auto kAvatarSize = 64;
constexpr auto kColorAssignments = "conversation-stats-palette";
constexpr auto kColorOverrides = "conversation-stats-colors";
constexpr auto kPalette = std::array{
	"#14a88f", "#9064df", "#4085df", "#e9832e", "#d94e70", "#259bc1",
	"#b98614", "#6364c7", "#c65c9f", "#627f9d", "#66973a", "#eb624d",
	"#267d76", "#ae6541", "#b73955", "#944fb5", "#087aae", "#379652",
	"#d66ca6", "#b9771b", "#8b79c3", "#36794c", "#516195", "#816354",
};

[[nodiscard]] QJsonObject ReadColors(
		not_null<Main::Session*> session,
		std::string_view key) {
	return QJsonDocument::fromJson(
		session->local().readPref<QByteArray>(key, QByteArray())).object();
}

void WriteColors(
		not_null<Main::Session*> session,
		std::string_view key,
		const QJsonObject &colors) {
	session->local().writePref<QByteArray>(
		key,
		QJsonDocument(colors).toJson(QJsonDocument::Compact));
}

[[nodiscard]] QString ColorKey(PeerId id) {
	return QString::number(SerializePeerId(id));
}

[[nodiscard]] QString Avatar(const QImage &photo, int size = kAvatarSize) {
	auto buffer = QBuffer();
	buffer.open(QIODevice::WriteOnly);
	const auto image = photo.scaled(
		size, size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
	return image.save(&buffer, "PNG")
		? u"data:image/png;base64,"_q + QString::fromLatin1(
			buffer.data().toBase64())
		: QString();
}

rpl::event_stream<Main::Session*> ColorChanges;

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
	std::map<QDate, Counts> months;
	MTPDocument document;
	QString emoji;
	std::shared_ptr<Data::DocumentMedia> media;
};

[[nodiscard]] bool CommonWord(QStringView word) {
	static const auto words = u" a an and are as at be been but by can could "
		"did do does for from had has have he her here him his how i if in is "
		"it its me my of on or our she so some than that the their them then "
		"there these they this those to too up us was we were what when where "
		"which who will with would you your "_q;
	return words.contains(u' ' + word.toString() + u' ');
}

using Frequencies = std::map<QString, int64>;

struct Language {
	std::array<Frequencies, 3> counts;
	bool limited = false;

	void add(int category, const QString &entry, int64 amount = 1) {
		auto &frequency = counts[category];
		const auto position = frequency.lower_bound(entry);
		if (position != frequency.end() && position->first == entry) {
			position->second += amount;
		} else if (frequency.size() < kVocabularyLimit) {
			frequency.emplace_hint(position, entry, amount);
		} else {
			limited = true;
		}
	}

	void count(const QString &text) {
		static const auto pattern = QRegularExpression(
			uR"(\p{L}[\p{L}\p{M}]*(?:['’]\p{L}[\p{L}\p{M}]*)*)"_q);
		auto matches = pattern.globalMatch(text);
		auto older = QString();
		auto previous = QString();
		auto end = qsizetype(0);
		while (matches.hasNext()) {
			const auto match = matches.next();
			const auto gap = QStringView(text).mid(end, match.capturedStart() - end);
			end = match.capturedEnd();
			if (!gap.trimmed().isEmpty() || gap.contains(u'\n')) {
				older.clear();
				previous.clear();
			}
			if (match.capturedLength() > kMaxWordLength) {
				older.clear();
				previous.clear();
				continue;
			}
			const auto word = match.captured().toCaseFolded();
			add(0, word);
			if (!previous.isEmpty()) {
				add(1, previous + u' ' + word);
				if (!older.isEmpty()) {
					add(1, older + u' ' + previous + u' ' + word);
				}
			}
			older = std::move(previous);
			previous = word;
		}
		const auto finish = text.constData() + text.size();
		for (auto start = text.constData(); start != finish;) {
			auto length = 0;
			if (const auto emoji = Ui::Emoji::Find(start, finish, &length)) {
				add(2, emoji->text());
				start += length;
			} else {
				++start;
			}
		}
	}
};

struct Summary {
	std::optional<Language> language;
	bool stickerHistoryComplete = true;
	bool writingComplete = true;
	int64 textMessages = 0;
	int64 characters = 0;
	int64 questions = 0;
	int64 longestText = 0;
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
	stream << quint32(4) << QTimeZone::systemTimeZoneId()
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
		stream << quint32(sticker.months.size());
		for (const auto &[month, counts] : sticker.months) {
			stream << month << counts.total << counts.sent;
		}
	}
	stream << summary.stickerHistoryComplete << summary.writingComplete
		<< summary.textMessages << summary.characters << summary.questions
		<< summary.longestText;
	stream << summary.language.has_value();
	if (summary.language) {
		stream << summary.language->limited;
		for (const auto &category : summary.language->counts) {
			stream << quint32(category.size());
			for (const auto &[term, count] : category) {
				stream << term << count;
			}
		}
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
	if ((version < 1 || version > 4) || zone != QTimeZone::systemTimeZoneId() || result.top <= 0) {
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
		if (version >= 2) {
			auto entries = quint32();
			stream >> entries;
			while (entries-- && stream.status() == QDataStream::Ok) {
				auto month = QDate();
				auto counts = Counts();
				stream >> month >> counts.total >> counts.sent;
				sticker.months.emplace(month, counts);
			}
		}
		result.stickers.emplace(id, std::move(sticker));
	}
	if (version >= 2) {
		stream >> result.stickerHistoryComplete;
	} else {
		result.stickerHistoryComplete = result.stickers.empty();
	}
	if (version >= 3) {
		stream >> result.writingComplete >> result.textMessages
			>> result.characters >> result.questions >> result.longestText;
	} else {
		result.writingComplete = false;
	}
	if (version >= 4) {
		auto enabled = false;
		stream >> enabled;
		if (enabled) {
			auto &language = result.language.emplace();
			stream >> language.limited;
			for (auto &category : language.counts) {
				auto entries = quint32();
				stream >> entries;
				if (entries > kVocabularyLimit) {
					return {};
				}
				while (entries-- && stream.status() == QDataStream::Ok) {
					auto term = QString();
					auto count = int64();
					stream >> term >> count;
					category.emplace(std::move(term), count);
				}
			}
		}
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
	auto top = std::vector<decltype(std::addressof(*range.begin()))>();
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
		{ u"recap"_q, tr::lng_conversation_stats_recap(tr::now) },
		{ u"messages"_q, tr::lng_conversation_stats_messages(tr::now) },
		{ u"conversations"_q, tr::lng_conversation_stats_conversations(tr::now) },
		{ u"chartColor"_q, tr::lng_conversation_stats_chartcolor(tr::now) },
		{ u"colorScope"_q, tr::lng_conversation_stats_colorscope(tr::now) },
		{ u"customColor"_q, tr::lng_conversation_stats_customcolor(tr::now) },
		{ u"isolate"_q, tr::lng_conversation_stats_isolate(tr::now) },
		{ u"showAll"_q, tr::lng_conversation_stats_showall(tr::now) },
		{ u"showSeries"_q, tr::lng_conversation_stats_showseries(tr::now) },
		{ u"hideSeries"_q, tr::lng_conversation_stats_hideseries(tr::now) },
		{ u"resetColor"_q, tr::lng_conversation_stats_resetcolor(tr::now) },
		{ u"longest"_q, tr::lng_conversation_stats_longest(tr::now) },
		{ u"span"_q, tr::lng_conversation_stats_span(tr::now) },
		{ u"volume"_q, tr::lng_conversation_stats_volume(tr::now) },
		{ u"outgoing"_q, tr::lng_conversation_stats_outgoing(tr::now) },
		{ u"senders"_q, tr::lng_conversation_stats_senders(tr::now) },
		{ u"byPerson"_q, tr::lng_conversation_stats_byperson(tr::now) },
		{ u"toPeople"_q, tr::lng_conversation_stats_topeople(tr::now) },
		{ u"fromPeople"_q, tr::lng_conversation_stats_frompeople(tr::now) },
		{ u"leaderboard"_q, tr::lng_conversation_stats_leaderboard(tr::now) },
		{ u"recipients"_q, tr::lng_conversation_stats_recipients(tr::now) },
		{ u"sendersSticker"_q, tr::lng_conversation_stats_senderssticker(tr::now) },
		{ u"sentShare"_q, tr::lng_conversation_stats_sentshare(tr::now) },
		{ u"receivedShare"_q, tr::lng_conversation_stats_receivedshare(tr::now) },
		{ u"more"_q, tr::lng_credits_more_options(tr::now) },
		{ u"nightMode"_q, tr::lng_menu_night_mode(tr::now) },
		{ u"podium"_q, tr::lng_conversation_stats_podium(tr::now) },
		{ u"timeline"_q, tr::lng_conversation_stats_timeline(tr::now) },
		{ u"insideJokes"_q, tr::lng_conversation_stats_insidejokes(tr::now) },
		{ u"historyLimited"_q, tr::lng_conversation_stats_historylimited(tr::now) },
		{ u"chooseSticker"_q, tr::lng_conversation_stats_choosesticker(tr::now) },
		{ u"sharedWith"_q, tr::lng_conversation_stats_sharedwith(tr::now) },
		{ u"noShared"_q, tr::lng_conversation_stats_noshared(tr::now) },
		{ u"monthlyFavorites"_q, tr::lng_conversation_stats_monthlyfavorites(tr::now) },
		{ u"words"_q, tr::lng_conversation_stats_words(tr::now) },
		{ u"writing"_q, tr::lng_conversation_stats_writing(tr::now) },
		{ u"writingLimited"_q, tr::lng_conversation_stats_writinglimited(tr::now) },
		{ u"avgText"_q, tr::lng_conversation_stats_avgtext(tr::now) },
		{ u"longestText"_q, tr::lng_conversation_stats_longesttext(tr::now) },
		{ u"questions"_q, tr::lng_conversation_stats_questions(tr::now) },
		{ u"uniqueStickers"_q, tr::lng_conversation_stats_uniquestickers(tr::now) },
		{ u"close"_q, tr::lng_close(tr::now) },
		{ u"activeDays"_q, tr::lng_conversation_stats_days(tr::now) },
		{ u"export"_q, tr::lng_conversation_stats_export(tr::now) },
		{ u"account"_q, tr::lng_conversation_stats_account(tr::now) },
		{ u"wordFilter"_q, tr::lng_conversation_stats_scanwordfilter(tr::now) },
		{ u"phrases"_q, tr::lng_conversation_stats_phrases(tr::now) },
		{ u"emojis"_q, tr::lng_conversation_stats_emojis(tr::now) },
		{ u"languageLimited"_q, tr::lng_conversation_stats_languagelimited(tr::now) },
		{ u"phraseDefinition"_q, tr::lng_conversation_stats_phrasedefinition(tr::now) },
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
		{ u"countMode"_q, tr::lng_conversation_stats_countmode(tr::now) },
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
	void showScanProgress();
	void requestDialogs(int date, int id, MTPInputPeer offset);
	void startHistory();
	void readSummary(bool legacy);
	void saveSummary(QByteArray bytes);
	void beginScan();
	void connectMessages(PeerId sender, TimeId time);
	void mergeChat();
	void requestHistory();
	void nextHistory();
	void historyFailed(const QString &reason);
	void count(const MTPDmessage &message);
	void countDocument(
		const MTPDocument &document,
		bool outgoing,
		QDate date);
	void finish(bool partial);
	void updatePhotos();
	void assignColors();
	[[nodiscard]] QJsonObject seriesColors() const;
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
	bool _findingChats = false;
	bool _failed = false;
	bool _finished = false;
	bool _usedCache = false;
	int _boundary = 0;
	int _added = 0;
	int _previousCount = 0;
	int _messagesRead = 0;
	int _messageTotal = 0;
	int _cachedChats = 0;
	int _scannedChats = 0;
	int _updatedChats = 0;
	int _failedChats = 0;
	QStringList _scanIssues;
	QString _waiting;
	PeerId _previousSender = 0;
	TimeId _previousTime = 0;
	Summary _batch;
	const QString _title;
	QTextBrowser *_view = nullptr;
	Ui::RoundButton *_action = nullptr;
	Fn<void(QPoint)> _showMenu;
	rpl::variable<bool> _dashboardReady = false;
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
	bool _stickerHistoryComplete = true;
	bool _writingComplete = true;
	Language _language;
	int64 _textMessages = 0;
	int64 _characters = 0;
	int64 _questions = 0;
	int64 _longestText = 0;
	std::map<DocumentId, std::vector<std::pair<PeerId, Counts>>> _stickerPeople;
	struct StickerExchange {
		std::vector<std::pair<DocumentId, Counts>> favorites;
	};
	std::map<PeerId, StickerExchange> _stickerExchanges;
	std::vector<Sticker*> _pending;
	base::flat_set<DocumentId> _extraStickers;
	std::vector<PeerData*> _series;
	std::map<int, std::shared_ptr<QImage>> _pendingPhotos;
	std::map<int, QString> _avatars;
	std::shared_ptr<QImage> _profilePhoto;
	QString _profileAvatar;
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
	_showMenu = [=](QPoint position) {
		const auto popup = new Ui::PopupMenu(this, st::popupMenuWithIcons);
		popup->addAction(tr::lng_conversation_stats_rebuild(tr::now), [=] {
			crl::on_main(this, [=] {
				hide();
				deleteLater();
				(new Conversation(parent, session, peer, true))->show();
			});
		}, &st::menuIconRestore);
		if (_finished && _partial) {
			popup->addAction(tr::lng_conversation_stats_scanresume(tr::now), [=] {
				crl::on_main(this, [=] {
					hide();
					deleteLater();
					(new Conversation(parent, session, peer, false))->show();
				});
			}, &st::menuIconRestore);
		}
		popup->popup(position);
	};
	menu->setClickedCallback([=] {
		_showMenu(menu->mapToGlobal(menu->rect().bottomRight()));
	});
	_action->setClickedCallback([=] {
		_api.request(_requestId).cancel();
		finish(true);
	});
	paintRequest() | rpl::on_next([=](QRect clip) {
		QPainter(this).fillRect(clip, st::windowBg);
	}, lifetime());
	rpl::combine(
		parent->sizeValue(),
		_action->sizeValue(),
		_dashboardReady.value()
	) | rpl::on_next([=](QSize size, QSize action, bool ready) {
		resize(size);
		const auto skip = st::conversationStatsPadding;
		const auto height = std::max(menu->height(), action.height());
		const auto top = ready ? 0 : (height + skip);
		_action->setVisible(!ready);
		menu->setVisible(!ready);
		_action->moveToRight(2 * skip + menu->width(), (height + skip - action.height()) / 2);
		menu->moveToRight(skip, (height + skip - menu->height()) / 2);
		_view->setGeometry(0, top, size.width(), size.height() - top);
		if (_web && _web->widget()) {
			_web->widget()->setGeometry(_view->geometry());
		}
	}, lifetime());

	if (peer) {
		_chats.push_back({ peer });
	}
	_findingChats = _account;
	showScanProgress();
	showDashboard();
	if (_account) {
		requestDialogs(0, 0, MTP_inputPeerEmpty());
	} else {
		startHistory();
	}
}

[[nodiscard]] bool IncludeInAccount(not_null<PeerData*> peer) {
	return peer->isUser()
		&& !peer->isSelf()
		&& !peer->isBot()
		&& !peer->isServiceUser()
		&& CanShowConversation(peer);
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
			_scanIssues.push_back(tr::lng_conversation_stats_dialogerror(tr::now));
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
				_scanIssues.push_back(tr::lng_conversation_stats_dialogerror(tr::now));
			}
		});
		if (result.type() == mtpc_messages_dialogsSlice && last && !_partial) {
			showScanProgress();
			requestDialogs(lastDate, lastId, last->input());
		} else {
			startHistory();
		}
	}).fail([=](const MTP::Error &error) {
		_partial = true;
		if (!MTP::IgnoreError(error)) {
			_scanIssues.push_back(tr::lng_conversation_stats_dialogerror(tr::now)
				+ u" · "_q + error.type());
		}
		startHistory();
	}).send();
}

void Conversation::startHistory() {
	if (_index == _chats.size()) {
		finish(false);
		return;
	}
	_findingChats = false;
	_current = _chats[_index].peer;
	_failed = false;
	if (_rebuild) {
		beginScan();
		return;
	}
	readSummary(false);
}

void Conversation::readSummary(bool legacy) {
	const auto key = Data::ConversationCacheKey(_current->id, _account);
	const auto weak = base::make_weak(this);
	auto &cache = legacy
		? _session->data().cache()
		: _session->local().statisticsCache();
	cache.get(key, [=](QByteArray &&bytes) {
		if (!legacy && bytes.isEmpty()) {
			crl::on_main(weak, [=] {
				if (!_finished) {
					readSummary(true);
				}
			});
			return;
		}
		auto summary = Decode(bytes);
		crl::on_main(weak, [=, summary = std::move(summary)]() mutable {
			if (_finished) {
				return;
			}
			const auto top = _chats[_index].top;
			if (summary.top
				&& summary.language.has_value()
				&& (!_account || top >= summary.top)) {
				_batch = std::move(summary);
				if (legacy) {
					saveSummary(bytes);
				}
				if (_account && top == _batch.top) {
					_usedCache = true;
					++_cachedChats;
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

void Conversation::saveSummary(QByteArray bytes) {
	const auto peer = _chats[_index].peer->id;
	const auto key = Data::ConversationCacheKey(peer, _account);
	if (bytes.isEmpty() || bytes.size() >= Storage::Cache::details::kDataSizeLimit) {
		Ui::Toast::Show(this, tr::lng_conversation_stats_savefailed(tr::now));
		return;
	}
	auto &local = _session->local();
	local.writePref<int>(Data::ConversationCheckpointKey(peer, _account), _batch.top);
	const auto weak = base::make_weak(this);
	local.statisticsCache().put(key, std::move(bytes), [=](Storage::Cache::Error error) {
		crl::on_main(weak, [=] {
			if (error.type == Storage::Cache::Error::Type::None) {
				_session->data().cache().remove(key);
			} else {
				Ui::Toast::Show(this, tr::lng_conversation_stats_savefailed(tr::now));
			}
		});
	});
}

void Conversation::beginScan() {
	if (!_batch.language) {
		_batch.language.emplace();
	}
	_messagesRead = 0;
	_messageTotal = 0;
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

void Conversation::showScanProgress() {
	const auto discovery = _findingChats;
	const auto total = int(_chats.size());
	const auto ready = _cachedChats + _updatedChats + _scannedChats;
	const auto border = st::windowBgOver->c.name();
	const auto accent = st::windowActiveTextFg->c.name();
	const auto muted = st::windowSubTextFg->c.name();
	const auto bar = [&](const QString &label, int maximum, int value, int cached) {
		const auto attributes = maximum
			? u" aria-valuenow='%1' aria-valuemin='0' aria-valuemax='%2'"_q
				.arg(std::clamp(value, 0, maximum)).arg(maximum)
			: QString();
		const auto width = [&](int part) {
			return QString::number(maximum ? std::clamp(100 * int64(part) / maximum,
				int64(0), int64(100)) : 0);
		};
		return u"<div class='track %1' role='progressbar' aria-label='%2'%3>"
			"<i class='cache' style='width:%4%'></i>"
			"<i class='read' style='width:%5%'></i></div>"_q
			.arg(maximum ? QString() : u"unknown"_q,
				label.toHtmlEscaped(),
				attributes,
				width(cached),
				width(value - cached));
	};
	const auto count = [](auto key, int value) {
		return key(tr::now, lt_amount, Number(value));
	};
	const auto stages = [&](bool first) {
		return u"<div class='stages'><b class='%1'>%2</b> › "
			"<b class='%3'>%4</b> › %5</div>"_q.arg(
				first ? u"active"_q : QString(),
				tr::lng_conversation_stats_scanfind(tr::now).toHtmlEscaped(),
				first ? QString() : u"active"_q,
				tr::lng_conversation_stats_scanread(tr::now).toHtmlEscaped(),
				tr::lng_conversation_stats_scanprepare(tr::now).toHtmlEscaped());
	};
	const auto title = discovery
		? tr::lng_conversation_stats_dialogs(tr::now)
		: tr::lng_conversation_stats_scanready(
			tr::now, lt_ready, Number(ready), lt_total, Number(total));
	auto body = u"<header>%1<span>%2</span></header><article>"_q.arg(
		tr::lng_conversation_stats_title(tr::now).toHtmlEscaped(),
		_title.toHtmlEscaped())
		+ stages(discovery) + u"<h1>"_q + title.toHtmlEscaped() + u"</h1>"_q;
	if (_account) {
		body += Paragraph(tr::lng_conversation_stats_directscope(tr::now));
	}
	if (discovery) {
		body += bar(title, 0, 0, 0)
			+ Paragraph(count(tr::lng_conversation_stats_scanfound, total));
	} else {
		body += bar(title, total, ready, _cachedChats)
			+ u"<div class='legend'>"_q;
		const auto legend = [](const QString &kind, const QString &label) {
			return u"<span><i class='%1'></i>%2</span>"_q
				.arg(kind, label.toHtmlEscaped());
		};
		body += legend(u"cache"_q, count(
			tr::lng_conversation_stats_scanfromcache, _cachedChats))
			+ legend(u"read"_q, count(
				tr::lng_conversation_stats_scanupdated, _updatedChats))
			+ legend(u"read"_q, count(
				tr::lng_conversation_stats_scancompleted, _scannedChats))
			+ legend(u"left"_q, count(
				tr::lng_conversation_stats_scanremaining, total - _index));
		if (_failedChats) {
			body += legend(u"left"_q, count(
				tr::lng_conversation_stats_scanfailed, _failedChats));
		}
		body += u"</div>"_q;
		if (_current && _index < total) {
			const auto known = _boundary == 0 && _messageTotal > 0;
			const auto read = known
				? tr::lng_conversation_stats_scanmessagestotal(
					tr::now, lt_ready, Number(_messagesRead),
					lt_total, Number(_messageTotal))
				: count(tr::lng_conversation_stats_scanmessages, _messagesRead);
			const auto scanning = _boundary
				? tr::lng_conversation_stats_scannew(tr::now)
				: (_current != _chats[_index].peer.get())
				? tr::lng_conversation_stats_scanolder(tr::now)
				: known ? QString()
				: tr::lng_conversation_stats_scannototal(tr::now);
			body += u"<section>"_q + Heading(Name(_chats[_index].peer))
				+ Paragraph(read) + bar(read, known ? _messageTotal : 0,
					_messagesRead, 0) + Paragraph(scanning) + u"</section>"_q;
		}
	}
	if (!_waiting.isEmpty()) {
		body += Paragraph(_waiting);
	}
	body += Paragraph(tr::lng_conversation_stats_scanlanguageon(tr::now))
		+ Paragraph(tr::lng_conversation_stats_scanbackground(tr::now));
	body += u"</article>"_q;
	_html = u"<!doctype html><meta charset='utf-8'>"
		"<meta name='viewport' content='width=device-width, initial-scale=1'>"
		"<meta http-equiv='Content-Security-Policy' "
		"content=\"default-src 'none'; style-src 'unsafe-inline'\">"
		"<style>body{margin:0;padding:24px;color:%1;background:%2;"
		"font:14px/1.45 system-ui,sans-serif;font-variant-numeric:tabular-nums}"
		"main{max-width:620px;margin:12px auto;border:1px solid %3;border-radius:16px}"
		"header{padding:14px 20px;border-bottom:1px solid %3;font-weight:650;"
		"display:flex;justify-content:space-between;gap:12px;flex-wrap:wrap}"
		"article{padding:20px}p,header span,.stages,.legend{color:%4}"
		"h1{font-size:26px;margin:7px 0}h2{font-size:15px;margin:0}"
		"p{margin:6px 0}.stages{font-size:12px}.active{color:%5}"
		".track{height:9px;display:flex;background:%3;border-radius:8px;"
		"overflow:hidden;margin:12px 0 8px}.cache{background:#75aaa0}"
		".read{background:%5}.left{background:%3}"
		".unknown .read{width:26%!important;border-radius:8px}"
		"@media(prefers-reduced-motion:no-preference){"
		".unknown .read{animation:move 2s ease-in-out infinite alternate}}"
		"@keyframes move{to{transform:translateX(280%)}}"
		".legend{display:flex;gap:8px 14px;flex-wrap:wrap;font-size:12px}"
		".legend i{display:inline-block;width:7px;height:7px;"
		"border-radius:8px;margin-inline-end:5px}"
		"section{padding:12px;margin:14px 0;background:%3;border-radius:10px}"
		"section .track{background:%2;height:6px}"
		"</style><main>"_q.arg(
			st::windowFg->c.name(),
			st::windowBg->c.name(),
			border,
			muted,
			accent) + body + u"</main>"_q;
	_view->setHtml(body);
	if (_web && _web->widget()) {
		const auto encoded = QJsonDocument(QJsonArray{ body })
			.toJson(QJsonDocument::Compact);
		_web->eval("document.querySelector('main').innerHTML=" + encoded + "[0]");
	}
}

void Conversation::requestHistory() {
	showScanProgress();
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
			historyFailed(tr::lng_conversation_stats_pageerror(tr::now));
		}, [&](const auto &data) {
			if (!_account) {
				_session->data().processUsers(data.vusers());
				_session->data().processChats(data.vchats());
			}
			if (!_current->allowsForwarding()) {
				historyFailed(tr::lng_conversation_stats_protected(tr::now));
				return;
			}
			const auto primary = (_current == _chats[_index].peer);
			if (primary && !_offset) {
				if constexpr (requires { data.vcount(); }) {
					_batch.serverCount = data.is_inexact() ? 0 : data.vcount().v;
					_messageTotal = _batch.serverCount;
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
				++_messagesRead;
				if (primary) {
					_batch.top = std::max(_batch.top, id);
					++_added;
				}
				if (!next || id < next) {
					next = id;
				}
				if (message.type() == mtpc_message) {
					count(message.c_message());
				} else if (primary && !_boundary
					&& message.type() == mtpc_messageService) {
					const auto &action = message.c_messageService().vaction();
					if (action.type() == mtpc_messageActionChannelMigrateFrom) {
						const auto &data = action.c_messageActionChannelMigrateFrom();
						_migrated = _session->data().chat(data.vchat_id().v);
					}
				}
			}
			if (!_boundary && !next && !data.vmessages().v.isEmpty()) {
				historyFailed(tr::lng_conversation_stats_pageerror(tr::now));
			}
		});
		if (next > 1 && result.type() != mtpc_messages_messages) {
			_offset = next;
			requestHistory();
		} else if (_boundary && !_failed && (!reached
			|| (_previousCount && _batch.serverCount
				&& _batch.serverCount != _previousCount + _added))) {
			_batch = {};
			beginScan();
		} else {
			nextHistory();
		}
	}).fail([=](const MTP::Error &error) {
		if (MTP::IsFloodError(error)) {
			const auto seconds = error.type().section(u'_', -1).toInt();
			if (seconds > 0) {
				_waiting = tr::lng_conversation_stats_retry(
					tr::now, lt_amount, Number(seconds));
				showScanProgress();
				base::call_delayed(crl::time(seconds) * 1000, this, [=] {
					if (!_finished) {
						_waiting.clear();
						requestHistory();
					}
				});
				return;
			}
		}
		historyFailed(MTP::IgnoreError(error) ? QString() : error.type());
		nextHistory();
	}).handleFloodErrors().send();
}

void Conversation::historyFailed(const QString &reason) {
	_failed = true;
	if (!reason.isEmpty()) {
		_scanIssues.push_back(Name(_chats[_index].peer)
			+ u" · "_q + ((_current == _chats[_index].peer.get())
				? QString()
				: tr::lng_conversation_stats_scanolder(tr::now) + u" · "_q)
			+ reason);
	}
}

void Conversation::nextHistory() {
	if (!_failed && _migrated && _migrated->allowsForwarding()) {
		_current = base::take(_migrated);
		_messageTotal = 0;
		_messagesRead = 0;
		_offset = 0;
		requestHistory();
		return;
	}
	if (_failed) {
		++_failedChats;
	} else if (_boundary && !_added) {
		++_cachedChats;
	} else if (_boundary) {
		++_updatedChats;
	} else {
		++_scannedChats;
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
			saveSummary(Encode(_batch));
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
	_stickerHistoryComplete &= _batch.stickerHistoryComplete;
	_writingComplete &= _batch.writingComplete;
	if (_batch.language) {
		_language.limited |= _batch.language->limited;
		for (auto i = 0; i != int(_language.counts.size()); ++i) {
			for (const auto &[term, count] : _batch.language->counts[i]) {
				_language.add(i, term, count);
			}
		}
	}
	_textMessages += _batch.textMessages;
	_characters += _batch.characters;
	_questions += _batch.questions;
	_longestText = std::max(_longestText, _batch.longestText);
	if (_account) {
		for (const auto &[id, sticker] : _batch.stickers) {
			_stickerPeople[id].emplace_back(chat.peer->id, sticker.counts);
		}
	}
	if (chat.peer->isUser() && !chat.peer->isSelf() && !chat.peer->isBot()) {
		auto &exchange = _stickerExchanges[chat.peer->id];
		const auto favorites = TopEntries(_batch.stickers, [](const auto &entry) {
			const auto &counts = entry.second.counts;
			return counts.sent && counts.sent < counts.total ? counts.total : 0;
		}, kStickerLimit);
		for (const auto entry : favorites) {
			exchange.favorites.emplace_back(entry->first, entry->second.counts);
		}
	}
	_stickers.merge(_batch.stickers);
	for (const auto &[id, sticker] : _batch.stickers) {
		auto &counts = _stickers[id].counts;
		counts.total += sticker.counts.total;
		counts.sent += sticker.counts.sent;
		for (const auto &[month, counts] : sticker.months) {
			auto &combined = _stickers[id].months[month];
			combined.total += counts.total;
			combined.sent += counts.sent;
		}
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
	if (outgoing) {
		const auto text = qs(message.vmessage()).trimmed();
		if (!text.isEmpty()) {
			const auto length = int64(text.size());
			if (_batch.language) {
				_batch.language->count(text);
			}
			++_batch.textMessages;
			_batch.characters += length;
			_batch.questions += text.endsWith(u'?') || text.endsWith(u'？')
				|| text.endsWith(u'؟');
			_batch.longestText = std::max(_batch.longestText, length);
		}
	}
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
			countDocument(*document, outgoing, date);
		}
	}
}

void Conversation::countDocument(
		const MTPDocument &document,
		bool outgoing,
		QDate date) {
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
			sticker.months[QDate(date.year(), date.month(), 1)].add(outgoing);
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
	_web.reset();
	_finished = true;
	_partial |= partial;
	if (partial && _index < _chats.size()) {
		mergeChat();
	}
	if (!_account && _chats.front().peer->isUser()) {
		_activity.try_emplace(_chats.front().peer->id);
	}
	for (const auto &[id, activity] : _activity) {
		const auto peer = _session->data().peer(id);
		const auto photo = peer->activeUserpicView().cloud;
		if (photo && !photo->isNull()) {
			_avatars.emplace(int(_series.size()), Avatar(*photo));
		}
		_series.push_back(peer);
	}
	_profilePhoto = _session->user()->createUserpicView().cloud;
	updatePhotos();
	assignColors();
	ColorChanges.events() | rpl::on_next([=](Main::Session *session) {
		if (session == _session.get() && _web) {
			_web->eval("window.updateSeriesColors?.("
				+ QJsonDocument(seriesColors()).toJson(QJsonDocument::Compact)
				+ ")");
		}
	}, lifetime());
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
	if (_profilePhoto && !_profilePhoto->isNull()) {
		_profileAvatar = Avatar(*_profilePhoto, 320);
		_profilePhoto.reset();
		if (_web && !_profileAvatar.isEmpty()) {
			_web->eval("window.updateProfileAvatar?.('"
				+ _profileAvatar.toLatin1() + "')");
		}
	}
	auto changes = QJsonObject();
	std::erase_if(_pendingPhotos, [&](const auto &entry) {
		const auto &[index, photo] = entry;
		if (photo->isNull()) {
			return false;
		}
		const auto avatar = Avatar(*photo);
		_avatars.emplace(index, avatar);
		changes.insert(QString::number(index), avatar);
		return true;
	});
	if (_web && !changes.isEmpty()) {
		_web->eval("window.updateAvatars?.("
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
	return u"<td data-sticker='"_q + QString::number(id)
		+ u"' width='20%' align='center' valign='bottom'><span>"_q
		+ image + u"</span><br><b>"_q + Number(value) + u"</b></td>"_q;
}

void Conversation::assignColors() {
	auto colors = ReadColors(_session, kColorAssignments);
	auto use = std::array<int, kPalette.size()>();
	for (const auto &value : colors) {
		const auto index = value.toInt(-1);
		if (index >= 0 && index < int(use.size())) {
			++use[index];
		}
	}
	auto changed = false;
	auto ranked = std::vector<std::pair<PeerId, int64>>();
	for (const auto &[id, activity] : _activity) {
		auto total = int64(0);
		for (const auto &[date, count] : activity.days) {
			total += count.total;
		}
		ranked.emplace_back(id, total);
	}
	std::ranges::stable_sort(ranked, std::greater<>(), [](const auto &entry) {
		return entry.second;
	});
	for (const auto &[id, total] : ranked) {
		const auto key = ColorKey(id);
		const auto previous = colors.value(key).toInt(-1);
		if (previous >= 0 && previous < int(use.size())) {
			continue;
		}
		const auto index = int(std::ranges::min_element(use) - use.begin());
		colors.insert(key, index);
		++use[index];
		changed = true;
	}
	if (changed) {
		WriteColors(_session, kColorAssignments, colors);
	}
}

QJsonObject Conversation::seriesColors() const {
	const auto assignments = ReadColors(_session, kColorAssignments);
	const auto overrides = ReadColors(_session, kColorOverrides);
	auto result = QJsonObject();
	for (auto i = 0; i != int(_series.size()); ++i) {
		const auto key = ColorKey(_series[i]->id);
		const auto index = std::clamp(
			assignments.value(key).toInt(),
			0,
			int(kPalette.size()) - 1);
		const auto automatic = QString::fromLatin1(kPalette[index]);
		const auto custom = overrides.value(key).toString();
		result.insert(QString::number(i), QJsonObject{
			{ u"automatic"_q, automatic },
			{ u"color"_q, custom.isEmpty() ? automatic : custom },
		});
	}
	return result;
}

QString Conversation::dashboardData() const {
	const auto colors = seriesColors();
	auto palette = QJsonArray();
	for (const auto color : kPalette) {
		palette.append(QString::fromLatin1(color));
	}
	auto series = QJsonArray();
	auto indices = std::map<PeerId, int>();
	for (const auto &[id, activity] : _activity) {
		const auto peer = _session->data().peer(id);
		const auto fallback = peer->name().isEmpty() && !activity.name.isEmpty();
		const auto color = colors.value(QString::number(int(series.size()))).toObject();
		const auto avatar = _avatars.find(int(series.size()));
		auto days = QJsonArray();
		for (const auto &[date, counts] : activity.days) {
			days.append(QJsonArray{
				date.toString(Qt::ISODate),
				counts.total,
				counts.sent,
			});
		}
		indices.emplace(id, int(series.size()));
		series.append(QJsonObject{
			{ u"name"_q, (!_account && peer->isSelf())
				? tr::lng_from_you(tr::now)
				: fallback ? activity.name : Name(peer) },
			{ u"color"_q, color.value(u"color"_q) },
			{ u"automatic"_q, color.value(u"automatic"_q) },
			{ u"avatar"_q, avatar == _avatars.end() ? QString() : avatar->second },
			{ u"hasPhoto"_q, peer->hasUserpic() },
			{ u"days"_q, days },
			{ u"starts"_q, activity.starts },
			{ u"median"_q, activity.medianMinutes() },
		});
	}
	auto hours = QJsonArray();
	for (const auto count : _hours) {
		hours.append(count);
	}
	const auto stickerValue = [](const Counts &counts, bool outgoing) {
		return outgoing ? counts.sent : counts.total - counts.sent;
	};
	auto timeline = QJsonArray();
	auto featured = base::flat_set<DocumentId>();
	auto stickerSent = int64(0);
	auto monthly = QJsonArray();
	for (const auto outgoing : { true, false }) {
		auto winners = std::map<QDate, std::pair<DocumentId, int64>>();
		for (const auto &[id, sticker] : _stickers) {
			if (outgoing) {
				stickerSent += sticker.counts.sent;
			}
			for (const auto &[month, counts] : sticker.months) {
				const auto count = stickerValue(counts, outgoing);
				if (count > winners[month].second) {
					winners[month] = { id, count };
				}
			}
		}
		auto months = QJsonArray();
		for (const auto &[month, winner] : winners) {
			const auto [id, count] = winner;
			if (count) {
				featured.emplace(id);
				months.append(QJsonArray{
					month.toString(Qt::ISODate),
					QString::number(id),
					count,
				});
			}
		}
		monthly.append(months);
		for (const auto entry : TopEntries(_stickers, [&](const auto &entry) {
			return stickerValue(entry.second.counts, outgoing);
		}, kStickerLimit)) {
			featured.emplace(entry->first);
		}
	}
	for (const auto id : featured) {
		const auto &sticker = _stickers.at(id);
		auto months = QJsonArray();
		for (const auto &[month, counts] : sticker.months) {
			months.append(QJsonArray{
				month.toString(Qt::ISODate),
				counts.total,
				counts.sent,
			});
		}
		auto people = QJsonArray();
		if (_account) {
			for (const auto &[peer, counts] : _stickerPeople.at(id)) {
				people.append(QJsonArray{
					indices.at(peer),
					counts.sent,
					counts.total - counts.sent,
				});
			}
		}
		timeline.append(QJsonObject{
			{ u"people"_q, people },
			{ u"id"_q, QString::number(id) },
			{ u"emoji"_q, sticker.emoji },
			{ u"total"_q, sticker.counts.total },
			{ u"sent"_q, sticker.counts.sent },
			{ u"months"_q, months },
		});
	}
	auto unique = std::map<PeerId, int>();
	for (const auto &[document, people] : _stickerPeople) {
		if (people.size() == 1) {
			++unique[people.front().first];
		}
	}
	auto exchanges = QJsonArray();
	for (const auto &[id, exchange] : _stickerExchanges) {
		if (exchange.favorites.empty()) {
			continue;
		}
		auto favorites = QJsonArray();
		for (const auto &[document, counts] : exchange.favorites) {
			const auto &sticker = _stickers.at(document);
			favorites.append(QJsonArray{
				QString::number(document),
				sticker.emoji,
				counts.sent,
				counts.total - counts.sent,
			});
		}
		exchanges.append(QJsonObject{
			{ u"index"_q, indices.at(id) },
			{ u"unique"_q, unique[id] },
			{ u"favorites"_q, favorites },
		});
	}
	auto rankings = QJsonArray();
	for (auto i = 0; i != int(_language.counts.size()); ++i) {
		auto entries = QJsonArray();
		const auto rank = [=](const auto &entry) -> int64 {
			if (i == 0 && CommonWord(entry.first)) {
				return 0;
			}
			if (i == 1) {
				const auto words = entry.first.split(u' ');
				if (std::ranges::all_of(words, [](const QString &word) {
					return CommonWord(word);
				})) {
					return 0;
				}
			}
			return entry.second;
		};
		for (const auto entry : TopEntries(_language.counts[i], rank, kLanguageLimit)) {
			entries.append(QJsonArray{ entry->first, entry->second });
		}
		rankings.append(entries);
	}
	const auto data = QJsonObject{
		{ u"stickerHistoryComplete"_q, _stickerHistoryComplete },
		{ u"writing"_q, QJsonObject{
			{ u"complete"_q, _writingComplete },
			{ u"count"_q, _textMessages },
			{ u"characters"_q, _characters },
			{ u"questions"_q, _questions },
			{ u"longest"_q, _longestText },
		} },
		{ u"direct"_q, !_account && _chats.front().peer->isUser()
			&& !_chats.front().peer->isSelf() },
		{ u"chatIndex"_q, (!_account && _chats.front().peer->isUser())
			? indices.at(_chats.front().peer->id)
			: -1 },
		{ u"stickerTotals"_q, QJsonArray{ stickerSent, _stickerCount - stickerSent } },
		{ u"stickerSeries"_q, timeline },
		{ u"stickerMonthly"_q, monthly },
		{ u"exchanges"_q, exchanges },
		{ u"account"_q, _account },
		{ u"profileAvatar"_q, _profileAvatar },
		{ u"profileName"_q, _session->user()->name() },
		{ u"palette"_q, palette },
		{ u"series"_q, series },
		{ u"hours"_q, hours },
		{ u"labels"_q, Labels() },
		{ u"theme"_q, QJsonObject{
			{ u"dark"_q, st::windowBg->c.lightnessF() < 0.5 },
		} },
		{ u"language"_q, QJsonObject{
			{ u"rankings"_q, rankings },
			{ u"limited"_q, _language.limited },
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
			if (message.isObject()) {
				const auto command = message.object();
				const auto action = command.value(u"action"_q).toString();
				if (action == u"ready"_q) {
					_dashboardReady = true;
					return;
				}
				if (action == u"menu"_q) {
					const auto anchor = [&](const QString &key, int extent) {
						const auto ratio = command.value(key).toDouble();
						return int(std::clamp(ratio, 0., 1.) * extent);
					};
					_showMenu(mapToGlobal(QPoint(
						anchor(u"x"_q, width()),
						anchor(u"y"_q, height()))));
					return;
				}
				if (action == u"export"_q) {
					save();
					return;
				}
				if (action == u"account"_q && !_account) {
					ShowConversation(_session, nullptr);
					return;
				}
				if (action == u"stickers"_q) {
					auto changed = false;
					for (const auto &value : command.value(u"ids"_q).toArray()) {
						const auto id = DocumentId(value.toString().toULongLong());
						if (_stickers.contains(id) && _extraStickers.emplace(id).second) {
							changed = true;
						}
					}
					if (changed) {
						render();
					}
					return;
				}
				const auto index = command.value(u"index"_q).toInt(-1);
				if (index < 0 || index >= int(_series.size())) {
					return;
				}
				const auto peer = _series[index];
				if (action == u"chat"_q && _account
					&& IncludeInAccount(peer)) {
					ShowConversation(_session, peer);
				} else if (action == u"color"_q) {
					const auto value = command.value(u"color"_q).toString();
					const auto color = QColor(value);
					auto overrides = ReadColors(_session, kColorOverrides);
					const auto key = ColorKey(peer->id);
					if (value.isEmpty()) {
						overrides.remove(key);
					} else if (color.isValid() && value.size() == 7
						&& value.startsWith('#')) {
						overrides.insert(key, color.name());
					} else {
						return;
					}
					WriteColors(_session, kColorOverrides, overrides);
					ColorChanges.fire_copy(_session.get());
				}
				return;
			}
			for (const auto &value : message.array()) {
				const auto index = value.toInt(-1);
				if (index < 0
					|| index >= int(_series.size())
					|| _avatars.contains(index)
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
			_dashboardReady = false;
			_web->widget()->hide();
		} else if (!_finished) {
			showScanProgress();
		} else if (success && !_profileAvatar.isEmpty()) {
			_web->eval("window.updateProfileAvatar?.('"
				+ _profileAvatar.toLatin1() + "')");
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
		body += u"<p class='scan-problem'>"_q
			+ tr::lng_conversation_stats_partial(tr::now).toHtmlEscaped();
		for (const auto &issue : _scanIssues) {
			body += u"<br>"_q + issue.toHtmlEscaped();
		}
		body += u"<br>"_q + tr::lng_conversation_stats_scanpaused(tr::now).toHtmlEscaped()
			+ u"</p>"_q;
	}
	if (!_partial && !_chats.empty()) {
		body += Paragraph(tr::lng_conversation_stats_scanready(
			tr::now,
			lt_ready, Number(_cachedChats + _updatedChats + _scannedChats),
			lt_total, Number(_chats.size())));
	}
	if (_cachedChats || _updatedChats || _scannedChats) {
		body += Paragraph(tr::lng_conversation_stats_scanfromcache(
			tr::now, lt_amount, Number(_cachedChats))
			+ u" · "_q + tr::lng_conversation_stats_scanupdated(
				tr::now, lt_amount, Number(_updatedChats))
			+ u" · "_q + tr::lng_conversation_stats_scancompleted(
				tr::now, lt_amount, Number(_scannedChats)));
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
	auto stickers = grid(tr::lng_sr_chat_received(tr::now),
		[](const auto &entry) {
			return entry.second.counts.total - entry.second.counts.sent;
		});
	stickers += grid(tr::lng_conversation_stats_favorites(tr::now),
		[](const auto &entry) { return entry.second.counts.sent; });
	if (stickers.isEmpty()) {
		stickers = Paragraph(tr::lng_switch_stickers(tr::now) + u" · 0"_q);
	}
	if (!_extraStickers.empty()) {
		stickers += u"<table hidden><tr>"_q;
		for (const auto id : _extraStickers) {
			stickers += stickerTile(id, _stickers.at(id), 0);
		}
		stickers += u"</tr></table>"_q;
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
		_web->eval("window.updateStickerImages?.(" + encoded + "[0])");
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
