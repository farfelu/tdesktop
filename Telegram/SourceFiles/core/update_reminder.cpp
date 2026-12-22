#include "core/update_reminder.h"

#include "base/timer.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/update_checker.h"
#include "core/version.h"
#include "lang/lang_keys.h"
#include "settings.h"
#include "ui/boxes/confirm_box.h"
#include "window/window_controller.h"

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QVersionNumber>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>

namespace Core {
namespace {

constexpr auto kReminderVersion = "custom_release_shown"_cs;
constexpr auto kCheckInterval = crl::time(8 * 60 * 60 * 1000);
constexpr auto kRetryInterval = crl::time(15 * 60 * 1000);

QString StableRelease(const QByteArray &data) {
	const auto release = QJsonDocument::fromJson(data).object();
	if (release.value(u"draft"_q).toBool(true)
		|| release.value(u"prerelease"_q).toBool(true)) {
		return {};
	}
	const auto tag = release.value(u"tag_name"_q).toString();
	static const auto pattern = QRegularExpression(
		u"^v([0-9]+\\.[0-9]+\\.[0-9]+)\\z"_q);
	return pattern.match(tag).captured(1);
}

bool IsStableTag(const QByteArray &data, const QString &version) {
	const auto lines = data.split('\n');
	const auto field = [&](const QByteArray &name) {
		for (const auto &line : lines) {
			const auto parts = line.simplified().split(' ');
			if (parts.size() == 2 && parts.front() == name) {
				return parts.back();
			}
		}
		return QByteArray();
	};
	return field("AppVersionStr") == version.toLatin1()
		&& field("BetaChannel") == "0"
		&& field("AlphaVersion") == "0";
}

void FetchMetadata(
		not_null<QNetworkAccessManager*> manager,
		const QString &url,
		Fn<void(QByteArray)> done) {
	auto request = QNetworkRequest(QUrl(url));
	request.setRawHeader("User-Agent", "TelegramDesktop-Custom");
	const auto reply = manager->get(request);
	QObject::connect(reply, &QNetworkReply::finished, manager, [=] {
		done((reply->error() == QNetworkReply::NoError)
			? reply->readAll()
			: QByteArray());
	});
}

}

void StartUpdateReminder(rpl::lifetime &lifetime) {
	if (!UpdaterDisabled() || !QFile::exists(cExeDir() + u"update.bat"_q)) {
		return;
	}
	const auto manager = lifetime.make_state<QNetworkAccessManager>();
	manager->setAutoDeleteReplies(true);
	manager->setTransferTimeout(15000);
	const auto timer = lifetime.make_state<base::Timer>();
	timer->setCallback([=] {
		const auto latest = u"https://api.github.com/repos/"
			u"telegramdesktop/tdesktop/releases/latest"_q;
		FetchMetadata(manager, latest, [=](QByteArray data) {
			const auto version = StableRelease(data);
			timer->callOnce(data.isEmpty() ? kRetryInterval : kCheckInterval);
			const auto current = QVersionNumber::fromString(
				QString::fromLatin1(AppVersionStr));
			if (QVersionNumber::fromString(version) <= current
				|| version.toLatin1() == App().settings().readPref<QByteArray>(
					kReminderVersion)) {
				return;
			}
			const auto url = u"https://raw.githubusercontent.com/"
				u"telegramdesktop/tdesktop/v%1/Telegram/build/version"_q;
			FetchMetadata(manager, url.arg(version), [=](QByteArray data) {
				const auto window = App().activeWindow();
				if (data.isEmpty() || !window || window->locked()) {
					timer->callOnce(kRetryInterval);
				} else if (IsStableTag(data, version)) {
					window->show(Ui::MakeInformBox(
						tr::lng_custom_release_available(
							tr::now,
							lt_version,
							version)));
					App().settings().writePref<QByteArray>(
						kReminderVersion,
						version.toLatin1());
				}
			});
		});
	});
	timer->callOnce(30000);
}

}
