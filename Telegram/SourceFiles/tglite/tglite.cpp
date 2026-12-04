/*
Plume — свои функции поверх Telegram Desktop.
Licensed under GNU GPL v. 3.

VPN: подписка StealthSurf (User-Agent Happ → готовые JSON-настройки xray) → xray(.exe) рядом с программой
слушает SOCKS5 127.0.0.1:kPort → Telegram ходит через него как через обычный прокси.
Разбор подписки — как Sub.kt «Тропы» (m0t1v3131/tropa) и LiteVpn.java Android-версии; менять вместе.

Обновления: https://plume.amdiveev.ru/tglite-desktop.json {"win": {"build", "url"}, "mac": {...}, "notes"}.
*/
#include "tglite/tglite.h"

#include "tglite/chat_status_rules.h"

#include "base/timer_rpl.h"
#include "base/timer.h"
#include "tglite/tglite_ai.h"

#include "base/call_delayed.h"
#include <deque>
#include "base/unixtime.h"
#include "api/api_updates.h"
#include "api/api_user_privacy.h"
#include "apiwrap.h"
#include "calls/calls_instance.h"
#include "chat_helpers/compose/compose_show.h"
#include "boxes/peer_list_controllers.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_folder.h"
#include "data/data_histories.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_key.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "media/audio/media_audio_capture.h"
#include "history/history_item.h"
#include "history/history_unread_things.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "data/data_changes.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "settings.h"
#include "mtproto/mtproto_proxy_data.h"
#include "storage/localstorage.h"
#include "ui/boxes/choose_date_time.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/menu/menu_add_action_callback_factory.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "ui/widgets/shadow.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/vertical_list.h"
#include "settings/settings_common.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "window/window_controller.h"
#include "window/window_peer_menu.h"
#include "window/notifications_manager.h"
#include "mainwindow.h"
#include "window/window_session_controller.h"
#include "window/window_session_controller_link_info.h"
#include "styles/style_layers.h"
#include "styles/style_boxes.h"
#include "styles/style_settings.h"
#include "styles/style_basic.h"
#include "styles/style_dialogs.h"
#include "styles/style_info.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <array>
#include <limits>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtNetwork/QNetworkInterface>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QUrlQuery>
#include <QtCore/QTimer>
#include <QtCore/QTimeZone>
#include <QtCore/QPointer>
#include <QtWidgets/QFrame>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QVBoxLayout>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace TgLite {
namespace {

constexpr auto kPort = 10879;
constexpr auto kUpdateUrl = "https://plume.amdiveev.ru/tglite-desktop.json";
constexpr auto kSubscriptionAgent = "Happ/3.0.0";
constexpr auto kTaktBotId = uint64(8909004776); // бот Такт — свой, из архива не прячем
constexpr auto kMayakBotId = uint64(8957007851); // бот Маяка — тоже свой
constexpr auto kQuietUnread = 30;

struct Entry {
	QString name;
	QJsonObject config;
};

QNetworkAccessManager *Network = nullptr;
QProcess *Xray = nullptr;
QString LastError;

QNetworkAccessManager *Net() {
	if (!Network) {
		Network = new QNetworkAccessManager(QCoreApplication::instance());
	}
	return Network;
}

QString StatePath() {
	return cWorkingDir() + u"tglite.json"_q;
}

QString SubscriptionPath() {
	return cWorkingDir() + u"tglite-sub.txt"_q;
}

QJsonObject ReadState() {
	QFile f(StatePath());
	if (!f.open(QIODevice::ReadOnly)) {
		return {};
	}
	return QJsonDocument::fromJson(f.readAll()).object();
}

void WriteState(const QJsonObject &state) {
	QFile f(StatePath());
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		f.write(QJsonDocument(state).toJson());
	}
}

QString VpnUrl() {
	return ReadState().value(u"vpnUrl"_q).toString();
}

bool VpnEnabled() {
	const auto state = ReadState();
	return state.value(u"vpnEnabled"_q).toBool()
		&& !state.value(u"vpnUrl"_q).toString().isEmpty();
}

int VpnServer() {
	return ReadState().value(u"vpnServer"_q).toInt();
}

// Общие настройки на телефоне, ПК и Mac (plume.amdiveev.ru/api/settings/<id>): эти ключи уходят на сервер.
bool ApplyingRemote = false;

bool IsSyncedKey(const QString &key) {
	static const auto keys = base::flat_set<QString>{
		u"hideStories"_q,
		u"hideRecentSearch"_q,
		u"hideArchiveChannels"_q,
		u"hideArchiveBots"_q,
		u"quietGroups"_q,
		u"muteAll"_q,
		u"ghostMode"_q,
		u"focusMode"_q,
		u"focusChats"_q,
		u"hideTaktBot"_q,
		u"hideMayakBot"_q,
		u"noisyDigest"_q,
		u"quietChats"_q,
		u"snoozedChats"_q,
		u"waitingDismissed"_q,
		u"chatStatuses"_q,
		u"workChats"_q,
	};
	return keys.contains(key);
}

void SetState(const QString &key, const QJsonValue &value) {
	auto state = ReadState();
	state.insert(key, value);
	const auto synced = !ApplyingRemote && IsSyncedKey(key);
	if (synced) {
		state.insert(
			u"settingsUpdated"_q,
			double(QDateTime::currentMSecsSinceEpoch()));
	}
	WriteState(state);
	if (synced) {
		PushSettings();
	}
}

QByteArray ReadSubscription() {
	QFile f(SubscriptionPath());
	return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

void WriteSubscription(const QByteArray &data) {
	QFile f(SubscriptionPath());
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		f.write(data);
	}
}

// ---------- разбор подписки ----------

QJsonObject Stream(const QUrlQuery &q, const QString &host) {
	const auto get = [&](const QString &key, const QString &def) {
		return q.hasQueryItem(key)
			? q.queryItemValue(key, QUrl::FullyDecoded)
			: def;
	};
	auto s = QJsonObject{ { u"network"_q, get(u"type"_q, u"tcp"_q) } };
	const auto security = get(u"security"_q, QString());
	if (security == u"reality"_q) {
		s.insert(u"security"_q, u"reality"_q);
		s.insert(u"realitySettings"_q, QJsonObject{
			{ u"serverName"_q, get(u"sni"_q, QString()) },
			{ u"publicKey"_q, get(u"pbk"_q, QString()) },
			{ u"shortId"_q, get(u"sid"_q, QString()) },
			{ u"fingerprint"_q, get(u"fp"_q, u"chrome"_q) },
			{ u"spiderX"_q, get(u"spx"_q, u"/"_q) },
		});
	} else if (security == u"tls"_q) {
		auto tls = QJsonObject{ { u"serverName"_q, get(u"sni"_q, host) } };
		if (q.hasQueryItem(u"fp"_q)) {
			tls.insert(u"fingerprint"_q, get(u"fp"_q, QString()));
		}
		if (q.hasQueryItem(u"alpn"_q)) {
			tls.insert(
				u"alpn"_q,
				QJsonArray::fromStringList(get(u"alpn"_q, QString()).split(',')));
		}
		s.insert(u"security"_q, u"tls"_q);
		s.insert(u"tlsSettings"_q, tls);
	}
	const auto type = get(u"type"_q, QString());
	if (type == u"grpc"_q) {
		s.insert(u"grpcSettings"_q, QJsonObject{
			{ u"serviceName"_q, get(u"serviceName"_q, QString()) },
		});
	} else if (type == u"ws"_q) {
		auto ws = QJsonObject{ { u"path"_q, get(u"path"_q, u"/"_q) } };
		if (q.hasQueryItem(u"host"_q)) {
			ws.insert(u"headers"_q, QJsonObject{
				{ u"Host"_q, get(u"host"_q, QString()) },
			});
		}
		s.insert(u"wsSettings"_q, ws);
	} else if (type == u"xhttp"_q) {
		auto x = QJsonObject{
			{ u"path"_q, get(u"path"_q, u"/"_q) },
			{ u"mode"_q, get(u"mode"_q, u"auto"_q) },
		};
		if (q.hasQueryItem(u"host"_q)) {
			x.insert(u"host"_q, get(u"host"_q, QString()));
		}
		s.insert(u"xhttpSettings"_q, x);
	}
	return s;
}

std::optional<Entry> LinkToEntry(QString link) {
	if (link.startsWith(u"hy2:"_q, Qt::CaseInsensitive)) {
		link = u"hysteria2:"_q + link.mid(4);
	}
	const auto url = QUrl(link);
	const auto q = QUrlQuery(url);
	const auto host = url.host();
	if (host.isEmpty()) {
		return std::nullopt;
	}
	const auto port = url.port(443);
	const auto user = url.userName(QUrl::FullyDecoded);
	const auto name = url.fragment(QUrl::FullyDecoded).isEmpty()
		? host
		: url.fragment(QUrl::FullyDecoded);
	const auto scheme = url.scheme().toLower();
	auto outbound = QJsonObject{ { u"tag"_q, u"proxy"_q } };
	if (scheme == u"vless"_q) {
		auto vu = QJsonObject{
			{ u"id"_q, user },
			{ u"encryption"_q, q.hasQueryItem(u"encryption"_q)
				? q.queryItemValue(u"encryption"_q)
				: u"none"_q },
		};
		if (!q.queryItemValue(u"flow"_q).isEmpty()) {
			vu.insert(u"flow"_q, q.queryItemValue(u"flow"_q));
		}
		outbound.insert(u"protocol"_q, u"vless"_q);
		outbound.insert(u"settings"_q, QJsonObject{ { u"vnext"_q, QJsonArray{
			QJsonObject{
				{ u"address"_q, host },
				{ u"port"_q, port },
				{ u"users"_q, QJsonArray{ vu } },
			},
		} } });
		outbound.insert(u"streamSettings"_q, Stream(q, host));
	} else if (scheme == u"trojan"_q) {
		auto tq = q;
		if (!tq.hasQueryItem(u"security"_q)) {
			tq.addQueryItem(u"security"_q, u"tls"_q);
		}
		outbound.insert(u"protocol"_q, u"trojan"_q);
		outbound.insert(u"settings"_q, QJsonObject{ { u"servers"_q, QJsonArray{
			QJsonObject{
				{ u"address"_q, host },
				{ u"port"_q, port },
				{ u"password"_q, user },
			},
		} } });
		outbound.insert(u"streamSettings"_q, Stream(tq, host));
	} else if (scheme == u"hysteria2"_q) {
		outbound.insert(u"protocol"_q, u"hysteria"_q);
		outbound.insert(u"settings"_q, QJsonObject{
			{ u"address"_q, host },
			{ u"port"_q, port },
			{ u"version"_q, 2 },
		});
		outbound.insert(u"streamSettings"_q, QJsonObject{
			{ u"network"_q, u"hysteria"_q },
			{ u"hysteriaSettings"_q, QJsonObject{
				{ u"version"_q, 2 },
				{ u"auth"_q, user },
			} },
			{ u"security"_q, u"tls"_q },
			{ u"tlsSettings"_q, QJsonObject{
				{ u"serverName"_q, q.hasQueryItem(u"sni"_q)
					? q.queryItemValue(u"sni"_q)
					: host },
				{ u"alpn"_q, QJsonArray{ u"h3"_q } },
			} },
		});
	} else {
		return std::nullopt;
	}
	const auto config = QJsonObject{
		{ u"outbounds"_q, QJsonArray{
			outbound,
			QJsonObject{ { u"tag"_q, u"direct"_q }, { u"protocol"_q, u"freedom"_q } },
		} },
	};
	return Entry{ name, config };
}

std::vector<Entry> Parse(const QByteArray &data) {
	auto result = std::vector<Entry>();
	const auto text = QString::fromUtf8(data).trimmed();
	if (text.startsWith('[') || text.startsWith('{')) {
		const auto doc = QJsonDocument::fromJson(text.toUtf8());
		const auto list = doc.isArray()
			? doc.array()
			: QJsonArray{ doc.object() };
		for (auto i = 0; i != list.size(); ++i) {
			const auto config = list[i].toObject();
			if (!config.value(u"outbounds"_q).isArray()) {
				continue;
			}
			const auto name = config.value(u"remarks"_q).toString();
			result.push_back({
				name.isEmpty() ? (u"Сервер "_q + QString::number(i + 1)) : name,
				config,
			});
		}
		return result;
	}
	auto links = text;
	if (!QRegularExpression(u"^[a-z0-9]+://"_q, QRegularExpression::CaseInsensitiveOption).match(links).hasMatch()) {
		links = QString::fromUtf8(QByteArray::fromBase64(
			text.toUtf8(),
			QByteArray::Base64UrlEncoding | QByteArray::Base64Encoding));
	}
	for (const auto &line : links.split('\n')) {
		if (auto entry = LinkToEntry(line.trimmed())) {
			result.push_back(std::move(*entry));
		}
	}
	return result;
}

QStringList ServerHosts(const QJsonObject &config) {
	auto result = QStringList();
	for (const auto &value : config.value(u"outbounds"_q).toArray()) {
		const auto settings = value.toObject().value(u"settings"_q).toObject();
		auto addresses = QStringList{ settings.value(u"address"_q).toString() };
		for (const auto key : { u"vnext"_q, u"servers"_q }) {
			for (const auto &server : settings.value(key).toArray()) {
				addresses.push_back(server.toObject().value(u"address"_q).toString());
			}
		}
		for (const auto &address : addresses) {
			if (!address.isEmpty()
				&& !QRegularExpression(u"^[\\d.]+$"_q).match(address).hasMatch()
				&& !address.contains(':')) {
				result.push_back(u"full:"_q + address);
			}
		}
	}
	result.removeDuplicates();
	return result;
}

// Настройки сервера как есть; меняем только вход (SOCKS5 для Telegram) и DNS — как у «Тропы».
QByteArray SocksConfig(const Entry &entry) {
	auto c = entry.config;
	c.remove(u"remarks"_q);
	c.insert(u"log"_q, QJsonObject{ { u"loglevel"_q, u"warning"_q } });
	c.insert(u"inbounds"_q, QJsonArray{ QJsonObject{
		{ u"tag"_q, u"socks-in"_q },
		{ u"protocol"_q, u"socks"_q },
		{ u"listen"_q, u"127.0.0.1"_q },
		{ u"port"_q, kPort },
		{ u"settings"_q, QJsonObject{
			{ u"auth"_q, u"noauth"_q },
			{ u"udp"_q, true },
		} },
	} });
	auto local = QStringList{
		u"domain:ru"_q,
		u"domain:su"_q,
		u"domain:xn--p1ai"_q,
		u"domain:stealthsurf.net"_q,
		u"domain:stealthsurf.app"_q,
	} + ServerHosts(c);
	c.insert(u"dns"_q, QJsonObject{
		{ u"queryStrategy"_q, u"UseIPv4"_q },
		{ u"servers"_q, QJsonArray{
			QJsonObject{
				{ u"address"_q, u"77.88.8.8"_q },
				{ u"domains"_q, QJsonArray::fromStringList(local) },
			},
			u"https://1.1.1.1/dns-query"_q,
		} },
	});
	return QJsonDocument(c).toJson(QJsonDocument::Compact);
}

// ---------- xray и прокси Telegram ----------

MTP::ProxyData OurProxy() {
	auto proxy = MTP::ProxyData();
	proxy.type = MTP::ProxyData::Type::Socks5;
	proxy.host = u"127.0.0.1"_q;
	proxy.port = kPort;
	return proxy;
}

void ApplyProxy(bool enabled) {
	auto &settings = Core::App().settings().proxy();
	const auto proxy = OurProxy();
	if (enabled) {
		if (ranges::find(settings.list(), proxy) == end(settings.list())) {
			settings.addToList(proxy);
		}
		Core::App().setCurrentProxy(proxy, MTP::ProxyData::Settings::Enabled);
	} else if (settings.selected() == proxy) {
		Core::App().setCurrentProxy(proxy, MTP::ProxyData::Settings::System);
	}
	Local::writeSettings();
}

QString XrayPath() {
#ifdef Q_OS_WIN
	return QCoreApplication::applicationDirPath() + u"/xray.exe"_q;
#else // Q_OS_WIN
	return QCoreApplication::applicationDirPath() + u"/xray"_q;
#endif // Q_OS_WIN
}

void StopXray() {
	if (Xray) {
		Xray->kill();
		Xray->waitForFinished(2000);
		delete Xray;
		Xray = nullptr;
	}
}

// Включён ли на компьютере другой VPN (Тропа, Happ, WireGuard и т.п.).
// Тогда Telegram и так идёт через него, а свой xray даёт туннель в туннеле:
// кружки и фото грузятся в разы дольше.
bool OtherVpnActive() {
	static const auto names = QRegularExpression(
		u"^(utun|tun|tap|wg|ppp|ipsec)\\d*$|wintun|wireguard|sing|tropa|happ|vpn|outline|amnezia|tunnel"_q,
		QRegularExpression::CaseInsensitiveOption);
	for (const auto &iface : QNetworkInterface::allInterfaces()) {
		const auto flags = iface.flags();
		if (!(flags & QNetworkInterface::IsUp)
			|| !(flags & QNetworkInterface::IsRunning)
			|| (flags & QNetworkInterface::IsLoopBack)) {
			continue;
		}
		const auto virtualType = (iface.type() == QNetworkInterface::Virtual);
		if (!virtualType
			&& !names.match(iface.name()).hasMatch()
			&& !names.match(iface.humanReadableName()).hasMatch()) {
			continue;
		}
		for (const auto &entry : iface.addressEntries()) {
			const auto ip = entry.ip();
			if (ip.protocol() == QAbstractSocket::IPv4Protocol
				&& !ip.isLoopback()
				&& !ip.isLinkLocal()) {
				return true;
			}
		}
	}
	return false;
}

bool StartXray() {
	StopXray();
	if (OtherVpnActive()) {
		ApplyProxy(false);
		LastError = u"на компьютере уже включён другой VPN — Плюм идёт через него"_q;
		return true;
	}
	const auto list = Parse(ReadSubscription());
	if (list.empty()) {
		LastError = u"в подписке нет серверов"_q;
		return false;
	}
	auto index = VpnServer();
	if (index < 0 || index >= int(list.size())) {
		index = 0;
	}
	const auto configPath = cWorkingDir() + u"tglite-xray.json"_q;
	QFile f(configPath);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		LastError = u"не удалось записать настройки xray"_q;
		return false;
	}
	f.write(SocksConfig(list[index]));
	f.close();
	if (!QFile::exists(XrayPath())) {
		LastError = u"нет файла xray рядом с программой"_q;
		return false;
	}
	Xray = new QProcess();
	Xray->setProgram(XrayPath());
	Xray->setArguments({ u"run"_q, u"-c"_q, configPath });
	Xray->setWorkingDirectory(QCoreApplication::applicationDirPath());
	Xray->setStandardOutputFile(cWorkingDir() + u"tglite-xray.log"_q);
	Xray->setStandardErrorFile(cWorkingDir() + u"tglite-xray.log"_q, QIODevice::Append);
	Xray->start();
	if (!Xray->waitForStarted(5000)) {
		LastError = u"xray не запустился"_q;
		StopXray();
		return false;
	}
	LastError = QString();
	ApplyProxy(true);
	return true;
}

void FetchSubscription(Fn<void(QString error)> done) {
	auto request = QNetworkRequest(QUrl(VpnUrl()));
	request.setHeader(QNetworkRequest::UserAgentHeader, QString(kSubscriptionAgent));
	request.setTransferTimeout(20000);
	const auto reply = Net()->get(request);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) {
			done(u"подписка не скачалась: "_q + reply->errorString());
			return;
		}
		const auto data = reply->readAll();
		if (Parse(data).empty()) {
			done(u"в подписке нет серверов"_q);
			return;
		}
		WriteSubscription(data);
		done(QString());
	});
}

// ---------- обновления ----------

// Найденное обновление ждёт, пока владелец сам нажмёт «Обновить» (просьба владельца 28.10: «чтобы накапливались»).
struct PendingUpdate {
	int build = 0;
	QString url;
	QStringList notes;
};

PendingUpdate &Pending() {
	static auto result = PendingUpdate();
	return result;
}

rpl::variable<bool> &UpdateReadyVariable() {
	static auto result = rpl::variable<bool>(false);
	return result;
}

QString PendingNotesText() {
	auto result = QString();
	for (const auto &note : Pending().notes) {
		result += (result.isEmpty() ? u"• "_q : u"\n• "_q) + note;
	}
	return result;
}

// Обновление весит ~250 МБ: оно пишется сразу в файл, при обрыве докачивается
// с места обрыва и через раз идёт мимо VPN Плюма — сервер обновлений в России.
constexpr auto kUpdateAttempts = 6;
constexpr auto kUpdateRetryDelay = 3000;
constexpr auto kUpdateMinSize = qint64(1024 * 1024);

struct UpdateDownload {
	QString url;
	QFile file;
	QPointer<QNetworkReply> reply;
	qint64 total = 0;
	int attempts = 0;
	bool canceled = false;
	bool writeFailed = false;
	Fn<void(qint64 received, qint64 total)> progress;
	Fn<void(QString error)> done;
};

QString UpdatePath() {
#ifdef Q_OS_WIN
	return QCoreApplication::applicationFilePath() + u".new"_q;
#else // Q_OS_WIN
	return QDir::tempPath() + u"/tglite-update.zip"_q;
#endif // Q_OS_WIN
}

QNetworkAccessManager *UpdateNet() {
	static const auto result = new QNetworkAccessManager(
		QCoreApplication::instance());
	return result;
}

void FinishUpdateDownload(
		const std::shared_ptr<UpdateDownload> &download,
		QString error) {
	const auto size = download->file.size();
	download->file.close();
	if (error.isEmpty()) {
		if (size < kUpdateMinSize
			|| (download->total > 0 && size != download->total)) {
			error = u"файл скачался не целиком"_q;
		}
	}
	if (!error.isEmpty()) {
		download->file.remove();
	}
	download->done(error);
}

void RequestUpdateChunk(const std::shared_ptr<UpdateDownload> &download) {
	const auto offset = download->file.size();
	auto request = QNetworkRequest(QUrl(download->url));
	request.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::NoLessSafeRedirectPolicy);
	request.setTransferTimeout(60000);
	if (offset > 0) {
		request.setRawHeader(
			"Range",
			"bytes=" + QByteArray::number(offset) + '-');
	}
	// Чётные попытки идут напрямую, нечётные — через прокси Плюма, если прямой путь не работает.
	UpdateNet()->setProxy((download->attempts % 2)
		? QNetworkProxy::applicationProxy()
		: QNetworkProxy(QNetworkProxy::NoProxy));
	const auto reply = UpdateNet()->get(request);
	download->reply = reply;
	const auto received = std::make_shared<bool>(false);
	const auto write = [=] {
		const auto data = reply->readAll();
		if (data.isEmpty() || download->writeFailed) {
			return;
		}
		*received = true;
		if (download->file.write(data) != data.size()) {
			download->writeFailed = true;
			reply->abort();
			return;
		}
		if (download->progress) {
			download->progress(download->file.size(), download->total);
		}
	};
	QObject::connect(reply, &QNetworkReply::metaDataChanged, [=] {
		const auto status = reply->attribute(
			QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (status != 200 && status != 206) {
			return;
		}
		if (status == 200 && download->file.size() > 0) {
			// Сервер прислал файл целиком, а не продолжение — пишем заново
			download->file.resize(0);
			download->file.seek(0);
		}
		const auto length = reply->header(
			QNetworkRequest::ContentLengthHeader).toLongLong();
		if (length > 0) {
			download->total = download->file.size() + length;
		}
	});
	QObject::connect(reply, &QNetworkReply::readyRead, write);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		reply->deleteLater();
		if (download->canceled) {
			return;
		}
		write();
		if (download->writeFailed) {
			FinishUpdateDownload(download, u"не хватает места на диске"_q);
			return;
		} else if (reply->error() == QNetworkReply::NoError
			|| (download->total > 0
				&& download->file.size() == download->total)) {
			FinishUpdateDownload(download, QString());
			return;
		}
		// Попытка, которая что-то скачала, не тратит запас повторов
		download->attempts = *received ? 1 : (download->attempts + 1);
		if (download->attempts >= kUpdateAttempts) {
			FinishUpdateDownload(download, reply->errorString());
			return;
		}
		base::call_delayed(kUpdateRetryDelay, QCoreApplication::instance(), [=] {
			if (!download->canceled) {
				RequestUpdateChunk(download);
			}
		});
	});
}

void InstallUpdate(const QString &url) {
	static bool updating = false;
	if (updating) {
		return;
	}
	const auto main = Core::App().activePrimaryWindow();
	if (!main) {
		return;
	}
	const auto download = std::make_shared<UpdateDownload>();
	download->url = url;
	download->file.setFileName(UpdatePath());
	if (!download->file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		main->showToast(u"Не удалось скачать обновление: нет доступа к папке Плюма"_q);
		return;
	}
	updating = true;
	// Окно скачивания — обычное окно Plume (раньше был серый системный QProgressDialog).
	const auto progressBox = main->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Обновление Плюма"_q));
		box->setCloseByOutsideClick(false);
		box->setCloseByEscape(false);
		const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			u"Скачиваю новую версию…"_q,
			st::boxLabel));
		const auto bar = box->addRow(object_ptr<Ui::RpWidget>(box));
		bar->resize(bar->width(), style::ConvertScale(6));
		const auto share = std::make_shared<float64>(0.);
		bar->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(bar);
			PainterHighQualityEnabler hq(p);
			p.setPen(Qt::NoPen);
			const auto radius = bar->height() / 2.;
			p.setBrush(st::windowBgOver);
			p.drawRoundedRect(QRectF(bar->rect()), radius, radius);
			if (*share > 0.) {
				const auto filled = std::max(
					float64(bar->height()),
					bar->width() * *share);
				p.setBrush(st::activeButtonBg);
				p.drawRoundedRect(
					QRectF(0., 0., filled, bar->height()),
					radius,
					radius);
			}
		}, bar->lifetime());
		box->addSkip(st::boxLittleSkip);
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			u"Потом Плюм закроется, поставит новую версию и откроется снова. Чаты и настройки сохранятся."_q,
			st::boxDividerLabel));
		box->addButton(rpl::single(u"Отмена"_q), [=] {
			// abort() сразу вызывает finished, а тот закрывает и удаляет это окно —
			// поэтому сначала закрыть окно, потом прервать (раньше Плюм падал).
			const auto r = download->reply;
			download->canceled = true;
			download->progress = nullptr;
			updating = false;
			box->closeBox();
			if (r) {
				r->abort();
			}
			download->file.close();
			download->file.remove();
		});
		const auto weak = QPointer<Ui::FlatLabel>(label);
		download->progress = [=](qint64 received, qint64 total) {
			if (!weak) {
				return;
			}
			const auto mb = [](qint64 bytes) {
				return QString::number(bytes / 1048576., 'f', 0);
			};
			if (total > 0) {
				*share = std::clamp(float64(received) / total, 0., 1.);
				label->setText(u"Скачано %1 из %2 МБ · %3%"_q
					.arg(mb(received), mb(total))
					.arg(int(*share * 100)));
			} else {
				label->setText(u"Скачано %1 МБ"_q.arg(mb(received)));
			}
			bar->update();
		};
	}), Ui::LayerOption::CloseOther);
	download->done = [=](QString error) {
		updating = false;
		download->progress = nullptr;
		if (const auto strong = progressBox.get()) {
			strong->closeBox();
		}
		if (!error.isEmpty()) {
			if (const auto window = Core::App().activePrimaryWindow()) {
				window->showToast(u"Не удалось скачать обновление: "_q + error);
			}
			return;
		}
		const auto window = Core::App().activePrimaryWindow();
		if (!window) {
			return;
		}
		window->show(Ui::MakeConfirmBox({
			.text = u"Обновление скачано.\n\nПлюм закроется, установит новую версию и откроется снова. Чаты и настройки сохранятся."_q,
			.confirmed = [=](Fn<void()> close) {
			close();
			const auto fail = [] {
				if (const auto window = Core::App().activePrimaryWindow()) {
					window->showToast(u"Не удалось запустить установку. Попробуйте обновить ещё раз."_q);
				}
			};
			const auto dir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_WIN
			// Новый Telegram.exe кладём рядом, а заменяет его скрипт после выхода программы.
			const auto exe = QCoreApplication::applicationFilePath();
			const auto fresh = UpdatePath();
			const auto script = QDir::tempPath() + u"/tglite-update.cmd"_q;
			QFile s(script);
			if (!s.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				fail();
				return;
			}
			const auto native = [](const QString &path) {
				return QDir::toNativeSeparators(path);
			};
			// Пути передаём аргументами, а не текстом скрипта: cmd читает .cmd в кодировке OEM,
			// и кириллица в пути (C:/Users/Александр/...) ломала move — Plume закрывался без обновления.
			s.write(
				"@echo off\r\n"
				"title Plume Update\r\n"
				"echo Installing Plume update. Please wait...\r\n"
				"timeout /t 2 /nobreak >nul\r\n"
				"set n=0\r\n"
				":wait\r\n"
				"move /y \"%~1\" \"%~2\" >nul 2>&1 && goto run\r\n"
				"set /a n+=1\r\n"
				"if %n% geq 60 goto run\r\n"
				"timeout /t 1 /nobreak >nul\r\n"
				"goto wait\r\n"
				":run\r\n"
				"start \"\" \"%~2\"\r\n"
				"del \"%~f0\"\r\n");
			s.close();
			QProcess process;
			process.setProgram(u"cmd.exe"_q);
			process.setNativeArguments(u"/c \"\"%1\" \"%2\" \"%3\"\""_q.arg(
				native(script),
				native(fresh),
				native(exe)));
			if (!process.startDetached()) {
				fail();
				return;
			}
#else // Q_OS_WIN
			// Mac: архив .app распаковывается во временную папку и заменяет
			// программу целиком, затем Плюм перезапускается. Плюм помечает
			// скачанное карантином (LSFileQuarantineEnabled), а ditto с таким
			// архивом не может распаковать прямо в «Программы» — поэтому
			// карантин снимается заранее, а распаковка идёт не туда.
			const auto zip = UpdatePath();
			auto app = QDir(dir);
			app.cdUp();
			app.cdUp();
			const auto bundle = app.absolutePath();
			const auto script = QString(
				"n=0; while kill -0 \"$3\" 2>/dev/null && [ $n -lt 60 ]; do "
				"sleep 1; n=$((n+1)); done; "
				"xattr -c \"$1\"; "
				"t=$(mktemp -d /tmp/plume-update.XXXXXX) || exit 1; "
				"if ditto -x -k \"$1\" \"$t\" && [ -d \"$t/Plume.app\" ]; then "
				"xattr -cr \"$t/Plume.app\"; "
				"if mv \"$2\" \"$t/old.app\"; then "
				"mv \"$t/Plume.app\" \"$2\" || mv \"$t/old.app\" \"$2\"; "
				"else ditto \"$t/Plume.app\" \"$2\"; fi; "
				"xattr -cr \"$2\"; "
				"fi; "
				"open \"$2\"; "
				"rm -rf \"$t\" \"$1\"");
			QProcess::startDetached(
				u"/bin/sh"_q,
				{
					u"-c"_q,
					script,
					u"plume-update"_q,
					zip,
					bundle,
					QString::number(QCoreApplication::applicationPid()),
				});
#endif // Q_OS_WIN
			Core::Quit();
			},
			.confirmText = u"Установить и перезапустить"_q,
			.cancelText = u"Позже"_q,
		}));
	};
	RequestUpdateChunk(download);
}

// Шторка остаётся поверх чата, пока владелец не выберет действие.
class UpdateCurtain final : public QFrame {
public:
	UpdateCurtain(QWidget *parent, const QString &url, const QString &notes)
	: QFrame(parent) {
		setObjectName("plumeUpdateCurtain");
		setStyleSheet(u"QFrame#plumeUpdateCurtain { background: #27406b; border-radius: 12px; } QLabel { color: white; } QPushButton { background: white; color: #27406b; border: none; border-radius: 6px; padding: 8px 14px; }"_q);
		auto layout = new QVBoxLayout(this);
		layout->setContentsMargins(18, 14, 18, 14);
		auto title = new QLabel(u"Накопились обновления Плюма"_q, this);
		layout->addWidget(title);
		auto details = new QLabel(notes.isEmpty()
			? u"Новая версия готова к установке. Чаты и настройки сохранятся."_q
			: notes.left(1500), this);
		details->setWordWrap(true);
		layout->addWidget(details);
		auto buttons = new QHBoxLayout();
		auto install = new QPushButton(u"Скачать и установить"_q, this);
		auto later = new QPushButton(u"Позже"_q, this);
		buttons->addWidget(install);
		buttons->addWidget(later);
		buttons->addStretch();
		layout->addLayout(buttons);
		QObject::connect(install, &QPushButton::clicked, this, [=] {
			deleteLater();
			InstallUpdate(url);
		});
		QObject::connect(later, &QPushButton::clicked, this, [=] {
			deleteLater();
		});
		parent->installEventFilter(this);
		place();
		show();
		raise();
	}
protected:
	bool eventFilter(QObject *watched, QEvent *event) override {
		if (watched == parentWidget() && event->type() == QEvent::Resize) {
			place();
		}
		return QFrame::eventFilter(watched, event);
	}
private:
	void place() {
		const auto available = parentWidget()->width();
		setFixedWidth(std::max(1, std::min(560, available - 24)));
		adjustSize();
		move((available - width()) / 2, 12);
	}
};

void OfferUpdate(const QString &url, const QString &notes) {
	const auto window = Core::App().activePrimaryWindow();
	if (!window || QUrl(url).scheme() != u"https"_q) return;
	static auto curtain = QPointer<UpdateCurtain>();
	if (curtain) {
		curtain->raise();
		return;
	}
	curtain = new UpdateCurtain(window->widget()->bodyWidget(), url, notes);
}


// Фокус-режим — как LiteFocus.java на Android. tglite.json: focusMode, focusChats (id чатов строками),
// focusPrivacy<id аккаунта> — правило «Время захода» до включения, возвращается при выключении.
struct FocusState {
	bool on = false;
	base::flat_set<uint64> chats;
};

FocusState &Focus() {
	static auto result = [] {
		auto state = FocusState();
		const auto saved = ReadState();
		state.on = saved.value(u"focusMode"_q).toBool();
		for (const auto &id : saved.value(u"focusChats"_q).toArray()) {
			state.chats.emplace(id.toString().toULongLong());
		}
		return state;
	}();
	return result;
}

// «Выключить все уведомления» — одним переключателем, как LiteConfig.muteAll на Android. tglite.json: muteAll.
rpl::variable<bool> &MuteAllVariable() {
	static auto result = rpl::variable<bool>(
		ReadState().value(u"muteAll"_q).toBool());
	return result;
}

rpl::variable<bool> &FocusVariable() {
	static auto result = rpl::variable<bool>(Focus().on);
	return result;
}

// Невидимка — как LiteFocus.isGhost на Android: для всех «не в сети» и без «печатает…», чаты не прячутся.
// tglite.json: ghostMode. «Время захода» общее с фокусом (focusPrivacy<id>): «Никто», пока включён любой из двух.
rpl::variable<bool> &GhostVariable() {
	static auto result = rpl::variable<bool>(
		ReadState().value(u"ghostMode"_q).toBool());
	return result;
}

void SaveFocusChats() {
	auto list = QJsonArray();
	for (const auto id : Focus().chats) {
		list.push_back(QString::number(id));
	}
	SetState(u"focusChats"_q, list);
}

void RefreshFocusChat(not_null<Main::Session*> session, uint64 id) {
	if (const auto history = session->data().historyLoaded(PeerId(id))) {
		history->updateChatListExistence();
	}
}

QString FocusPrivacyKey(not_null<Main::Session*> session) {
	return u"focusPrivacy"_q + QString::number(session->userId().bare);
}

QJsonArray PeersToJson(const std::vector<not_null<PeerData*>> &peers) {
	auto result = QJsonArray();
	for (const auto &peer : peers) {
		result.push_back(QString::number(peer->id.value));
	}
	return result;
}

std::vector<not_null<PeerData*>> PeersFromJson(
		not_null<Main::Session*> session,
		const QJsonValue &value) {
	auto result = std::vector<not_null<PeerData*>>();
	for (const auto &id : value.toArray()) {
		const auto peerId = PeerId(id.toString().toULongLong());
		if (const auto peer = session->data().peerLoaded(peerId)) {
			result.push_back(peer);
		}
	}
	return result;
}

QJsonObject RuleToJson(const Api::UserPrivacy::Rule &rule) {
	return QJsonObject{
		{ u"option"_q, int(rule.option) },
		{ u"always"_q, PeersToJson(rule.always.peers) },
		{ u"alwaysPremiums"_q, rule.always.premiums },
		{ u"alwaysMiniapps"_q, rule.always.miniapps },
		{ u"never"_q, PeersToJson(rule.never.peers) },
		{ u"neverPremiums"_q, rule.never.premiums },
		{ u"neverMiniapps"_q, rule.never.miniapps },
	};
}

Api::UserPrivacy::Rule RuleFromJson(
		not_null<Main::Session*> session,
		const QJsonObject &json) {
	auto rule = Api::UserPrivacy::Rule();
	rule.option = Api::UserPrivacy::Option(json.value(u"option"_q).toInt());
	rule.always.peers = PeersFromJson(session, json.value(u"always"_q));
	rule.always.premiums = json.value(u"alwaysPremiums"_q).toBool();
	rule.always.miniapps = json.value(u"alwaysMiniapps"_q).toBool();
	rule.never.peers = PeersFromJson(session, json.value(u"never"_q));
	rule.never.premiums = json.value(u"neverPremiums"_q).toBool();
	rule.never.miniapps = json.value(u"neverMiniapps"_q).toBool();
	return rule;
}

void ApplyFocusPrivacy(not_null<Main::Session*> session, bool enabled) {
	using Key = Api::UserPrivacy::Key;
	const auto key = FocusPrivacyKey(session);
	auto &privacy = session->api().userPrivacy();
	if (enabled) {
		privacy.reload(Key::LastSeen);
		privacy.value(
			Key::LastSeen
		) | rpl::take(1) | rpl::on_next([=](Api::UserPrivacy::Rule rule) {
			if (!ReadState().contains(key)) {
				SetState(key, RuleToJson(rule));
			}
			auto nobody = Api::UserPrivacy::Rule();
			nobody.option = Api::UserPrivacy::Option::Nobody;
			session->api().userPrivacy().save(Key::LastSeen, nobody);
		}, session->lifetime());
	} else {
		auto state = ReadState();
		if (state.contains(key)) {
			const auto saved = state.value(key).toObject();
			state.remove(key);
			WriteState(state);
			privacy.save(Key::LastSeen, RuleFromJson(session, saved));
		}
	}
}

// «Свои» (quiet) — как LiteQuiet.java на Android. tglite.json: quietChats — id чатов как на телефоне
// (личные — id, группы — -id, каналы — -100…id), поэтому список общий через /api/settings.
constexpr auto kChannelDialogShift = qint64(1000000000000);

QString QuietDialogId(PeerId id) {
	if (peerIsUser(id)) {
		return QString::number(peerToUser(id).bare);
	} else if (peerIsChat(id)) {
		return QString::number(-qint64(peerToChat(id).bare));
	}
	return QString::number(-kChannelDialogShift - qint64(peerToChannel(id).bare));
}

PeerId QuietPeerId(qint64 dialogId) {
	if (dialogId > 0) {
		return peerFromUser(UserId(BareId(dialogId)));
	} else if (dialogId < -kChannelDialogShift) {
		return peerFromChannel(ChannelId(BareId(-kChannelDialogShift - dialogId)));
	}
	return peerFromChat(ChatId(BareId(-dialogId)));
}

using details::BoardSection;

constexpr auto kChatStatusLimit = size_t(500);

struct BoardSectionInfo {
	QString code;
	QString label;
};

const auto kBoardSections = std::array{
	BoardSectionInfo{ QString(), u"Новые"_q },
	BoardSectionInfo{ QString(), u"Ответили"_q },
	BoardSectionInfo{ u"write"_q, u"Надо написать"_q },
	BoardSectionInfo{ u"work"_q, u"В процессе"_q },
	BoardSectionInfo{ u"reply"_q, u"Жду ответа"_q },
	BoardSectionInfo{ u"deal"_q, u"Договорились"_q },
	BoardSectionInfo{ u"pause"_q, u"На паузе"_q },
};

static_assert(kBoardSections.size() == size_t(BoardSection::None));

const BoardSectionInfo &BoardSectionData(BoardSection section) {
	return kBoardSections[size_t(section)];
}

BoardSection StatusFromCode(const QString &code) {
	if (!code.isEmpty()) {
		for (auto i = size_t(BoardSection::Write); i != kBoardSections.size(); ++i) {
			if (kBoardSections[i].code == code) {
				return BoardSection(i);
			}
		}
	}
	return BoardSection::None;
}

struct ChatStatusItem {
	BoardSection status = BoardSection::None;
	TimeId since = 0;

	bool operator==(const ChatStatusItem &) const = default;
};

using ChatStatusMap = base::flat_map<uint64, ChatStatusItem>;

ChatStatusMap ChatStatusesFromJson(const QJsonObject &json, bool limit = true) {
	auto result = ChatStatusMap();
	for (auto i = json.constBegin(); i != json.constEnd(); ++i) {
		const auto id = i.key().toLongLong();
		const auto value = i.value().toString();
		const auto split = value.indexOf(':');
		const auto status = StatusFromCode((split < 0) ? value : value.left(split));
		auto validSince = true;
		const auto since = (split < 0)
			? qint64(0)
			: value.mid(split + 1).toLongLong(&validSince);
		if (id && status != BoardSection::None && validSince
			&& since >= 0 && since <= std::numeric_limits<TimeId>::max()) {
			result.emplace(QuietPeerId(id).value, ChatStatusItem{
				.status = status,
				.since = TimeId(since),
			});
			if (limit && result.size() == kChatStatusLimit) {
				break;
			}
		}
	}
	return result;
}

QJsonObject ChatStatusesToJson(const ChatStatusMap &chats) {
	auto result = QJsonObject();
	for (const auto &[id, item] : chats) {
		result.insert(QuietDialogId(PeerId(id)),
			BoardSectionData(item.status).code + ':' + QString::number(item.since));
	}
	return result;
}

QJsonArray WorkChatsToJson(const ChatStatusMap &chats) {
	auto result = QJsonArray();
	for (const auto &[id, item] : chats) {
		if (item.status == BoardSection::Work) {
			result.push_back(QuietDialogId(PeerId(id)));
		}
	}
	return result;
}

QJsonValue ChatStatusSnapshot(const QJsonObject &settings) {
	const auto statuses = settings.value(u"chatStatuses"_q);
	const auto work = settings.value(u"workChats"_q);
	if (statuses.isObject() || !work.isArray()) {
		return statuses;
	}
	auto result = QJsonObject();
	for (const auto &id : work.toArray()) {
		if (const auto dialogId = id.toString().toLongLong()) {
			result.insert(QString::number(dialogId), u"work:0"_q);
		}
	}
	return result;
}

QString ChatStatusStateKey(const QString &key, not_null<Main::Session*> session) {
	return key + '_' + QString::number(session->userId().bare);
}

ChatStatusMap MergeChatStatusEdits(QJsonObject snapshot, const QJsonObject &edits) {
	// Сначала снимаем и обновляем статусы, затем добавляем новые. Снимок
	// сервера может уже содержать 500 записей.
	for (auto i = edits.constBegin(); i != edits.constEnd(); ++i) {
		snapshot.remove(i.key());
	}
	auto result = ChatStatusesFromJson(snapshot);
	for (const auto &[id, item] : ChatStatusesFromJson(edits, false)) {
		result.emplace(id, item);
	}
	while (result.size() > kChatStatusLimit) {
		const auto oldest = ranges::min_element(result, ranges::less(), [](const auto &entry) {
			return entry.second.since;
		});
		result.erase(oldest);
	}
	return result;
}

ChatStatusMap &ChatStatuses(not_null<Main::Session*> session) {
	static auto accounts = base::flat_map<uint64, ChatStatusMap>();
	const auto id = uint64(session->userId().bare);
	if (!accounts.contains(id)) {
		const auto state = ReadState();
		accounts.emplace(id, MergeChatStatusEdits(
			state.value(ChatStatusStateKey(u"chatStatuses"_q, session)).toObject(),
			state.value(ChatStatusStateKey(u"chatStatusEdits"_q, session)).toObject()));
	}
	return accounts.find(id)->second;
}

Main::Session *ActiveSettingsSession() {
	const auto window = Core::App().activePrimaryWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	return controller ? &controller->session() : nullptr;
}

rpl::event_stream<> &ChatStatusesStream() {
	static auto result = rpl::event_stream<>();
	return result;
}

ChatStatusItem FindChatStatus(not_null<History*> history) {
	const auto &chats = ChatStatuses(&history->session());
	const auto i = chats.find(history->peer->id.value);
	return (i != chats.end()) ? i->second : ChatStatusItem();
}

void ReplaceChatStatuses(
		not_null<Main::Session*> session,
		ChatStatusMap chats) {
	auto &current = ChatStatuses(session);
	if (ranges::equal(chats, current)) {
		return;
	}
	const auto was = std::exchange(current, std::move(chats));
	SetState(ChatStatusStateKey(u"chatStatuses"_q, session), ChatStatusesToJson(current));
	const auto refresh = [=](uint64 id) {
		if (const auto history = session->data().historyLoaded(PeerId(id))) {
			history->updateChatListEntry();
		}
	};
	for (const auto &[id, item] : was) {
		const auto i = current.find(id);
		if (i == current.end() || i->second != item) {
			refresh(id);
		}
	}
	for (const auto &[id, item] : current) {
		if (!was.contains(id)) {
			refresh(id);
		}
	}
	ChatStatusesStream().fire({});
}

base::flat_set<uint64> QuietFromJson(const QJsonArray &list) {
	auto result = base::flat_set<uint64>();
	for (const auto &id : list) {
		if (const auto value = id.toString().toLongLong()) {
			result.emplace(QuietPeerId(value).value);
		}
	}
	return result;
}

QJsonArray QuietToJson(const base::flat_set<uint64> &chats) {
	auto result = QJsonArray();
	for (const auto id : chats) {
		result.push_back(QuietDialogId(PeerId(id)));
	}
	return result;
}

rpl::event_stream<> &QuietStream() {
	static auto result = rpl::event_stream<>();
	return result;
}

base::flat_set<uint64> &Quiet() {
	static auto result = QuietFromJson(ReadState().value(u"quietChats"_q).toArray());
	return result;
}

// При изменении «Своих» обновляем выделение и снимаем тихие уведомления
void RefreshQuietChat(not_null<Main::Session*> session, uint64 id) {
	if (const auto history = session->data().historyLoaded(PeerId(id))) {
		history->updateChatListExistence();
		history->updateChatListEntry();
		if (Quiet().contains(id)) {
			Core::App().notifications().clearFromHistory(history);
		}
	}
}

void ReplaceQuiet(not_null<Main::Session*> session, base::flat_set<uint64> chats) {
	auto &quiet = Quiet();
	if (ranges::equal(chats, quiet)) {
		return;
	}
	const auto was = std::exchange(quiet, std::move(chats));
	SetState(u"quietChats"_q, QuietToJson(quiet));
	for (const auto id : was) {
		RefreshQuietChat(session, id);
	}
	for (const auto id : quiet) {
		RefreshQuietChat(session, id);
	}
	QuietStream().fire({});
}

QString FocusChatName(not_null<Main::Session*> session, uint64 id) {
	const auto peer = session->data().peerLoaded(PeerId(id));
	return peer ? peer->name() : (u"Чат "_q + QString::number(id));
}

// «Отложить ответ» — как LiteSnooze.java на Android. tglite.json → snoozedChats: [{id, until (мс), mid}],
// id чатов как на телефоне, поэтому список общий через /api/settings. До срока чат не в списке,
// если с откладывания не было нового; в срок — в «Ждут меня» первым с пометкой «Пора ответить».
constexpr auto kSnoozeHour = 10; // «Завтра» — в 10:00 по Москве
constexpr auto kSnoozeLimit = size_t(200);
constexpr auto kSnoozeRecheck = crl::time(6 * 3600 * 1000); // таймер дольше не ставим — перепроверим

struct SnoozeItem {
	qint64 until = 0; // мс
	qint64 mid = 0; // последнее сообщение чата при откладывании
};

base::flat_map<uint64, SnoozeItem> SnoozeFromJson(const QJsonArray &list) {
	auto result = base::flat_map<uint64, SnoozeItem>();
	for (const auto &value : list) {
		const auto item = value.toObject();
		if (const auto id = item.value(u"id"_q).toString().toLongLong()) {
			result.emplace(QuietPeerId(id).value, SnoozeItem{
				qint64(item.value(u"until"_q).toDouble()),
				qint64(item.value(u"mid"_q).toDouble()),
			});
		}
	}
	return result;
}

QJsonArray SnoozeToJson(const base::flat_map<uint64, SnoozeItem> &chats) {
	auto result = QJsonArray();
	for (const auto &[id, item] : chats) {
		result.push_back(QJsonObject{
			{ u"id"_q, QuietDialogId(PeerId(id)) },
			{ u"until"_q, double(item.until) },
			{ u"mid"_q, double(item.mid) },
		});
	}
	return result;
}

base::flat_map<uint64, SnoozeItem> &Snoozed() {
	static auto result = SnoozeFromJson(ReadState().value(u"snoozedChats"_q).toArray());
	return result;
}

rpl::event_stream<> &SnoozeStream() {
	static auto result = rpl::event_stream<>();
	return result;
}

qint64 NowMs() {
	return QDateTime::currentMSecsSinceEpoch();
}

const SnoozeItem *FindSnooze(not_null<const History*> history) {
	const auto &snoozed = Snoozed();
	const auto i = snoozed.find(history->peer->id.value);
	return (i != snoozed.end()) ? &i->second : nullptr;
}

qint64 LastServerId(not_null<const History*> history) {
	const auto last = history->lastServerMessage();
	return last ? qint64(last->id.bare) : 0;
}

// После срока человек ответил — отсрочка больше не нужна
bool SnoozeAnswered(not_null<const History*> history, const SnoozeItem &item) {
	const auto last = history->lastServerMessage();
	return last
		&& last->out()
		&& qint64(last->id.bare) > item.mid
		&& qint64(last->date()) * 1000 >= item.until;
}

void RefreshSnoozedChats(not_null<Main::Session*> session) {
	for (const auto &[id, item] : Snoozed()) {
		if (const auto history = session->data().historyLoaded(PeerId(id))) {
			history->updateChatListExistence();
		}
	}
	SnoozeStream().fire({});
}

// Ближайший срок — вернуть чат в список, когда приложение открыто
void ArmSnoozeTimer(not_null<Main::Session*> session, qint64 until) {
	static auto armed = qint64(0);
	const auto now = NowMs();
	if (armed > now && armed <= until) {
		return;
	}
	armed = until;
	const auto delay = std::clamp(until - now + 1000, crl::time(1000), kSnoozeRecheck);
	base::call_delayed(delay, session.get(), [=] {
		armed = 0;
		RefreshSnoozedChats(session);
	});
}

void ReplaceSnoozed(
		not_null<Main::Session*> session,
		base::flat_map<uint64, SnoozeItem> chats) {
	auto &snoozed = Snoozed();
	const auto same = (chats.size() == snoozed.size()) && ranges::all_of(chats, [&](const auto &pair) {
		const auto i = snoozed.find(pair.first);
		return (i != snoozed.end())
			&& (i->second.until == pair.second.until)
			&& (i->second.mid == pair.second.mid);
	});
	if (same) {
		return;
	}
	const auto was = std::exchange(snoozed, std::move(chats));
	while (snoozed.size() > kSnoozeLimit) {
		snoozed.erase(snoozed.begin());
	}
	SetState(u"snoozedChats"_q, SnoozeToJson(snoozed));
	for (const auto &[id, item] : was) {
		if (const auto history = session->data().historyLoaded(PeerId(id))) {
			history->updateChatListExistence();
		}
	}
	RefreshSnoozedChats(session);
}

void SetSnooze(not_null<History*> history, qint64 until) {
	auto chats = Snoozed();
	const auto id = history->peer->id.value;
	chats.remove(id);
	if (until > 0) {
		chats.emplace(id, SnoozeItem{ until, LastServerId(history) });
	}
	ReplaceSnoozed(&history->session(), std::move(chats));
}

// «Не требует ответа» — как LiteWaiting.java на Android. tglite.json → waitingDismissed: [{id, mid}],
// id как на телефоне; чат убран из «Ждут меня», пока не придёт сообщение новее mid.
constexpr auto kDismissedLimit = size_t(200);

base::flat_map<uint64, qint64> DismissedFromJson(const QJsonArray &list) {
	auto result = base::flat_map<uint64, qint64>();
	for (const auto &value : list) {
		const auto item = value.toObject();
		if (const auto id = item.value(u"id"_q).toString().toLongLong()) {
			result.emplace(QuietPeerId(id).value, qint64(item.value(u"mid"_q).toDouble()));
		}
	}
	return result;
}

QJsonArray DismissedToJson(const base::flat_map<uint64, qint64> &chats) {
	auto result = QJsonArray();
	for (const auto &[id, mid] : chats) {
		result.push_back(QJsonObject{
			{ u"id"_q, QuietDialogId(PeerId(id)) },
			{ u"mid"_q, double(mid) },
		});
	}
	return result;
}

base::flat_map<uint64, qint64> &Dismissed() {
	static auto result = DismissedFromJson(ReadState().value(u"waitingDismissed"_q).toArray());
	return result;
}

void ReplaceDismissed(base::flat_map<uint64, qint64> chats) {
	auto &dismissed = Dismissed();
	if (ranges::equal(chats, dismissed)) {
		return;
	}
	dismissed = std::move(chats);
	while (dismissed.size() > kDismissedLimit) {
		dismissed.erase(dismissed.begin());
	}
	SetState(u"waitingDismissed"_q, DismissedToJson(dismissed));
}

bool WaitingDismissed(not_null<const History*> history) {
	const auto &dismissed = Dismissed();
	const auto i = dismissed.find(history->peer->id.value);
	return (i != dismissed.end()) && (LastServerId(history) <= i->second);
}

// Написавшие снова уже вернулись — их записи больше ничего не значат
base::flat_map<uint64, qint64> ActualDismissed(not_null<Main::Session*> session) {
	auto result = Dismissed();
	for (auto i = result.begin(); i != result.end();) {
		const auto history = session->data().historyLoaded(PeerId(i->first));
		if (history && LastServerId(history) > i->second) {
			i = result.erase(i);
		} else {
			++i;
		}
	}
	return result;
}

void DismissWaiting(not_null<History*> history) {
	auto chats = ActualDismissed(&history->session());
	chats[history->peer->id.value] = LastServerId(history);
	ReplaceDismissed(std::move(chats));
}

// Ответили после срока — убрать напоминание
void ClearAnsweredSnoozed(not_null<Main::Session*> session) {
	auto chats = Snoozed();
	const auto now = NowMs();
	for (auto i = chats.begin(); i != chats.end();) {
		const auto history = session->data().historyLoaded(PeerId(i->first));
		if (history && i->second.until <= now && SnoozeAnswered(history, i->second)) {
			i = chats.erase(i);
		} else {
			++i;
		}
	}
	ReplaceSnoozed(session, std::move(chats));
}

qint64 TomorrowMorning() {
	const auto moscow = QTimeZone(QByteArrayLiteral("Europe/Moscow"));
	const auto now = QDateTime::currentDateTime().toTimeZone(moscow);
	return QDateTime(now.date().addDays(1), QTime(kSnoozeHour, 0), moscow).toMSecsSinceEpoch();
}

QString SnoozeWhen(qint64 until) {
	const auto when = QDateTime::fromMSecsSinceEpoch(until);
	const auto days = QDate::currentDate().daysTo(when.date());
	const auto time = when.toString(u"HH:mm"_q);
	return (days == 0)
		? (u"сегодня "_q + time)
		: (days == 1)
		? (u"завтра "_q + time)
		: when.toString(u"dd.MM HH:mm"_q);
}

QString SnoozeLabel(not_null<const History*> history) {
	const auto item = FindSnooze(history);
	return !item
		? QString()
		: (item->until <= NowMs())
		? u"Пора ответить"_q
		: (u"до "_q + SnoozeWhen(item->until));
}

base::flat_set<uint64> &Stealth() {
	static auto result = base::flat_set<uint64>();
	return result;
}

void ShowSnoozeTimeBox(
		not_null<Window::SessionController*> controller,
		not_null<History*> history) {
	const auto item = FindSnooze(history);
	const auto time = item ? TimeId(item->until / 1000) : TimeId(TomorrowMorning() / 1000);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		Ui::ChooseDateTimeBox(box, {
			.title = rpl::single(u"Отложить до"_q),
			.submit = rpl::single(u"Отложить"_q),
			.done = [=](TimeId result) {
				box->closeBox();
				SetSnooze(history, qint64(result) * 1000);
				controller->showToast(u"Отложено до "_q + SnoozeWhen(qint64(result) * 1000)
					+ u". Можно читать — в срок чат будет в «Ждут меня» с пометкой «Пора ответить»"_q);
			},
			.min = [] { return base::unixtime::now() + 60; },
			.time = time,
		});
	}));
}

} // namespace

bool HideStories() {
	const auto state = ReadState();
	return !state.contains(u"hideStories"_q)
		|| state.value(u"hideStories"_q).toBool();
}

bool HideRecentSearch() {
	const auto state = ReadState();
	return !state.contains(u"hideRecentSearch"_q)
		|| state.value(u"hideRecentSearch"_q).toBool();
}

bool &HideArchiveJunkFlag() {
	static auto result = [] {
		const auto state = ReadState();
		return !state.contains(u"hideArchiveChannels"_q)
			|| state.value(u"hideArchiveChannels"_q).toBool();
	}();
	return result;
}

bool &HideArchiveBotsFlag() {
	static auto result = ReadState().value(u"hideArchiveBots"_q).toBool(true);
	return result;
}

bool &QuietGroupsFlag() {
	static auto result = ReadState().value(u"quietGroups"_q).toBool(true);
	return result;
}

bool HideArchiveJunk() {
	return HideArchiveJunkFlag() || HideArchiveBotsFlag();
}

bool HideArchiveBots() {
	return HideArchiveBotsFlag();
}

// Канал или открытая группа в архиве, где вы не создатель и не админ, или чужой бот.
// Закреплённое в архиве не прячем.
bool ArchiveJunkHidden(not_null<const History*> history) {
	if (IsQuiet(history->peer) || !history->folder() || history->isPinnedDialog(FilterId())) {
		return false;
	}
	if (const auto user = history->peer->asUser()) {
		return HideArchiveBotsFlag()
			&& user->isBot()
			&& (user->id.value != kTaktBotId)
			&& (user->id.value != kMayakBotId)
			&& !(user->botInfo && user->botInfo->canEditInformation);
	}
	const auto channel = history->peer->asChannel();
	return HideArchiveJunkFlag()
		&& channel
		&& !channel->amCreator()
		&& !channel->hasAdminRights()
		&& (channel->isBroadcast() || channel->isPublic());
}

void SetHideArchiveBots(not_null<Main::Session*> session, bool enabled) {
	if (HideArchiveBotsFlag() == enabled) {
		return;
	}
	HideArchiveBotsFlag() = enabled;
	SetState(u"hideArchiveBots"_q, enabled);
	session->data().enumerateUsers([=](not_null<UserData*> user) {
		if (!user->isBot()) {
			return;
		} else if (const auto history = session->data().historyLoaded(user)) {
			history->updateChatListExistence();
		}
	});
}

bool QuietGroups() {
	return QuietGroupsFlag();
}

// Тихая группа: вы её не читаете (больше kQuietUnread непрочитанных), вы не создатель и не админ.
// Плюм не присылает от неё уведомлений, кроме упоминаний и ответов вам.
bool QuietGroup(not_null<const History*> history) {
	if (!QuietGroupsFlag() || history->unreadCount() < kQuietUnread) {
		return false;
	} else if (const auto channel = history->peer->asChannel()) {
		return channel->isMegagroup()
			&& !channel->amCreator()
			&& !channel->hasAdminRights();
	} else if (const auto chat = history->peer->asChat()) {
		return !chat->amCreator() && !chat->hasAdminRights();
	}
	return false;
}

void SetQuietGroups(bool enabled) {
	QuietGroupsFlag() = enabled;
	SetState(u"quietGroups"_q, enabled);
}

constexpr auto kPlumeBotId = uint64(8629329150); // @plume_organizer_bot
constexpr auto kWaitingSeconds = 30 * 24 * 3600; // последнее слово за собеседником — ждёт вас 30 дней

// «Сводка» убрана (21.11.2026, владелец: «убери эту сводку вообще»): шумные чаты больше не прячутся.
bool NoisyDigest() {
	return false;
}

// Чаты, где вы сами писали за 14 дней, не шумные (14.11.2026, владелец: «не прятать чаты, где я пишу»).
// Время своего последнего сообщения по чату — в tglite.json (mineChats), только на этом устройстве.
constexpr auto kMineSeconds = TimeId(14 * 24 * 3600);
constexpr auto kMineCheckDelay = crl::time(1500); // пауза между запросами «писал ли я тут»

base::flat_map<uint64, TimeId> &MineChats() {
	static auto result = [] {
		auto map = base::flat_map<uint64, TimeId>();
		const auto saved = ReadState().value(u"mineChats"_q).toObject();
		for (auto i = saved.begin(); i != saved.end(); ++i) {
			map.emplace(i.key().toULongLong(), TimeId(i.value().toDouble()));
		}
		return map;
	}();
	return result;
}

bool WroteRecently(not_null<PeerData*> peer) {
	const auto &mine = MineChats();
	const auto i = mine.find(peer->id.value);
	return (i != mine.end()) && (i->second > base::unixtime::now() - kMineSeconds);
}

void SaveMineChatsLater() {
	static auto scheduled = false;
	if (std::exchange(scheduled, true)) {
		return;
	}
	base::call_delayed(5000, QCoreApplication::instance(), [] {
		scheduled = false;
		const auto from = base::unixtime::now() - kMineSeconds;
		auto json = QJsonObject();
		for (const auto &[id, date] : MineChats()) {
			if (date > from) {
				json.insert(QString::number(id), double(date));
			}
		}
		SetState(u"mineChats"_q, json);
	});
}

void NoteMine(not_null<History*> history, TimeId date) {
	const auto was = WroteRecently(history->peer);
	auto &stored = MineChats()[history->peer->id.value];
	if (stored >= date) {
		return;
	}
	stored = date;
	SaveMineChatsLater();
	if (!was && WroteRecently(history->peer)) {
		crl::on_main(&history->session(), [=] {
			history->refreshPlumeNoisy();
		});
	}
}

void NoteOwnMessage(not_null<HistoryItem*> item) {
	if (!item->out()
		|| item->isService()
		|| item->isScheduled()
		|| item->history()->peer->isUser()
		|| item->date() <= base::unixtime::now() - kMineSeconds) {
		return;
	}
	NoteMine(item->history(), item->date());
}

// Спрятанная группа: один раз за запуск спросить у Telegram, писали ли вы в ней за 14 дней
// (в списке чатов видно только последнее сообщение). По одному запросу, с паузой.
auto &CheckMineQueue() {
	static auto result = std::deque<std::pair<base::weak_ptr<Main::Session>, PeerId>>();
	return result;
}

bool &CheckMineRunning() {
	static auto result = false;
	return result;
}

void CheckMineNext() {
	auto &queue = CheckMineQueue();
	while (!queue.empty()) {
		const auto [weak, peerId] = queue.front();
		queue.pop_front();
		const auto session = weak.get();
		const auto history = session
			? session->data().historyLoaded(peerId)
			: nullptr;
		if (!history || WroteRecently(history->peer)) {
			continue;
		}
		using Flag = MTPmessages_Search::Flag;
		session->api().request(MTPmessages_Search(
			MTP_flags(Flag::f_from_id),
			history->peer->input(),
			MTP_string(QString()),
			MTP_inputPeerSelf(),
			MTP_inputPeerEmpty(),
			MTPVector<MTPReaction>(),
			MTP_int(0), // top_msg_id
			MTP_inputMessagesFilterEmpty(),
			MTP_int(base::unixtime::now() - kMineSeconds), // min_date
			MTP_int(0), // max_date
			MTP_int(0), // offset_id
			MTP_int(0), // add_offset
			MTP_int(1), // limit
			MTP_int(0), // max_id
			MTP_int(0), // min_id
			MTP_long(0) // hash
		)).done([=](const MTPmessages_Messages &result) {
			const auto list = result.match([](
					const MTPDmessages_messagesNotModified &) {
				return QVector<MTPMessage>();
			}, [](const auto &data) {
				return data.vmessages().v;
			});
			for (const auto &message : list) {
				const auto date = message.match([](const MTPDmessageEmpty &) {
					return TimeId(0);
				}, [](const auto &data) {
					return TimeId(data.vdate().v);
				});
				if (date > base::unixtime::now() - kMineSeconds) {
					NoteMine(history, date);
				}
			}
			base::call_delayed(kMineCheckDelay, session, CheckMineNext);
		}).fail([=] {
			base::call_delayed(kMineCheckDelay * 4, session, CheckMineNext);
		}).send();
		return;
	}
	CheckMineRunning() = false;
}

void CheckMineLater(not_null<const History*> history) {
	static auto asked = base::flat_set<uint64>();
	if (!asked.emplace(history->peer->id.value).second) {
		return;
	}
	// Очередь общая для всех аккаунтов; запрос — от аккаунта этого чата
	CheckMineQueue().emplace_back(
		base::make_weak(&history->session()),
		history->peer->id);
	if (!std::exchange(CheckMineRunning(), true)) {
		base::call_delayed(
			kMineCheckDelay,
			QCoreApplication::instance(),
			CheckMineNext);
	}
}

// Шумный чат: чужой канал или группа без звука, где вы не создатель и не админ. Закреплённые
// и те, где вы сами писали за 14 дней, — не шумные.
bool NoisyHidden(not_null<const History*> history) {
	if (IsQuiet(history->peer) || !NoisyDigest() || history->isPinnedDialog(FilterId())) {
		return false;
	} else if (WroteRecently(history->peer)) {
		return false;
	} else if (const auto channel = history->peer->asChannel()) {
		const auto noisy = !channel->isCommunity()
			&& !channel->amCreator()
			&& !channel->hasAdminRights()
			&& (channel->isBroadcast() || history->muted());
		if (noisy && !channel->isBroadcast()) {
			CheckMineLater(history);
		}
		return noisy;
	} else if (const auto chat = history->peer->asChat()) {
		const auto noisy = !chat->amCreator()
			&& !chat->hasAdminRights()
			&& history->muted();
		if (noisy) {
			CheckMineLater(history);
		}
		return noisy;
	}
	return false;
}

// Бот Такт спрятан: всё с ним — через Помощника, а сам бот отвечает людям на сервере.
constexpr auto kHiddenTaktBotId = uint64(8909004776); // @takt52_bot

bool &HideTaktBotFlag() {
	static auto result = ReadState().value(u"hideTaktBot"_q).toBool(true);
	return result;
}

bool HideTaktBot() {
	return HideTaktBotFlag();
}

bool TaktBotHidden(not_null<const History*> history) {
	return HideTaktBotFlag()
		&& (history->peer->id == peerFromUser(UserId(kHiddenTaktBotId)));
}

void SetHideTaktBot(not_null<Main::Session*> session, bool enabled) {
	if (HideTaktBotFlag() == enabled) {
		return;
	}
	HideTaktBotFlag() = enabled;
	SetState(u"hideTaktBot"_q, enabled);
	const auto peer = peerFromUser(UserId(kHiddenTaktBotId));
	if (const auto history = session->data().historyLoaded(peer)) {
		history->updateChatListExistence();
	}
}

bool &HideMayakBotFlag() {
	static auto result = ReadState().value(u"hideMayakBot"_q).toBool(true);
	return result;
}

bool HideMayakBot() {
	return HideMayakBotFlag();
}

bool MayakBotHidden(not_null<const History*> history) {
	return HideMayakBotFlag()
		&& (history->peer->id == peerFromUser(UserId(kMayakBotId)));
}

void SetHideMayakBot(not_null<Main::Session*> session, bool enabled) {
	if (HideMayakBotFlag() == enabled) {
		return;
	}
	HideMayakBotFlag() = enabled;
	SetState(u"hideMayakBot"_q, enabled);
	const auto peer = peerFromUser(UserId(kMayakBotId));
	if (const auto history = session->data().historyLoaded(peer)) {
		history->updateChatListExistence();
	}
}

void SetHideArchiveJunk(not_null<Main::Session*> session, bool enabled) {
	if (HideArchiveJunkFlag() == enabled) {
		return;
	}
	HideArchiveJunkFlag() = enabled;
	SetState(u"hideArchiveChannels"_q, enabled);
	const auto refresh = [=](auto peer) {
		if (const auto history = session->data().historyLoaded(peer->id)) {
			history->updateChatListExistence();
		}
	};
	session->data().enumerateGroups(refresh);
	session->data().enumerateBroadcasts(refresh);
}

bool MuteAll() {
	return MuteAllVariable().current();
}

rpl::producer<bool> MuteAllValue() {
	return MuteAllVariable().value();
}

void SetMuteAll(not_null<Window::SessionController*> controller, bool enabled) {
	if (MuteAll() == enabled) {
		return;
	}
	SetState(u"muteAll"_q, enabled);
	MuteAllVariable() = enabled;
	if (enabled) {
		Core::App().notifications().clearAll();
	}
	controller->showToast(enabled
		? u"Все уведомления выключены: Плюм молчит. Включить — там же."_q
		: u"Уведомления снова включены."_q);
}

bool FocusActive() {
	return Focus().on;
}

bool FocusHidden(not_null<const History*> history) {
	const auto &focus = Focus();
	return focus.on
		&& !focus.chats.empty()
		&& focus.chats.contains(history->peer->id.value);
}

rpl::producer<bool> FocusValue() {
	return FocusVariable().value();
}

bool GhostActive() {
	return GhostVariable().current();
}

rpl::producer<bool> GhostValue() {
	return GhostVariable().value();
}

void SetGhost(not_null<Window::SessionController*> controller, bool enabled) {
	if (GhostActive() == enabled) {
		return;
	}
	SetState(u"ghostMode"_q, enabled);
	GhostVariable() = enabled;
	const auto session = &controller->session();
	ApplyFocusPrivacy(session, enabled || FocusActive());
	session->api().updates().updateOnline();
	controller->showToast(enabled
		? u"Невидимка включена: для всех вы «не в сети», без «печатает…»."_q
		: FocusActive()
		? u"Невидимка выключена. Фокус ещё включён — вы по-прежнему «не в сети»."_q
		: u"Невидимка выключена: «Время захода» как было."_q);
}

static bool FocusBoxShown = false; // окно «Фокус-режим» открыто

void SetFocus(not_null<Window::SessionController*> controller, bool enabled) {
	auto &focus = Focus();
	if (focus.on == enabled) {
		return;
	}
	focus.on = enabled;
	SetState(u"focusMode"_q, enabled);
	FocusVariable() = enabled;
	const auto session = &controller->session();
	ApplyFocusPrivacy(session, enabled || GhostActive());
	session->api().updates().updateOnline();
	for (const auto id : focus.chats) {
		RefreshFocusChat(session, id);
	}
	controller->showToast(enabled
		? (focus.chats.empty()
			? u"Фокус включён: для всех вы не в сети. Выберите чаты, которые спрятать."_q
			: u"Фокус включён: для всех вы не в сети, выбранные чаты спрятаны."_q)
		: GhostActive()
		? u"Фокус выключен: чаты вернулись. Невидимка ещё включена."_q
		: u"Фокус выключен: «Время захода» как было, чаты вернулись."_q);
	if (enabled && focus.chats.empty() && !FocusBoxShown) {
		ShowFocusBox(controller); // без выбранных чатов прятать нечего — сразу выбор
	}
}

void ShowFocusBox(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Фокус-режим"_q));
		FocusBoxShown = true;
		box->lifetime().add([] { FocusBoxShown = false; });
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			u"Для всех вы «не в сети» («Время захода» — «Никто», при выключении вернётся как было). "
			u"Выбранные личные чаты пропадают из списка и не присылают уведомлений, "
			u"найти их можно поиском. Включать быстро — в разделе «Плюм» над папками."_q,
			st::boxLabel));
		const auto toggle = box->addRow(object_ptr<Ui::Checkbox>(
			box,
			u"Фокус-режим включён"_q,
			FocusActive()));
		toggle->checkedChanges() | rpl::on_next([=](bool checked) {
			SetFocus(controller, checked);
		}, toggle->lifetime());
		FocusValue() | rpl::on_next([=](bool on) {
			toggle->setChecked(on);
		}, toggle->lifetime());

		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				u"Скрытые чаты"_q,
				st::defaultSubsectionTitle),
			st::defaultSubsectionTitlePadding);
		const auto list = box->addRow(object_ptr<Ui::VerticalLayout>(box));
		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [=] {
			list->clear();
			if (Focus().chats.empty()) {
				list->add(object_ptr<Ui::FlatLabel>(
					list,
					u"Пока нет — добавьте ниже."_q,
					st::boxDividerLabel));
			}
			for (const auto id : Focus().chats) {
				list->add(object_ptr<Ui::LinkButton>(
					list,
					FocusChatName(session, id) + u"  ✕"_q
				))->setClickedCallback([=] {
					Focus().chats.remove(id);
					SaveFocusChats();
					RefreshFocusChat(session, id);
					(*rebuild)();
				});
			}
			list->resizeToWidth(list->width());
		};
		(*rebuild)();
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			u"Нажмите на чат, чтобы убрать его из скрытых."_q,
			st::boxDividerLabel));
		box->addRow(object_ptr<Ui::LinkButton>(
			box,
			u"+ Добавить чат"_q))->setClickedCallback([=] {
			const auto chooser = std::make_shared<base::weak_qptr<Ui::BoxContent>>();
			auto callback = [=](not_null<Data::Thread*> thread) {
				const auto id = thread->peer()->id.value;
				Focus().chats.emplace(id);
				SaveFocusChats();
				RefreshFocusChat(session, id);
				(*rebuild)();
				if (const auto strong = *chooser) {
					strong->closeBox();
				}
			};
			auto filter = [](not_null<Data::Thread*> thread) {
				const auto user = thread->peer()->asUser();
				return user && !user->isSelf() && !user->isBot()
					&& !Focus().chats.contains(thread->peer()->id.value);
			};
			*chooser = controller->show(Box<PeerListBox>(
				std::make_unique<ChooseRecipientBoxController>(
					session,
					std::move(callback),
					std::move(filter)),
				[](not_null<PeerListBox*> choose) {
					choose->setTitle(rpl::single(u"Какой чат спрятать"_q));
					choose->addButton(rpl::single(u"Отмена"_q), [=] {
						choose->closeBox();
					});
				}));
		});
		box->addButton(rpl::single(u"Готово"_q), [=] { box->closeBox(); });
	}));
}

QJsonObject PendingChatStatusEdits() {
	const auto session = ActiveSettingsSession();
	return session
		? ReadState().value(ChatStatusStateKey(u"chatStatusEdits"_q, session)).toObject()
		: QJsonObject();
}

QJsonObject SyncedSettings(const QJsonObject &remote, const QJsonObject &statusEdits) {
	auto chats = QJsonArray();
	for (const auto id : Focus().chats) {
		if (peerIsUser(PeerId(id))) {
			chats.push_back(QString::number(id));
		}
	}
	auto result = QJsonObject{
		{ u"hideStories"_q, HideStories() },
		{ u"hideRecentSearch"_q, HideRecentSearch() },
		{ u"hideArchiveChannels"_q, HideArchiveJunkFlag() },
		{ u"hideArchiveBots"_q, HideArchiveBotsFlag() },
		{ u"quietGroups"_q, QuietGroupsFlag() },
		{ u"muteAll"_q, MuteAll() },
		{ u"ghostMode"_q, GhostActive() },
		{ u"focusMode"_q, FocusActive() },
		{ u"focusChats"_q, chats },
		{ u"hideTaktBot"_q, HideTaktBotFlag() },
		{ u"hideMayakBot"_q, HideMayakBotFlag() },
		{ u"quietChats"_q, QuietToJson(Quiet()) },
		{ u"snoozedChats"_q, SnoozeToJson(Snoozed()) },
		{ u"waitingDismissed"_q, DismissedToJson(Dismissed()) },
	};
	if (!statusEdits.isEmpty()) {
		const auto statuses = MergeChatStatusEdits(
			ChatStatusSnapshot(remote).toObject(), statusEdits);
		result.insert(u"chatStatuses"_q, ChatStatusesToJson(statuses));
		result.insert(u"workChats"_q, WorkChatsToJson(statuses));
	}
	return result;
}

bool ApplySyncedChatStatuses(
		const QJsonObject &settings,
		qint64 updated,
		const QJsonObject &confirmedEdits) {
	const auto session = ActiveSettingsSession();
	if (!session) {
		return false;
	}
	static auto latestByAccount = base::flat_map<uint64, qint64>();
	auto &latest = latestByAccount[uint64(session->userId().bare)];
	if (updated < latest) {
		return false;
	}
	latest = updated;
	const auto snapshot = ChatStatusSnapshot(settings);
	if (snapshot.isObject()) {
		const auto key = ChatStatusStateKey(u"chatStatusEdits"_q, session);
		auto state = ReadState();
		auto edits = state.value(key).toObject();
		if (!confirmedEdits.isEmpty()) {
			for (auto i = confirmedEdits.constBegin(); i != confirmedEdits.constEnd(); ++i) {
				if (edits.value(i.key()) == i.value()) {
					edits.remove(i.key());
				}
			}
			state.insert(key, edits);
			WriteState(state);
		}
		ReplaceChatStatuses(session, MergeChatStatusEdits(snapshot.toObject(), edits));
	}
	return true;
}

qint64 SettingsUpdated() {
	return qint64(ReadState().value(u"settingsUpdated"_q).toDouble());
}

void SetSettingsUpdated(qint64 updated) {
	ApplyingRemote = true;
	SetState(u"settingsUpdated"_q, double(updated));
	ApplyingRemote = false;
}

bool ApplySyncedSettings(const QJsonObject &settings, qint64 updated) {
	const auto window = Core::App().activePrimaryWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	if (!controller) {
		return false;
	}
	const auto session = &controller->session();
	ApplyingRemote = true;
	const auto flag = [&](const QString &key, bool current, auto &&apply) {
		if (settings.contains(key) && settings.value(key).toBool() != current) {
			apply(settings.value(key).toBool());
		}
	};
	flag(u"hideStories"_q, HideStories(), [](bool v) {
		SetState(u"hideStories"_q, v);
	});
	flag(u"hideRecentSearch"_q, HideRecentSearch(), [](bool v) {
		SetState(u"hideRecentSearch"_q, v);
	});
	flag(u"hideArchiveChannels"_q, HideArchiveJunkFlag(), [&](bool v) {
		SetHideArchiveJunk(session, v);
	});
	flag(u"hideArchiveBots"_q, HideArchiveBotsFlag(), [&](bool v) {
		SetHideArchiveBots(session, v);
	});
	flag(u"hideTaktBot"_q, HideTaktBotFlag(), [&](bool v) {
		SetHideTaktBot(session, v);
	});
	flag(u"hideMayakBot"_q, HideMayakBotFlag(), [&](bool v) {
		SetHideMayakBot(session, v);
	});
	flag(u"quietGroups"_q, QuietGroupsFlag(), [](bool v) {
		SetQuietGroups(v);
	});
	flag(u"muteAll"_q, MuteAll(), [&](bool v) {
		SetMuteAll(controller, v);
	});
	if (settings.contains(u"quietChats"_q)) {
		ReplaceQuiet(session, QuietFromJson(settings.value(u"quietChats"_q).toArray()));
	}
	if (settings.contains(u"snoozedChats"_q)) {
		ReplaceSnoozed(session, SnoozeFromJson(settings.value(u"snoozedChats"_q).toArray()));
	}
	if (settings.contains(u"waitingDismissed"_q)) {
		ReplaceDismissed(DismissedFromJson(settings.value(u"waitingDismissed"_q).toArray()));
	}
	if (settings.contains(u"focusChats"_q)) {
		auto chats = base::flat_set<uint64>();
		for (const auto &id : settings.value(u"focusChats"_q).toArray()) {
			if (const auto value = id.toString().toULongLong()) {
				chats.emplace(value);
			}
		}
		auto &focus = Focus();
		if (chats != focus.chats) {
			const auto was = focus.chats;
			focus.chats = chats;
			SaveFocusChats();
			for (const auto id : was) {
				RefreshFocusChat(session, id);
			}
			for (const auto id : chats) {
				RefreshFocusChat(session, id);
			}
		}
	}
	const auto shown = FocusBoxShown;
	FocusBoxShown = true; // выбор чатов с другого устройства не открываем
	flag(u"ghostMode"_q, GhostActive(), [&](bool v) {
		SetGhost(controller, v);
	});
	flag(u"focusMode"_q, FocusActive(), [&](bool v) {
		SetFocus(controller, v);
	});
	FocusBoxShown = shown;
	SetState(u"settingsUpdated"_q, double(updated));
	ApplyingRemote = false;
	return true;
}

bool UpdateReady() {
	return UpdateReadyVariable().current();
}

rpl::producer<bool> UpdateReadyValue() {
	return UpdateReadyVariable().value();
}

void UpdateNow() {
	const auto window = Core::App().activePrimaryWindow();
	const auto capture = ::Media::Capture::instance();
	if (Core::App().calls().inCall()
		|| Core::App().calls().inGroupCall()
		|| (capture && capture->started())) {
		if (window) {
			window->showToast(u"Обновлю после звонка или записи"_q);
		}
		return;
	}
	if (window) {
		window->showToast(u"Проверяю обновления…"_q);
	}
	CheckUpdates(true, true);
}

void CheckUpdates(bool manual, bool install) {
	static auto checking = false;
	if (checking) return;
	checking = true;
	auto request = QNetworkRequest(QUrl(QString(kUpdateUrl)));
	request.setTransferTimeout(15000);
	const auto reply = Net()->get(request);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		reply->deleteLater();
		checking = false;
		const auto info = QJsonDocument::fromJson(reply->readAll()).object();
#ifdef Q_OS_WIN
		const auto platform = info.value(u"win"_q).toObject();
#else // Q_OS_WIN
		const auto platform = info.value(u"mac"_q).toObject();
#endif // Q_OS_WIN
		const auto build = platform.value(u"build"_q).toInt();
		const auto window = Core::App().activePrimaryWindow();
		if (reply->error() != QNetworkReply::NoError || !build) {
			if (manual && window) {
				window->showToast(u"Не удалось проверить обновления"_q);
			}
		} else if (build > kBuild) {
			// Всё, что вышло после этой сборки: history [{"win"|"mac": сборка, "notes"}] от старых к новым.
#ifdef Q_OS_WIN
			const auto key = u"win"_q;
#else // Q_OS_WIN
			const auto key = u"mac"_q;
#endif // Q_OS_WIN
			auto notes = QStringList();
			for (const auto &value : info.value(u"history"_q).toArray()) {
				const auto entry = value.toObject();
				const auto note = entry.value(u"notes"_q).toString().trimmed();
				if (entry.value(key).toInt() > kBuild
					&& !note.isEmpty()
					&& !notes.contains(note)) {
					notes.push_back(note);
				}
			}
			const auto last = info.value(u"notes"_q).toString().trimmed();
			if (notes.isEmpty() && !last.isEmpty()) {
				notes.push_back(last);
			}
			Pending() = PendingUpdate{
				.build = build,
				.url = platform.value(u"url"_q).toString(),
				.notes = notes,
			};
			UpdateReadyVariable() = true;
			if (install) {
				InstallUpdate(Pending().url);
			} else if (manual) {
				OfferUpdate(Pending().url, PendingNotesText());
			}
		} else {
			Pending() = PendingUpdate();
			UpdateReadyVariable() = false;
			if (manual && window) {
				window->showToast(u"У вас последняя версия Плюма"_q);
			}
		}
	});
}

namespace {

base::flat_set<uint64> &HiddenAccountIds() {
	static auto result = [] {
		auto ids = base::flat_set<uint64>();
		for (const auto &v : ReadState().value(u"hiddenAccounts"_q).toArray()) {
			if (const auto id = v.toString().toULongLong()) {
				ids.emplace(id);
			}
		}
		return ids;
	}();
	return result;
}

rpl::event_stream<> &HiddenAccountsStream() {
	static auto result = rpl::event_stream<>();
	return result;
}

QString AccountTitle(not_null<Main::Account*> account) {
	const auto user = account->session().user();
	const auto phone = user->phone();
	return phone.isEmpty()
		? user->name()
		: (user->name() + u" (+"_q + phone + u")"_q);
}

} // namespace

bool AccountHidden(not_null<Main::Account*> account) {
	const auto &ids = HiddenAccountIds();
	return !ids.empty()
		&& account->sessionExists()
		&& ids.contains(account->session().userId().bare);
}

rpl::producer<> HiddenAccountsChanges() {
	return HiddenAccountsStream().events();
}

void SetAccountHidden(not_null<Main::Account*> account, bool hidden) {
	if (!account->sessionExists() || AccountHidden(account) == hidden) {
		return;
	}
	auto &ids = HiddenAccountIds();
	const auto id = account->session().userId().bare;
	if (hidden) {
		ids.emplace(id);
	} else {
		ids.remove(id);
	}
	auto list = QJsonArray();
	for (const auto hiddenId : ids) {
		list.push_back(QString::number(hiddenId));
	}
	SetState(u"hiddenAccounts"_q, list);
	HiddenAccountsStream().fire({});
	Core::App().domain().notifyUnreadBadgeChanged();
	ReportAccounts();
}

void ShowHiddenAccountsBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Скрытые аккаунты"_q));
		auto count = 0;
		for (const auto &account : Core::App().domain().orderedAccounts()) {
			if (!AccountHidden(account)) {
				continue;
			}
			++count;
			const auto active = (account == &controller->session().account());
			const auto button = box->addRow(
				object_ptr<Ui::SettingsButton>(
					box,
					rpl::single(AccountTitle(account)
						+ (active ? u" — открыт"_q : QString())),
					st::settingsButtonNoIcon),
				style::margins());
			button->setClickedCallback([=] {
				box->closeBox();
				if (!active) {
					base::call_delayed(200, account, [=] {
						Core::App().domain().maybeActivate(account);
					});
				}
			});
		}
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			count
				? u"Нажмите — откроется этот аккаунт. Скрытые аккаунты не видны "
					u"в списке аккаунтов и не присылают уведомлений. Вернуть в список — "
					u"«Настройки Плюма» → «Аккаунты»."_q
				: u"Скрытых аккаунтов нет."_q,
			st::boxDividerLabel));
		box->addButton(rpl::single(u"Настройки Плюма"_q), [=] {
			box->closeBox();
			ShowSettingsBox(controller);
		});
		box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	}));
}

void Start() {
	static auto vpnWatch = new QTimer(QCoreApplication::instance());
	if (!vpnWatch->isActive()) {
		// Другой VPN включили или выключили — переключаемся без перезапуска.
		QObject::connect(vpnWatch, &QTimer::timeout, [] {
			if (!VpnEnabled()) {
				return;
			}
			const auto other = OtherVpnActive();
			if (other && Xray) {
				StopXray();
				ApplyProxy(false);
			} else if (!other && !Xray) {
				StartXray();
			}
		});
		vpnWatch->start(20 * 1000);
	}
	if (VpnEnabled()) {
		if (!StartXray()) {
			// В кэше нет подписки или она испорчена — скачиваем заново.
			FetchSubscription([](QString error) {
				if (error.isEmpty()) {
					StartXray();
				} else {
					LastError = error;
				}
			});
		} else {
			FetchSubscription([](QString) {});
		}
	}
	StartCommandPolling();
	StartAccountSync();
	static auto timer = new QTimer(QCoreApplication::instance());
	if (!timer->isActive()) {
		QObject::connect(timer, &QTimer::timeout, [] { CheckUpdates(false); });
		timer->start(3 * 60 * 60 * 1000);
	}
	base::call_delayed(10000, QCoreApplication::instance(), [] {
		CheckUpdates(false);
	});
}

void Stop() {
	StopXray();
}

namespace {

// Переключатель как в настройках Telegram — ползунок на всю строку.
not_null<Ui::SettingsButton*> AddToggle(
		not_null<Ui::GenericBox*> box,
		const QString &text,
		rpl::producer<bool> value) {
	const auto button = box->addRow(
		object_ptr<Ui::SettingsButton>(
			box,
			rpl::single(text),
			st::settingsButtonNoIcon),
		style::margins());
	button->toggleOn(std::move(value));
	return button;
}

not_null<Ui::SettingsButton*> AddLink(
		not_null<Ui::GenericBox*> box,
		const QString &text) {
	return box->addRow(
		object_ptr<Ui::SettingsButton>(
			box,
			rpl::single(text),
			st::settingsButtonNoIcon),
		style::margins());
}

void AddHint(not_null<Ui::GenericBox*> box, const QString &text) {
	box->addRow(
		object_ptr<Ui::FlatLabel>(box, text, st::boxDividerLabel),
		style::margins(
			st::boxRowPadding.left(),
			0,
			st::boxRowPadding.right(),
			st::boxRowPadding.bottom()));
}

QFont StatFont(int size) {
	auto result = st::semiboldFont->f;
	result.setPixelSize(style::ConvertScale(size));
	return result;
}

// Ждёт вас: личный чат с непрочитанным или где последнее слово за собеседником (до 2 дней),
// в группе или канале — упоминание вам; плюс отмеченные «непрочитанными» и сводки бота Плюм.
bool Waiting(not_null<History*> history, TimeId now) {
	if (FocusHidden(history)
		|| TaktBotHidden(history)
		|| SnoozeHidden(history)
		|| WaitingDismissed(history)) {
		return false;
	} else if (SnoozeDue(history)) {
		return true; // Плюм: срок отсрочки — «Пора ответить», даже если прочитано
	} else if (history->unreadMark() || history->unreadMentions().has()) {
		return true;
	}
	const auto user = history->peer->asUser();
	if (!user
		|| user->isSelf()
		|| user->isInaccessible()
		|| user->isServiceUser()
		|| user->isRepliesChat()
		|| user->isVerifyCodes()
		|| (user->isBot() && user->id.value != kPlumeBotId)) {
		return false;
	} else if (history->unreadCount() > 0) {
		return true;
	} else if (user->id.value == kPlumeBotId) {
		return false;
	}
	const auto last = history->chatListMessage();
	return last
		&& !last->out()
		&& !last->isService()
		&& (last->date() > now - kWaitingSeconds);
}

QString WaitingWhen(TimeId date) {
	const auto when = base::unixtime::parse(date);
	const auto days = when.date().daysTo(QDate::currentDate());
	return (days == 0)
		? when.toString(u"HH:mm"_q)
		: (days == 1)
		? u"вчера"_q
		: when.toString(u"dd.MM"_q);
}

// Ждут вашего ответа, «Пора ответить» и новые — сверху
std::vector<not_null<History*>> WaitingChats(not_null<Main::Session*> session) {
	const auto now = base::unixtime::now();
	auto result = std::vector<not_null<History*>>();
	const auto visit = [&](not_null<PeerData*> peer) {
		if (const auto history = session->data().historyLoaded(peer)) {
			if (Waiting(history, now)) {
				result.push_back(history);
			}
		}
	};
	session->data().enumerateUsers([&](not_null<UserData*> user) {
		visit(user);
	});
	session->data().enumerateGroups([&](not_null<PeerData*> peer) {
		visit(peer);
	});
	session->data().enumerateBroadcasts([&](not_null<ChannelData*> channel) {
		visit(channel);
	});
	ranges::sort(result, ranges::greater(), [](not_null<History*> history) {
		return std::make_pair(SnoozeDue(history), history->chatListTimeId());
	});
	return result;
}

// «По одному»: основной список без архива, шумных, отложенных и спрятанных фокусом —
// люди с новым или «отмеченные непрочитанными», группы с упоминанием или ответом вам.
bool InboxCandidate(not_null<History*> history) {
	if (history->folder()
		|| FocusHidden(history)
		|| TaktBotHidden(history)
		|| MayakBotHidden(history)
		|| SnoozeHidden(history)
		|| NoisyHidden(history)) {
		return false;
	} else if (SnoozeDue(history)) {
		return true;
	}
	const auto peer = history->peer;
	if (const auto user = peer->asUser()) {
		return !user->isSelf()
			&& !user->isInaccessible()
			&& !user->isServiceUser()
			&& !user->isRepliesChat()
			&& !user->isVerifyCodes()
			&& !user->isBot()
			&& (history->unreadCount() > 0 || history->unreadMark());
	} else if (peer->isChat() || peer->isMegagroup()) {
		return history->unreadMentions().has() || history->unreadMark();
	}
	return false;
}

// «Пора ответить» и новые — сверху
std::vector<not_null<History*>> InboxChats(not_null<Main::Session*> session) {
	auto result = std::vector<not_null<History*>>();
	for (const auto row : *session->data().chatsList()->indexed()) {
		if (const auto history = row->history()) {
			if (InboxCandidate(history)) {
				result.push_back(history);
			}
		}
	}
	ranges::sort(result, ranges::greater(), [](not_null<History*> history) {
		return std::make_pair(SnoozeDue(history), history->chatListTimeId());
	});
	return result;
}

// Открыть чат справа без отметки «прочитано» (как «Прочитать незаметно»), до ухода из чата.
void OpenStealthChat(not_null<Window::SessionController*> controller, not_null<PeerData*> peer) {
	const auto id = peer->id.value;
	Stealth().emplace(id);
	controller->showPeerHistory(peer);
	// Ушли из чата — режим заканчивается, чат остаётся непрочитанным
	controller->activeChatChanges() | rpl::filter([=](const Dialogs::Key &key) {
		return !key.peer() || key.peer()->id.value != id;
	}) | rpl::take(1) | rpl::to_empty | rpl::on_next([=] {
		Stealth().remove(id);
	}, controller->lifetime());
}

// Прочитано на всех устройствах: сообщения, метка «непрочитан» и упоминания.
void ReadInboxChat(not_null<History*> history) {
	MarkStealthRead(history);
	if (history->unreadMark()) {
		history->owner().histories().changeDialogUnreadMark(history, false);
	}
	if (history->unreadMentions().has()) {
		const auto peer = history->peer;
		peer->session().api().request(MTPmessages_ReadMentions(
			MTP_flags(MTPmessages_ReadMentions::Flag()),
			peer->input(),
			MTP_int(0)
		)).done([=](const MTPmessages_AffectedHistory &result) {
			peer->session().api().applyAffectedHistory(peer, result);
			peer->owner().history(peer)->clearUnreadMentionsFor(MsgId(0));
		}).send();
	}
}

} // namespace

bool IsQuiet(not_null<PeerData*> peer) {
	return Quiet().contains(peer->id.value);
}

void SetQuiet(not_null<Main::Session*> session, not_null<PeerData*> peer, bool quiet) {
	auto chats = Quiet();
	if (quiet) {
		chats.emplace(peer->id.value);
	} else {
		chats.remove(peer->id.value);
	}
	ReplaceQuiet(session, std::move(chats));
}

std::vector<not_null<History*>> QuietChats(not_null<Main::Session*> session) {
	auto result = std::vector<not_null<History*>>();
	for (const auto id : Quiet()) {
		if (const auto peer = session->data().peerLoaded(PeerId(id))) {
			result.push_back(session->data().history(peer));
		}
	}
	ranges::sort(result, ranges::greater(), [](not_null<History*> history) {
		return history->chatListTimeId();
	});
	// Закреплённые — наверху, как в общем списке
	std::stable_partition(result.begin(), result.end(), [](not_null<History*> history) {
		return history->isPinnedDialog(FilterId());
	});
	return result;
}

// Скрытые из списка чаты не шлют UnreadView, поэтому ещё и по новым сообщениям и раз в 15 с.
rpl::producer<int> QuietUnreadValue(not_null<Main::Session*> session) {
	return rpl::single(rpl::empty) | rpl::then(rpl::merge(
		QuietStream().events(),
		session->data().newItemAdded() | rpl::to_empty,
		session->changes().historyUpdates(
			Data::HistoryUpdate::Flag::UnreadView) | rpl::to_empty,
		base::timer_each(15 * crl::time(1000))
	)) | rpl::map([=] {
		return int(ranges::count_if(QuietChats(session), [](not_null<History*> history) {
			return history->unreadCount() > 0 || history->unreadMark();
		}));
	}) | rpl::distinct_until_changed();
}

QString ChatStatus(not_null<History*> history) {
	const auto status = FindChatStatus(history).status;
	return (status == BoardSection::None) ? QString() : BoardSectionData(status).code;
}

QString ChatStatusLabel(not_null<History*> history) {
	const auto item = FindChatStatus(history);
	if (item.status == BoardSection::None) {
		return {};
	}
	const auto last = history->chatListMessage();
	const auto section = details::ResolveBoardSection(
		item.status, false, last && !last->out(),
		last ? last->date() : 0, item.since, 0);
	return BoardSectionData(section).label;
}

TimeId ChatStatusSince(not_null<History*> history) {
	return FindChatStatus(history).since;
}

QString ChatStatusMenuTitle(not_null<History*> history) {
	const auto status = FindChatStatus(history).status;
	return (status == BoardSection::None)
		? u"Статус…"_q
		: u"Статус: %1…"_q.arg(BoardSectionData(status).label);
}

void SetChatStatus(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		const QString &code) {
	const auto status = StatusFromCode(code);
	if (!code.isEmpty() && status == BoardSection::None) {
		return;
	}
	const auto &current = ChatStatuses(session);
	const auto id = peer->id.value;
	const auto i = current.find(id);
	if ((i == current.end() ? BoardSection::None : i->second.status) == status) {
		return;
	}
	const auto key = ChatStatusStateKey(u"chatStatusEdits"_q, session);
	auto pending = ReadState().value(key).toObject();
	const auto dialogId = QuietDialogId(peer->id);
	const auto value = code.isEmpty()
		? QJsonValue(QJsonValue::Null)
		: QJsonValue(code + ':' + QString::number(base::unixtime::now()));
	pending.insert(dialogId, value);
	SetState(key, pending);
	ReplaceChatStatuses(session, MergeChatStatusEdits(
		ChatStatusesToJson(current), QJsonObject{ { dialogId, value } }));
	PushSettings();
}

rpl::producer<> ChatStatusesChanged() {
	return ChatStatusesStream().events();
}

void FillChatStatusMenu(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		not_null<History*> history) {
	const auto current = FindChatStatus(history).status;
	const auto peer = history->peer;
	const auto weak = base::make_weak(controller.get());
	const auto setStatus = [=](const QString &code, const QString &toast) {
		// Доска может убрать строку и её меню после смены статуса.
		QTimer::singleShot(0, [=] {
			if (const auto strong = weak.get()) {
				SetChatStatus(&strong->session(), peer, code);
				strong->showToast(toast);
			}
		});
	};
	for (const auto section : {
		BoardSection::Reply,
		BoardSection::Work,
		BoardSection::Write,
		BoardSection::Deal,
		BoardSection::Pause,
	}) {
		const auto entry = BoardSectionData(section);
		menu->addAction((section == current ? u"✓ "_q : QString()) + entry.label, [=] {
			setStatus(entry.code, u"Статус: %1"_q.arg(entry.label));
		}, nullptr);
	}
	menu->addAction(u"Снять статус"_q, [=] {
		setStatus(QString(), u"Статус снят"_q);
	}, nullptr);
}

namespace {

using BoardRows = std::array<
	std::vector<not_null<History*>>,
	size_t(BoardSection::None)>;

BoardRows BuildBoardRows(not_null<Main::Session*> session) {
	auto result = BoardRows();
	const auto now = base::unixtime::now();
	const auto add = [&](not_null<History*> history, const ChatStatusItem &item, bool personal) {
		const auto last = history->chatListMessage();
		const auto section = details::ResolveBoardSection(
			item.status, personal, last && !last->out(),
			last ? last->date() : 0, item.since, now);
		if (section != BoardSection::None) {
			result[size_t(section)].push_back(history);
		}
	};
	const auto &statuses = ChatStatuses(session);
	for (const auto &[id, item] : statuses) {
		if (const auto peer = session->data().peerLoaded(PeerId(id))) {
			if (!peer->isSelf()) {
				add(session->data().history(peer), item, false);
			}
		}
	}
	session->data().enumerateUsers([&](not_null<UserData*> user) {
		if (user->isSelf() || user->isBot() || user->isServiceUser()
			|| user->isRepliesChat() || user->isVerifyCodes()
			|| statuses.contains(user->id.value)) {
			return;
		}
		if (const auto history = session->data().historyLoaded(user)) {
			add(history, ChatStatusItem(), true);
		}
	});
	return result;
}

rpl::producer<> BoardUpdates(not_null<Main::Session*> session) {
	return rpl::merge(
		ChatStatusesChanged(),
		session->data().newItemAdded() | rpl::to_empty,
		session->changes().historyUpdates(
			Data::HistoryUpdate::Flag::UnreadView) | rpl::to_empty,
		session->changes().historyUpdates(
			Data::HistoryUpdate::Flag::MessageSent) | rpl::to_empty,
		base::timer_each(60 * crl::time(1000)));
}

} // namespace

int BoardAttentionCount(not_null<Main::Session*> session) {
	const auto rows = BuildBoardRows(session);
	auto result = 0;
	for (auto i = size_t(0); i != rows.size(); ++i) {
		if (details::NeedsBoardAttention(BoardSection(i))) {
			result += int(rows[i].size());
		}
	}
	return result;
}

rpl::producer<int> BoardAttentionValue(not_null<Main::Session*> session) {
	return rpl::single(rpl::empty) | rpl::then(BoardUpdates(session))
		| rpl::map([=] { return BoardAttentionCount(session); })
		| rpl::distinct_until_changed();
}

namespace {

enum class PlumeListKind {
	Quiet,
	Waiting,
	Board,
	Inbox,
};

constexpr auto kInboxSentDelay = crl::time(700); // ответ ушёл — следующий чат чуть позже, чтобы его было видно

constexpr auto kWaitingRefreshSeconds = 60; // «вчера» и окно в 30 дней меняются со временем

// Строка как в списке чатов: последнее сообщение, справа время и счётчик.
// В «Ждут меня» при наведении справа — «Убрать».
class QuietRow final : public PeerListRow {
public:
	QuietRow(not_null<History*> history, bool canDismiss)
	: PeerListRow(history->peer)
	, _history(history)
	, _canDismiss(canDismiss) {
		refreshPreview();
	}

	void refreshPreview() {
		const auto last = _history->chatListMessage();
		auto text = last ? last->notificationText().text.simplified() : QString();
		if (last && !last->isService() && !text.isEmpty()) {
			if (last->out()) {
				text = u"Вы: "_q + text;
			} else if (!_history->peer->isUser() && last->from() != _history->peer) {
				text = last->from()->shortName() + u": "_q + text;
			}
		}
		if (text.isEmpty()) {
			text = u"Нет сообщений"_q;
		}
		if (_canDismiss && SnoozeDue(_history)) {
			text = u"⏰ Пора ответить · "_q + text;
		}
		setCustomStatus(text);
		_when = last ? WaitingWhen(last->date()) : QString();
		const auto unread = _history->unreadCount();
		_unread = (_canDismiss && _history->unreadMentions().has())
			? u"@"_q
			: (unread > 0)
			? QString::number(unread)
			: _history->unreadMark()
			? u" "_q
			: QString();
	}

	[[nodiscard]] not_null<History*> history() const {
		return _history;
	}

	QSize rightActionSize() const override {
		const auto width = _canDismiss
			? std::max(st::dialogsUnreadHeight * 3, st::linkFont->width(DismissText()))
			: st::dialogsUnreadHeight * 3;
		return QSize(width, st::dialogsUnreadHeight * 2);
	}
	QMargins rightActionMargins() const override {
		return QMargins(0, st::peerListBoxItem.namePosition.y(), st::boxRowPadding.right(), 0);
	}
	bool rightActionDisabled() const override {
		return !_canDismiss;
	}
	void rightActionPaint(
			Painter &p,
			int x,
			int y,
			int outerWidth,
			bool selected,
			bool actionSelected) override {
		const auto size = rightActionSize();
		const auto right = outerWidth - x - size.width();
		if (_canDismiss && selected) {
			p.setFont(actionSelected ? st::linkFont->underline() : st::linkFont);
			p.setPen(st::windowActiveTextFg);
			p.drawText(
				QRect(x, y, size.width(), size.height()),
				DismissText(),
				style::al_right);
			return;
		}
		p.setFont(st::dialogsDateFont);
		p.setPen(st::dialogsDateFg);
		p.drawTextRight(right, y, outerWidth, _when);
		if (_unread.isEmpty()) {
			return;
		}
		const auto font = st::dialogsUnreadFont;
		const auto height = st::dialogsUnreadHeight;
		const auto width = std::max(height, font->width(_unread) + 2 * st::dialogsUnreadPadding);
		const auto rect = QRect(x + size.width() - width, y + size.height() - height, width, height);
		{
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(st::dialogsUnreadBg);
			p.drawRoundedRect(rect, height / 2., height / 2.);
		}
		p.setFont(font);
		p.setPen(st::dialogsUnreadFg);
		p.drawText(rect, _unread, style::al_center);
	}

private:
	[[nodiscard]] static QString DismissText() {
		return u"Убрать"_q;
	}

	const not_null<History*> _history;
	const bool _canDismiss = false;
	QString _when;
	QString _unread;

};

class QuietListController final : public PeerListController {
public:
	explicit QuietListController(not_null<Window::SessionController*> window)
	: _window(window)
	, _sentTimer([=] { inboxNext(); }) {
	}

	void setKind(PlumeListKind kind) {
		if (kind == PlumeListKind::Inbox) {
			// «По одному» продолжает с того же места, разобрано всё — собирает очередь заново
			_kind = kind;
			if (!inboxCurrent()) {
				_queue.clear();
				_seen.clear();
				_index = 0;
			}
			rebuild();
			showInboxCurrent();
		} else if (_kind != kind) {
			_kind = kind;
			rebuild();
		}
	}

	// Панель видна: только тогда ответ в текущем чате переводит к следующему.
	void setShownCheck(Fn<bool()> shown) {
		_shown = std::move(shown);
	}

	[[nodiscard]] History *inboxCurrent() const {
		return (_index < int(_queue.size())) ? _queue[_index].get() : nullptr;
	}

	[[nodiscard]] int inboxIndex() const {
		return _index;
	}

	[[nodiscard]] int inboxTotal() const {
		return int(_queue.size());
	}

	[[nodiscard]] rpl::producer<> inboxChanges() const {
		return _inboxChanges.events();
	}

	void inboxRead() {
		if (const auto history = inboxCurrent()) {
			ReadInboxChat(history);
			inboxNext();
		}
	}

	void inboxNext() {
		_sentTimer.cancel();
		if (_index < int(_queue.size())) {
			++_index;
		}
		inboxMoved();
	}

	void inboxLater() {
		_sentTimer.cancel();
		if (_index + 1 < int(_queue.size())) {
			const auto history = _queue[_index];
			_queue.erase(_queue.begin() + _index);
			_queue.push_back(history);
		}
		inboxMoved();
	}

	void inboxBack() {
		_sentTimer.cancel();
		if (_index > 0) {
			--_index;
		}
		inboxMoved();
	}

	void inboxRestart() {
		_sentTimer.cancel();
		_queue.clear();
		_seen.clear();
		_index = 0;
		inboxMoved();
	}

	[[nodiscard]] PlumeListKind kind() const {
		return _kind;
	}

	void refresh() {
		rebuild();
	}

	Main::Session &session() const override {
		return _window->session();
	}

	void prepare() override {
		const auto session = &_window->session();
		rpl::single(rpl::empty) | rpl::then(rpl::merge(
			QuietStream().events(),
			session->data().newItemAdded() | rpl::to_empty,
			session->data().pinnedDialogsOrderUpdated(),
			session->changes().historyUpdates(
				Data::HistoryUpdate::Flag::UnreadView) | rpl::to_empty,
			base::timer_each(kWaitingRefreshSeconds * crl::time(1000))
		)) | rpl::on_next([=] {
			if (_kind != PlumeListKind::Board) {
				rebuild();
			}
		}, lifetime());
		BoardUpdates(session) | rpl::on_next([=] {
			if (_kind == PlumeListKind::Board) {
				rebuild();
			}
		}, lifetime());

		// «По одному»: ответили в текущем чате — прочитано и следующий
		session->data().newItemAdded(
		) | rpl::filter([=](not_null<HistoryItem*> item) {
			return (_kind == PlumeListKind::Inbox)
				&& item->out()
				&& !item->isService()
				&& (item->history().get() == inboxCurrent())
				&& (!_shown || _shown());
		}) | rpl::on_next([=](not_null<HistoryItem*> item) {
			ReadInboxChat(item->history());
			_sentTimer.callOnce(kInboxSentDelay);
		}, lifetime());
	}

	void rowRightActionClicked(not_null<PeerListRow*> row) override {
		dismiss(static_cast<QuietRow*>(row.get())->history());
	}

	void rowClicked(not_null<PeerListRow*> row) override {
		if (_kind == PlumeListKind::Inbox) {
			// Выбранный чат — следующим по очереди, текущий остаётся сразу за ним
			const auto history = static_cast<QuietRow*>(row.get())->history();
			const auto i = ranges::find(_queue, history);
			if (i != end(_queue) && (i - begin(_queue)) > _index) {
				_queue.erase(i);
				_queue.insert(_queue.begin() + _index, history);
				_sentTimer.cancel();
				inboxMoved();
			}
			return;
		}
		const auto peer = row->peer();
		_window->hideLayer();
		_window->showPeerHistory(peer);
	}

	base::unique_qptr<Ui::PopupMenu> rowContextMenu(
			QWidget *parent,
			not_null<PeerListRow*> row) override {
		auto result = base::make_unique_q<Ui::PopupMenu>(
			parent,
			st::popupMenuWithIcons);
		if (_kind == PlumeListKind::Board) {
			FillChatStatusMenu(
				result.get(),
				_window,
				static_cast<QuietRow*>(row.get())->history());
			return result;
		}
		if (_kind == PlumeListKind::Waiting) {
			const auto history = static_cast<QuietRow*>(row.get())->history();
			result->addAction(u"Не требует ответа"_q, [=] {
				dismiss(history);
			}, &st::menuIconMarkRead);
			result->addSeparator();
		}
		// То же меню, что в общем списке: закрепить, без звука, архив, «Убрать из своих»
		Window::FillDialogsEntryMenu(
			_window,
			Dialogs::EntryState{
				.key = Dialogs::Key(_window->session().data().history(row->peer())),
				.section = Dialogs::EntryState::Section::ContextMenu,
			},
			Ui::Menu::CreateAddActionCallback(result));
		return result;
	}

private:
	void dismiss(not_null<History*> history) {
		DismissWaiting(history);
		rebuild();
		_window->showToast(u"Убрано — вернётся со следующим сообщением"_q);
	}

	void inboxMoved() {
		rebuild();
		showInboxCurrent();
	}

	void showInboxCurrent() {
		if (const auto history = inboxCurrent()) {
			if (!_shown || _shown()) {
				OpenStealthChat(_window, history->peer);
			}
		}
	}

	// Новые ждущие — в конец очереди; кто уже был в ней, второй раз не попадёт.
	[[nodiscard]] std::vector<not_null<History*>> inboxRest() {
		// Дальше по очереди — только кто ещё ждёт (прочитали на телефоне — выпадает)
		for (auto i = _index + 1; i < int(_queue.size());) {
			if (InboxCandidate(_queue[i])) {
				++i;
			} else {
				_queue.erase(_queue.begin() + i);
			}
		}
		for (const auto &history : InboxChats(&_window->session())) {
			if (_seen.emplace(history).second) {
				_queue.push_back(history);
			}
		}
		return (_index + 1 < int(_queue.size()))
			? std::vector<not_null<History*>>(_queue.begin() + _index + 1, _queue.end())
			: std::vector<not_null<History*>>();
	}

	void rebuild() {
		const auto isWaiting = (_kind == PlumeListKind::Waiting);
		const auto isInbox = (_kind == PlumeListKind::Inbox);
		const auto isBoard = (_kind == PlumeListKind::Board);
		auto list = std::vector<not_null<History*>>();
		auto sections = std::vector<QString>();
		if (isBoard) {
			auto groups = BuildBoardRows(&_window->session());
			for (auto i = size_t(0); i != groups.size(); ++i) {
				auto &rows = groups[i];
				ranges::sort(rows, ranges::greater(), [](not_null<History*> history) {
					const auto last = history->chatListMessage();
					return last ? last->date() : TimeId(0);
				});
				const auto title = u"%1 · %2"_q
					.arg(BoardSectionData(BoardSection(i)).label)
					.arg(int(rows.size()));
				list.insert(list.end(), rows.begin(), rows.end());
				sections.insert(sections.end(), rows.size(), title);
			}
		} else {
			list = isInbox
				? inboxRest()
				: isWaiting
				? WaitingChats(&_window->session())
				: QuietChats(&_window->session());
		}
		const auto guard = gsl::finally([&] {
			if (isInbox) {
				_inboxChanges.fire({});
			}
		});
		const auto count = delegate()->peerListFullRowsCount();
		auto same = (_builtKind == _kind) && (count == int(list.size()));
		for (auto i = 0; same && i != count; ++i) {
			const auto row = delegate()->peerListRowAt(i);
			same = (row->peer() == list[i]->peer)
				&& (!isBoard || row->section() == sections[i]);
		}
		if (same) {
			for (auto i = 0; i != count; ++i) {
				const auto row = delegate()->peerListRowAt(i);
				static_cast<QuietRow*>(row.get())->refreshPreview();
				delegate()->peerListUpdateRow(row);
			}
			return;
		}
		while (delegate()->peerListFullRowsCount() > 0) {
			delegate()->peerListRemoveRow(
				delegate()->peerListRowAt(
					delegate()->peerListFullRowsCount() - 1));
		}
		for (auto i = size_t(0); i != list.size(); ++i) {
			auto row = std::make_unique<QuietRow>(list[i], isWaiting);
			if (isBoard) {
				row->setSection(sections[i]);
			}
			delegate()->peerListAppendRow(std::move(row));
		}
		const auto switched = (_builtKind != _kind);
		_builtKind = _kind;
		if (switched) {
			delegate()->peerListSetShowSectionHeaders(isBoard);
		}
		delegate()->peerListRefreshRows();
	}

	const not_null<Window::SessionController*> _window;
	PlumeListKind _kind = PlumeListKind::Quiet;
	PlumeListKind _builtKind = PlumeListKind::Quiet;
	std::vector<not_null<History*>> _queue;
	base::flat_set<not_null<History*>> _seen;
	int _index = 0;
	Fn<bool()> _shown;
	base::Timer _sentTimer;
	rpl::event_stream<> _inboxChanges;

};

} // namespace

namespace {

constexpr auto kQuietListOpened = "plumeQuietOpened";
constexpr auto kQuietListAllowed = "plumeQuietAllowed";

struct QuietListRequest {
	not_null<Window::SessionController*> controller;
	PlumeListKind kind = PlumeListKind::Quiet;
	bool toggle = false;
};

rpl::event_stream<QuietListRequest> &QuietListRequests() {
	static auto result = rpl::event_stream<QuietListRequest>();
	return result;
}

void UpdateQuietListVisibility(not_null<Ui::RpWidget*> list) {
	const auto isShown = list->property(kQuietListOpened).toBool()
		&& list->property(kQuietListAllowed).toBool();
	list->setVisible(isShown);
	if (isShown) {
		list->raise();
	}
}

void SetQuietListOpened(not_null<Ui::RpWidget*> list, bool opened) {
	list->setProperty(kQuietListOpened, opened);
	UpdateQuietListVisibility(list);
}

} // namespace

void ShowQuietList(not_null<Window::SessionController*> controller, bool toggle) {
	QuietListRequests().fire({ .controller = controller, .toggle = toggle });
}

void ShowWaitingList(not_null<Window::SessionController*> controller, bool toggle) {
	QuietListRequests().fire({
		.controller = controller,
		.kind = PlumeListKind::Waiting,
		.toggle = toggle,
	});
}

void ShowBoardList(not_null<Window::SessionController*> controller, bool toggle) {
	QuietListRequests().fire({
		.controller = controller,
		.kind = PlumeListKind::Board,
		.toggle = toggle,
	});
}

void ShowInboxList(not_null<Window::SessionController*> controller, bool toggle) {
	QuietListRequests().fire({
		.controller = controller,
		.kind = PlumeListKind::Inbox,
		.toggle = toggle,
	});
}

Ui::RpWidget *CreateQuietList(
		not_null<QWidget*> parent,
		not_null<Window::SessionController*> controller) {
	const auto result = new Ui::RpWidget(parent);
	result->setProperty(kQuietListAllowed, true);
	result->hide();
	result->paintRequest() | rpl::on_next([=](const QRect &clip) {
		auto p = QPainter(result);
		p.fillRect(clip, st::dialogsBg);
	}, result->lifetime());

	const auto back = Ui::CreateChild<Ui::IconButton>(result, st::infoTopBarBack);
	back->setAccessibleName(u"Назад к чатам"_q);
	back->setClickedCallback([=] {
		SetQuietListOpened(result, false);
	});
	const auto title = Ui::CreateChild<Ui::FlatLabel>(result, u"Свои"_q, st::boxTitle);
	const auto restore = Ui::CreateChild<Ui::LinkButton>(result, QString());
	restore->hide();
	const auto line = Ui::CreateChild<Ui::PlainShadow>(result);
	const auto scroll = Ui::CreateChild<Ui::ScrollArea>(result, st::defaultSolidScroll);
	const auto inner = scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(scroll));

	auto &lifetime = result->lifetime();
	const auto delegate = lifetime.make_state<PeerListContentDelegateShow>(
		controller->uiShow());
	const auto listController = lifetime.make_state<QuietListController>(controller);
	listController->setShownCheck([=] { return result->isVisible(); });

	// «Ждут меня» → разобрать тех же по одному
	const auto inboxLink = inner->add(object_ptr<Ui::SlideWrap<Ui::LinkButton>>(
		inner,
		object_ptr<Ui::LinkButton>(inner, u"Разобрать по одному ›"_q),
		st::boxRowPadding + QMargins(0, st::boxRowPadding.left() / 2, 0, st::boxRowPadding.left() / 2)));
	inboxLink->hide(anim::type::instant);
	inboxLink->entity()->setClickedCallback([=] {
		ShowInboxList(controller);
	});

	// «По одному»: текущий чат открыт справа, здесь — кто это и что с ним сделать
	const auto card = inner->add(object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
		inner,
		object_ptr<Ui::VerticalLayout>(inner)));
	card->hide(anim::type::instant);
	const auto cardBody = card->entity();
	const auto cardName = cardBody->add(
		object_ptr<Ui::FlatLabel>(cardBody, QString(), st::defaultSubsectionTitle),
		st::defaultSubsectionTitlePadding);
	const auto cardInfo = cardBody->add(
		object_ptr<Ui::FlatLabel>(cardBody, QString(), st::boxDividerLabel),
		st::boxRowPadding);
	const auto cardButtons = cardBody->add(
		object_ptr<Ui::RpWidget>(cardBody),
		st::boxRowPadding + QMargins(0, st::boxRowPadding.left() / 2, 0, 0));
	const auto cardButton = [=](const QString &text, bool primary) {
		const auto button = Ui::CreateChild<Ui::RoundButton>(
			cardButtons,
			rpl::single(text),
			primary ? st::defaultActiveButton : st::defaultLightButton);
		button->setTextTransform(Ui::RoundButtonTextTransform::NoTransform);
		return button;
	};
	const auto readButton = cardButton(u"✓ Прочитано"_q, true);
	const auto laterButton = cardButton(u"Позже"_q, false);
	const auto prevButton = cardButton(u"← Назад"_q, false);
	const auto againButton = cardButton(u"Собрать заново"_q, true);
	readButton->setClickedCallback([=] { listController->inboxRead(); });
	laterButton->setClickedCallback([=] { listController->inboxLater(); });
	prevButton->setClickedCallback([=] { listController->inboxBack(); });
	againButton->setClickedCallback([=] { listController->inboxRestart(); });
	const auto layoutButtons = [=](int width) {
		const auto gap = st::boxRowPadding.left() / 2;
		auto x = 0;
		auto y = 0;
		auto rowHeight = 0;
		for (const auto button : { readButton, laterButton, prevButton, againButton }) {
			if (button->isHidden()) {
				continue;
			} else if (x > 0 && x + button->width() > width) {
				x = 0;
				y += rowHeight + gap;
				rowHeight = 0;
			}
			button->moveToLeft(x, y, width);
			x += button->width() + gap;
			rowHeight = std::max(rowHeight, button->height());
		}
		cardButtons->resize(width, y + rowHeight);
	};
	cardButtons->widthValue() | rpl::on_next(layoutButtons, cardButtons->lifetime());
	const auto cardHint = cardBody->add(
		object_ptr<Ui::FlatLabel>(cardBody, QString(), st::boxDividerLabel),
		st::boxRowPadding + QMargins(0, st::boxRowPadding.left() / 2, 0, 0));
	const auto cardNext = cardBody->add(
		object_ptr<Ui::FlatLabel>(cardBody, QString(), st::defaultSubsectionTitle),
		st::defaultSubsectionTitlePadding);
	const auto content = inner->add(object_ptr<PeerListContent>(inner, listController));
	delegate->setContent(content);
	listController->setDelegate(delegate);
	const auto empty = inner->add(object_ptr<Ui::SlideWrap<Ui::FlatLabel>>(
		inner,
		object_ptr<Ui::FlatLabel>(inner, QString(), st::boxDividerLabel),
		st::boxRowPadding));
	const auto hint = inner->add(object_ptr<Ui::SlideWrap<Ui::FlatLabel>>(
		inner,
		object_ptr<Ui::FlatLabel>(
			inner,
			u"Наведите на чат → «Убрать», если ответ не нужен: "
			u"чат вернётся со следующим сообщением."_q,
			st::boxDividerLabel),
		st::boxRowPadding));
	const auto layoutHeader = [=](int width) {
		const auto right = st::boxRowPadding.right();
		restore->moveToRight(right, (back->height() - restore->height()) / 2, width);
		const auto available = width
			- back->width()
			- (restore->isHidden() ? right : (restore->width() + 2 * right));
		title->resizeToNaturalWidth(std::max(available, 0));
		title->moveToLeft(back->width(), (back->height() - title->height()) / 2);
	};
	const auto refreshCard = [=] {
		const auto isInbox = (listController->kind() == PlumeListKind::Inbox);
		const auto history = listController->inboxCurrent();
		const auto total = listController->inboxTotal();
		const auto rest = delegate->peerListFullRowsCount();
		card->toggle(isInbox && total > 0, anim::type::instant);
		if (!isInbox || !total) {
			return;
		} else if (history) {
			const auto peer = history->peer;
			cardName->setText(peer->name());
			auto parts = QStringList();
			if (!peer->username().isEmpty()) {
				parts.push_back('@' + peer->username());
			}
			parts.push_back(peer->isUser() ? u"личный"_q : u"группа"_q);
			const auto unread = history->unreadCount();
			if (SnoozeDue(history)) {
				parts.push_back(u"⏰ пора ответить"_q);
			} else if (!peer->isUser() && history->unreadMentions().has()) {
				parts.push_back(u"вас упомянули"_q);
			} else if (unread > 0) {
				parts.push_back(u"новых: "_q + QString::number(unread));
			} else if (history->unreadMark()) {
				parts.push_back(u"отмечен непрочитанным"_q);
			}
			cardInfo->setText(parts.join(u" · "_q));
			cardHint->setText(u"Чат открыт справа, отметка «прочитано» не уходит. "
				u"Ответьте там — чат станет прочитанным и откроется следующий. "
				u"«Позже» — в конец очереди."_q);
		} else {
			cardName->setText(u"Готово"_q);
			cardInfo->setText(u"Разобрано чатов: "_q + QString::number(total) + u"."_q);
			cardHint->setText(u"Кто напишет ещё — «Собрать заново»."_q);
		}
		readButton->setVisible(history != nullptr);
		laterButton->setVisible(history != nullptr);
		prevButton->setVisible(listController->inboxIndex() > 0);
		againButton->setVisible(history == nullptr);
		layoutButtons(cardButtons->width());
		cardNext->setText(rest
			? (u"Дальше · "_q + QString::number(rest))
			: history
			? u"Это последний"_q
			: QString());
	};
	const auto refreshHeader = [=] {
		const auto kind = listController->kind();
		const auto isWaiting = (kind == PlumeListKind::Waiting);
		const auto isBoard = (kind == PlumeListKind::Board);
		const auto isInbox = (kind == PlumeListKind::Inbox);
		const auto count = delegate->peerListFullRowsCount();
		const auto total = listController->inboxTotal();
		const auto current = listController->inboxCurrent();
		title->setText(isInbox
			? (current
				? (u"По одному · "_q
					+ QString::number(listController->inboxIndex() + 1)
					+ u" из "_q
					+ QString::number(total))
				: u"По одному"_q)
			: isWaiting
			? u"Ждут меня · "_q + QString::number(count)
			: isBoard
			? u"Доска"_q
			: u"Свои"_q);
		empty->entity()->setText(isBoard
			? u"Пока пусто. Новые личные чаты появятся здесь — разложите их по статусам"_q
			: isWaiting || isInbox
			? u"Сейчас никто не ждёт ответа — можно выдохнуть."_q
			: u"Пока пусто. Добавить — правый клик по чату → «В свои»."_q);
		empty->toggle(isInbox ? !total : !count, anim::type::instant);
		hint->toggle(isWaiting && count > 0, anim::type::instant);
		inboxLink->toggle(isWaiting && count > 0, anim::type::instant);
		refreshCard();
		const auto dismissed = isWaiting
			? int(ActualDismissed(&controller->session()).size())
			: 0;
		restore->setText(u"Вернуть убранных · "_q + QString::number(dismissed));
		restore->setVisible(dismissed > 0);
		layoutHeader(result->width());
	};
	content->heightValue() | rpl::on_next(refreshHeader, lifetime);
	listController->inboxChanges() | rpl::on_next(refreshHeader, lifetime);
	restore->setClickedCallback([=] {
		ReplaceDismissed({});
		listController->refresh();
	});

	rpl::merge(
		scroll->scrolls(),
		scroll->heightValue() | rpl::to_empty
	) | rpl::on_next([=] {
		const auto top = scroll->scrollTop();
		inner->setVisibleTopBottom(top, top + scroll->height());
	}, lifetime);
	result->sizeValue() | rpl::on_next([=](QSize size) {
		back->moveToLeft(0, 0);
		layoutHeader(size.width());
		line->setGeometry(0, back->height(), size.width(), st::lineWidth);
		scroll->setGeometry(
			0,
			back->height() + st::lineWidth,
			size.width(),
			std::max(size.height() - back->height() - st::lineWidth, 0));
		inner->resizeToWidth(size.width());
	}, lifetime);

	QuietListRequests().events(
	) | rpl::filter([=](const QuietListRequest &request) {
		return request.controller == controller;
	}) | rpl::on_next([=](const QuietListRequest &request) {
		const auto isOpened = result->property(kQuietListOpened).toBool();
		const auto isSame = (listController->kind() == request.kind);
		SetQuietListOpened(result, !(request.toggle && isOpened && isSame));
		if (!isOpened || !isSame) {
			listController->setKind(request.kind);
			refreshHeader();
			scroll->scrollToY(0);
		}
	}, lifetime);
	return result;
}

void SetQuietListAllowed(not_null<Ui::RpWidget*> list, bool allowed) {
	list->setProperty(kQuietListAllowed, allowed);
	UpdateQuietListVisibility(list);
}

bool SnoozeHidden(not_null<const History*> history) {
	const auto item = FindSnooze(history);
	if (!item || item->until <= NowMs() || LastServerId(history) > item->mid) {
		return false;
	}
	ArmSnoozeTimer(&history->session(), item->until);
	return true;
}

bool IsSnoozed(not_null<const History*> history) {
	return FindSnooze(history) != nullptr;
}

bool SnoozeDue(not_null<const History*> history) {
	const auto item = FindSnooze(history);
	return item && item->until <= NowMs() && !SnoozeAnswered(history, *item);
}

bool StealthReading(not_null<const History*> history) {
	const auto &stealth = Stealth();
	return !stealth.empty() && stealth.contains(history->peer->id.value);
}

void OpenStealth(not_null<Window::SessionController*> controller, not_null<PeerData*> peer) {
	OpenStealthChat(controller, peer);
	controller->showToast(u"Читаете незаметно — отметки «прочитано» нет. "
		u"Ответ или реакция её поставят. Отметить сразу — ⋮ → «Отметить прочитанным»"_q);
}

void MarkStealthRead(not_null<History*> history) {
	Stealth().remove(history->peer->id.value);
	history->session().data().histories().readInbox(history);
}

void ShowSnoozeBox(not_null<Window::SessionController*> controller, not_null<History*> history) {
	const auto peer = history->peer;
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(peer->name()));
		const auto label = SnoozeLabel(history);
		AddHint(box, label.isEmpty()
			? u"Чат уйдёт из списка до срока и вернётся с пометкой «Пора ответить». Читать можно и сейчас."_q
			: (u"Отложено: "_q + label));
		const auto add = [&](const QString &text, Fn<void()> click) {
			AddLink(box, text)->setClickedCallback([=] {
				box->closeBox();
				click();
			});
		};
		add(u"Открыть"_q, [=] { controller->showPeerHistory(peer); });
		add(u"Прочитать незаметно"_q, [=] { OpenStealth(controller, peer); });
		add(u"Завтра в 10:00"_q, [=] {
			SetSnooze(history, TomorrowMorning());
			controller->showToast(u"Отложено до "_q + SnoozeWhen(TomorrowMorning())
				+ u". Список — «Плюм» → «Отложено»"_q);
		});
		add(label.isEmpty() ? u"Выбрать день и время…"_q : u"Перенести на другое время…"_q, [=] {
			ShowSnoozeTimeBox(controller, history);
		});
		if (!label.isEmpty()) {
			add(u"Готово, убрать напоминание"_q, [=] {
				SetSnooze(history, 0);
				controller->showToast(u"Напоминание снято"_q);
			});
		}
		box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	}));
}

void ShowSnoozedBox(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	ClearAnsweredSnoozed(session);
	auto list = std::vector<std::pair<not_null<History*>, qint64>>();
	for (const auto &[id, item] : Snoozed()) {
		if (const auto peer = session->data().peerLoaded(PeerId(id))) {
			list.emplace_back(session->data().history(peer), item.until);
		}
	}
	ranges::sort(list, ranges::less(), [](const auto &pair) { return pair.second; });
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Отложено · "_q + QString::number(list.size())));
		box->setWidth(st::boxWideWidth);
		AddHint(box, list.empty()
			? u"Пока пусто. Отложить — правый клик по чату → «Отложить ответ»."_q
			: u"Нажмите на чат: открыть, прочитать незаметно, перенести или убрать напоминание."_q);
		for (const auto &pair : list) {
			const auto history = pair.first;
			AddLink(box, history->peer->name() + u" · "_q + SnoozeLabel(history))->setClickedCallback([=] {
				box->closeBox();
				ShowSnoozeBox(controller, history);
			});
		}
		box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	}));
}

void ShowSummaryBox(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	struct Noisy {
		QString name;
		int unread = 0;
	};
	auto total = 0;
	auto hidden = 0;
	auto noisy = std::vector<Noisy>();
	auto dead = std::vector<std::pair<int, not_null<ChannelData*>>>();
	const auto now = base::unixtime::now();
	const auto visit = [&](not_null<PeerData*> peer) {
		const auto history = session->data().historyLoaded(peer);
		if (!history) {
			return;
		}
		const auto hiddenHere = ArchiveJunkHidden(history);
		if (!hiddenHere && !history->inChatList()) {
			return;
		} else if (hiddenHere) {
			++hidden;
		}
		const auto unread = history->unreadCount();
		total += unread;
		if (unread > 0 && (peer->isChat() || peer->isChannel())) {
			noisy.push_back({ peer->name(), unread });
		}
		const auto channel = peer->asChannel();
		if (channel
			&& channel->amIn()
			&& !channel->amCreator()
			&& !channel->hasAdminRights()
			&& !history->isPinnedDialog(FilterId())) {
			const auto last = history->chatListTimeId();
			if (unread >= 100 || (last && now - last > 90 * 86400)) {
				dead.emplace_back(unread, channel);
			}
		}
	};
	session->data().enumerateUsers([&](not_null<UserData*> user) {
		visit(user);
	});
	session->data().enumerateGroups([&](not_null<PeerData*> peer) {
		visit(peer);
	});
	session->data().enumerateBroadcasts([&](not_null<ChannelData*> channel) {
		visit(channel);
	});
	ranges::sort(noisy, ranges::greater(), &Noisy::unread);
	if (noisy.size() > 5) {
		noisy.resize(5);
	}
	auto inNoisy = 0;
	for (const auto &entry : noisy) {
		inNoisy += entry.unread;
	}
	ranges::sort(dead, ranges::greater(), [](const auto &p) { return p.first; });
	if (dead.size() > 80) {
		dead.erase(dead.begin() + 80, dead.end());
	}

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Сводка"_q));
		box->setWidth(st::boxWideWidth);

		const auto tiles = box->addRow(object_ptr<Ui::RpWidget>(box));
		tiles->resize(tiles->width(), style::ConvertScale(152));
		const auto values = std::vector<std::pair<QString, QString>>{
			{ QString::number(total), u"непрочитанных"_q },
			{ (total ? QString::number(inNoisy * 100 / total) : u"0"_q) + '%',
				u"в "_q + QString::number(noisy.size()) + u" самых шумных"_q },
			{ QString::number(hidden), u"спрятано в архиве"_q },
			{ QString::number(dead.size()), u"давно не читаете"_q },
		};
		tiles->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(tiles);
			auto hq = PainterHighQualityEnabler(p);
			const auto gap = style::ConvertScale(8);
			const auto w = (tiles->width() - gap) / 2;
			const auto h = (tiles->height() - gap) / 2;
			const auto pad = style::ConvertScale(14);
			for (auto i = 0; i != int(values.size()); ++i) {
				const auto r = QRect(
					(i % 2) * (w + gap),
					(i / 2) * (h + gap),
					w,
					h);
				p.setPen(Qt::NoPen);
				p.setBrush(st::windowBgOver);
				p.drawRoundedRect(r, pad, pad);
				p.setPen(st::windowFg);
				p.setFont(StatFont(24));
				p.drawText(
					r.x() + pad,
					r.y() + pad + style::ConvertScale(24),
					values[i].first);
				p.setPen(st::windowSubTextFg);
				p.setFont(st::normalFont);
				p.drawText(
					r.x() + pad,
					r.y() + h - pad,
					values[i].second);
			}
		}, tiles->lifetime());

		const auto section = [=](const QString &title) {
			box->addRow(
				object_ptr<Ui::FlatLabel>(box, title, st::defaultSubsectionTitle),
				st::defaultSubsectionTitlePadding);
		};
		if (!noisy.empty()) {
			section(u"Кто больше всех шумит"_q);
			const auto rowHeight = style::ConvertScale(40);
			const auto bars = box->addRow(object_ptr<Ui::RpWidget>(box));
			bars->resize(bars->width(), rowHeight * int(noisy.size()));
			const auto max = noisy.front().unread;
			bars->paintRequest() | rpl::on_next([=] {
				auto p = QPainter(bars);
				auto hq = PainterHighQualityEnabler(p);
				const auto line = style::ConvertScale(4);
				for (auto i = 0; i != int(noisy.size()); ++i) {
					const auto top = i * rowHeight;
					const auto count = QString::number(noisy[i].unread);
					const auto countWidth = st::normalFont->width(count);
					p.setFont(st::normalFont);
					p.setPen(st::windowFg);
					p.drawText(
						QRect(0, top, bars->width() - countWidth - line * 4, rowHeight - line * 3),
						Qt::AlignLeft | Qt::AlignVCenter,
						st::normalFont->elided(
							noisy[i].name,
							bars->width() - countWidth - line * 4));
					p.setPen(st::windowSubTextFg);
					p.drawText(
						QRect(0, top, bars->width(), rowHeight - line * 3),
						Qt::AlignRight | Qt::AlignVCenter,
						count);
					const auto y = top + rowHeight - line * 2;
					p.setPen(Qt::NoPen);
					p.setBrush(st::windowBgOver);
					p.drawRoundedRect(QRect(0, y, bars->width(), line), line / 2., line / 2.);
					p.setBrush(st::activeButtonBg);
					p.drawRoundedRect(
						QRect(0, y, std::max(line, bars->width() * noisy[i].unread / std::max(max, 1)), line),
						line / 2.,
						line / 2.);
				}
			}, bars->lifetime());
		}

		struct State {
			base::flat_set<ChannelData*> chosen;
			std::vector<not_null<ChannelData*>> queue;
			int done = 0;
			bool running = false;
			rpl::variable<QString> button;
			Fn<void()> step;
		};
		const auto state = box->lifetime().make_state<State>();
		const auto updateButton = [=] {
			state->button = state->running
				? u"Остановить"_q
				: state->chosen.empty()
				? u"Готово"_q
				: (u"Выйти из "_q + QString::number(state->chosen.size()));
		};
		if (!dead.empty()) {
			section(u"Давно не читаете"_q);
			AddHint(box, u"Каналы и группы, где больше 100 непрочитанных или 3 месяца тишины. "
				u"Свои (где вы создатель или админ) и закреплённые сюда не попадают. "
				u"Снимите галочку с того, что оставить."_q);
			for (const auto &[unread, channel] : dead) {
				state->chosen.emplace(channel.get());
				const auto check = box->addRow(object_ptr<Ui::Checkbox>(
					box,
					channel->name()
						+ (channel->isBroadcast() ? u" · канал"_q : u" · группа"_q)
						+ (unread ? (u" · "_q + QString::number(unread)) : QString()),
					true));
				const auto raw = channel.get();
				check->checkedChanges() | rpl::on_next([=](bool checked) {
					if (state->running) {
						return;
					} else if (checked) {
						state->chosen.emplace(raw);
					} else {
						state->chosen.remove(raw);
					}
					updateButton();
				}, check->lifetime());
			}
		} else {
			AddHint(box, u"Давно заброшенных каналов и групп нет — чистить нечего."_q);
		}
		const auto status = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			QString(),
			st::boxDividerLabel));
		updateButton();

		state->step = [=] {
			if (!state->running) {
				return;
			} else if (state->done >= int(state->queue.size())) {
				state->running = false;
				status->setText(u"Готово: вышли из "_q
					+ QString::number(state->done)
					+ u". Публичные каналы можно вернуть поиском."_q);
				state->chosen.clear();
				updateButton();
				return;
			}
			const auto channel = state->queue[state->done++];
			session->api().leaveChannel(channel);
			status->setText(u"Выхожу: "_q
				+ QString::number(state->done)
				+ u" из "_q
				+ QString::number(state->queue.size())
				+ u" · "_q
				+ channel->name());
			base::call_delayed(3000, box, [=] { state->step(); });
		};
		box->addButton(state->button.value(), [=] {
			if (state->running) {
				state->running = false;
				status->setText(u"Остановлено: вышли из "_q
					+ QString::number(state->done)
					+ u"."_q);
				updateButton();
				return;
			} else if (state->chosen.empty()) {
				box->closeBox();
				return;
			}
			const auto count = int(state->chosen.size());
			controller->show(Ui::MakeConfirmBox({
				.text = u"Выйти из "_q
					+ QString::number(count)
					+ u" каналов и групп? По одному раз в 3 секунды, можно остановить."_q,
				.confirmed = [=](Fn<void()> close) {
					close();
					state->queue.clear();
					for (const auto &[unread, channel] : dead) {
						if (state->chosen.contains(channel.get())) {
							state->queue.push_back(channel);
						}
					}
					state->done = 0;
					state->running = true;
					updateButton();
					state->step();
				},
				.confirmText = rpl::single(u"Выйти"_q),
			}));
		});
		box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	}));
}

namespace {

// «Разбор чатов»: люди из основного списка по одному — в архив, в контакты или оставить.
// Оставленных помним (tglite.json → triageKept), в следующий раз их не показываем.
base::flat_set<uint64> &TriageKept() {
	static auto result = [] {
		auto list = base::flat_set<uint64>();
		for (const auto &id : ReadState().value(u"triageKept"_q).toArray()) {
			list.emplace(id.toString().toULongLong());
		}
		return list;
	}();
	return result;
}

void SaveTriageKept() {
	auto list = QJsonArray();
	for (const auto id : TriageKept()) {
		list.push_back(QString::number(id));
	}
	SetState(u"triageKept"_q, list);
}

bool TriageCandidate(not_null<History*> history) {
	const auto user = history->peer->asUser();
	return user
		&& !user->isSelf()
		&& !user->isServiceUser()
		&& !user->isRepliesChat()
		&& !user->isVerifyCodes()
		&& !history->folder()
		&& !history->isPinnedDialog(FilterId())
		&& !FocusHidden(history)
		&& !TaktBotHidden(history)
		&& !MayakBotHidden(history)
		&& !TriageKept().contains(user->id.value);
}

// Пачкой по 100 одним запросом: сотни чатов уходят в архив за пару секунд и без флуда.
void ArchiveMany(
		not_null<Main::Session*> session,
		std::vector<not_null<History*>> list,
		Fn<void(int)> done,
		int sent = 0) {
	if (list.empty()) {
		done(sent);
		return;
	}
	const auto chunk = std::min(int(list.size()), 100);
	const auto part = std::vector<not_null<History*>>(list.begin(), list.begin() + chunk);
	const auto rest = std::vector<not_null<History*>>(list.begin() + chunk, list.end());
	auto peers = QVector<MTPInputFolderPeer>();
	peers.reserve(chunk);
	for (const auto &history : part) {
		peers.push_back(MTP_inputFolderPeer(
			history->peer->input(),
			MTP_int(Data::Folder::kId)));
	}
	session->api().request(MTPfolders_EditPeerFolders(
		MTP_vector<MTPInputFolderPeer>(peers)
	)).done([=](const MTPUpdates &result) {
		session->api().applyUpdates(result);
		const auto folder = session->data().folder(Data::Folder::kId);
		for (const auto &history : part) {
			history->setFolder(folder);
		}
		ArchiveMany(session, rest, done, sent + chunk);
	}).fail([=] {
		done(sent);
	}).send();
}

void AddToContacts(not_null<UserData*> user, Fn<void(bool)> done) {
	const auto first = user->firstName.isEmpty() ? user->name() : user->firstName;
	user->session().api().request(MTPcontacts_AddContact(
		MTP_flags(MTPcontacts_AddContact::Flag(0)),
		user->inputUser(),
		MTP_string(first),
		MTP_string(user->firstName.isEmpty() ? QString() : user->lastName),
		MTP_string(user->phone()),
		MTPTextWithEntities()
	)).done([=](const MTPUpdates &result) {
		user->session().api().applyUpdates(result);
		done(true);
	}).fail([=] {
		done(false);
	}).send();
}

QString TriageWhen(TimeId date) {
	const auto when = base::unixtime::parse(date);
	const auto days = when.date().daysTo(QDate::currentDate());
	return (days == 0)
		? when.toString(u"HH:mm"_q)
		: (days == 1)
		? u"вчера"_q
		: (days < 300)
		? when.toString(u"dd.MM"_q)
		: when.toString(u"dd.MM.yyyy"_q);
}

} // namespace

void ShowTriageBox(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	session->api().requestMoreDialogsIfNeeded();

	enum class Did {
		Archive,
		Keep,
		Contact,
		ContactArchive,
	};
	struct Step {
		not_null<History*> history;
		Did did = Did::Keep;
	};
	struct State {
		std::vector<not_null<History*>> queue;
		base::flat_set<not_null<History*>> seen;
		int index = 0;
		std::vector<Step> steps;
		int archived = 0;
		int contacts = 0;
		int kept = 0;
		bool busy = false;
		rpl::variable<QString> contactText;
		rpl::variable<QString> contactArchiveText;
		rpl::variable<QString> strangersText;
		rpl::variable<QString> restText;
		Fn<void()> refresh;
		Fn<void()> collect;
	};

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Разбор чатов"_q));
		box->setWidth(st::boxWideWidth);
		const auto state = box->lifetime().make_state<State>();

		const auto current = [=]() -> History* {
			return (state->index < int(state->queue.size()))
				? state->queue[state->index].get()
				: nullptr;
		};
		const auto left = [=] {
			auto result = std::vector<not_null<History*>>();
			for (auto i = state->index; i < int(state->queue.size()); ++i) {
				const auto history = state->queue[i];
				if (!history->folder()) {
					result.push_back(history);
				}
			}
			return result;
		};
		state->collect = [=] {
			for (const auto row : *session->data().chatsList()->indexed()) {
				if (const auto history = row->history()) {
					if (!state->seen.contains(history) && TriageCandidate(history)) {
						state->seen.emplace(history);
						state->queue.push_back(history);
					}
				}
			}
		};
		state->collect();

		const auto progress = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			QString(),
			st::boxDividerLabel));
		const auto name = box->addRow(
			object_ptr<Ui::FlatLabel>(box, QString(), st::defaultSubsectionTitle),
			st::defaultSubsectionTitlePadding);
		const auto info = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			QString(),
			st::boxDividerLabel));
		const auto preview = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			QString(),
			st::boxLabel));

		const auto action = [=](rpl::producer<QString> text) {
			return box->addRow(
				object_ptr<Ui::SettingsButton>(
					box,
					std::move(text),
					st::settingsButtonNoIcon),
				style::margins());
		};
		const auto archive = action(rpl::single(u"В архив"_q));
		const auto contact = action(state->contactText.value());
		const auto contactArchive = action(state->contactArchiveText.value());
		const auto keep = action(rpl::single(u"Оставить в списке"_q));
		const auto open = action(rpl::single(u"Открыть чат"_q));

		box->addRow(
			object_ptr<Ui::FlatLabel>(box, u"Сразу всех"_q, st::defaultSubsectionTitle),
			st::defaultSubsectionTitlePadding);
		const auto strangers = action(state->strangersText.value());
		const auto rest = action(state->restText.value());
		AddHint(box, u"Личные чаты из основного списка, новые сверху. Закреплённые и спрятанные фокусом сюда не попадают. "
			u"Кого оставили — в следующий раз не покажем; в архиве люди никуда не пропадают, "
			u"а напишут — чат вернётся в список."_q);

		state->refresh = [=] {
			const auto history = current();
			const auto total = int(state->queue.size());
			auto line = history
				? (QString::number(state->index + 1) + u" из "_q + QString::number(total))
				: (u"Разобрано: "_q + QString::number(total));
			if (state->archived) {
				line += u" · в архив "_q + QString::number(state->archived);
			}
			if (state->contacts) {
				line += u" · в контакты "_q + QString::number(state->contacts);
			}
			if (state->kept) {
				line += u" · оставлено "_q + QString::number(state->kept);
			}
			if (!session->data().chatsListLoaded()) {
				line += u" · чаты ещё догружаются"_q;
			}
			progress->setText(line);

			const auto list = left();
			auto unknown = 0;
			for (const auto &entry : list) {
				const auto user = entry->peer->asUser();
				if (user && !user->isContact()) {
					++unknown;
				}
			}
			state->strangersText = u"Всех, кого нет в контактах, — в архив · "_q + QString::number(unknown);
			state->restText = u"Всех оставшихся — в архив · "_q + QString::number(list.size());

			if (!history) {
				name->setText(u"Готово — всё разобрано"_q);
				info->setText(total
					? u"Новые люди появятся здесь, когда напишут."_q
					: u"В основном списке не осталось неразобранных личных чатов."_q);
				preview->setText(QString());
				state->contactText = u"В контакты"_q;
				state->contactArchiveText = u"В контакты и в архив"_q;
				return;
			}
			const auto user = history->peer->asUser();
			name->setText(history->peer->name());
			auto details = QStringList();
			if (user && !user->username().isEmpty()) {
				details.push_back('@' + user->username());
			}
			if (user && !user->phone().isEmpty()) {
				details.push_back('+' + user->phone());
			}
			details.push_back(!user
				? QString()
				: user->isBot()
				? u"бот"_q
				: user->isInaccessible()
				? u"удалённый аккаунт"_q
				: user->isContact()
				? u"в контактах"_q
				: u"не в контактах"_q);
			if (const auto unread = history->unreadCount()) {
				details.push_back(u"непрочитанных "_q + QString::number(unread));
			}
			info->setText(details.join(u" · "_q));
			const auto last = history->chatListMessage();
			auto text = last
				? last->notificationText().text.simplified()
				: QString();
			if (text.size() > 280) {
				text = text.left(279) + u"…"_q;
			}
			preview->setText(last
				? (TriageWhen(last->date())
					+ u" · "_q
					+ (last->out() ? u"Вы: "_q : QString())
					+ text)
				: u"Сообщений нет"_q);
			const auto canAdd = user && !user->isBot() && !user->isInaccessible() && !user->isContact();
			state->contactText = canAdd
				? u"В контакты"_q
				: (user && user->isContact())
				? u"Уже в контактах — оставить"_q
				: u"В контакты нельзя — оставить"_q;
			state->contactArchiveText = canAdd
				? u"В контакты и в архив"_q
				: u"В архив (в контакты не добавить)"_q;
		};

		const auto next = [=] {
			++state->index;
			state->busy = false;
			state->refresh();
		};
		const auto doArchive = [=](not_null<History*> history, Fn<void()> done) {
			ArchiveMany(session, { history }, crl::guard(box, [=](int sent) {
				if (!sent) {
					controller->showToast(u"Не получилось убрать в архив — проверьте связь"_q);
				}
				done();
			}));
		};
		const auto doKeep = [=](not_null<History*> history) {
			TriageKept().emplace(history->peer->id.value);
			SaveTriageKept();
		};

		archive->setClickedCallback([=] {
			const auto history = current();
			if (!history || state->busy) {
				return;
			}
			state->busy = true;
			state->steps.push_back({ history, Did::Archive });
			++state->archived;
			doArchive(history, next);
		});
		const auto contactClicked = [=](bool alsoArchive) {
			const auto history = current();
			if (!history || state->busy) {
				return;
			}
			const auto user = history->peer->asUser();
			const auto canAdd = user && !user->isBot() && !user->isInaccessible() && !user->isContact();
			state->busy = true;
			if (!canAdd) {
				if (alsoArchive) {
					state->steps.push_back({ history, Did::Archive });
					++state->archived;
					doArchive(history, next);
				} else {
					state->steps.push_back({ history, Did::Keep });
					++state->kept;
					doKeep(history);
					next();
				}
				return;
			}
			AddToContacts(user, crl::guard(box, [=](bool ok) {
				if (!ok) {
					state->busy = false;
					controller->showToast(u"Не получилось добавить в контакты — проверьте связь"_q);
					return;
				}
				++state->contacts;
				if (alsoArchive) {
					state->steps.push_back({ history, Did::ContactArchive });
					doArchive(history, next);
				} else {
					state->steps.push_back({ history, Did::Contact });
					doKeep(history);
					next();
				}
			}));
		};
		contact->setClickedCallback([=] { contactClicked(false); });
		contactArchive->setClickedCallback([=] { contactClicked(true); });
		keep->setClickedCallback([=] {
			const auto history = current();
			if (!history || state->busy) {
				return;
			}
			state->steps.push_back({ history, Did::Keep });
			++state->kept;
			doKeep(history);
			next();
		});
		open->setClickedCallback([=] {
			if (const auto history = current()) {
				box->closeBox();
				controller->showPeerHistory(history->peer);
			}
		});

		const auto bulk = [=](bool onlyStrangers) {
			if (state->busy) {
				return;
			}
			auto list = left();
			if (onlyStrangers) {
				list.erase(ranges::remove_if(list, [](not_null<History*> history) {
					const auto user = history->peer->asUser();
					return !user || user->isContact();
				}), list.end());
			}
			if (list.empty()) {
				controller->showToast(u"Некого убирать"_q);
				return;
			}
			const auto count = int(list.size());
			controller->show(Ui::MakeConfirmBox({
				.text = (onlyStrangers
					? u"Убрать в архив всех, кого нет в контактах: "_q
					: u"Убрать в архив всех оставшихся: "_q)
					+ QString::number(count)
					+ u"? Вернуть можно из архива, а напишут — чат вернётся сам."_q,
				.confirmed = crl::guard(box, [=](Fn<void()> close) {
					close();
					state->busy = true;
					progress->setText(u"Убираю в архив: "_q + QString::number(count) + u"…"_q);
					ArchiveMany(session, list, crl::guard(box, [=](int sent) {
						state->busy = false;
						state->archived += sent;
						state->steps.clear();
						// Убранные пропускаем: в очереди остаются только те, кто ещё в списке.
						auto keepQueue = std::vector<not_null<History*>>();
						for (auto i = 0; i != int(state->queue.size()); ++i) {
							if (i < state->index || !state->queue[i]->folder()) {
								keepQueue.push_back(state->queue[i]);
							}
						}
						state->queue = std::move(keepQueue);
						if (sent < count) {
							controller->showToast(u"Убрано "_q
								+ QString::number(sent)
								+ u" из "_q
								+ QString::number(count)
								+ u" — связь прервалась, нажмите ещё раз"_q);
						} else {
							controller->showToast(u"В архиве: "_q + QString::number(sent));
						}
						state->refresh();
					}));
				}),
				.confirmText = rpl::single(u"В архив"_q),
			}));
		};
		strangers->setClickedCallback([=] { bulk(true); });
		rest->setClickedCallback([=] { bulk(false); });

		box->addLeftButton(rpl::single(u"Назад"_q), [=] {
			if (state->busy || state->steps.empty() || !state->index) {
				return;
			}
			const auto step = state->steps.back();
			state->steps.pop_back();
			const auto history = step.history;
			switch (step.did) {
			case Did::Archive:
				--state->archived;
				[[fallthrough]];
			case Did::ContactArchive:
				session->api().toggleHistoryArchived(history, false, [] {});
				break;
			case Did::Keep:
				--state->kept;
				[[fallthrough]];
			case Did::Contact:
				TriageKept().remove(history->peer->id.value);
				SaveTriageKept();
				break;
			}
			if (step.did == Did::Contact || step.did == Did::ContactArchive) {
				--state->contacts;
				controller->showToast(u"Из контактов не убирали — это можно в профиле"_q);
			}
			const auto i = ranges::find(state->queue, history);
			if (i != end(state->queue)) {
				state->index = int(i - begin(state->queue));
			} else {
				state->queue.insert(begin(state->queue) + state->index - 1, history);
				--state->index;
			}
			state->refresh();
		});
		box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });

		session->data().chatsListChanges(
		) | rpl::on_next([=](Data::Folder *folder) {
			if (!folder) {
				state->collect();
				state->refresh();
			}
		}, box->lifetime());
		session->data().chatsListLoadedEvents(
		) | rpl::on_next([=](Data::Folder *folder) {
			if (!folder) {
				state->collect();
				state->refresh();
			}
		}, box->lifetime());
		state->refresh();
	}));
}

void ShowPlumeBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Плюм"_q));
		AddHint(box, u"Ваше пространство для спокойного общения."_q);
		const auto section = [=](const QString &title) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				box, title, st::defaultSubsectionTitle),
				st::defaultSubsectionTitlePadding);
		};
		const auto add = [&](const QString &text, Fn<void()> click) {
			AddLink(box, text)->setClickedCallback([=] {
				box->closeBox();
				click();
			});
		};
		section(u"Под рукой"_q);
		add(u"Свои"_q, [=] { ShowQuietList(controller); });
		add(u"Ждут меня"_q, [=] { ShowWaitingList(controller); });
		add(u"Доска"_q, [=] { ShowBoardList(controller); });
		add(u"По одному"_q, [=] { ShowInboxList(controller); });
		add(u"Отложено"_q, [=] { ShowSnoozedBox(controller); });
		section(u"Помощь и порядок"_q);
		add(u"Разбор чатов"_q, [=] { ShowTriageBox(controller); });
		add(u"Сводка и чистка"_q, [=] { ShowSummaryBox(controller); });
		section(u"Спокойный режим"_q);
		const auto focus = AddToggle(box, u"Фокус"_q, FocusValue());
		focus->toggledChanges() | rpl::filter([](bool on) {
			return on != FocusActive();
		}) | rpl::on_next([=](bool on) {
			SetFocus(controller, on);
		}, focus->lifetime());
		const auto ghost = AddToggle(box, u"Невидимка"_q, GhostValue());
		ghost->toggledChanges() | rpl::filter([](bool on) {
			return on != GhostActive();
		}) | rpl::on_next([=](bool on) {
			SetGhost(controller, on);
		}, ghost->lifetime());
		const auto mute = AddToggle(box, u"Выключить все уведомления"_q, MuteAllValue());
		mute->toggledChanges() | rpl::filter([](bool on) {
			return on != MuteAll();
		}) | rpl::on_next([=](bool on) {
			SetMuteAll(controller, on);
		}, mute->lifetime());
		section(u"Приложение"_q);
		add(u"Маяк"_q, [=] { OpenMayak(controller); });
		const auto settings = box->addRow(object_ptr<Ui::SettingsButton>(
			box,
			UpdateReadyValue() | rpl::map([](bool ready) {
				return ready ? u"Настройки Плюма · есть обновления"_q : u"Настройки Плюма"_q;
			}),
			st::settingsButtonNoIcon), style::margins());
		settings->setClickedCallback([=] {
			box->closeBox();
			ShowSettingsBox(controller);
		});
		box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	}));
}

constexpr auto kCardNotes = 3;

// Не больше трёх пунктов, чтобы вкладки оставались на виду
QString ShortPendingNotes() {
	const auto &notes = Pending().notes;
	if (notes.isEmpty()) {
		return u"• новая версия"_q;
	}
	auto lines = QStringList();
	for (auto i = 0; i != std::min(int(notes.size()), kCardNotes); ++i) {
		lines.push_back(u"• "_q + notes[i]);
	}
	if (notes.size() > kCardNotes) {
		lines.push_back(u"…и ещё "_q + QString::number(notes.size() - kCardNotes));
	}
	return lines.join('\n');
}

// Карточка обновлений — первой строкой настроек; «Обновить» только по нажатию владельца
void AddUpdateCard(not_null<Ui::VerticalLayout*> to, not_null<Ui::GenericBox*> box) {
	const auto ready = (Pending().build > kBuild);
	const auto pad = st::boxRowPadding.left() / 2;
	const auto card = to->add(
		object_ptr<Ui::RpWidget>(to),
		style::margins(st::boxRowPadding.left(), 0, st::boxRowPadding.right(), pad));
	const auto title = Ui::CreateChild<Ui::FlatLabel>(
		card,
		ready
			? (u"Накопились обновления ("_q
				+ QString::number(std::max(int(Pending().notes.size()), 1)) + u")"_q)
			: (u"Плюм, версия "_q + QString::number(kBuild)),
		st::boxLabel);
	const auto notes = Ui::CreateChild<Ui::FlatLabel>(
		card,
		ready
			? ShortPendingNotes()
			: u"Новых нет. Сами не ставятся — когда появятся, здесь будет «Обновить»."_q,
		st::boxDividerLabel);
	const auto button = Ui::CreateChild<Ui::RoundButton>(
		card,
		rpl::single(ready ? u"Обновить"_q : u"Проверить"_q),
		ready ? st::defaultActiveButton : st::defaultLightButton);
	button->setTextTransform(Ui::RoundButtonTextTransform::NoTransform);
	const auto updateUrl = Pending().url;
	button->setClickedCallback([=] {
		if (ready) {
			box->closeBox();
			InstallUpdate(updateUrl);
		} else {
			CheckUpdates(true);
		}
	});
	card->widthValue() | rpl::on_next([=](int width) {
		const auto textWidth = width - 3 * pad - button->width();
		title->resizeToWidth(textWidth);
		notes->resizeToWidth(textWidth);
		title->moveToLeft(pad, pad);
		notes->moveToLeft(pad, pad + title->height());
		const auto height = std::max(
			2 * pad + title->height() + notes->height(),
			2 * pad + button->height());
		button->moveToLeft(width - pad - button->width(), (height - button->height()) / 2);
		card->resize(width, height);
	}, card->lifetime());
	card->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(card);
		auto hq = PainterHighQualityEnabler(p);
		if (ready) {
			p.setPen(QPen(st::activeButtonBg, 2));
		} else {
			p.setPen(Qt::NoPen);
		}
		p.setBrush(st::boxDividerBg);
		p.drawRoundedRect(QRectF(card->rect()).marginsRemoved({ 1., 1., 1., 1. }), st::boxRadius, st::boxRadius);
	}, card->lifetime());
}

void ShowSettingsBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Настройки Плюма"_q));
		box->setWidth(st::boxWideWidth);
		// Одна высота для всех вкладок — окно не прыгает при переключении
		box->setMinHeight(st::boxMaxListHeight);
		box->setMaxHeight(st::boxMaxListHeight);
		const auto session = &controller->session();

		// Сверху, не прокручивается: обновления и вкладки (просьба владельца 06.11: «обновления пусть сверху будут»)
		const auto top = box->setPinnedToTopContent(object_ptr<Ui::VerticalLayout>(box));
		AddUpdateCard(top, box);
		const auto tabs = top->add(object_ptr<Ui::SettingsSlider>(top, st::defaultTabsSlider));
		tabs->setSections({
			u"Чаты"_q,
			u"Тишина"_q,
			u"Маяк"_q,
			u"Связь"_q,
		});

		auto pages = std::vector<not_null<Ui::SlideWrap<Ui::VerticalLayout>*>>();
		const auto page = [&] {
			const auto wrap = box->addRow(
				object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
					box,
					object_ptr<Ui::VerticalLayout>(box)),
				style::margins());
			wrap->toggle(pages.empty(), anim::type::instant);
			pages.push_back(wrap);
			return wrap->entity();
		};
		const auto title = [](not_null<Ui::VerticalLayout*> to, const QString &text) {
			Ui::AddSubsectionTitle(to, rpl::single(text));
		};
		const auto link = [](
				not_null<Ui::VerticalLayout*> to,
				const QString &text,
				const style::icon &icon) {
			return Settings::AddButtonWithIcon(to, rpl::single(text), st::settingsButton, { &icon });
		};
		const auto toggle = [](
				not_null<Ui::VerticalLayout*> to,
				const QString &text,
				const style::icon &icon,
				rpl::producer<bool> value) {
			const auto button = Settings::AddButtonWithIcon(
				to,
				rpl::single(text),
				st::settingsButton,
				{ &icon });
			button->toggleOn(std::move(value));
			return button;
		};
		const auto hint = [](not_null<Ui::VerticalLayout*> to, const QString &text) {
			Ui::AddDividerText(to, rpl::single(text));
		};
		const auto closeAnd = [=](Fn<void()> action) {
			return [=] {
				box->closeBox();
				action();
			};
		};

		// ---------- Чаты ----------
		const auto chats = page();
		Ui::AddSkip(chats);
		link(chats, u"Ждут меня"_q, st::menuIconChatBubble)->setClickedCallback(
			closeAnd([=] { ShowWaitingList(controller); }));
		link(chats, u"По одному"_q, st::menuIconReply)->setClickedCallback(
			closeAnd([=] { ShowInboxList(controller); }));
		link(chats, u"Разбор чатов"_q, st::menuIconArchive)->setClickedCallback(
			closeAnd([=] { ShowTriageBox(controller); }));
		link(chats, u"Сводка и чистка"_q, st::menuIconClear)->setClickedCallback([=] {
			ShowSummaryBox(controller);
		});
		Ui::AddSkip(chats);
		hint(chats, u"«Ждут меня» — кто ждёт вашего ответа. Разбор — люди по одному: в архив, в контакты или оставить."_q);
		Ui::AddSkip(chats);
		title(chats, u"Список и архив"_q);
		const auto stories = toggle(chats, u"Скрыть истории"_q, st::menuIconStoriesArchiveSection, rpl::single(HideStories()));
		stories->toggledChanges() | rpl::on_next([](bool on) {
			SetState(u"hideStories"_q, on);
		}, stories->lifetime());
		const auto recent = toggle(chats, u"Скрыть недавние в поиске"_q, st::menuIconSearch, rpl::single(HideRecentSearch()));
		recent->toggledChanges() | rpl::on_next([](bool on) {
			SetState(u"hideRecentSearch"_q, on);
		}, recent->lifetime());
		const auto junk = toggle(chats, u"Архив без чужих каналов и групп"_q, st::menuIconArchiveOpen, rpl::single(HideArchiveJunkFlag()));
		junk->toggledChanges() | rpl::on_next([=](bool on) {
			SetHideArchiveJunk(session, on);
		}, junk->lifetime());
		const auto bots = toggle(chats, u"Архив без чужих ботов"_q, st::menuIconBotCommands, rpl::single(HideArchiveBotsFlag()));
		bots->toggledChanges() | rpl::on_next([=](bool on) {
			SetHideArchiveBots(session, on);
		}, bots->lifetime());
		Ui::AddSkip(chats);
		hint(chats, u"Настройки общие для телефона, ПК и Mac: поменяли здесь — через пару минут так же везде "
			u"(кроме VPN и аккаунтов)."_q);

		// ---------- Тишина ----------
		const auto calm = page();
		Ui::AddSkip(calm);
		const auto ghost = toggle(calm, u"Невидимка"_q, st::menuIconStealth, GhostValue());
		ghost->toggledChanges() | rpl::filter([](bool on) {
			return on != GhostActive();
		}) | rpl::on_next([=](bool on) {
			SetGhost(controller, on);
		}, ghost->lifetime());
		const auto focus = toggle(calm, u"Фокус"_q, st::menuIconTagFilter, FocusValue());
		focus->toggledChanges() | rpl::filter([](bool on) {
			return on != FocusActive();
		}) | rpl::on_next([=](bool on) {
			SetFocus(controller, on);
		}, focus->lifetime());
		link(calm, u"Чаты фокуса: "_q + QString::number(Focus().chats.size()), st::menuIconSelect)->setClickedCallback([=] {
			ShowFocusBox(controller);
		});
		Ui::AddSkip(calm);
		hint(calm, u"Невидимка — для всех вы «не в сети», без «печатает…». Фокус — то же, и выбранные чаты пропадают из списка."_q);
		Ui::AddSkip(calm);
		title(calm, u"Уведомления"_q);
		const auto muteAll = toggle(calm, u"Выключить все уведомления"_q, st::menuIconMute, MuteAllValue());
		muteAll->toggledChanges() | rpl::filter([](bool on) {
			return on != MuteAll();
		}) | rpl::on_next([=](bool on) {
			SetMuteAll(controller, on);
		}, muteAll->lifetime());
		const auto quiet = toggle(calm, u"Тихие группы"_q, st::menuIconGroups, rpl::single(QuietGroups()));
		quiet->toggledChanges() | rpl::on_next([](bool on) {
			SetQuietGroups(on);
		}, quiet->lifetime());
		Ui::AddSkip(calm);
		hint(calm, u"Тихие группы — где больше 30 непрочитанных, приходят без звука; упоминания и ответы вам — как обычно."_q);

		// ---------- Помощники ----------
		const auto helpers = page();
		Ui::AddSkip(helpers);
		title(helpers, u"Маяк"_q);
		link(helpers, u"Открыть Маяк"_q, st::menuIconLink)->setClickedCallback(
			closeAnd([=] { OpenMayak(controller); }));
		const auto hideMayak = toggle(helpers, u"Спрятать бота Маяка"_q, st::menuIconBot, rpl::single(HideMayakBot()));
		hideMayak->toggledChanges() | rpl::on_next([=](bool on) {
			SetHideMayakBot(session, on);
		}, hideMayak->lifetime());
		Ui::AddSkip(helpers);
		hint(helpers, u"«В Маяк» в меню сообщения — новый чат в Маяке с ним. "
			u"Спрятанный бот не виден в чатах, уведомления от него приходят."_q);

		// ---------- Связь ----------
		const auto connection = page();
		Ui::AddSkip(connection);
		title(connection, u"VPN StealthSurf"_q);
		const auto enabled = toggle(connection, u"Плюм через VPN"_q, st::menuIconIpAddress, rpl::single(VpnEnabled()));
		const auto url = connection->add(
			object_ptr<Ui::InputField>(
				connection,
				st::defaultInputField,
				rpl::single(u"Ссылка на подписку"_q),
				VpnUrl()),
			st::boxRowPadding);
		const auto list = Parse(ReadSubscription());
		const auto status = connection->add(
			object_ptr<Ui::FlatLabel>(
				connection,
				Xray
					? (u"Работает, сервер: "_q + ((VpnServer() < int(list.size()))
						? list[VpnServer()].name
						: QString()))
					: (LastError.isEmpty() ? u"VPN выключен"_q : (u"Ошибка: "_q + LastError)),
				st::boxDividerLabel),
			st::boxRowPadding);
		if (!list.empty()) {
			link(connection, u"Выбрать сервер"_q, st::menuIconSettings)->setClickedCallback([=] {
				auto names = std::vector<QString>();
				for (const auto &entry : list) {
					names.push_back(entry.name);
				}
				controller->show(Box([=](not_null<Ui::GenericBox*> choose) {
					SingleChoiceBox(choose, {
						.title = rpl::single(u"Сервер"_q),
						.options = names,
						.initialSelection = std::min(VpnServer(), int(names.size()) - 1),
						.callback = [=](int index) {
							SetState(u"vpnServer"_q, index);
							if (VpnEnabled()) {
								StartXray();
							}
						},
					});
				}));
			});
		}
		Ui::AddSkip(connection);
		hint(connection, u"Через подписку идёт только Плюм, другие программы не затрагиваются. Ссылка — в кабинете "
			u"StealthSurf или в Happ. Подключится по «Готово»."_q);
		Ui::AddSkip(connection);
		title(connection, u"Аккаунты"_q);
		for (const auto &account : Core::App().domain().orderedAccounts()) {
			if (!account->sessionExists()) {
				continue;
			}
			const auto hide = toggle(
				connection,
				u"Скрыть: "_q + AccountTitle(account),
				st::menuIconProfile,
				rpl::single(AccountHidden(account)));
			hide->toggledChanges() | rpl::on_next([=](bool on) {
				SetAccountHidden(account, on);
			}, hide->lifetime());
		}
		link(connection, u"Аккаунты с других устройств"_q, st::menuIconProfile)->setClickedCallback(
			closeAnd([=] { ShowAccountSync(); }));
		Ui::AddSkip(connection);
		hint(connection, u"Аккаунты с других устройств: один раз войдите паролем Плюма — дальше аккаунты сами "
			u"подтягиваются сюда с других ваших устройств (и отсюда туда). До 30 аккаунтов: ☰ → ваше имя → «Добавить аккаунт». Скрытые не видны в списке и молчат; "
			u"открыть — «Скрытые аккаунты» под списком. Все аккаунты — plume.amdiveev.ru/accounts."_q);

		tabs->sectionActivated() | rpl::on_next([=](int index) {
			for (auto i = 0; i != int(pages.size()); ++i) {
				pages[i]->toggle(i == index, anim::type::instant);
			}
		}, tabs->lifetime());

		box->addButton(rpl::single(u"Готово"_q), [=] {
			const auto subscription = url->getLastText().trimmed();
			const auto on = enabled->toggled() && !subscription.isEmpty();
			const auto changed = (subscription != VpnUrl());
			if (!changed && on == VpnEnabled()) {
				box->closeBox();
				return;
			}
			SetState(u"vpnUrl"_q, subscription);
			SetState(u"vpnEnabled"_q, on);
			if (!on) {
				StopXray();
				ApplyProxy(false);
				box->closeBox();
				return;
			}
			tabs->setActiveSection(3);
			status->setText(u"Подключаю…"_q);
			const auto start = [=] {
				if (StartXray()) {
					controller->showToast(u"VPN включён"_q);
					box->closeBox();
				} else {
					status->setText(u"Ошибка: "_q + LastError);
				}
			};
			if (changed || ReadSubscription().isEmpty()) {
				FetchSubscription([=](QString error) {
					if (error.isEmpty()) {
						start();
					} else {
						LastError = error;
						status->setText(u"Ошибка: "_q + error);
					}
				});
			} else {
				start();
			}
		});
	}));
}

} // namespace TgLite
